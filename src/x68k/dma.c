/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HD63450: four channels that move bytes, words or longwords between memory and a device (0 the floppy, 1 the hard disk, 2 the
// program's own, 3 the voice chip), one block, a chain of them, or one after another. An operand is moved whole, and its bus cycles
// are taken from the processor.
#include "x68k.h"

enum { COC = 0x80, BTC = 0x40, NDT = 0x20, ERR = 0x10, ACT = 0x08, DIT = 0x04, PCT = 0x02, PCS = 0x01 };
enum { STR = 0x80, CNT = 0x40, HLT = 0x20, SAB = 0x10, INT = 0x08 };
enum { ERROR_CONFIG = 1, ERROR_TIMING = 2, ERROR_ADDRESS = 4, ERROR_BUS = 8, ERROR_COUNT = 12, ERROR_ABORT = 17, IN_MEMORY = 1, IN_DEVICE = 2, IN_BASE = 3 };
enum { ARRAY = 2, LINK = 3 };

static unsigned chain(const struct X68Dma* c) { return c->ocr >> 2 & 3; }

static void changed(struct X68* x) { x->m.next = x->m.clock; }

static void fails(struct X68* x, struct X68Dma* c, unsigned error) {
	c->cer = (uint8_t) error;
	c->csr = (uint8_t) ((c->csr | COC | ERR) & ~ACT);
	c->ccr &= (uint8_t) ~(STR | CNT | SAB);
	changed(x);
}

static bool long32(struct X68* x, uint32_t at, uint32_t* v) {
	uint16_t high, low;
	if (!x68BusGet(x, at, &high, true, true) || !x68BusGet(x, at + 2, &low, true, true)) {
		return false;
	}
	*v = (uint32_t) high << 16 | low;
	return true;
}

// The next of a chain's blocks
static bool loadBlock(struct X68* x, struct X68Dma* c) {
	uint32_t next = 0;
	if (c->bar & 1) {
		fails(x, c, ERROR_ADDRESS | IN_BASE);
		return false;
	}
	if (!long32(x, c->bar, &c->mar) || !x68BusGet(x, c->bar + 4, &c->mtc, true, true) || (chain(c) == LINK && !long32(x, c->bar + 6, &next))) {
		fails(x, c, ERROR_BUS | IN_BASE);
		return false;
	}
	if (chain(c) == LINK) {
		c->bar = next;
	} else {
		c->bar += 6;
		c->btc--;
	}
	if (!c->mtc) {
		fails(x, c, ERROR_COUNT | IN_MEMORY);
		return false;
	}
	return true;
}

static void start(struct X68* x, struct X68Dma* c) {
	if (c->csr & (COC | BTC | NDT | ERR | ACT)) {
		fails(x, c, ERROR_TIMING);
		return;
	}
	c->cer = 0;
	if (chain(c) == 1 || (c->dcr >> 6) == 1 || (c->scr & 3) == 3 || (c->scr >> 2 & 3) == 3) {
		fails(x, c, ERROR_CONFIG);
		return;
	}
	if (chain(c)) {
		if (chain(c) == ARRAY && !c->btc) {
			fails(x, c, ERROR_COUNT | IN_BASE);
			return;
		}
		c->csr |= ACT;
		if (!loadBlock(x, c)) {
			return;
		}
	} else if (!c->mtc) {
		fails(x, c, ERROR_COUNT | IN_MEMORY);
		return;
	}
	c->csr |= ACT;
	c->first = 1;
	changed(x);
}

static void blockEnds(struct X68* x, struct X68Dma* c, int channel) {
	if (chain(c) == ARRAY ? c->btc != 0 : chain(c) == LINK && c->bar) {
		loadBlock(x, c);
		return;
	}
	if (c->ccr & CNT) {
		c->ccr &= (uint8_t) ~CNT;
		c->csr |= BTC;
		c->mar = c->bar;
		c->mtc = c->btc;
		c->mfc = c->bfc;
		if (!c->mtc) {
			fails(x, c, ERROR_COUNT | IN_BASE);
		}
		changed(x);
		return;
	}
	c->csr = (uint8_t) ((c->csr | COC) & ~ACT);
	c->ccr &= (uint8_t) ~STR;
	if (!channel) {
		x68DiskEnds(x);
	}
	changed(x);
}

static uint32_t moved(uint32_t address, unsigned how, unsigned by) {
	return (how == 1 ? address + by : how == 2 ? address - by : address) & 0xFFFFFF;
}

static bool getByte(struct X68* x, uint32_t at, uint8_t* v) {
	uint16_t word;
	bool const ok = x68BusGet(x, at & ~1u, &word, !(at & 1), at & 1);
	*v = (uint8_t) (at & 1 ? word : word >> 8);
	return ok;
}

static bool putByte(struct X68* x, uint32_t at, uint8_t v) { return x68BusPut(x, at & ~1u, (uint16_t) (v << 8 | v), !(at & 1), at & 1); }

static void operand(struct X68* x, int channel) {
	struct X68Dma* const c = &x->m.dma[channel];
	unsigned const size = c->ocr >> 4 & 3, bytes = size == 1 ? 2 : size == 2 ? 4 : 1;
	unsigned const memory = c->scr >> 2 & 3, device = c->scr & 3;
	bool const toMemory = c->ocr & 0x80, wide = c->dcr & 0x08;
	if (bytes > 1 && ((c->mar & 1) || (wide && (c->dar & 1)))) {
		fails(x, c, ERROR_ADDRESS | (c->mar & 1 ? IN_MEMORY : IN_DEVICE));
		return;
	}
	uint8_t data[4];
	// (An 8-bit port's bytes are at every other address)
	unsigned const apart = wide ? 1 : 2;
	bool memoryOk = true, deviceOk = true;
	for (int side = 0; side < 2; side++) {
		bool const isMemory = side == (toMemory ? 1 : 0), reads = !side;
		bool ok = true;
		if (bytes > 1 && (isMemory || wide)) {
			uint32_t const at = isMemory ? c->mar : c->dar;
			for (unsigned i = 0; i < bytes && ok; i += 2) {
				uint16_t word = (uint16_t) (data[i] << 8 | data[i + 1]);
				ok = reads ? x68BusGet(x, at + i, &word, true, true) : x68BusPut(x, at + i, word, true, true);
				if (reads) {
					data[i] = (uint8_t) (word >> 8);
					data[i + 1] = (uint8_t) word;
				}
			}
		} else {
			for (unsigned i = 0; i < bytes && ok; i++) {
				uint32_t const at = isMemory ? c->mar + i : c->dar + i * apart;
				ok = reads ? getByte(x, at, &data[i]) : putByte(x, at, data[i]);
			}
		}
		if (!ok) {
			*(isMemory ? &memoryOk : &deviceOk) = false;
			break;
		}
	}
	if (!memoryOk || !deviceOk) {
		fails(x, c, ERROR_BUS | (memoryOk ? IN_DEVICE : IN_MEMORY));
		return;
	}
	c->mar = moved(c->mar, memory, bytes);
	c->dar = moved(c->dar, device, bytes * apart);
	c->first = 0;
	if (!--c->mtc) {
		blockEnds(x, c, channel);
	}
}

// At a limited rate it has 2^(BT + 4) clocks of every 2^(BT + BR + 5). By a real machine's copying at all sixteen rates it begins
// nothing with too few of them left, and what it takes too many is less of the next turn's, but of none after that
enum { LEAST_LEFT = 10 };
static uint64_t burst(const struct X68* x) { return 16u << (x->m.dmaRate >> 2 & 3); }
static uint64_t period(const struct X68* x) { return burst(x) << ((x->m.dmaRate & 3) + 1); }

static bool wants(const struct X68* x, const struct X68Dma* c) {
	if (!(c->csr & ACT) || (c->ccr & HLT)) {
		return false;
	}
	switch (c->ocr & 3) {
	case 0: return x->m.clock >= x->m.dmaRests && (x->m.clock & (period(x) - 1)) + LEAST_LEFT <= burst(x);
	case 1: return true;
	case 2: return c->asked;
	default: return c->first || c->asked;
	}
}

static int next(const struct X68* x) {
	int best = -1;
	for (int i = 0; i < 4; i++) {
		int const n = (x->m.dmaTurn + 1 + i) & 3;   // (those as high take turns)
		if (wants(x, &x->m.dma[n]) && (best < 0 || (x->m.dma[n].cpr & 3) < (x->m.dma[best].cpr & 3))) {
			best = n;
		}
	}
	return best;
}

// When a channel at a limited rate next begins: the bus is its own then even in the middle of a long instruction
uint64_t x68DmaNext(const struct X68* x) {
	bool limited = false;
	for (int i = 0; i < 4; i++) {
		struct X68Dma const* const c = &x->m.dma[i];
		limited |= (c->csr & ACT) && !(c->ccr & HLT) && !(c->ocr & 3);
	}
	if (!limited) {
		return UINT64_MAX;
	}
	uint64_t const at = x->m.clock > x->m.dmaRests ? x->m.clock : x->m.dmaRests, into = at & (period(x) - 1);
	return into + LEAST_LEFT <= burst(x) ? at : at - into + period(x);
}

bool x68DmaBusy(const struct X68* x) {
	return ((x->m.dma[0].csr | x->m.dma[1].csr | x->m.dma[2].csr | x->m.dma[3].csr) & ACT) && next(x) >= 0;
}

void x68DmaRun(struct X68* x) {
	int const n = next(x);
	if (n >= 0) {
		bool const limited = !(x->m.dma[n].ocr & 3);
		uint64_t const from = x->m.clock & ~(period(x) - 1), share = burst(x);
		x->m.dmaTurn = (uint8_t) n;
		uint64_t const owed = (x->m.dmaRests & ~(period(x) - 1)) == from ? x->m.dmaOwed : 0;
		x->dmaLimited = limited;
		operand(x, n);
		x->dmaLimited = false;
		if (limited) {
			uint64_t const used = x->m.clock - from - owed, much = used > share ? used - share : 0, over = much < share ? much : share;
			x->m.dmaOwed = (uint8_t) over;
			x->m.dmaRests = over ? from + period(x) + over : x->m.clock + 4;   // (the processor has a cycle between)
			changed(x);
		}
	}
}

void x68DmaAsk(struct X68* x, int channel, bool asked) {
	struct X68Dma* const c = &x->m.dma[channel];
	c->csr |= c->asked == asked || !asked ? 0 : PCT;
	c->asked = asked;
}

int x68DmaVector(struct X68* x, bool take) {
	(void) take;
	int best = -1;
	for (int i = 0; i < 4; i++) {
		const struct X68Dma* const c = &x->m.dma[i];
		uint8_t const why = (uint8_t) (COC | BTC | NDT | ERR | ((c->dcr & 3) == 1 ? PCT : 0));
		if ((c->ccr & INT) && (c->csr & why) && (best < 0 || (c->cpr & 3) < (x->m.dma[best].cpr & 3))) {
			best = i;
		}
	}
	return best < 0 ? -1 : x->m.dma[best].csr & ERR ? x->m.dma[best].eiv : x->m.dma[best].niv;
}

static uint8_t get(const struct X68* x, unsigned at) {
	const struct X68Dma* const c = &x->m.dma[at >> 6 & 3];
	switch (at & 63) {
	case 0x00: return (uint8_t) (c->csr & ~PCS) | (c->asked ? 0 : PCS);
	case 0x01: return c->cer;
	case 0x04: return c->dcr;
	case 0x05: return c->ocr;
	case 0x06: return c->scr;
	case 0x07: return c->ccr;
	case 0x0A: return (uint8_t) (c->mtc >> 8);
	case 0x0B: return (uint8_t) c->mtc;
	case 0x0C: case 0x0D: case 0x0E: case 0x0F: return (uint8_t) (c->mar >> ((3 - (at & 3)) * 8));
	case 0x14: case 0x15: case 0x16: case 0x17: return (uint8_t) (c->dar >> ((3 - (at & 3)) * 8));
	case 0x1A: return (uint8_t) (c->btc >> 8);
	case 0x1B: return (uint8_t) c->btc;
	case 0x1C: case 0x1D: case 0x1E: case 0x1F: return (uint8_t) (c->bar >> ((3 - (at & 3)) * 8));
	case 0x25: return c->niv;
	case 0x27: return c->eiv;
	case 0x29: return c->mfc;
	case 0x2D: return c->cpr;
	case 0x31: return c->dfc;
	case 0x39: return c->bfc;
	case 0x3F: return (at >> 6 & 3) == 3 ? x->m.dmaRate : 0;
	default: return 0;
	}
}

static void putLong(uint32_t* v, unsigned at, uint8_t b) {
	unsigned const by = (3 - (at & 3)) * 8;
	*v = ((*v & ~(0xFFu << by)) | (uint32_t) b << by) & 0xFFFFFF;
}

static void put(struct X68* x, unsigned at, uint8_t v) {
	struct X68Dma* const c = &x->m.dma[at >> 6 & 3];
	unsigned const reg = at & 63;
	// While it runs, its settings can't be changed
	if ((c->csr & ACT) && (reg == 4 || reg == 5 || reg == 6 || (reg >= 0x0A && reg < 0x18) || reg == 0x29 || reg == 0x31)) {
		fails(x, c, ERROR_TIMING);
		return;
	}
	switch (reg) {
	case 0x00:
		c->csr &= (uint8_t) ~(v & (COC | BTC | NDT | ERR | DIT | PCT));
		c->cer = c->csr & ERR ? c->cer : 0;
		changed(x);
		break;
	case 0x04: c->dcr = v & 0xFB; break;
	case 0x05: c->ocr = v; break;
	case 0x06: c->scr = v & 15; break;
	case 0x07:
		c->ccr = (uint8_t) ((v & (HLT | INT)) | (c->ccr & (STR | CNT)));
		if ((v & SAB) && ((c->ccr & STR) || (c->csr & ACT))) {    // (there's nothing to abort in one that rests)
			fails(x, c, ERROR_ABORT);
			break;
		}
		if (v & STR) {
			c->ccr |= STR;
			start(x, c);
		}
		if (v & CNT) {
			if (chain(c)) {
				fails(x, c, ERROR_CONFIG);
			} else if (!(c->csr & ACT) || (c->csr & BTC)) {
				fails(x, c, ERROR_TIMING);
			} else {
				c->ccr |= CNT;
			}
		}
		changed(x);
		break;
	case 0x0A: c->mtc = (uint16_t) (v << 8 | (c->mtc & 0xFF)); break;
	case 0x0B: c->mtc = (uint16_t) ((c->mtc & 0xFF00) | v); break;
	case 0x0C: case 0x0D: case 0x0E: case 0x0F: putLong(&c->mar, at, v); break;
	case 0x14: case 0x15: case 0x16: case 0x17: putLong(&c->dar, at, v); break;
	case 0x1A: c->btc = (uint16_t) (v << 8 | (c->btc & 0xFF)); break;
	case 0x1B: c->btc = (uint16_t) ((c->btc & 0xFF00) | v); break;
	case 0x1C: case 0x1D: case 0x1E: case 0x1F: putLong(&c->bar, at, v); break;
	case 0x25: c->niv = v; break;
	case 0x27: c->eiv = v; break;
	case 0x29: c->mfc = v & 7; break;
	case 0x2D: c->cpr = v & 3; break;
	case 0x31: c->dfc = v & 7; break;
	case 0x39: c->bfc = v & 7; break;
	case 0x3F: x->m.dmaRate = (at >> 6 & 3) == 3 ? v & 15 : x->m.dmaRate; break;
	default: break;
	}
}

uint16_t x68DmaRead(struct X68* x, uint32_t address) {
	return (uint16_t) (get(x, address & 0xFE) << 8 | get(x, (address & 0xFE) | 1));
}

void x68DmaWrite(struct X68* x, uint32_t address, uint16_t v, bool upper, bool lower) {
	if (upper) {
		put(x, address & 0xFE, (uint8_t) (v >> 8));
	}
	if (lower) {
		put(x, (address & 0xFE) | 1, (uint8_t) v);
	}
}
