/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The A3000's SCSI at $DD0000. The DMA controller's registers are as Commodore's A3000+ specification (2.4.1) and the
// SDMAC's own description have them, the WD33C93A as its data sheet has it (the numbers here are that one's), and which of
// it all is needed as Kickstart's scsi.device uses it (40.68). The disk answers as SCSI-2 has it. Guesses: how long the disk
// takes to answer, and how much goes over the bus in a line.
#include "ami.h"

#include <string.h>

enum { DIRECTION = 2, INTERRUPTS = 4, PERIPHERAL_RESET = 16 };                      // the DMA controller's control register
enum { OWN = 0, CONTROL = 1, TIMEOUT = 2, CDB = 3, LUN = 0x0F, PROGRESS = 0x10, COUNT = 0x12, TARGET = 0x15, STATUS = 0x17, COMMAND = 0x18, DATA = 0x19, AUXILIARY = 0x1F };
enum { ASKING = 0x80, BUSY = 0x20, READY = 1 };                                     // the auxiliary status (6.2.1)
// The bus's phases, numbered as the chip's status codes have them, and none
enum { DATA_OUT = 0, DATA_IN = 1, COMMAND_OUT = 2, STATUS_IN = 3, MESSAGE_OUT = 6, MESSAGE_IN = 7, FREE = 8 };
enum { SELECTED = 0x11, ALL_DONE = 0x16, DONE = 0x18, PAUSED = 0x20, INVALID = 0x40, TIMED_OUT = 0x42, OTHER_PHASE = 0x48, LEFT = 0x85, WANTED = 0x88 };
enum { NOTHING, ACT, ASK };                                                         // what's waited for
enum { GOOD = 0, CHECK = 2, NO_SENSE = 0, ILLEGAL = 5 };
enum { LINE_BYTES = 256 };

void scsiPower(struct Ami* a) {
	memset(&a->scsi, 0, sizeof(a->scsi));
	a->scsi.phase = FREE;
}

bool scsiAt(const struct Ami* a, uint32_t address) { return a->model == AMI_A3000 && address >> 8 == 0xDD00; }
bool scsiAsks(const struct Ami* a) { return a->scsi.asks && a->scsi.control & INTERRUPTS && a->model == AMI_A3000; }

static uint32_t count(const struct AmiScsi* s) { return (uint32_t) s->reg[COUNT] << 16 | (uint32_t) s->reg[COUNT + 1] << 8 | s->reg[COUNT + 2]; }
static void setCount(struct AmiScsi* s, uint32_t n) {
	s->reg[COUNT] = (uint8_t) (n >> 16), s->reg[COUNT + 1] = (uint8_t) (n >> 8), s->reg[COUNT + 2] = (uint8_t) n;
}

// Its interrupt, a line from now, or once the one before has been seen
static void ask(struct AmiScsi* s, uint8_t status) {
	if (s->asks || s->waiting == ASK) {
		s->queued = 1;
		s->queuedStatus = status;
		return;
	}
	s->reg[STATUS] = status;
	s->wait = 1;
	s->waiting = ASK;
}
static void finish(struct AmiScsi* s, uint8_t status) {
	s->command = 0;
	ask(s, status);
}

// --- The disk

static void statusNext(struct AmiScsi* s, uint8_t status, uint8_t sense) {
	s->status = status;
	s->sense = sense;
	s->phase = STATUS_IN;
	s->reply = 0;
}

static void answer(struct AmiScsi* s, unsigned size, uint32_t most) {
	s->left = most < size ? most : size;
	s->size = (uint16_t) size;
	s->at = 0;
	statusNext(s, GOOD, NO_SENSE);
	s->phase = s->left ? DATA_IN : STATUS_IN;
}

static void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t) (v >> 24), p[1] = (uint8_t) (v >> 16), p[2] = (uint8_t) (v >> 8), p[3] = (uint8_t) v; }

static void transfer(struct Ami* a, uint32_t sector, uint32_t sectors, bool in) {
	struct AmiScsi* const s = &a->scsi;
	if (sector > a->hardSectors || sectors > a->hardSectors - sector) {
		statusNext(s, CHECK, ILLEGAL);
		return;
	}
	statusNext(s, GOOD, NO_SENSE);
	s->sector = sector;
	s->left = sectors * SCSI_BLOCK;
	s->at = 0;
	s->size = in ? 0 : SCSI_BLOCK;
	s->dataIn = 1;   // (the sectors', and not an answer's)
	s->phase = !sectors ? STATUS_IN : in ? DATA_IN : DATA_OUT;
}

