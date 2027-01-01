/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The ST's registers, its disk's DMA, its serial chips and its sound; and what happens when
#include "st.h"

#include <string.h>

#define AY8910_NAME(x) psg##x
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ay8910.inc"
#pragma GCC diagnostic pop

enum { MFP_HZ = 2457600, SERIAL = ST_HZ / 7812 * 10 };
enum { ACIA_FULL = 1, ACIA_EMPTY = 2, ACIA_OVERRUN = 0x20, ACIA_ASKS = 0x80 };
enum { DMA_HARD = 8, DMA_COUNT = 0x10, DMA_OFF = 0x40, DMA_FLOPPY = 0x80, DMA_WRITE = 0x100 };

// --- Memory

static unsigned columns(uint32_t bank) { return bank >= 2 << 20 ? 10 : bank >= 512 << 10 ? 9 : 8; }

// The MMU gives each bank's chips a row and a column as wide as it's been told they are, and chips with fewer lines don't see the rest
uint32_t stRamAt(const struct St* st, uint32_t address) {
	static uint32_t const sizes[4] = { 128 << 10, 512 << 10, 2 << 20, 2 << 20 };
	uint32_t const has0 = st->ramSize > 1 << 20 ? 2 << 20 : 512 << 10, has1 = st->ramSize - has0;
	uint32_t const told0 = sizes[st->m.config >> 2 & 3], told1 = sizes[st->m.config & 3];
	if (__builtin_expect(told0 == has0 && (told1 == has1 || !has1), 1)) {
		return address < st->ramSize ? address : UINT32_MAX;
	}
	bool const second = address >= told0;
	uint32_t const at = second ? address - told0 : address, has = second ? has1 : has0, told = second ? told1 : told0;
	if (!has || at >= told) {
		return UINT32_MAX;
	}
	if (st->model == ST_STE) {
		// (The STE's lines are laid out otherwise: its own TOS finds a bank's size by where it begins again, at 256 or 512 KB)
		return (second ? has0 : 0) + (at & (has - 1));
	}
	unsigned const wide = columns(told), real = columns(has);
	uint32_t const mask = (1u << wide) - 1, seen = (1u << real) - 1;
	uint32_t const column = at >> 1 & mask & seen, row = at >> (1 + wide) & mask & seen;
	return (second ? has0 : 0) + ((row << real | column) << 1 | (at & 1));
}

static uint8_t ramGet(const struct St* st, uint32_t address) {
	uint32_t const at = stRamAt(st, address & 0x3FFFFF);
	return at == UINT32_MAX ? 0xFF : st->ram[at];
}
static void ramPut(struct St* st, uint32_t address, uint8_t v) {
	uint32_t const at = stRamAt(st, address & 0x3FFFFF);
	if (at != UINT32_MAX) {
		st->ram[at] = v;
	}
}

// --- The 68901

static uint64_t mfpTime(uint64_t clock) { return clock / ST_HZ * MFP_HZ + clock % ST_HZ * MFP_HZ / ST_HZ; }
static uint64_t mfpClock(uint64_t time) { return time / MFP_HZ * ST_HZ + (time % MFP_HZ * ST_HZ + MFP_HZ - 1) / MFP_HZ; }

void stSyncMfp(struct St* st) {
	struct StState* const m = &st->m;
	uint64_t const now = mfpTime(m->clock), past = now - m->mfpAt;
	if (!past) {
		return;
	}
	m->mfpAt = now;
	mfpRun(&m->mfp, (uint32_t) past);
	// Timer D's output is the serial port's clock
	static uint8_t const divisors[8] = { 0, 4, 10, 16, 50, 64, 100, 200 };
	const struct MfpTimer* const d = &m->mfp.timer[3];
	if (m->mfp.shifting && d->mode & 7) {
		uint32_t const edge = 2u * divisors[d->mode & 7] * (d->data ? d->data : 256u);
		m->serialEdges += (uint32_t) past;
		mfpSerialClock(&m->mfp, m->serialEdges / edge);
		m->serialEdges %= edge;
	}
}

static void pins(struct St* st) {
	struct StState* const m = &st->m;
	bool const serial = (m->acia[0].status | m->acia[1].status) & ACIA_ASKS;
	// (Without a blitter nothing's on its pin; the STE's samples turn the monitor's over while they play)
	uint8_t const now = (uint8_t) (0x47 | (st->model == ST_ST || stBlitBusy(st) ? 8 : 0) | (serial ? 0 : 0x10) |
		(wd179xIntrq(&m->fdc) || m->hard.asks ? 0 : 0x20) | (st->mono == m->samples.active ? 0x80 : 0));
	if (now != m->mfp.pins) {
		stSyncMfp(st);
		mfpPins(&m->mfp, now);
	}
}

void stBlitChanged(struct St* st) { pins(st); }

// --- The 6850s

static void aciaAsks(struct St* st, struct StAcia* a) {
	bool const asks = (a->control & 0x80 && a->status & (ACIA_FULL | ACIA_OVERRUN)) || ((a->control & 0x60) == 0x20 && a->status & ACIA_EMPTY);
	a->status = (uint8_t) ((a->status & ~ACIA_ASKS) | (asks ? ACIA_ASKS : 0));
	pins(st);
}

void stArrives(struct St* st, int which, uint8_t v) {
	struct StAcia* const a = &st->m.acia[which];
	if ((a->control & 3) == 3) {
		return;
	}
	if (a->status & ACIA_FULL) {
		a->status |= ACIA_OVERRUN;
	} else {
		a->received = v;
		a->status |= ACIA_FULL;
	}
	aciaAsks(st, a);
}

static uint8_t aciaRead(struct St* st, int which, bool data) {
	struct StAcia* const a = &st->m.acia[which];
	if (!data) {
		return a->status;
	}
	a->status &= (uint8_t) ~(ACIA_FULL | ACIA_OVERRUN);
	aciaAsks(st, a);
	return a->received;
}

static void aciaFeed(struct St* st, int which) {
	struct StAcia* const a = &st->m.acia[which];
	if (a->sendFull && !a->sentAt) {
		a->sending = a->sendBuffer;
		a->sendFull = 0;
		a->sentAt = st->m.clock + (which ? SERIAL / 4 : SERIAL);
		a->status |= ACIA_EMPTY;
	}
}

