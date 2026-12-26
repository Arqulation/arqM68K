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
	uint8_t const now = (uint8_t) (0x4F | (serial ? 0 : 0x10) | (wd179xIntrq(&m->fdc) ? 0 : 0x20) | (st->mono ? 0 : 0x80));
	if (now != m->mfp.pins) {
		stSyncMfp(st);
		mfpPins(&m->mfp, now);
	}
}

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

static void moveByte(struct St* st, const struct Wd179xDrives* d) {
	struct StState* const m = &st->m;
	if (!m->dmaSectors) {
		wd179xRead(&m->fdc, d, 3);   // (it still takes the byte, and drops it: protections read a sector's label so)
		return;
	}
	if (m->dmaMode & DMA_WRITE) {
		if (!m->dmaFill) {
			for (int i = 0; i < 16; i++) {
				m->dmaFifo[i] = ramGet(st, m->dmaAt + (uint32_t) i);
			}
			m->dmaAt = (m->dmaAt + 16) & 0xFFFFFE;
		}
		wd179xWrite(&m->fdc, d, 3, m->dmaFifo[m->dmaFill]);
		m->dmaFill = (m->dmaFill + 1) & 15;
	} else {
		uint8_t const v = wd179xRead(&m->fdc, d, 3);
		m->dmaFifo[m->dmaFill] = __builtin_expect(m->starting, 0) ? stStartByte(st, v) : v;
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
	pins(st);
}

static uint64_t diskNext(const struct St* st) { return st->m.diskAt + (st->m.fdc.busy ? 512 : 8192); }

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
		return 0xFFFF;
	}
	struct Wd179xDrives const d = drives(st);
	uint8_t const v = wd179xRead(&m->fdc, &d, m->dmaMode >> 1 & 3);
	pins(st);
	return m->dmaBus = 0xFF00 | v;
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
		wd179xWrite(&m->fdc, &d, m->dmaMode >> 1 & 3, (uint8_t) v);
		pins(st);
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

// --- The sound

// A level is 3 dB under the next; three voices at the most fill two thirds of the range
static int32_t const levels[16] = { 0, 56, 79, 112, 158, 224, 316, 447, 632, 894, 1265, 1789, 2530, 3578, 5060, 7156 };

void stSoundRun(struct St* st) {
	struct StState* const m = &st->m;
	while (m->soundAt + 32 <= m->clock) {
		uint8_t level[3];
		m->soundAt += 32;
		psgStep(&m->psg, level);
		m->soundSum += (uint32_t) (levels[level[0] & 15] + levels[level[1] & 15] + levels[level[2] & 15]);
		m->soundSteps++;
		m->soundPhase += 32ull * ST_SOUND_HZ;
		if (m->soundPhase >= ST_HZ) {
			m->soundPhase -= ST_HZ;
			int32_t const v = (int32_t) (m->soundSum / m->soundSteps);
			m->soundSum = m->soundSteps = 0;
			m->soundLow += ((v << 8) - m->soundLow) >> 10;   // (the output's capacitor, about 7 Hz)
			int16_t const s = (int16_t) (v - (m->soundLow >> 8));
			if (st->soundFrames < ST_SOUND_MOST) {
				st->samples[st->soundFrames * 2] = st->samples[st->soundFrames * 2 + 1] = s;
				st->soundFrames++;
			}
		}
	}
}

// --- The registers

static bool nothingAt(uint32_t a) {
	return !(a < 0xFF8010 || (a >= 0xFF8200 && a < 0xFF8210) || (a >= 0xFF8240 && a < 0xFF8280) || (a >= 0xFF8600 && a < 0xFF8610)
		|| (a >= 0xFF8800 && a < 0xFF8900) || (a >= 0xFFFA00 && a < 0xFFFA40) || (a >= 0xFFFC00 && a < 0xFFFE00));
}