static unsigned commandSize(const struct AmiScsi* s, uint8_t first) {
	unsigned const group = first >> 5;
	return group == 0 ? 6 : group == 1 || group == 2 ? 10 : group == 5 ? 12 : s->advanced && s->reg[OWN] & 15 && (s->reg[OWN] & 15) < 12 ? s->reg[OWN] & 15 : 6;
}

static void obey(struct Ami* a) {
	struct AmiScsi* const s = &a->scsi;
	const uint8_t* const c = s->bytes;
	uint32_t const small = (uint32_t) (c[1] & 31) << 16 | (uint32_t) c[2] << 8 | c[3];
	uint32_t const large = (uint32_t) c[2] << 24 | (uint32_t) c[3] << 16 | (uint32_t) c[4] << 8 | c[5];
	uint8_t const sense = s->sense;
	s->dataIn = 0;
	memset(s->block, 0, sizeof(s->block));
	if (s->reg[LUN] & 7 && c[0] != 0x12 && c[0] != 0x03) {
		statusNext(s, CHECK, ILLEGAL);
		return;
	}
	switch (c[0]) {
	case 0x00: case 0x01: case 0x0B: case 0x15: case 0x1B: case 0x1E: case 0x2B: case 0x2F: case 0x35:   // ready, seeks, stops and the like
		if (c[0] == 0x15 && c[4]) {   // (MODE SELECT: what it's sent isn't looked at)
			statusNext(s, GOOD, NO_SENSE);
			s->left = c[4], s->at = 0, s->size = SCSI_BLOCK;
			s->phase = DATA_OUT;
			return;
		}
		statusNext(s, GOOD, NO_SENSE);
		return;
	case 0x03:
		s->block[0] = 0x70, s->block[2] = sense, s->block[7] = 10;
		s->block[12] = sense == ILLEGAL ? 0x20 : 0;
		answer(s, 18, c[4] ? c[4] : 4);
		return;
	case 0x08: transfer(a, small, c[4] ? c[4] : 256, true); return;
	case 0x0A: transfer(a, small, c[4] ? c[4] : 256, false); return;
	case 0x28: transfer(a, large, (uint32_t) c[7] << 8 | c[8], true); return;
	case 0x2A: transfer(a, large, (uint32_t) c[7] << 8 | c[8], false); return;
	case 0x12:
		s->block[0] = s->reg[LUN] & 7 ? 0x7F : 0;
		s->block[2] = s->block[3] = 2, s->block[4] = 31;
		memcpy(s->block + 8, "ARQAMI  DISK            1.0 ", 28);
		answer(s, 36, c[4]);
		return;
	case 0x25:
		put32(s->block, a->hardSectors - 1);
		put32(s->block + 4, SCSI_BLOCK);
		answer(s, 8, 8);
		return;
	case 0x1A: {
		// (The pages of its tracks and of its cylinders)
		uint8_t* const p = s->block;
		unsigned n = 12;
		unsigned const page = c[2] & 63;
		p[3] = 8;
		put32(p + 4, a->hardSectors & 0xFFFFFF);
		put32(p + 8, SCSI_BLOCK);
		if (page == 3 || page == 63) {
			p[n] = 3, p[n + 1] = 22, p[n + 11] = 63, p[n + 12] = SCSI_BLOCK >> 8;
			n += 24;
		}
		if (page == 4 || page == 63) {
			uint32_t const cylinders = a->hardSectors / (16 * 63);
			p[n] = 4, p[n + 1] = 22, p[n + 2] = (uint8_t) (cylinders >> 16), p[n + 3] = (uint8_t) (cylinders >> 8), p[n + 4] = (uint8_t) cylinders, p[n + 5] = 16;
			n += 24;
		}
		p[0] = (uint8_t) (n - 1);
		answer(s, n, c[4]);
		return;
	}
	default: statusNext(s, CHECK, ILLEGAL); return;
	}
}

static void messageDone(struct AmiScsi* s) {
	s->attention = 0;
	s->got = 0;
	if (s->bytes[0] == 1 || (s->bytes[0] < 0x80 && s->bytes[0] != 8)) {
		s->reply = 7;   // (rejected: it doesn't send at the driver's speeds)
		s->phase = MESSAGE_IN;
		return;
	}
	s->phase = COMMAND_OUT;
}