static void aciaWrite(struct St* st, int which, bool data, uint8_t v) {
	struct StAcia* const a = &st->m.acia[which];
	if (data) {
		a->sendBuffer = v;
		a->sendFull = 1;
		a->status &= (uint8_t) ~ACIA_EMPTY;
		aciaFeed(st, which);
	} else {
		a->control = v;
		if ((v & 3) == 3) {
			a->status = ACIA_EMPTY;
			a->sendFull = 0;
			a->sentAt = 0;
		}
	}
	aciaAsks(st, a);
}

static uint64_t aciaRun(struct St* st) {
	uint64_t next = UINT64_MAX;
	for (int i = 0; i < 2; i++) {
		struct StAcia* const a = &st->m.acia[i];
		if (a->sentAt && st->m.clock >= a->sentAt) {
			a->sentAt = 0;
			if (!i) {
				stKeyboardTakes(st, a->sending);
			}
			aciaFeed(st, i);
			aciaAsks(st, a);
		}
		next = a->sentAt && a->sentAt < next ? a->sentAt : next;
	}
	return next;
}

// --- The disks and their DMA

static struct Wd179xDrives drives(const struct St* st) {
	return (struct Wd179xDrives) { .disk = { st->disks[0], st->disks[1] }, .protect = { st->protect[0], st->protect[1] }, .heads = { 2, 2 }, .cylinders = 83, .kind = WD179X_1772 };
}

bool stDmaByte(struct St* st, uint8_t* v, bool out) {
	struct StState* const m = &st->m;
	if (!m->dmaSectors) {
		return false;
	}
	if (out) {
		if (!m->dmaFill) {
			for (int i = 0; i < 16; i++) {
				m->dmaFifo[i] = ramGet(st, m->dmaAt + (uint32_t) i);
			}
			m->dmaAt = (m->dmaAt + 16) & 0xFFFFFE;
		}
		*v = m->dmaFifo[m->dmaFill];
		m->dmaFill = (m->dmaFill + 1) & 15;
	} else {
		m->dmaFifo[m->dmaFill] = *v;
		m->dmaFill = (m->dmaFill + 1) & 15;
		if (!m->dmaFill) {
			for (int i = 0; i < 16; i++) {
				ramPut(st, m->dmaAt + (uint32_t) i, m->dmaFifo[i]);
			}
			m->dmaAt = (m->dmaAt + 16) & 0xFFFFFE;
		}
	}
	if (++m->dmaBytes == 512) {
		m->dmaBytes = 0;
		m->dmaSectors--;
	}
	return true;
}

static void moveByte(struct St* st, const struct Wd179xDrives* d) {
	struct StState* const m = &st->m;
	uint8_t v;
	if (m->dmaMode & DMA_WRITE && m->dmaSectors) {
		stDmaByte(st, &v, true);
		wd179xWrite(&m->fdc, d, 3, v);
		return;
	}
	v = wd179xRead(&m->fdc, d, 3);       // (with no count left it still takes the byte, and drops it: protections read a sector's label so)
	if (m->dmaSectors) {
		v = __builtin_expect(m->starting, 0) ? stStartByte(st, v) : v;
		stDmaByte(st, &v, false);
	}
}

enum { DISK_STEP = 64 };

static void diskRun(struct St* st) {
	struct StState* const m = &st->m;
	struct Wd179xDrives const d = drives(st);
	while (m->diskAt < m->clock) {
		uint64_t const left = m->clock - m->diskAt, n = m->fdc.busy && left > DISK_STEP ? DISK_STEP : left > 65536 ? 65536 : left;
		m->diskAt += n;
		m->diskLeft += n * 1000000000ull;
		wd179xRun(&m->fdc, &d, (uint32_t) (m->diskLeft / ST_HZ));
		m->diskLeft %= ST_HZ;
		if (wd179xDrq(&m->fdc) && (m->dmaSectors || !(m->dmaMode & DMA_WRITE)) && !(m->dmaMode & (DMA_OFF | DMA_HARD))) {
			moveByte(st, &d);
		}
	}
	stHardRun(st);
	pins(st);
}

static uint64_t diskNext(const struct St* st) {
	uint64_t const next = st->m.diskAt + (st->m.fdc.busy ? 512 : 8192);
	return st->m.hard.state == 2 && st->m.hard.readyAt < next ? st->m.hard.readyAt : next;
}

static uint16_t diskRead(struct St* st, uint32_t address) {
	struct StState* const m = &st->m;
	diskRun(st);
	if (address == 0xFF8606) {
		// The other bits are nobody's, and hold what last passed at $FF8604: a program that takes them for the disk chip's
		// status, which it has just read, finds no error there
		return (uint16_t) ((m->dmaBus & 0xFFF8) | !m->dmaError | (m->dmaSectors ? 2 : 0) | (wd179xDrq(&m->fdc) ? 4 : 0));
	}
	if (m->dmaMode & DMA_COUNT) {
		return 0xFF00 | m->dmaSectors;
	}
	if (m->dmaMode & DMA_HARD) {
		uint8_t const v = stHardRead(st);
		pins(st);
		return m->dmaBus = 0xFF00 | v;
	}
	struct Wd179xDrives const d = drives(st);
	uint8_t const v = wd179xRead(&m->fdc, &d, m->dmaMode >> 1 & 3);
	pins(st);
	return m->dmaBus = 0xFF00 | v;
}

enum { FLOCK = 0x43E };

bool stLocks(const uint8_t* data, size_t size) {
	static const struct { uint32_t size, crc; } known[] = { { 527932, 0xCD252332 }, { 1010945, 0xD263DCD9 } };
	for (size_t n = 0; n < sizeof(known) / sizeof(*known); n++) {
		uint32_t crc = 0xFFFFFFFF;
		for (size_t i = 0; size == known[n].size && i < size; i++) {
			crc ^= data[i];
			for (int bit = 0; bit < 8; bit++) {
				crc = crc >> 1 ^ (0xEDB88320 & -(crc & 1));
			}
		}
		if (size == known[n].size && ~crc == known[n].crc) {
			return true;
		}
	}
	return false;
}

