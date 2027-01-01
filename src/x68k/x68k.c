/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The X68000's ports, sound, keyboard, mouse, drives and interrupts, and what happens when
#include "x68k.h"

#include <string.h>

#define OPM_NAME(x) x68Opm##x
#define OPM_Y struct Opm* y
#define OPM_CT(y, pins) opmPins(pins)
static void opmPins(unsigned pins);
#include "opm.inc"

enum { MFP_HZ = 4000000, OPM_HZ = 4000000, OPM_SAMPLE = 64 };
enum { PIN_ALARM = 0x01, PIN_EXPANSION = 0x02, PIN_POWER = 0x04, PIN_FM = 0x08, PIN_SHOWN = 0x10, PIN_NONE = 0x20, PIN_RASTER = 0x40, PIN_SYNC = 0x80 };
enum { FDC_EXECUTION = 1 };     // (its phase, in upd765.c)
enum { IO_FDC = 0x80, IO_FDD = 0x40, IO_PRINTER = 0x20, IO_HARD = 0x10 };

static struct X68* machine;     // for the sound chip's pins

// --- The 68901

static uint64_t mfpClock(const struct X68* x, uint64_t mfp) { return (mfp * x->hz + MFP_HZ - 1) / MFP_HZ; }

static void syncMfp(struct X68* x) {
	struct X68State* const m = &x->m;
	uint64_t const now = m->clock * MFP_HZ / x->hz, past = now - m->mfpAt;
	if (!past) {
		return;
	}
	m->mfpAt = now;
	mfpRun(&m->mfp, (uint32_t) past);
	// Timer B's output is the serial port's clock
	static uint8_t const divisors[8] = { 0, 4, 10, 16, 50, 64, 100, 200 };
	const struct MfpTimer* const b = &m->mfp.timer[1];
	if (m->mfp.shifting && b->mode & 7) {
		uint32_t const edge = 2u * divisors[b->mode & 7] * (b->data ? b->data : 256u);
		m->serialEdges += (uint32_t) past;
		mfpSerialClock(&m->mfp, m->serialEdges / edge);
		m->serialEdges %= edge;
	}
}

void x68Pins(struct X68* x, uint8_t set, uint8_t clear) {
	uint8_t const now = (uint8_t) ((x->m.mfp.pins & ~clear) | set);
	if (now != x->m.mfp.pins) {
		syncMfp(x);
		mfpPins(&x->m.mfp, now);
		if ((set | clear) & PIN_SHOWN) {
			mfpInput(&x->m.mfp, 0, now & PIN_SHOWN);
		}
	}
}

// --- Sound: the YM2151 and the MSM6258

static const int16_t adpcmSteps[49] = { 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190,
	209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552 };