// A byte to it
static void take(struct Ami* a, uint8_t v) {
	struct AmiScsi* const s = &a->scsi;
	switch (s->phase) {
	case MESSAGE_OUT:
		if (!s->got && v >= 0x80) {
			s->reg[LUN] = (uint8_t) ((s->reg[LUN] & 0xF8) | (v & 7));
			s->bytes[0] = v;
			return;   // (another message may follow while there's attention)
		}
		if (s->got < sizeof(s->bytes)) {
			s->bytes[s->got++] = v;
		}
		return;
	case COMMAND_OUT:
		s->wants = (uint8_t) commandSize(s, s->got ? s->bytes[0] : v);
		s->bytes[s->got++] = v;
		if (s->got >= s->wants) {
			s->got = 0;
			obey(a);
		}
		return;
	case DATA_OUT:
		s->block[s->at++] = v;
		if (s->at >= SCSI_BLOCK) {
			s->at = 0;
			if (s->dataIn && s->sector < a->hardSectors) {
				ideStore(a, s->sector++, s->block);
			}
		}
		if (!--s->left) {
			s->phase = STATUS_IN;
		}
		return;
	}
}

// And one from it
static uint8_t give(struct Ami* a) {
	struct AmiScsi* const s = &a->scsi;
	uint8_t v = 0;
	switch (s->phase) {
	case DATA_IN:
		if (s->at >= s->size && s->dataIn && s->sector < a->hardSectors) {
			memcpy(s->block, ideSector(a, s->sector++), SCSI_BLOCK);
			s->at = 0;
			s->size = SCSI_BLOCK;
		}
		v = s->at < s->size ? s->block[s->at++] : 0;
		if (!--s->left) {
			s->phase = STATUS_IN;
		}
		return v;
	case STATUS_IN:
		s->phase = MESSAGE_IN;
		return s->status;
	case MESSAGE_IN: return s->reply;
	}
	return v;
}

// A message was taken: a command's last one ends it all
static void messageOver(struct AmiScsi* s) { s->phase = s->reply ? COMMAND_OUT : FREE; }

// --- The chip

static bool combined(const struct AmiScsi* s) { return s->command == 8 || s->command == 9; }
static bool byDma(const struct AmiScsi* s) { return s->reg[CONTROL] >> 5 && s->phase <= DATA_IN; }
static bool sends(const struct AmiScsi* s) { return !(s->phase & 1); }
static bool dataReady(const struct AmiScsi* s) {
	return (s->command & 0x7F) == 0x20 ? s->waiting == NOTHING && !byDma(s) : combined(s) && s->phase <= DATA_IN && s->waiting == NOTHING && !byDma(s);
}

// Everything of a combined command (7.6.1) that needs no data from the machine
static void carryOn(struct Ami* a) {
	struct AmiScsi* const s = &a->scsi;
	while (combined(s)) {
		uint32_t const left = count(s);
		switch (s->phase) {
		case MESSAGE_OUT:
			s->bytes[0] = (uint8_t) (0x80 | (s->reg[LUN] & 7));
			messageDone(s);
			s->reg[PROGRESS] = 0x20;
			break;
		case COMMAND_OUT:
			for (unsigned i = 0, n = commandSize(s, s->reg[CDB]); i < n && s->phase == COMMAND_OUT; i++) {
				take(a, s->reg[CDB + i]);
				s->reg[PROGRESS] = (uint8_t) (0x31 + i);
			}
			break;
		case DATA_IN: case DATA_OUT:
			if (!left) {
				finish(s, (uint8_t) (OTHER_PHASE | s->phase));
			}
			return;
		case STATUS_IN:
			if (left) {
				finish(s, OTHER_PHASE | STATUS_IN);
				return;
			}
			s->reg[LUN] = give(a);
			s->reg[PROGRESS] = 0x50;
			break;
		case MESSAGE_IN:
			s->reg[PROGRESS] = 0x60;
			messageOver(s);
			finish(s, ALL_DONE);
			if (!(s->reg[CONTROL] & 8)) {
				ask(s, LEFT);
			}
			return;
		default: finish(s, 0x41); return;
		}
	}
}

// After each byte of a transfer: whether it's over
static bool moved(struct Ami* a, uint8_t phase) {
	struct AmiScsi* const s = &a->scsi;
	bool const single = s->command & 0x80;
	uint32_t const left = single ? 0 : count(s) - 1;
	if (!single) {
		setCount(s, left);
	}
	if (combined(s)) {
		if (!left) {
			s->reg[PROGRESS] = 0x46;
		}
		if (left && s->phase == phase) {
			return false;
		}
		carryOn(a);
		return true;
	}
	if (phase == MESSAGE_OUT && !left) {
		messageDone(s);
	}
	if (phase == MESSAGE_IN) {
		finish(s, PAUSED);
		return true;
	}
	if (left && s->phase == phase) {
		return false;
	}
	finish(s, (uint8_t) ((left ? OTHER_PHASE : DONE) | s->phase));
	return true;
}