static void diskWrite(struct St* st, uint32_t address, uint16_t v) {
	struct StState* const m = &st->m;
	diskRun(st);
	if (address == 0xFF8606) {
		if ((v ^ m->dmaMode) & DMA_WRITE) {
			m->dmaFill = 0, m->dmaBytes = 0, m->dmaSectors = 0, m->dmaError = 0;
		}
		m->dmaMode = v;
		return;
	}
	m->dmaBus = v;
	if (m->dmaMode & DMA_COUNT) {
		m->dmaSectors = (uint8_t) v;
		m->dmaBytes = 0;
	} else if (!(m->dmaMode & DMA_HARD)) {
		struct Wd179xDrives const d = drives(st);
		if (st->locks && !(m->dmaMode & 6)) {
			st->ram[FLOCK] = 0xFF;   // (TOS's own commands come with it set, and it's cleared after them)
		}
		wd179xWrite(&m->fdc, &d, m->dmaMode >> 1 & 3, (uint8_t) v);
		pins(st);
	} else {
		stHardWrite(st, m->dmaMode & 2, (uint8_t) v);
		pins(st);
		m->next = m->clock;
	}
}

static void selectDrive(struct St* st) {
	uint8_t const a = st->m.psg.regs[14];
	diskRun(st);
	wd179xSelect(&st->m.fdc, !(a & 2) ? 0 : !(a & 4) ? 1 : WD179X_NO_DRIVE, !(a & 1));
}

void stInsert(struct St* st, int drive, struct ArqDisk* disk, bool protect) {
	st->disks[drive] = disk;
	if (!drive) {
		st->start.count = 0;
		st->m.starting = 0;
	}
	st->protect[drive] = protect;
	wd179xChanged(&st->m.fdc);
}

// --- The STE's samples

// A frame's reading begins or ends: timer A can count it, and the monitor's pin shows it
static void sampling(struct St* st, bool on) {
	struct StState* const m = &st->m;
	if (m->samples.active != on) {
		m->samples.active = on;
		stSyncMfp(st);
		mfpInput(&m->mfp, 0, on);
		pins(st);
	}
}

static void fillSamples(struct St* st) {
	struct StSamples* const s = &st->m.samples;
	while (s->control & 1 && s->count <= sizeof(s->fifo) - 2) {
		s->fifo[s->count++] = ramGet(st, s->at);
		s->fifo[s->count++] = ramGet(st, s->at + 1);
		s->at = (s->at + 2) & 0x3FFFFE;
		if (s->at == s->stop) {
			sampling(st, false);
			if (s->control & 2) {
				s->at = s->start, s->stop = s->end;
				sampling(st, true);
			} else {
				s->control = 0;
			}
		}
	}
}

static unsigned samplePeriod(const struct StSamples* s) { return 5u << (3 - (s->mode & 3)); }   // of the sound's 32 clocks

static void stepSamples(struct St* st) {
	struct StSamples* const s = &st->m.samples;
	if (s->wait > 1) {
		s->wait--;
		return;
	}
	s->wait = (uint8_t) samplePeriod(s);
	unsigned const takes = s->mode & 0x80 ? 1 : 2;
	if (s->count >= takes) {
		s->now[0] = (int8_t) s->fifo[0], s->now[1] = (int8_t) s->fifo[takes - 1];
		s->count = (uint8_t) (s->count - takes);
		memmove(s->fifo, s->fifo + takes, s->count);
	} else {
		s->now[0] = s->now[1] = 0;
	}
	fillSamples(st);
}

static void controlSamples(struct St* st, uint8_t v) {
	struct StSamples* const s = &st->m.samples;
	bool const was = s->control & 1;
	s->control = v & 3;
	if (!was && v & 1) {
		s->at = s->start, s->stop = s->end;
		s->count = 0;
		s->wait = (uint8_t) samplePeriod(s);
		sampling(st, true);
		fillSamples(st);
	} else if (was && !(v & 1)) {
		s->count = 0;
		sampling(st, false);
	}
	st->m.next = st->m.clock;
}

// When the frame's last word may be read
static uint64_t samplesNext(const struct St* st) {
	const struct StSamples* const s = &st->m.samples;
	if (!(s->control & 1)) {
		return UINT64_MAX;
	}
	uint64_t const words = ((s->stop - s->at) & 0x3FFFFE) >> 1, each = 32u * samplePeriod(s) * (s->mode & 0x80 ? 2 : 1);
	return st->m.soundAt + (words > 1 ? (words - 1) * each : 0) + 32;
}

// The volume chip hears the bits its mask lets through, the highest first: two for its address, three for what, six for how much
enum { WIRE_CLOCKS = 8 };
static void tellVolume(struct St* st) {
	struct StSamples* const s = &st->m.samples;
	unsigned v = 0, bits = 0;
	for (int i = 15; i >= 0; i--) {
		if (s->mask >> i & 1) {
			v = v << 1 | (s->data >> i & 1);
			bits++;
		}
	}
	if (bits < 11 || (v >> 9 & 3) != 2) {
		return;
	}
	uint8_t const n = v & 63;
	switch (v >> 6 & 7) {
	case 0: s->mix = n & 3; break;
	case 1: s->bass = (n & 15) > 12 ? 12 : n & 15; break;
	case 2: s->treble = (n & 15) > 12 ? 12 : n & 15; break;
	case 3: s->master = n > 40 ? 40 : n; break;
	case 4: s->right = (n & 31) > 20 ? 20 : n & 31; break;
	case 5: s->left = (n & 31) > 20 ? 20 : n & 31; break;
	default: break;
	}
}

// While it's sent the mask goes round, and is back as it was at the end; the data goes out, and leaves nothing: the STE's own TOS waits for that
static unsigned sent(const struct St* st) {
	uint64_t const past = (st->m.clock - st->m.samples.sentAt) / WIRE_CLOCKS;
	return past < 16 ? (unsigned) past : 16;
}
static uint16_t wireData(const struct St* st) { return st->m.samples.sentAt ? (uint16_t) ((uint32_t) st->m.samples.data << sent(st)) : st->m.samples.data; }
static uint16_t wireMask(const struct St* st) {
	unsigned const n = st->m.samples.sentAt ? sent(st) & 15 : 0;
	uint32_t const v = st->m.samples.mask;
	return (uint16_t) (v << n | v >> (16 - n));
}
static bool sending(const struct St* st) { return st->m.samples.sentAt && st->m.clock - st->m.samples.sentAt < 16 * WIRE_CLOCKS; }