static int16_t clamp(int32_t v) { return (int16_t) (v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

static void soundRun(struct X68* x) {
	struct X68State* const m = &x->m;
	uint64_t const now = m->clock * OPM_HZ / x->hz;
	while (m->opmAt < now) {
		uint32_t const clocks = now - m->opmAt < 64 * OPM_SAMPLE ? (uint32_t) (now - m->opmAt) : 64 * OPM_SAMPLE;
		int16_t out[2 * 66];
		uint32_t const count = x68OpmRun(&m->opm, clocks, out);
		m->opmAt += clocks;
		int32_t const voice = m->adpcm.signal * 12;
		int32_t const left = m->ppiC & 1 ? 0 : voice, right = m->ppiC & 2 ? 0 : voice;
		for (uint32_t i = 0; i < count && x->soundFrames < X68_SOUND_MOST; i++) {
			x->samples[x->soundFrames * 2] = clamp(out[i * 2] * 3 / 4 + left);
			x->samples[x->soundFrames * 2 + 1] = clamp(out[i * 2 + 1] * 3 / 4 + right);
			x->soundFrames++;
		}
	}
	x68Pins(x, x68OpmIrq(&m->opm, 0) ? 0 : PIN_FM, x68OpmIrq(&m->opm, 0) ? PIN_FM : 0);
}

static void opmPins(unsigned pins) {
	if (machine) {
		machine->m.opmPins = (uint8_t) pins;
	}
}

static uint64_t adpcmPeriod(const struct X68* x) {
	static uint16_t const divisors[4] = { 1024, 768, 512, 768 };
	return ((uint64_t) x->hz << 16) * divisors[x->m.ppiC >> 2 & 3] / (x->m.opmPins & 2 ? 4000000 : 8000000);
}

static void adpcmSample(struct X68* x) {
	struct X68Adpcm* const a = &x->m.adpcm;
	soundRun(x);
	uint8_t const code = a->high ? a->data >> 4 : a->data & 15;
	int const step = adpcmSteps[a->step];
	int delta = step >> 3;
	delta += code & 4 ? step : 0;
	delta += code & 2 ? step >> 1 : 0;
	delta += code & 1 ? step >> 2 : 0;
	int const v = a->signal + (code & 8 ? -delta : delta);
	a->signal = (int16_t) (v < -2048 ? -2048 : v > 2047 ? 2047 : v);
	static int8_t const moves[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
	int const next = a->step + moves[code & 7];
	a->step = (uint8_t) (next < 0 ? 0 : next > 48 ? 48 : next);
	a->high ^= 1;
	if (!a->high) {
		x68DmaAsk(x, 3, true);
	}
	a->at += adpcmPeriod(x);
}

static void adpcmCommand(struct X68* x, uint8_t v) {
	struct X68Adpcm* const a = &x->m.adpcm;
	soundRun(x);
	if (v & 1) {
		a->playing = a->recording = 0;
		x68DmaAsk(x, 3, false);
	} else if (v & 2) {
		if (!a->playing) {
			soundRun(x);            // (up to now it was as loud as the last one ended)
			a->playing = 1;
			a->signal = 0;
			a->step = a->high = 0;
			a->at = (x->m.clock << 16) + adpcmPeriod(x);
			x68DmaAsk(x, 3, true);
		}
	} else if (v & 4) {
		a->recording = 1;
	}
	x->m.next = x->m.clock;
}

// --- The drives

static void ioAsks(struct X68* x) { x->m.next = x->m.clock; }

static void diskLines(struct X68* x) {
	struct X68State* const m = &x->m;
	bool const moves = m->fdc.phase == FDC_EXECUTION && m->fdc.request;
	x68DmaAsk(x, 0, moves);
	bool const line = upd765Interrupt(&m->fdc) && !moves;
	if (line && !m->fdcLine) {
		m->ioWaiting |= IO_FDC;
		ioAsks(x);
	} else if (!line) {
		m->ioWaiting &= (uint8_t) ~IO_FDC;
	}
	m->fdcLine = line;
}

void x68SasiLine(struct X68* x, bool asks) {
	struct X68State* const m = &x->m;
	if (asks && !m->sasiLine) {
		m->ioWaiting |= IO_HARD;
		ioAsks(x);
	} else if (!asks) {
		m->ioWaiting &= (uint8_t) ~IO_HARD;
	}
	m->sasiLine = asks;
}

// (In nanoseconds)
static uint64_t diskTime(const struct X68* x) { return x->hz == 10000000 ? x->m.clock * 100 : x->m.clock * 60; }

static void diskRun(struct X68* x) {
	struct X68State* const m = &x->m;
	uint64_t const at = diskTime(x);
	if (at > m->fdcAt) {
		upd765Run(&m->fdc, &x->drives, (uint32_t) (at - m->fdcAt));
		m->fdcAt = at;
	}
	diskLines(x);
}

static bool diskWorks(const struct X68* x) {
	return x->m.fdc.phase == FDC_EXECUTION || x->m.fdc.drives[0].seeking || x->m.fdc.drives[1].seeking || x->m.fdc.drives[0].steps || x->m.fdc.drives[1].steps;
}

void x68DiskEnds(struct X68* x) {
	diskRun(x);
	upd765Tc(&x->m.fdc);
	diskLines(x);
}

static void disksIn(struct X68* x) {
	for (int i = 0; i < 2; i++) {
		struct ArqDisk* const in = x->m.backAt[i] ? NULL : x->disks[i];
		if (x->drives.disk[i] != in) {
			x->drives.disk[i] = in;
			upd765Changed(&x->m.fdc, &x->drives);
			x->m.ioWaiting |= IO_FDD;
			ioAsks(x);
		}
	}
}

void x68Insert(struct X68* x, int drive, struct ArqDisk* disk, bool protect) {
	x->disks[drive] = disk;
	x->drives.protect[drive] = protect;
	x->m.backAt[drive] = 0;
	disksIn(x);
}

// The machine has a motor to put a disk out, which programs do when they want another. The player's own choice of disk goes in
// at once; without one the same comes back in a while, for a program that only waits to see the drive opened.
static void eject(struct X68* x, int drive) {
	if (x->drives.disk[drive]) {
		x->m.backAt[drive] = x->m.clock + x->hz * 3ull / 2;
		disksIn(x);
	}
}

// --- The keyboard, on the 68901's serial port, and the mouse, on the Z8530's

static void keySend(struct X68Keyboard* k, uint8_t v) {
	if (k->count < sizeof(k->queue)) {
		k->queue[(k->first + k->count++) % sizeof(k->queue)] = v;
	}
}

static void keysNow(struct X68* x) {
	struct X68Keyboard* const k = &x->m.keyboard;
	for (unsigned i = 1; i < 128; i++) {
		uint8_t const bit = (uint8_t) (1 << (i & 7)), now = x->input.keys[i >> 3] & bit;
		if (now != (k->keys[i >> 3] & bit)) {
			k->keys[i >> 3] ^= bit;
			keySend(k, (uint8_t) (now ? i : i | 0x80));
			if (now) {
				k->held = (uint8_t) i;
				k->repeatAt = x->m.clock + (uint64_t) x->hz / 1000 * (200 + 100u * k->delay);
			} else if (k->held == i) {
				k->held = 0;
			}
		}
	}
}

static void keyboardRun(struct X68* x) {
	struct X68State* const m = &x->m;
	struct X68Keyboard* const k = &m->keyboard;
	if (k->held && m->clock >= k->repeatAt) {
		if (!k->count) {
			keySend(k, k->held);
		}
		k->repeatAt = m->clock + (uint64_t) x->hz / 1000 * (30 + 5u * k->repeat * k->repeat);
	}
	if (k->count && m->clock >= k->byteAt && k->enabled && m->keyControl & 8 && !(mfpRead(&m->mfp, MFP_RSR) & 0x80)) {
		mfpReceive(&m->mfp, k->queue[k->first]);
		k->first = (uint8_t) ((k->first + 1) % sizeof(k->queue));
		k->count--;
		k->byteAt = m->clock + x->hz / 240;   // ten bits at 2400 a second
	}
	if (m->mfp.hasSent) {
		m->mfp.hasSent = 0;
		uint8_t const v = m->mfp.sent;
		if (v & 0x80) {
			k->leds = v & 0x7F;
		} else if ((v & 0xF8) == 0x40) {
			if (m->mouse.line && !(v & 1) && !m->mouse.count) {
				m->mouse.count = 0xFF;   // asked
			}
			m->mouse.line = v & 1;
		} else if ((v & 0xF8) == 0x48) {
			k->enabled = v & 1;
		} else if ((v & 0xF0) == 0x60) {
			k->delay = v & 15;
		} else if ((v & 0xF0) == 0x70) {
			k->repeat = v & 15;
		}
	}
}

static void mouseAsked(struct X68* x) {
	struct X68Mouse* const u = &x->m.mouse;
	if (u->count && u->count != 0xFF) {
		return;
	}
	// (Its ROM has bit 0 as the left button, whatever's been printed: it's what its mouse call gives as the left one, and bit 1 opens the
	// ROM's own keyboard, which is the right button's)
	uint8_t status = (uint8_t) ((x->input.left ? 1 : 0) | (x->input.right ? 2 : 0));
	int32_t* const moves[2] = { &u->x, &u->y };
	for (int i = 0; i < 2; i++) {
		int32_t const v = *moves[i];
		status |= (uint8_t) (v > 127 ? 0x10 << (i * 2) : v < -128 ? 0x20 << (i * 2) : 0);
		int32_t const told = v > 127 ? 127 : v < -128 ? -128 : v;
		u->bytes[2 - (i + 1)] = (uint8_t) told;   // (they go from the last down)
		*moves[i] = 0;
	}
	u->bytes[2] = status;
	u->count = 3;
	u->at = x->m.clock + x->hz / 1000;
	x->m.next = x->m.clock;
}

static void mouseRun(struct X68* x) {
	struct X68State* const m = &x->m;
	struct X68Mouse* const u = &m->mouse;
	if (u->count == 0xFF) {
		mouseAsked(x);
	}
	if (u->count && m->clock >= u->at) {
		u->count--;
		if (m->scc.wr[1][3] & 1) {
			if (m->scc.count == sizeof(m->scc.fifo)) {
				m->scc.count--;
			}
			m->scc.fifo[m->scc.count++] = u->bytes[u->count];
		}
		u->at = m->clock + x->hz * 11ull / 4800;
	}
}

static int sccVector(const struct X68Scc* s) {
	bool const asks = s->count && (s->wr[1][1] >> 3 & 3) && (s->master & 8);
	if (!asks) {
		return -1;
	}
	// The vector says why: channel B has received
	return !(s->master & 1) ? s->vector : s->master & 0x10 ? (s->vector & 0x8F) | 0x20 : (s->vector & 0xF1) | 0x04;
}

static uint8_t sccRead(struct X68* x, unsigned at) {
	struct X68Scc* const s = &x->m.scc;
	bool const b = !(at & 2);     // channel B's at 001 and 003, A's at 005 and 007
	bool const data = at & 1;
	unsigned const reg = data ? 8 : s->pointer & 15;
	s->pointer = 0;
	switch (reg) {
	case 0: case 4: return (uint8_t) (0x2C | (b && s->count ? 1 : 0));
	case 1: case 5: return 0x07;
	case 2: case 6: {
		int const v = sccVector(s);
		return b ? (uint8_t) (v < 0 ? (s->vector & 0xF1) | 0x06 : v) : s->vector;
	}
	case 3: return !b && sccVector(s) >= 0 ? 0x04 : 0;
	case 8: {
		if (!b || !s->count) {
			return 0;
		}
		uint8_t const v = s->fifo[0];
		s->fifo[0] = s->fifo[1];
		s->fifo[1] = s->fifo[2];
		s->count--;
		return v;
	}
	default: return s->wr[b][reg];
	}
}

static void sccWrite(struct X68* x, unsigned at, uint8_t v) {
	struct X68Scc* const s = &x->m.scc;
	bool const b = !(at & 2);
	if (at & 1) {
		return;   // (nothing's on the serial port)
	}
	unsigned const reg = s->pointer & 15;
	s->pointer = 0;
	if (!reg) {
		s->pointer = (uint8_t) ((v & 7) | ((v >> 3 & 7) == 1 ? 8 : 0));
		if ((v >> 3 & 7) == 7) {
			s->inService = false;    // "reset highest IUS"
			x->m.next = x->m.clock;
		}
		return;
	}
	uint8_t const was = s->wr[b][reg];
	s->wr[b][reg] = v;
	if (reg == 2) {
		s->vector = v;
	} else if (reg == 9) {
		s->master = v;
		if (v >> 6 == 3 || v >> 6 == (b ? 1 : 2)) {
			s->count = 0;
			s->inService = false;
		}
	} else if (reg == 5 && b && (v & 2) && !(was & 2)) {
		mouseAsked(x);    // RTS falls
	}
	x->m.next = x->m.clock;
}

// --- Interrupts

int x68Interrupt(struct X68* x, unsigned mask) {
	const struct X68State* const m = &x->m;
	if (mask < 6 && mfpAsks(&m->mfp)) {
		return 6;
	}
	if (mask < 5 && !m->scc.inService && sccVector(&m->scc) >= 0) {
		return 5;
	}
	if (mask < 3 && ((m->dma[0].ccr | m->dma[1].ccr | m->dma[2].ccr | m->dma[3].ccr) & 8) && x68DmaVector(x, false) >= 0) {
		return 3;
	}
	static uint8_t const masks[16] = { 0, 0, 0x40, 0x40, 0x80, 0x80, 0xC0, 0xC0, 0x10, 0x10, 0x50, 0x50, 0x90, 0x90, 0xD0, 0xD0 };
	return mask < 1 && m->ioWaiting & masks[m->ioMask & 15] ? 1 : 0;
}

int x68Acknowledge(struct X68* x, int level) {
	struct X68State* const m = &x->m;
	int v = -1;
	switch (level) {
	case 6:
		syncMfp(x);
		v = mfpAcknowledge(&m->mfp);
		m->next = m->clock;
		break;
	case 5:
		v = sccVector(&m->scc);
		m->scc.inService = v >= 0;
		m->next = m->clock;
		break;
	case 3: v = x68DmaVector(x, true); break;
	case 1: {
		bool const controller = m->ioWaiting & IO_FDC && m->ioMask & 4;
		bool const drives = m->ioWaiting & IO_FDD && m->ioMask & 2;
		m->ioWaiting &= (uint8_t) ~(controller ? IO_FDC : drives ? IO_FDD : IO_HARD);
		v = (m->ioVector & 0xFC) | (controller ? 0 : drives ? 1 : 2);
		break;
	}
	default: break;
	}
	return v < 0 ? 24 : v;
}

// --- The ports

static uint8_t stick(const struct X68* x, int n) {
	return x->m.ppiC & (0x10 << n) ? 0xFF : (uint8_t) ~(x->input.stick[n] & 0x6F);
}

static uint8_t portRead(struct X68* x, uint32_t at) {
	struct X68State* const m = &x->m;
	switch (at >> 13) {
	case 0xE88000 >> 13:
		x68VideoRun(x);
		soundRun(x);
		syncMfp(x);
		m->next = m->clock;
		return (at & 63) < 48 ? mfpRead(&m->mfp, (at & 63) >> 1) : 0xFF;
	case 0xE8A000 >> 13:
		m->calendar.address = at >> 1 & 15;
		return rp5c01Read(&m->calendar);
	case 0xE8E000 >> 13:
		switch (at & 15) {
		case 1: return 0xF0 | m->contrast;
		case 3: return 0xF4;    // (the monitor's on)
		case 7: return 0xF4 | 8 | (m->keyControl & 2);
		case 11: return x->hz > 10000000 ? 0xFE : 0xFF;
		default: return 0xFF;
		}
	case 0xE90000 >> 13:
		soundRun(x);
		return x68OpmStatus(&m->opm, 0);
	case 0xE92000 >> 13: return at & 2 ? m->adpcm.data : (uint8_t) (0x40 | (m->adpcm.playing ? 0 : 0x80));
	case 0xE94000 >> 13:
		if (at & 4) {
			bool const in = (m->driveControl & 1 && x->drives.disk[0]) || (m->driveControl & 2 && x->drives.disk[1]);
			return at & 2 ? 0xFF : in ? 0x80 : 0;
		} else {
			diskRun(x);
			uint8_t const v = at & 2 ? upd765Read(&m->fdc) : upd765Status(&m->fdc);
			diskLines(x);
			m->next = m->clock;
			return v;
		}
	case 0xE96000 >> 13: return x68SasiRead(x, at >> 1 & 3);
	case 0xE98000 >> 13: return sccRead(x, at >> 1 & 3);
	case 0xE9A000 >> 13:
		switch (at >> 1 & 3) {
		case 0: return stick(x, 0) & (uint8_t) ~(m->ppiC >> 1 & 0x60);
		case 1: return stick(x, 1);
		case 2: return m->ppiC;
		default: return 0xFF;
		}
	case 0xE9C000 >> 13:
		return at & 2 ? 0xFF : (uint8_t) ((m->fdcLine ? IO_FDC : 0) | (m->ioWaiting & IO_FDD) | (m->sasiLine ? IO_HARD : 0) | IO_PRINTER | m->ioMask);
	default: return 0xFF;
	}
}

static void ppiWrite(struct X68* x, uint8_t v) {
	soundRun(x);
	x->m.ppiC = v;
}

static void portWrite(struct X68* x, uint32_t at, uint8_t v) {
	struct X68State* const m = &x->m;
	switch (at >> 13) {
	case 0xE86000 >> 13: m->area = v; break;
	case 0xE88000 >> 13:
		x68VideoRun(x);
		syncMfp(x);
		if ((at & 63) < 48) {
			mfpWrite(&m->mfp, (at & 63) >> 1, v);
		}
		m->next = m->clock;
		break;
	case 0xE8A000 >> 13:
		m->calendar.address = at >> 1 & 15;
		rp5c01Write(&m->calendar, v);
		break;
	case 0xE8E000 >> 13:
		switch (at & 15) {
		case 1:
			x68VideoRun(x);
			x->colorsStale |= m->contrast != (v & 15);
			m->contrast = v & 15;
			break;
		case 3: m->port3 = v & 11; break;
		case 7:
			x68VideoRun(x);
			m->keyControl = v & 15;
			break;
		case 13: m->sramOpen = v == 0x31; break;
		default: break;
		}
		m->next = m->clock;
		break;
	case 0xE90000 >> 13:
		soundRun(x);
		if (at & 2) {
			machine = x;
			x68OpmWrite(&m->opm, v);
			soundRun(x);
			x68Pins(x, x68OpmIrq(&m->opm, 0) ? 0 : PIN_FM, x68OpmIrq(&m->opm, 0) ? PIN_FM : 0);
			m->next = m->clock;
		} else {
			x68OpmAddress(&m->opm, v);
		}
		break;
	case 0xE92000 >> 13:
		if (at & 2) {
			m->adpcm.data = v;
			x68DmaAsk(x, 3, false);
		} else {
			adpcmCommand(x, v);
		}
		break;
	case 0xE94000 >> 13:
		diskRun(x);
		if (!(at & 4)) {
			if (at & 2) {
				upd765Write(&m->fdc, &x->drives, v);
			} else if (v == 0x36) {
				upd765Reset(&m->fdc);
			}
		} else if (at & 2) {
			m->driveSelect = v;
			upd765Motor(&m->fdc, v & 0x80);
		} else {
			uint8_t const ends = m->driveControl & ~v;
			for (int i = 0; i < 2; i++) {
				if (ends >> i & 1 && (m->driveControl | v) & 0x20) {
					eject(x, i);
				}
			}
			m->driveControl = v;
		}
		diskLines(x);
		m->next = m->clock;
		break;
	case 0xE96000 >> 13: x68SasiWrite(x, at >> 1 & 3, v); break;
	case 0xE98000 >> 13: sccWrite(x, at >> 1 & 3, v); break;
	case 0xE9A000 >> 13:
		if ((at >> 1 & 3) == 2) {
			ppiWrite(x, v);
		} else if ((at >> 1 & 3) == 3 && !(v & 0x80)) {
			uint8_t const bit = (uint8_t) (1 << (v >> 1 & 7));
			ppiWrite(x, (uint8_t) (v & 1 ? m->ppiC | bit : m->ppiC & ~bit));
		}
		break;
	case 0xE9C000 >> 13:
		if (at & 2) {
			m->ioVector = v;
		} else {
			m->ioMask = v & 15;
		}
		m->next = m->clock;
		break;
	default: break;
	}
}

static bool here(uint32_t at) { return at < 0xE9E000 || (at >= 0xEB0000 && at < 0xEC0000) || (at >= 0xED0000 && at < 0xED4000) || (at >= 0xF00000 && at < 0xFC0000); }

static uint16_t ioRead(struct X68* x, uint32_t at, bool upper, bool lower) {
	(void) upper;
	if (at < 0xE84000 || (at >= 0xEB0000 && at < 0xEC0000)) {
		return x68VideoRead(x, at);
	}
	if (at >= 0xF00000) {
		x->m.clock += 1;
		return x->font[(at - 0xF00000) >> 1];
	}
	if (at >= 0xED0000) {
		x->m.clock += 1;
		return x->sram[(at - 0xED0000) >> 1];
	}
	if (at < 0xE86000) {
		x->m.clock += 3;
		return x68DmaRead(x, at);
	}
	x->m.clock += 2;
	return (uint16_t) (0xFF00 | (lower ? portRead(x, at | 1) : 0xFF));
}

static void ioWrite(struct X68* x, uint32_t at, uint16_t v, bool upper, bool lower) {
	if (at < 0xE84000 || (at >= 0xEB0000 && at < 0xEC0000)) {
		x68VideoWrite(x, at, v, upper, lower);
		return;
	}
	if (at >= 0xF00000) {
		return;
	}
	if (at >= 0xED0000) {
		x->m.clock += 1;
		if (x->m.sramOpen) {
			uint16_t* const p = &x->sram[(at - 0xED0000) >> 1];
			uint16_t const now = (uint16_t) ((upper ? v & 0xFF00 : *p & 0xFF00) | (lower ? v & 0xFF : *p & 0xFF));
			x->sramChanged |= now != *p;
			*p = now;
		}
		return;
	}
	x->m.clock += 2;
	if (at < 0xE86000) {
		x68DmaWrite(x, at, v, upper, lower);
	} else if (lower) {
		portWrite(x, at | 1, (uint8_t) v);
	}
}

uint16_t x68Read(struct X68* x, uint32_t at, bool upper, bool lower) {
	if (!x68Supervisor() || !here(at)) {
		x68BusError(at | !upper, true);
	}
	return ioRead(x, at, upper, lower);
}

void x68Write(struct X68* x, uint32_t at, uint16_t v, bool upper, bool lower) {
	if (!x68Supervisor() || !here(at)) {
		x68BusError(at | !upper, false);
	}
	ioWrite(x, at, v, upper, lower);
}

// (The DMA's cycles are longer than the processor's, most in the main memory)
bool x68BusGet(struct X68* x, uint32_t at, uint16_t* v, bool upper, bool lower) {
	x->m.clock += 4;
	at &= 0xFFFFFE;
	if (at < x->ramSize) {
		x->m.clock += 1;
		*v = x->ram[at >> 1];
	} else if (at >= 0xFC0000) {
		x->m.clock += 2;
		*v = x->ipl[(at & 0x1FFFF) >> 1];
	} else if (at >= 0xC00000 && here(at)) {
		*v = ioRead(x, at, upper, lower);
	} else {
		*v = 0xFFFF;
		return false;
	}
	return true;
}

bool x68BusPut(struct X68* x, uint32_t at, uint16_t v, bool upper, bool lower) {
	x->m.clock += 5;
	at &= 0xFFFFFE;
	if (at < x->ramSize) {
		x->m.clock += 1;
		uint16_t* const p = &x->ram[at >> 1];
		*p = (uint16_t) ((upper ? v & 0xFF00 : *p & 0xFF00) | (lower ? v & 0xFF : *p & 0xFF));
	} else if (at >= 0xC00000 && here(at)) {
		ioWrite(x, at, v, upper, lower);
	} else {
		return false;
	}
	return true;
}

// --- Time

static uint64_t least(uint64_t a, uint64_t b) { return a < b ? a : b; }

// The memory's refresh takes its share of everything: 3.7% by a real machine's copying
static void refresh(struct X68State* m) {
	uint64_t const owed = m->refreshOwed + (m->clock - m->refreshAt) * 38;
	m->clock += owed >> 10;
	m->refreshOwed = owed & 1023;
	m->refreshAt = m->clock;
}

void x68Events(struct X68* x) {
	struct X68State* const m = &x->m;
	refresh(m);
	x68VideoRun(x);
	while (m->adpcm.playing && m->adpcm.at >> 16 <= m->clock) {
		adpcmSample(x);
	}
	soundRun(x);
	syncMfp(x);
	diskRun(x);
	if (m->sasi.phase) {
		x68SasiRun(x);
	}
	for (int i = 0; i < 2; i++) {
		if (m->backAt[i] && m->clock >= m->backAt[i]) {
			m->backAt[i] = 0;
			disksIn(x);
		}
	}
	keyboardRun(x);
	mouseRun(x);
	while (m->clock >= m->secondAt) {
		m->secondAt += x->hz;
		rp5c01Run(&m->calendar, 1, 1);
	}
	uint64_t next = (m->phaseAt >> 16) + 1;
	next = m->adpcm.playing ? least(next, (m->adpcm.at >> 16) + 1) : next;
	next = diskWorks(x) ? least(next, m->clock + 80) : next;
	next = m->sasi.phase && !m->sasi.ready && m->sasi.readyAt > m->clock ? least(next, m->sasi.readyAt) : next;
	uint32_t const timer = mfpNext(&m->mfp);
	next = timer != UINT32_MAX ? least(next, mfpClock(x, m->mfpAt + timer)) : next;
	uint32_t const fm = x68OpmNextTimer(&m->opm);
	next = fm != UINT32_MAX ? least(next, ((m->opmAt + fm) * x->hz + OPM_HZ - 1) / OPM_HZ) : next;
	next = least(next, x68DmaNext(x));
	m->next = next > m->clock ? next : m->clock + 1;
}

// The system takes the size of the memory from its battery-backed settings, and never looks for itself. Its ROM fills empty ones from a table
// of its own that says 1 MB, and an owner who fitted more put that right with a program. So: the same table, and what's really fitted.
// (Not before the first frame, as a frontend puts back what it kept only after it's loaded the game.)
static void settle(struct X68* x) {
	enum { WORDS = 46, SIZE_AT = 4, HARD_AT = 0x5A / 2, USED = 0x100 / 2 };    // (the ROM copies 91 bytes; the last word's low byte is 0)
	static const uint16_t mark[4] = { 0x8277, 0x3638, 0x3030, 0x3057 };
	x->m.settled = true;
	if (memcmp(x->sram, mark, sizeof(mark)) != 0) {
		size_t at = 0;
		while (at + WORDS <= X68_IPL_SIZE / 2 && memcmp(&x->ipl[at], mark, sizeof(mark)) != 0) {
			at++;
		}
		if (at + WORDS > X68_IPL_SIZE / 2) {
			return;
		}
		memcpy(x->sram, &x->ipl[at], WORDS * sizeof(uint16_t));
		x->sram[WORDS - 1] &= 0xFF00;
		x->sram[USED] = 0;
	}
	x->sram[SIZE_AT] = (uint16_t) (x->ramSize >> 16);
	x->sram[SIZE_AT + 1] = (uint16_t) x->ramSize;
	// How many hard disks to look for: the table has one, which does no harm without it
	if (x->hard.data && !(x->sram[HARD_AT] >> 8)) {
		x->sram[HARD_AT] |= 0x100;
	}
}

void x68RunFrame(struct X68* x) {
	if (!x->m.settled) {
		settle(x);
	}
	x->frameDone = false;
	x->soundFrames = 0;
	x->m.mouse.x += x->input.mouseX;
	x->m.mouse.y += x->input.mouseY;
	keysNow(x);
	x68CpuRun();
	soundRun(x);
	x68VideoDrawn();
}

double x68Fps(const struct X68* x) {
	uint16_t const* const r = x->m.crtc;
	bool const high = r[20] & 0x10;
	unsigned const wide = r[20] & 3;
	double const dots = high ? 69551990.0 / (wide >= 2 ? 2 : wide ? 3 : 6) : 38863630.0 / (wide ? 4 : 8);
	double const fps = dots / ((r[0] + 1) * 8.0 * (r[4] + 1));
	return fps > 40 && fps < 80 ? fps : 55.46;
}

// --- Power

static bool words(uint16_t* out, const uint8_t* in, size_t size) {
	for (size_t i = 0; i < size / 2; i++) {
		out[i] = (uint16_t) (in[i * 2] << 8 | in[i * 2 + 1]);
	}
	return true;
}

bool x68SetIpl(struct X68* x, const uint8_t* data, size_t size) {
	x->hasIpl = size == X68_IPL_SIZE && words(x->ipl, data, size);
	return x->hasIpl;
}

bool x68SetFont(struct X68* x, const uint8_t* data, size_t size) {
	x->hasFont = size == X68_FONT_SIZE && words(x->font, data, size);
	return x->hasFont;
}

void x68Reset(struct X68* x) {
	struct X68State* const m = &x->m;
	machine = x;
	uint64_t const clock = m->clock;
	struct Rp5c01 const calendar = m->calendar;
	uint64_t const second = m->secondAt;
	struct Opm const opm = m->opm;
	memset(m, 0, sizeof(*m));
	m->clock = clock;
	m->calendar = calendar;
	m->secondAt = second;
	m->opm = opm;
	m->low = 1;
	m->contrast = 15;
	mfpReset(&m->mfp);
	m->refreshAt = clock;
	m->mfpAt = clock * MFP_HZ / x->hz;
	m->opmAt = clock * OPM_HZ / x->hz;
	m->fdcAt = diskTime(x);
	x68OpmReset(&m->opm);
	mfpPins(&m->mfp, (uint8_t) (0xFF & ~(PIN_POWER | PIN_SHOWN | PIN_SYNC)));
	upd765Density(&m->fdc, true);
	upd765Reset(&m->fdc);
	m->keyboard.enabled = 1;
	m->keyboard.delay = 3, m->keyboard.repeat = 4;
	m->mouse.line = 1;
	m->ioVector = 0x60;
	for (int i = 0; i < 4; i++) {
		m->dma[i].niv = m->dma[i].eiv = 15;
	}
	m->scc.vector = 0;
	for (int i = 0; i < 2; i++) {
		x->drives.disk[i] = x->disks[i];
	}
	x68VideoPower(x);
	x68CpuReset();
}

void x68Power(struct X68* x) {
	x->hz = x->hz ? x->hz : 10000000;
	x->drives.heads[0] = x->drives.heads[1] = 2;
	x->drives.cylinders = 82;
	x->drives.four = true;
	x->drives.unpolled = true;
	x->drives.clock = 4000000;
	memset(&x->m, 0, sizeof(x->m));
	memset(x->ram, 0, sizeof(x->ram));
	memset(x->graphics, 0, sizeof(x->graphics));
	memset(x->text, 0, sizeof(x->text));
	memset(x->patterns, 0, sizeof(x->patterns));
	x68OpmPower(&x->m.opm);
	x->m.secondAt = x->hz;
	// The clock counts years from 1980
	int64_t const seconds = x->startTime;
	int64_t days = seconds / 86400;
	int const weekday = (int) ((days + 6) % 7);
	int year = 2000, month = 1;
	for (;; year++) {
		int const length = year % 4 ? 365 : 366;
		if (days < length) {
			break;
		}
		days -= length;
	}
	static uint8_t const lengths[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	for (;; month++) {
		int const length = lengths[month - 1] + (month == 2 && !(year % 4));
		if (days < length) {
			break;
		}
		days -= length;
	}
	int const s = (int) (seconds % 86400);
	rp5c01Set(&x->m.calendar, 1980, year, month, (int) days + 1, weekday, s / 3600, s / 60 % 60, s % 60);
	x->m.calendar.left = 1;
	x68CpuPower(x);
	x68Reset(x);
}

// --- Save states

struct Header {
	char mark[8];
	uint32_t size, ramSize, hz, cpuSize;
};

// (Its last number goes up when what a state holds changes)
#define MARK 'a', 'r', 'q', 'X', '6', '8', 0, 3

static size_t bodySize(const struct X68* x) {
	return sizeof(struct Header) + x68CpuStateSize() + sizeof(x->m) + sizeof(x->sram) + sizeof(x->graphics) + sizeof(x->text) + sizeof(x->patterns) + x->ramSize + (x->hard.data ? sizeof(x->hard.kept) : 0);
}

size_t x68StateSize(const struct X68* x) { return bodySize(x); }

bool x68SaveState(const struct X68* x, void* out) {
	uint8_t* p = out;
	struct Header const h = { .mark = { MARK }, .size = (uint32_t) bodySize(x), .ramSize = x->ramSize, .hz = x->hz, .cpuSize = (uint32_t) x68CpuStateSize() };
	memcpy(p, &h, sizeof(h)), p += sizeof(h);
	x68CpuStateSave(p), p += h.cpuSize;
	memcpy(p, &x->m, sizeof(x->m)), p += sizeof(x->m);
	memcpy(p, x->sram, sizeof(x->sram)), p += sizeof(x->sram);
	memcpy(p, x->graphics, sizeof(x->graphics)), p += sizeof(x->graphics);
	memcpy(p, x->text, sizeof(x->text)), p += sizeof(x->text);
	memcpy(p, x->patterns, sizeof(x->patterns)), p += sizeof(x->patterns);
	memcpy(p, x->ram, x->ramSize), p += x->ramSize;
	if (x->hard.data) {
		memcpy(p, &x->hard.kept, sizeof(x->hard.kept));
	}
	return true;
}

static uint64_t sane(uint64_t at, uint64_t now, uint64_t most) { return at > now || now - at > most ? now : at; }

bool x68LoadState(struct X68* x, const void* in, size_t size) {
	const uint8_t* p = in;
	struct Header h;
	if (size < bodySize(x)) {
		return false;
	}
	memcpy(&h, p, sizeof(h)), p += sizeof(h);
	static const char mark[8] = { MARK };
	if (memcmp(h.mark, mark, sizeof(mark)) || (x->hard.data && !hardIts(&x->hard, (const uint8_t*) in + bodySize(x) - sizeof(x->hard.kept))) || h.size != bodySize(x) || h.ramSize != x->ramSize || h.hz != x->hz || h.cpuSize != x68CpuStateSize()) {
		return false;
	}
	x68CpuStateLoad(p), p += h.cpuSize;
	memcpy(&x->m, p, sizeof(x->m)), p += sizeof(x->m);
	memcpy(x->sram, p, sizeof(x->sram)), p += sizeof(x->sram);
	memcpy(x->graphics, p, sizeof(x->graphics)), p += sizeof(x->graphics);
	memcpy(x->text, p, sizeof(x->text)), p += sizeof(x->text);
	memcpy(x->patterns, p, sizeof(x->patterns)), p += sizeof(x->patterns);
	memcpy(x->ram, p, x->ramSize), p += x->ramSize;
	if (x->hard.data) {
		hardLoad(&x->hard, p);
	}
	struct X68State* const m = &x->m;
	mfpLoaded(&m->mfp);
	x68OpmLoaded(&m->opm);
	for (int i = 0; i < 2; i++) {
		x->drives.disk[i] = m->backAt[i] ? NULL : x->disks[i];
	}
	upd765Loaded(&m->fdc, &x->drives);
	rp5c01Loaded(&m->calendar, 1);
	m->adpcm.step = m->adpcm.step > 48 ? 48 : m->adpcm.step;
	m->keyboard.first %= sizeof(m->keyboard.queue);
	m->keyboard.count = m->keyboard.count > sizeof(m->keyboard.queue) ? 0 : m->keyboard.count;
	m->keyboard.delay &= 15, m->keyboard.repeat &= 15;
	m->mouse.count = m->mouse.count > 3 ? 0xFF : m->mouse.count;
	m->scc.count = m->scc.count > 3 ? 0 : m->scc.count;
	m->sasi.at = m->sasi.at < 256 ? m->sasi.at : 0, m->sasi.length = m->sasi.length <= 256 && m->sasi.length > m->sasi.at ? m->sasi.length : 256;
	m->sasi.at = m->sasi.phase == 10 && m->sasi.at > 5 ? 0 : m->sasi.at;
	m->dmaTurn &= 3, m->phase &= 3, m->contrast &= 15, m->line &= 1023;
	// (Each part goes on from where it was, which can be a while ago; but not from what no state of ours says)
	m->dmaRests = m->dmaRests > m->clock + 65536 ? m->clock : m->dmaRests;
	m->refreshAt = sane(m->refreshAt, m->clock, x->hz), m->refreshOwed &= 1023;
	m->mfpAt = sane(m->mfpAt, m->clock * MFP_HZ / x->hz, MFP_HZ);
	m->opmAt = sane(m->opmAt, m->clock * OPM_HZ / x->hz, OPM_HZ);
	m->fdcAt = sane(m->fdcAt, diskTime(x), UINT32_MAX);
	m->lineAt = m->lineAt > m->clock << 16 ? m->clock << 16 : m->lineAt;
	m->next = m->next > m->clock + x->hz ? m->clock : m->next;    // (one more look now would round the parts' times otherwise)
	x->colorsStale = true;
	return true;
}