static uint8_t* memoryAt(struct Ami* a, uint32_t address) {
	uint8_t* const fast = amiFast(a, address);
	return fast ? fast : address < amiModels[a->model].chipSize ? a->chip + address : NULL;
}

static void dma(struct Ami* a) {
	struct AmiScsi* const s = &a->scsi;
	for (int i = 0; i < LINE_BYTES; i++) {
		uint8_t const phase = s->phase;
		uint8_t* const p = memoryAt(a, s->address++);
		if (phase == DATA_OUT) {
			take(a, p ? *p : 0xFF);
		} else {
			uint8_t const v = give(a);
			if (p) {
				*p = v;
			}
		}
		if (moved(a, phase)) {
			return;
		}
	}
}

static void later(struct AmiScsi* s, unsigned lines) {
	s->wait = (uint16_t) lines;
	s->waiting = ACT;
}

static void command(struct Ami* a, uint8_t c) {
	struct AmiScsi* const s = &a->scsi;
	s->reg[COMMAND] = c;
	switch (c & 0x7F) {
	case 0x00:
		s->advanced = s->reg[OWN] >> 3 & 1;
		memset(s->reg + 1, 0, SCSI_REGISTERS - 1);
		s->phase = FREE;
		s->command = s->asks = s->queued = s->attention = s->waiting = s->got = 0;
		ask(s, s->advanced);
		return;
	case 0x01:
		if (s->command) {
			bool const free = s->phase == FREE;
			s->waiting = NOTHING;
			finish(s, (uint8_t) (free ? 0x22 : 0x28 | s->phase));
		}
		return;
	case 0x02:
		s->attention = 1;
		return;
	case 0x03:
		if (s->phase == MESSAGE_IN && !s->command) {
			messageOver(s);
			ask(s, (uint8_t) (s->phase == FREE ? LEFT : WANTED | s->phase));
		}
		return;
	case 0x04:
		s->phase = FREE;
		s->command = 0;
		s->waiting = NOTHING;
		return;
	case 0x06: case 0x07: case 0x08: case 0x09:
		s->command = c & 0x7F;
		if (s->phase != FREE) {
			// (A combined one that goes on from where it was)
			later(s, 1);
			return;
		}
		s->reg[PROGRESS] = 0;
		// (The timeout in eighths of a millisecond at 1 MHz, and the A3000 has it at 14.3: Kickstart's own sum, 6.2.5)
		later(s, a->hard && !(s->reg[TARGET] & 7) ? 4 : s->reg[TIMEOUT] * 9u + 1);
		return;
	case 0x20:
		s->command = c;
		later(s, 1);
		return;
	default:
		ask(s, INVALID);
		return;
	}
}

// What a command comes to when its time's up
static void act(struct Ami* a) {
	struct AmiScsi* const s = &a->scsi;
	bool const here = a->hard && !(s->reg[TARGET] & 7);
	if ((s->command & 0x7F) == 0x20) {
		if (s->phase == FREE) {
			finish(s, INVALID);
		} else if (!(s->command & 0x80) && !count(s)) {
			finish(s, (uint8_t) (DONE | s->phase));
		}
		return;   // (and the data goes as it's asked for)
	}
	if (s->phase == FREE) {
		if (!here) {
			finish(s, TIMED_OUT);
			return;
		}
		s->got = 0;
		s->phase = s->command == 6 || s->command == 8 ? MESSAGE_OUT : COMMAND_OUT;
		s->reg[PROGRESS] = 0x10;
		if (!combined(s)) {
			finish(s, SELECTED);
			ask(s, (uint8_t) (WANTED | s->phase));
			return;
		}
	}
	carryOn(a);
}

void scsiLine(struct Ami* a) {
	struct AmiScsi* const s = &a->scsi;
	if (a->model != AMI_A3000) {
		return;
	}
	if (s->waiting) {
		if (!--s->wait) {
			uint8_t const what = s->waiting;
			s->waiting = NOTHING;
			if (what == ASK) {
				s->asks = 1;
			} else {
				act(a);
			}
		}
	} else if (s->running && s->command && byDma(s) && !s->asks) {
		dma(a);
	}
}

// --- As the processor sees them

static uint8_t chipRead(struct Ami* a) {
	struct AmiScsi* const s = &a->scsi;
	uint8_t const n = s->select;
	if (n == DATA) {
		if (dataReady(s) && !sends(s)) {
			uint8_t const phase = s->phase, v = give(a);
			moved(a, phase);
			return v;
		}
		return s->reg[DATA];
	}
	if (n == STATUS && s->asks) {
		uint8_t const v = s->reg[STATUS];
		s->asks = 0;
		if (s->queued) {
			s->queued = 0;
			ask(s, s->queuedStatus);
			// (It's there to be read only as it asks)
		}
		s->select++;
		return v;
	}
	uint8_t const v = n < SCSI_REGISTERS ? s->reg[n] : 0xFF;
	s->select = (uint8_t) (n == COMMAND || n == AUXILIARY ? n : (n + 1) & 31);
	return v;
}