static uint8_t sampleGet(struct St* st, uint32_t a) {
	const struct StSamples* const s = &st->m.samples;
	stSoundRun(st);
	switch (a & 63) {
	case 0x01: return s->control;
	case 0x03: case 0x05: case 0x07: return (uint8_t) (s->start >> (7 - (a & 63)) * 4);
	case 0x09: case 0x0B: case 0x0D: return (uint8_t) (s->at >> (13 - (a & 63)) * 4);
	case 0x0F: case 0x11: case 0x13: return (uint8_t) (s->end >> (19 - (a & 63)) * 4);
	case 0x20: return 0;
	case 0x21: return s->mode;
	case 0x22: return (uint8_t) (wireData(st) >> 8);
	case 0x23: return (uint8_t) wireData(st);
	case 0x24: return (uint8_t) (wireMask(st) >> 8);
	case 0x25: return (uint8_t) wireMask(st);
	default: return 0xFF;
	}
}

static uint32_t withByte(uint32_t old, uint8_t v, unsigned shift) { return ((old & ~(0xFFu << shift)) | (uint32_t) v << shift) & 0x3FFFFE; }

static void samplePut(struct St* st, uint32_t a, uint8_t v) {
	struct StSamples* const s = &st->m.samples;
	unsigned const reg = a & 63;
	stSoundRun(st);
	switch (reg) {
	case 0x01: controlSamples(st, v); break;
	case 0x03: case 0x05: case 0x07: s->start = withByte(s->start, v, (7 - reg) * 4); break;
	case 0x0F: case 0x11: case 0x13: s->end = withByte(s->end, v, (19 - reg) * 4); break;
	case 0x21: s->mode = v & 0x83, st->m.next = st->m.clock; break;
	default: break;
	}
}

static void wirePut(struct St* st, uint32_t a, uint16_t v, bool upper, bool lower) {
	struct StSamples* const s = &st->m.samples;
	uint16_t* const to = a & 4 ? &s->mask : &s->data;
	if (sending(st)) {
		return;
	}
	stSoundRun(st);
	*to = (uint16_t) ((*to & ~((upper ? 0xFF00 : 0) | (lower ? 0xFF : 0))) | (v & ((upper ? 0xFF00 : 0) | (lower ? 0xFF : 0))));
	if (!(a & 4)) {
		s->sentAt = st->m.clock;
		tellVolume(st);
	}
}

// --- The sound

// A level is 3 dB under the next, and the envelope's have one between each two (a fixed level n is its 2n + 1); three voices at the
// most fill two thirds of the range
static int32_t const levels[32] = { 0, 0, 47, 56, 66, 79, 94, 112, 133, 158, 188, 224, 266, 316, 376, 447, 532, 632, 752, 894, 1064, 1265, 1504, 1789, 2127, 2530,
	3009, 3578, 4255, 5060, 6017, 7156 };

// The YM2149's envelope has 32 steps where the AY-3-8910's has 16, at twice their rate: the shared chip's half steps
static unsigned envelope(const struct Ay8910* p) {
	return (p->envelopeStep * 2u + (p->envelopeHolding ? 0 : !p->envelopeHalf)) ^ (p->envelopeAttack ? 31 : 0);
}

// So many steps of 2 dB down, in 65536ths
static int32_t quieter(int steps) {
	int64_t v = 65536;
	for (int i = 0; i < steps; i++) {
		v = v * 52057 >> 16;
	}
	return (int32_t) v;
}