static uint8_t get(struct St* st, uint32_t a) {
	struct StState* const m = &st->m;
	switch (a) {
	case 0xFF8001: return m->config;
	case 0xFF8201: return m->baseHigh;
	case 0xFF8203: return m->baseMid;
	case 0xFF8205: case 0xFF8207: case 0xFF8209:
		stVideoRun(st);
		return (uint8_t) (m->counter >> (0xFF8209 - a) * 4);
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
		m->palette[n] = (uint16_t) (a & 1 ? (m->palette[n] & 0x700) | (v & 0x77) : (m->palette[n] & 0x77) | (v & 7) << 8);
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

// How long each chip keeps the processor: the 68901 four clocks, the 6850s until their own slow clock comes round
static void waits(struct St* st, uint32_t a) {
	struct StState* const m = &st->m;
	if (a < 0xFF8900) {
		m->clock = (m->clock + 3) & ~3ull;
	} else if (a < 0xFFFC00) {
		m->clock += 4;
	} else {
		m->clock += 6;
		m->clock += (10 - m->clock % 10) % 10;
	}
}

uint16_t stIoRead(struct St* st, uint32_t a, bool upper, bool lower) {
	if (nothingAt(a)) {
		stBusError(a | !upper, true);
	}
	waits(st, a);
	if (a == 0xFF8604 || a == 0xFF8606) {
		return diskRead(st, a);
	}
	if (a >= 0xFFFC00) {
		uint8_t const v = a < 0xFFFC08 && upper ? aciaRead(st, a >> 2 & 1, a & 2) : 0xFF;
		return (uint16_t) (v << 8 | 0xFF);
	}
	return (uint16_t) ((upper ? get(st, a) : 0xFF) << 8 | (lower ? get(st, a + 1) : 0xFF));
}

void stIoWrite(struct St* st, uint32_t a, uint16_t v, bool upper, bool lower) {
	if (nothingAt(a)) {
		stBusError(a | !upper, false);
	}
	waits(st, a);
	if (a == 0xFF8604 || a == 0xFF8606) {
		diskWrite(st, a, v);
		st->m.next = st->m.clock;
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
	uint64_t next = stVideoNext(st), n = aciaRun(st);
	next = n < next ? n : next;
	n = stKeyboardRun(st);
	next = n < next ? n : next;
	n = diskNext(st);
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
	if (size != 192 << 10 && size != 256 << 10) {
		return false;
	}
	memcpy(st->rom, data, size);
	st->romSize = (uint32_t) size;
	st->romAt = size == 192 << 10 ? 0xFC0000 : 0xE00000;
	return true;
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
	wd179xReset(&m->fdc, &d);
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
	wd179xReset(&m->fdc, &d);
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
	restart(st);
	stKeyboardPower(st);
	stCpuPower(st);
}

void stReset(struct St* st) {
	restart(st);
	st->m.starting = st->start.count > 0;
	stCpuReset();
}

// --- Save states: a mark, the machine, its memory and the processor

static char const mark[8] = "arqST\0\3";

size_t stStateSize(const struct St* st) { return sizeof(mark) + sizeof(uint32_t) + sizeof(st->m) + st->ramSize + stCpuStateSize(); }

bool stSaveState(const struct St* st, void* out) {
	uint8_t* p = out;
	memcpy(p, mark, sizeof(mark)), p += sizeof(mark);
	memcpy(p, &st->ramSize, 4), p += 4;
	memcpy(p, &st->m, sizeof(st->m)), p += sizeof(st->m);
	memcpy(p, st->ram, st->ramSize), p += st->ramSize;
	stCpuStateSave(p);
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
	if (ram != st->ramSize) {
		return false;
	}
	memcpy(&st->m, p, sizeof(st->m)), p += sizeof(st->m);
	memcpy(st->ram, p, st->ramSize), p += st->ramSize;
	stCpuStateLoad(p);
	struct StState* const m = &st->m;
	struct Wd179xDrives const d = drives(st);
	m->config &= 15, m->sync &= 3, m->shift &= 3;
	m->fetched &= 3, m->drawn = m->drawn > 16 ? 16 : m->drawn & 0x1C;
	m->at &= 0x1FC, m->lineClocks = m->lineClocks == 224 || m->lineClocks == 508 ? m->lineClocks : 512;
	m->line = m->line > 501 ? 0 : m->line;
	m->starting = m->starting && st->start.count;
	m->across &= 1, m->down &= 1, m->sixty &= 1;
	m->counter &= 0x3FFFFE, m->dmaAt &= 0x3FFFFE, m->dmaFill &= 15, m->dmaBytes &= 511;
	m->soundSteps = m->soundSteps > 8 ? 0 : m->soundSteps, m->soundPhase %= ST_HZ, m->diskLeft %= ST_HZ;
	// (Times too far from the clock are of no state it saved)
	uint64_t const now = m->clock;
	m->lineAt = now - m->lineAt > 1024 ? now : m->lineAt;
	m->mfpAt = mfpTime(now) - m->mfpAt > 1 << 16 ? mfpTime(now) : m->mfpAt;
	m->diskAt = now - m->diskAt > 1 << 20 ? now : m->diskAt;
	m->soundAt = now - m->soundAt > 1 << 20 ? now : m->soundAt;
	m->keyboard.secondAt = m->keyboard.secondAt + ST_HZ < now ? now : m->keyboard.secondAt;
	m->keyboard.got %= 7;
	mfpLoaded(&m->mfp);
	psgLoaded(&m->psg);
	wd179xLoaded(&m->fdc, &d);
	for (int i = 0; i < 16; i++) {
		m->palette[i] &= 0x777;
		stVideoColor(st, i);
	}
	m->next = now;
	return true;
}