static void chipWrite(struct Ami* a, uint8_t v) {
	struct AmiScsi* const s = &a->scsi;
	uint8_t const n = s->select;
	if (n == DATA) {
		if (dataReady(s) && sends(s)) {
			uint8_t const phase = s->phase;
			take(a, v);
			moved(a, phase);
		}
		return;
	}
	if (n == COMMAND) {
		command(a, v);
		return;
	}
	if (n < SCSI_REGISTERS && n != STATUS) {
		s->reg[n] = v;
	}
	s->select = (uint8_t) (n == AUXILIARY ? n : (n + 1) & 31);
}

static uint8_t auxiliary(const struct AmiScsi* s) {
	return (uint8_t) ((s->asks ? ASKING : 0) | (s->command ? BUSY : 0) | (dataReady(s) ? READY : 0));
}

static void strobe(struct AmiScsi* s, unsigned at) {
	switch (at >> 2) {
	case 0x10 >> 2: s->running = 1; break;
	case 0x3C >> 2: s->running = 0; break;
	}   // (Nothing's left behind to be flushed, and the chip's own interrupt goes only when its status is read)
}

static uint8_t byteRead(struct Ami* a, unsigned at) {
	struct AmiScsi* const s = &a->scsi;
	strobe(s, at);
	switch (at) {
	case 0x04: case 0x05: case 0x06: case 0x07: return (uint8_t) (s->words >> 8 * (7 - at));
	case 0x0B: return s->control;
	case 0x0C: case 0x0D: case 0x0E: case 0x0F: return (uint8_t) (s->address >> 8 * (0x0F - at));
	case 0x1F: return (uint8_t) ((s->asks ? 0xC0 | (s->control & INTERRUPTS ? 0x10 : 0) : 0) | 1);   // (its FIFO is always empty)
	case 0x41: case 0x49: return auxiliary(s);
	case 0x43: case 0x47: return chipRead(a);
	}
	return 0;
}

static void byteWrite(struct Ami* a, unsigned at, uint8_t v) {
	struct AmiScsi* const s = &a->scsi;
	strobe(s, at);
	switch (at) {
	case 0x04: case 0x05: case 0x06: case 0x07: s->words = (s->words & ~(255u << 8 * (7 - at))) | (uint32_t) v << 8 * (7 - at); break;
	case 0x0B:
		if (v & PERIPHERAL_RESET) {
			uint8_t const control = v;
			scsiPower(a);
			s->control = control;
		}
		s->control = v;
		break;
	case 0x0C: case 0x0D: case 0x0E: case 0x0F:
		s->address = (s->address & ~(255u << 8 * (0x0F - at))) | (uint32_t) v << 8 * (0x0F - at);
		s->address &= ~1u;
		break;
	case 0x41: case 0x49: s->select = v & 31; break;
	case 0x43: case 0x47: chipWrite(a, v); break;
	}
}

uint16_t scsiRead(struct Ami* a, uint32_t address, bool upper, bool lower) {
	unsigned const at = address & 0xFE;
	uint8_t const high = upper ? byteRead(a, at) : 0xFF;
	return (uint16_t) (high << 8 | (lower ? byteRead(a, at + 1) : 0xFF));
}

void scsiWrite(struct Ami* a, uint32_t address, uint16_t data, bool upper, bool lower) {
	unsigned const at = address & 0xFE;
	if (upper) {
		byteWrite(a, at, (uint8_t) (data >> 8));
	}
	if (lower) {
		byteWrite(a, at + 1, (uint8_t) data);
	}
}

void scsiLoaded(struct Ami* a) {
	struct AmiScsi* const s = &a->scsi;
	s->phase = s->phase <= FREE ? s->phase : FREE;
	s->select &= 31;
	s->size = s->size <= SCSI_BLOCK ? s->size : SCSI_BLOCK;
	s->at = s->at < SCSI_BLOCK ? s->at : s->phase == DATA_IN ? SCSI_BLOCK : 0;
	s->got = s->got < sizeof(s->bytes) ? s->got : 0;
	s->waiting = s->waiting <= ASK ? s->waiting : NOTHING;
	s->wait = s->waiting && !s->wait ? 1 : s->wait;
	s->left = s->phase <= DATA_IN && !s->left ? 1 : s->left;
}