static int16_t clipped(int64_t v) { return (int16_t) (v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

// The tone controls, 2 dB a step and flat at 6: the bass reaches its most by 50 Hz, the treble by 15 kHz. Atari's papers say no more, so
// how they get there (one pole, half way at 300 Hz and at 3 kHz) is a guess. y = b0 x + b1 x' - a1 y', in 16777216ths, at 48 kHz
static int32_t const tones[2][13][3] = {
	{ { 16303534, -15985742, -15512060 }, { 16390128, -16032090, -15645002 }, { 16472417, -16069212, -15764413 }, { 16551345, -16097453, -15871582 },
		{ 16627842, -16117067, -15967692 }, { 16702826, -16128220, -16053829 }, { 16777216, -16130982, -16130982 }, { 16851937, -16125329, -16200051 },
		{ 16927932, -16111136, -16261853 }, { 17006169, -16088176, -16317129 }, { 17087655, -16056112, -16366551 }, { 17173446, -16014493, -16410723 },
		{ 17264660, -15962746, -16450190 } },
	{ { 5353139, -2311270, -13735347 }, { 6459524, -3083831, -13401523 }, { 7805169, -4063510, -13035557 }, { 9441531, -5299677, -12635361 },
		{ 11430498, -6852217, -12198935 }, { 13846225, -8793431, -11724422 }, { 16777216, -11210177, -11210177 }, { 20328644, -14206266, -10654838 },
		{ 24624909, -17905095, -10057403 }, { 29812428, -22452521, -9417309 }, { 36062638, -28019940, -8734518 }, { 43575189, -34807558, -8009585 },
		{ 52581293, -43047805, -7243727 } },
};

static int32_t toned(struct StSamples* s, int side, int32_t v) {
	uint8_t const at[2] = { s->bass, s->treble };
	int64_t x = v * INT64_C(4096);
	for (int i = 0; i < 2; i++) {
		int64_t* const was = s->tone[side][i];
		const int32_t* const c = tones[i][at[i]];
		int64_t const y = at[i] == 6 ? x : (c[0] * x + c[1] * was[0] - c[2] * was[1]) >> 24;
		was[0] = x, was[1] = y;
		x = y;
	}
	return (int32_t) (x >> 12);
}

enum { SAMPLE_LEVEL = 80 };     // a sample's steps: at its loudest nearly half of the range

void stSoundRun(struct St* st) {
	struct StState* const m = &st->m;
	bool const ste = st->model == ST_STE;
	int64_t gain[2] = { 0, 0 };
	while (m->soundAt + 32 <= m->clock) {
		uint8_t level[3];
		m->soundAt += 32;
		psgStep(&m->psg, level);
		for (int i = 0; i < 3; i++) {
			m->soundSum += (uint32_t) (!level[i] ? 0 : levels[m->psg.regs[8 + i] & 16 ? envelope(&m->psg) : (level[i] & 15) * 2u + 1]);
		}
		m->soundSteps++;
		if (ste) {
			stepSamples(st);
			m->sampleSum[0] += m->samples.now[0];
			m->sampleSum[1] += m->samples.now[1];
		}
		m->soundPhase += 32ull * ST_SOUND_HZ;
		if (m->soundPhase >= ST_HZ) {
			m->soundPhase -= ST_HZ;
			int32_t const v = (int32_t) (m->soundSum / m->soundSteps), steps = (int32_t) m->soundSteps;
			m->soundSum = m->soundSteps = 0;
			m->soundLow += ((v << 8) - m->soundLow) >> 10;   // (the output's capacitor, about 7 Hz)
			int16_t const s = (int16_t) (v - (m->soundLow >> 8));
			if (st->soundFrames < ST_SOUND_MOST) {
				int16_t* const out = st->samples + st->soundFrames++ * 2;
				out[0] = out[1] = s;
				if (ste) {
					struct StSamples* const c = &m->samples;
					if (!gain[0] && !gain[1]) {
						gain[0] = quieter(40 - c->master + 20 - c->left), gain[1] = quieter(40 - c->master + 20 - c->right);
					}
					int32_t const psg = c->mix == 1 ? s : c->mix ? 0 : s / 4;
					out[0] = clipped(toned(c, 0, psg + m->sampleSum[0] * SAMPLE_LEVEL / steps) * gain[0] >> 16);
					out[1] = clipped(toned(c, 1, psg + m->sampleSum[1] * SAMPLE_LEVEL / steps) * gain[1] >> 16);
				}
			}
			m->sampleSum[0] = m->sampleSum[1] = 0;
		}
	}
}

// --- The registers

// Which addresses a chip answers at depends on the halves of the word asked for, and on the model's glue chip. As measured on
// a 1040 STf, a Mega ST and an STE, for reads
static bool nothingAt(const struct St* st, uint32_t a, bool upper, bool lower) {
	bool const word = upper && lower;
	switch (a >> 8 & 0xFF) {
	case 0x80: return st->model == ST_ST ? a != 0xFF8000 || !lower : a >= (st->model == ST_MEGA ? 0xFF800E : 0xFF8010);
	case 0x82:
		if (a >= 0xFF8210) {
			return a < 0xFF8240 || a >= 0xFF8280;
		}
		return st->model == ST_ST ? !lower && a != 0xFF820A : st->model == ST_MEGA && a == 0xFF820E;
	case 0x86:
		if (a == 0xFF8604 || a == 0xFF8606) {
			return !word;
		}
		return a < 0xFF8608 || a >= 0xFF8610 || (st->model == ST_ST ? !lower : st->model == ST_MEGA && a == 0xFF860E);
	case 0x88: return false;
	case 0x89: return st->model != ST_STE || a >= 0xFF8940;
	case 0x8A: return st->model == ST_ST || a >= 0xFF8A40;
	case 0x90: return st->model != ST_STE || a != 0xFF9000;
	case 0x92:
		if (st->model != ST_STE) {
			return true;
		}
		if (a == 0xFF9220 || a == 0xFF9222) {
			return !word;
		}
		return a != 0xFF9202 && (!lower || !(a == 0xFF9200 || (a >= 0xFF9210 && a < 0xFF9218)));
	case 0xFA: return a >= 0xFFFA40 || !lower;
	case 0xFC: case 0xFD: return false;
	default: return true;
	}
}

// The STE's controller ports, with nothing or the Jaguar's pads in them. What a program writes to the low
// byte of $FF9202 pulls rows low; Atari says only until it's read, but the ways to read a pad known here
// write for each row anyway.
// Paddles' buttons are on the lines a stick's left and right would be, which are two of those rows'. (Atari's text
// numbers their bits differently from its own drawing; these are the lines it names.) A light gun's trigger is on the
// one for up, as Atari's XG-1 has it: that it's low when pulled is a guess
static uint8_t padGet(const struct St* st, uint32_t a) {
	const struct StInput* const in = &st->input;
	uint8_t lines[2] = { 0, 0 };
	for (int i = 0; i < 8; i++) {
		lines[i >> 2] |= st->m.padRows >> i & 1 ? st->input.pads[i >> 2][i & 3] : 0;
	}
	switch (a) {
	case 0xFF9201: return (uint8_t) ~(lines[0] >> 4 | (lines[1] >> 4) << 2);
	case 0xFF9202: return (uint8_t) ~((lines[0] & 15) | lines[1] << 4);
	case 0xFF9203: return (uint8_t) ~(st->m.padRows | (in->paddles ? in->paddleButtons[0] << 2 | in->paddleButtons[1] << 6 : 0) | (in->gun && in->gunTrigger));
	case 0xFF9211: case 0xFF9213: case 0xFF9215: case 0xFF9217: return in->paddles ? in->paddle[a >> 2 & 1][a >> 1 & 1] : 0xFF;
	case 0xFF9220: return in->gun ? in->gunX >> 8 & 3 : 0xFF;
	case 0xFF9221: return in->gun ? (uint8_t) in->gunX : 0xFF;
	case 0xFF9222: return in->gun ? in->gunY >> 8 & 3 : 0xFF;
	case 0xFF9223: return in->gun ? (uint8_t) in->gunY : 0xFF;
	default: return 0xFF;
	}
}

static uint8_t get(struct St* st, uint32_t a) {
	struct StState* const m = &st->m;
	if (a >= 0xFF8900 && a < 0xFF9300) {
		return a < 0xFF8A00 ? sampleGet(st, a) : a < 0xFF8B00 ? stBlitGet(st, a & 63) : padGet(st, a);
	}
	if (st->model == ST_STE) {
		switch (a) {
		case 0xFF820D: return m->baseLow;
		case 0xFF820F: return m->wider;
		case 0xFF8264: case 0xFF8265: return m->scroll;
		default: break;
		}
	}
	switch (a) {
	case 0xFF8001: return m->config;
	case 0xFF8201: return m->baseHigh;
	case 0xFF8203: return m->baseMid;
	case 0xFF8205: case 0xFF8207: case 0xFF8209:
		stVideoRun(st);
		return (uint8_t) (m->counted[1] >> (0xFF8209 - a) * 4);   // (a word counts once it's been read)
	case 0xFF820A: return m->sync | 0xFC;
	case 0xFF8260: return m->shift | 0xFC;
	case 0xFF8609: case 0xFF860B: case 0xFF860D:
		diskRun(st);
		return (uint8_t) (m->dmaAt >> (0xFF860D - a) * 4);
	default: break;
	}
	if (a >= 0xFF8240 && a < 0xFF8260) {
		uint16_t const c = m->palette[(a & 31) >> 1];
		return (uint8_t) (a & 1 ? c : c >> 8);
	}
	if (a >= 0xFF8800 && a < 0xFF8900) {
		return a & 3 ? 0xFF : psgLoad(&m->psg, m->psg.address & 15);
	}
	if (a >= 0xFFFA00 && a < 0xFFFA40 && a & 1) {
		stSyncMfp(st);
		uint8_t const v = mfpRead(&m->mfp, (a & 63) >> 1);
		return v;
	}
	return 0xFF;
}

static void put(struct St* st, uint32_t a, uint8_t v) {
	struct StState* const m = &st->m;
	if (a >= 0xFF8900 && a < 0xFF9300) {
		if (a < 0xFF8A00) {
			samplePut(st, a, v);
		} else if (a < 0xFF8B00) {
			stBlitPut(st, a & 63, v);
		} else if (a == 0xFF9203) {
			m->padRows = (uint8_t) ~v;
		}
		return;
	}
	if (st->model == ST_STE && a >= 0xFF8200 && a < 0xFF8268) {
		switch (a) {
		case 0xFF8201: case 0xFF8203: m->baseLow = 0; break;   // (as a program for the ST expects)
		case 0xFF8205: case 0xFF8207: case 0xFF8209:
			stVideoRun(st);
			m->counter = withByte(m->counter, v, (0xFF8209 - a) * 4);
			m->counted[0] = m->counted[1] = m->counter;
			return;
		case 0xFF820D: stVideoRun(st), m->baseLow = v & 0xFE; return;
		case 0xFF820F: stVideoRun(st), m->wider = v; return;
		case 0xFF8264: case 0xFF8265: stVideoRun(st), m->scroll = v & 15, m->scrollEarly = a & 1; return;
		default: break;
		}
	}
	switch (a) {
	case 0xFF8001: stVideoRun(st), m->config = v & 15; return;
	case 0xFF8201: stVideoRun(st), m->baseHigh = v & 0x3F; return;
	case 0xFF8203: stVideoRun(st), m->baseMid = v; return;
	case 0xFF820A: stVideoRun(st), m->sync = v & 3; m->next = m->clock; return;
	case 0xFF8260: stVideoRun(st), m->shift = v & 3; m->next = m->clock; return;
	case 0xFF8609: diskRun(st), m->dmaAt = (m->dmaAt & 0x00FFFF) | (uint32_t) (v & 0x3F) << 16; return;
	case 0xFF860B: diskRun(st), m->dmaAt = (m->dmaAt & 0xFF00FF) | (uint32_t) v << 8; return;
	case 0xFF860D: diskRun(st), m->dmaAt = (m->dmaAt & 0xFFFF00) | (v & 0xFE); return;
	default: break;
	}
	if (a >= 0xFF8240 && a < 0xFF8260) {
		int const n = (int) (a & 31) >> 1;
		stVideoRun(st);
		m->palette[n] = (uint16_t) (a & 1 ? (m->palette[n] & 0xF00) | v : (m->palette[n] & 0xFF) | v << 8) & (st->model == ST_STE ? 0xFFF : 0x777);
		stVideoColor(st, n);
	} else if (a >= 0xFF8800 && a < 0xFF8900) {
		if (!(a & 3)) {
			m->psg.address = v;
		} else if ((a & 3) == 2 && m->psg.address < 16) {
			stSoundRun(st);
			psgStore(&m->psg, m->psg.address, v);
			if (m->psg.address == 14) {
				selectDrive(st);
			}
		}
	} else if (a >= 0xFFFA00 && a < 0xFFFA40 && a & 1) {
		stSyncMfp(st);
		mfpWrite(&m->mfp, (a & 63) >> 1, v);
		m->next = m->clock;
	}
}

static bool isCalendar(const struct St* st, uint32_t a) { return st->model == ST_MEGA && a >= 0xFFFC20 && a < 0xFFFC40; }

// How long each chip keeps the processor: the sound chip a clock, the 68901 four clocks, the 6850s until their own slow clock comes round
static void waits(struct St* st, uint32_t a) {
	struct StState* const m = &st->m;
	if (a >> 8 == 0xFF88) {
		m->clock++;   // (it isn't on the memory's bus, so only the next access that is waits for its turn: two in a row take four clocks more, not eight)
	} else if (a < 0xFFFA00) {
		m->clock = (m->clock + 3) & ~3ull;
	} else if (a < 0xFFFC00 || isCalendar(st, a)) {
		m->clock += 4;
	} else {
		m->clock += 6;
		m->clock += (10 - m->clock % 10) % 10;
	}
}

// The Mega ST's clock, in the low half of its bytes
static struct Rp5c01* calendar(struct St* st, uint32_t a) {
	struct StState* const m = &st->m;
	while (m->calendarAt + ST_HZ <= m->clock) {
		m->calendarAt += ST_HZ;
		rp5c01Run(&m->calendar, ST_HZ, ST_HZ);
	}
	m->calendar.address = a >> 1 & 15;
	return &m->calendar;
}

uint16_t stIoRead(struct St* st, uint32_t a, bool upper, bool lower) {
	if (nothingAt(st, a, upper, lower)) {
		stBusError(a | !upper, true);
	}
	waits(st, a);
	if (a == 0xFF8604 || a == 0xFF8606) {
		return diskRead(st, a);
	}
	if (isCalendar(st, a)) {
		return 0xFF00 | rp5c01Read(calendar(st, a));
	}
	if (a >= 0xFFFC00) {
		uint8_t const v = a < 0xFFFC08 && upper ? aciaRead(st, a >> 2 & 1, a & 2) : 0xFF;
		return (uint16_t) (v << 8 | 0xFF);
	}
	return (uint16_t) ((upper ? get(st, a) : 0xFF) << 8 | (lower ? get(st, a + 1) : 0xFF));
}

void stIoWrite(struct St* st, uint32_t a, uint16_t v, bool upper, bool lower) {
	if (nothingAt(st, a, upper, lower)) {
		stBusError(a | !upper, false);
	}
	waits(st, a);
	if (a == 0xFF8604 || a == 0xFF8606) {
		diskWrite(st, a, v);
		st->m.next = st->m.clock;
		return;
	}
	if (st->model == ST_STE && (a == 0xFF8922 || a == 0xFF8924)) {
		wirePut(st, a, v, upper, lower);
		return;
	}
	if (isCalendar(st, a)) {
		if (lower) {
			rp5c01Write(calendar(st, a), (uint8_t) v);
		}
		return;
	}
	if (a >= 0xFFFC00) {
		if (a < 0xFFFC08 && upper) {
			aciaWrite(st, a >> 2 & 1, a & 2, (uint8_t) (v >> 8));
			st->m.next = st->m.clock;
		}
		return;
	}
	if (upper) {
		put(st, a, (uint8_t) (v >> 8));
	}
	if (lower) {
		put(st, a + 1, (uint8_t) v);
	}
}

uint16_t stDmaRead(struct St* st, uint32_t a) {
	a &= 0xFFFFFE;
	if (a >= 8 && a < 0x400000) {
		uint32_t const at = stRamAt(st, a);
		return at == UINT32_MAX ? 0xFFFF : (uint16_t) (st->ram[at] << 8 | st->ram[at + 1]);
	}
	uint32_t const in = a < 8 ? a : a - st->romAt;
	if (in < st->romSize) {
		return (uint16_t) (st->rom[in] << 8 | st->rom[in + 1]);
	}
	return a < 0xFF8000 || nothingAt(st, a, true, true) || (a & 0xFFFFC0) == 0xFF8A00 ? 0xFFFF : stIoRead(st, a, true, true);
}

void stDmaWrite(struct St* st, uint32_t a, uint16_t v) {
	a &= 0xFFFFFE;
	if (a >= 8 && a < 0x400000) {
		uint32_t const at = stRamAt(st, a);
		if (at != UINT32_MAX) {
			st->ram[at] = (uint8_t) (v >> 8), st->ram[at + 1] = (uint8_t) v;
		}
	} else if (a >= 0xFF8000 && !nothingAt(st, a, true, true) && (a & 0xFFFFC0) != 0xFF8A00) {
		stIoWrite(st, a, v, true, true);
	}
}

// --- Time

void stEvents(struct St* st) {
	struct StState* const m = &st->m;
	stVideoRun(st);
	stSyncMfp(st);
	for (int i = 0; i < 2; i++) {
		if (m->enableAt[i] && m->clock >= m->enableAt[i]) {
			m->enableAt[i] = 0;
			mfpInput(&m->mfp, 1, i);
		}
	}
	diskRun(st);
	if (m->samples.control & 1) {
		stSoundRun(st);
	}
	uint64_t next = stVideoNext(st), n = aciaRun(st);
	next = n < next ? n : next;
	n = stKeyboardRun(st);
	next = n < next ? n : next;
	n = diskNext(st);
	next = n < next ? n : next;
	n = samplesNext(st);
	next = n < next ? n : next;
	n = stBlitBusy(st) ? m->blitter.at : UINT64_MAX;
	next = n < next ? n : next;
	uint32_t const timer = mfpNext(&m->mfp);
	if (timer != UINT32_MAX) {
		n = mfpClock(m->mfpAt + timer);
		next = n < next ? n : next;
	}
	m->next = next > m->clock ? next : m->clock + 1;
}

void stRunFrame(struct St* st) {
	st->frameDone = false;
	st->soundFrames = 0;
	st->width = st->mono ? 640 : ST_WIDTH;
	st->height = st->mono ? 400 : st->m.sixty ? 240 : 274;
	st->m.top = st->mono ? 34 : st->m.sixty ? 14 : 34;
	stKeyboardInput(st);
	st->m.next = st->m.clock;
	stCpuRun();
	stSoundRun(st);
}

double stClockHz(const struct St* st) { (void) st; return ST_HZ; }
double stFps(const struct St* st) { return st->mono ? ST_HZ / (224.0 * 501) : st->m.sixty ? ST_HZ / (508.0 * 263) : ST_HZ / (512.0 * 313); }

bool stSetRom(struct St* st, const uint8_t* data, size_t size) {
	if (size != 192 << 10 && size != 256 << 10 && size != 512 << 10) {
		return false;
	}
	memcpy(st->rom, data, size);
	st->romSize = (uint32_t) size;
	st->romAt = size == 192 << 10 ? 0xFC0000 : 0xE00000;
	return true;
}

// The STE's and the blitter's part of a reset: the volumes stay
static void resetLater(struct St* st) {
	struct StState* const m = &st->m;
	struct StSamples const was = m->samples;
	m->baseLow = m->wider = m->scroll = m->scrollEarly = 0;
	memset(&m->blitter, 0, sizeof(m->blitter));
	memset(&m->samples, 0, sizeof(m->samples));
	m->samples.master = was.master, m->samples.left = was.left, m->samples.right = was.right;
	m->samples.mix = was.mix, m->samples.bass = was.bass, m->samples.treble = was.treble;
	m->mfp.timer[0].input = 0;
}

// What the processor's RESET does to the others
void stResetPin(struct St* st) {
	struct StState* const m = &st->m;
	struct Wd179xDrives const d = drives(st);
	stVideoRun(st);
	stSoundRun(st);
	diskRun(st);
	stSyncMfp(st);
	m->sync = m->shift = 0;
	resetLater(st);
	wd179xReset(&m->fdc, &d);
	stHardReset(st);
	mfpReset(&m->mfp);
	psgPower(&m->psg);
	pins(st);
	m->next = m->clock;
}

static void restart(struct St* st) {
	struct StState* const m = &st->m;
	struct Wd179xDrives const d = drives(st);
	m->config = m->sync = m->shift = 0;
	m->baseHigh = m->baseMid = 0;
	m->dmaMode = m->dmaBytes = 0;
	m->dmaSectors = m->dmaFill = m->dmaError = 0;
	m->hbl = m->vbl = 0;
	resetLater(st);
	wd179xReset(&m->fdc, &d);
	stHardReset(st);
	mfpReset(&m->mfp);
	psgPower(&m->psg);
	memset(m->acia, 0, sizeof(m->acia));
	m->acia[0].status = m->acia[1].status = ACIA_EMPTY;
	pins(st);
	m->next = m->clock;
}

void stPower(struct St* st) {
	memset(&st->m, 0, sizeof(st->m));
	memset(st->ram, 0, sizeof(st->ram));
	st->m.lineClocks = 512;
	st->m.mfp.pins = 0xFF;
	st->m.drawn = 16;
	for (int i = 0; i < 16; i++) {
		stVideoColor(st, i);
	}
	struct StSamples* const s = &st->m.samples;
	s->master = 40, s->left = s->right = 20, s->mix = 1, s->bass = s->treble = 6;
	restart(st);
	stKeyboardPower(st);
	const uint8_t* const c = st->m.keyboard.clock;
	int64_t const days = (st->startTime > 0 ? st->startTime : 0) / 86400;
	int part[6];
	for (int i = 0; i < 6; i++) {
		part[i] = (c[i] >> 4) * 10 + (c[i] & 15);
	}
	rp5c01Set(&st->m.calendar, 1980, 2000 + part[0], part[1], part[2], (int) ((days + 6) % 7), part[3], part[4], part[5]);
	st->m.calendar.left = ST_HZ;
	stCpuPower(st);
}

void stReset(struct St* st) {
	restart(st);
	st->m.starting = st->start.count > 0;
	stCpuReset();
}

// --- Save states: a mark, the machine, its memory and the processor

static char const mark[8] = "arqST\0\10";

// What's written on the hard disks, which comes last
static size_t hardsSize(const struct St* st) {
	size_t size = 0;
	for (int i = 0; i < ST_HARDS; i++) {
		size += st->hard[i].data ? sizeof(st->hard[i].kept) : 0;
	}
	return size;
}

size_t stStateSize(const struct St* st) { return sizeof(mark) + sizeof(uint32_t) + sizeof(st->m) + st->ramSize + stCpuStateSize() + hardsSize(st); }

static uint32_t kindOf(const struct St* st) { return st->ramSize | (uint32_t) st->model | (st->hard[0].data ? 0x100 : 0) | (st->hard[1].data ? 0x200 : 0); }

bool stSaveState(const struct St* st, void* out) {
	uint8_t* p = out;
	memcpy(p, mark, sizeof(mark)), p += sizeof(mark);
	uint32_t const kind = kindOf(st);
	memcpy(p, &kind, 4), p += 4;
	memcpy(p, &st->m, sizeof(st->m)), p += sizeof(st->m);
	memcpy(p, st->ram, st->ramSize), p += st->ramSize;
	stCpuStateSave(p), p += stCpuStateSize();
	for (int i = 0; i < ST_HARDS; i++) {
		if (st->hard[i].data) {
			memcpy(p, &st->hard[i].kept, sizeof(st->hard[i].kept)), p += sizeof(st->hard[i].kept);
		}
	}
	return true;
}

bool stLoadState(struct St* st, const void* in, size_t size) {
	const uint8_t* p = in;
	uint32_t ram;
	if (size < stStateSize(st) || memcmp(p, mark, sizeof(mark))) {
		return false;
	}
	p += sizeof(mark);
	memcpy(&ram, p, 4), p += 4;
	if (ram != kindOf(st)) {
		return false;
	}
	const uint8_t* its = (const uint8_t*) in + stStateSize(st) - hardsSize(st);
	for (int i = 0; i < ST_HARDS; i++) {
		if (st->hard[i].data && !hardIts(&st->hard[i], its)) {
			return false;
		}
		its += st->hard[i].data ? sizeof(st->hard[i].kept) : 0;
	}
	memcpy(&st->m, p, sizeof(st->m)), p += sizeof(st->m);
	memcpy(st->ram, p, st->ramSize), p += st->ramSize;
	stCpuStateLoad(p), p += stCpuStateSize();
	for (int i = 0; i < ST_HARDS; i++) {
		if (st->hard[i].data) {
			hardLoad(&st->hard[i], p), p += sizeof(st->hard[i].kept);
		}
	}
	stHardLoaded(st);
	struct StState* const m = &st->m;
	struct Wd179xDrives const d = drives(st);
	m->config &= 15, m->sync &= 3, m->shift &= 3;
	m->fetched &= 3, m->drawn = m->drawn > 16 ? 16 : m->drawn & 0x1C;
	m->at &= 0x1FC, m->lineClocks = m->lineClocks == 224 || m->lineClocks == 508 ? m->lineClocks : 512;
	m->line = m->line > 501 ? 0 : m->line;
	m->starting = m->starting && st->start.count;
	m->across &= 1, m->down &= 1, m->sixty &= 1, m->sixtyNext &= 1;
	m->counter &= 0x3FFFFE, m->counted[0] &= 0x3FFFFE, m->counted[1] &= 0x3FFFFE, m->dmaAt &= 0x3FFFFE, m->dmaFill &= 15, m->dmaBytes &= 511;
	m->soundSteps = m->soundSteps > 8 ? 0 : m->soundSteps, m->soundPhase %= ST_HZ, m->diskLeft %= ST_HZ;
	// (Times too far from the clock are of no state it saved)
	uint64_t const now = m->clock;
	m->lineAt = now - m->lineAt > 1024 ? now : m->lineAt;
	m->mfpAt = mfpTime(now) - m->mfpAt > 1 << 16 ? mfpTime(now) : m->mfpAt;
	m->diskAt = now - m->diskAt > 1 << 20 ? now : m->diskAt;
	m->soundAt = now - m->soundAt > 1 << 20 ? now : m->soundAt;
	m->keyboard.secondAt = m->keyboard.secondAt + ST_HZ < now ? now : m->keyboard.secondAt;
	m->keyboard.got %= 7;
	m->samples.count = m->samples.count > 8 ? 0 : m->samples.count & (m->samples.mode & 0x80 ? 15 : 14);
	m->samples.bass = m->samples.bass > 12 ? 6 : m->samples.bass, m->samples.treble = m->samples.treble > 12 ? 6 : m->samples.treble;
	for (int i = 0; i < 8; i++) {
		int64_t* const t = &m->samples.tone[i >> 2][i >> 1 & 1][i & 1];
		*t = *t > INT64_C(1) << 34 || *t < -(INT64_C(1) << 34) ? 0 : *t;
	}
	m->samples.at &= 0x3FFFFE, m->samples.stop &= 0x3FFFFE, m->samples.active &= 1;
	m->scroll &= 15, m->scrolls &= 1;
	m->calendarAt = now - m->calendarAt > 1ull << 40 ? now : m->calendarAt;
	rp5c01Loaded(&m->calendar, ST_HZ);
	mfpLoaded(&m->mfp);
	psgLoaded(&m->psg);
	wd179xLoaded(&m->fdc, &d);
	for (int i = 0; i < 16; i++) {
		m->palette[i] &= st->model == ST_STE ? 0xFFF : 0x777;
		stVideoColor(st, i);
	}
	m->next = now;
	return true;
}
