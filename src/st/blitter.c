/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Mega ST's and STE's blitter: combines words from one place with those at another, shifted, masked and through a pattern of
// sixteen lines. It takes the bus from the processor: until it's done, or 64 of its cycles in each 128. From its chapter in
// "Atari ST Internals" (third revision).
#include "st.h"

enum { X_STEP = 0x20, Y_STEP = 0x22, SOURCE = 0x24, MASKS = 0x28, TO_X_STEP = 0x2E, TO_Y_STEP = 0x30, TARGET = 0x32, WIDTH = 0x36, HEIGHT = 0x38,
	HALFTONE = 0x3A, OPERATION = 0x3B, CONTROL = 0x3C, SHIFT = 0x3D };
enum { BUSY = 0x80, HOG = 0x40, SMUDGE = 0x20, EXTRA = 0x80, NOT_LAST = 0x40 };
enum { TURN = 64 };

static unsigned word(const uint8_t* r, int at) { return (unsigned) r[at] << 8 | r[at + 1]; }
static void setWord(uint8_t* r, int at, unsigned v) { r[at] = (uint8_t) (v >> 8), r[at + 1] = (uint8_t) v; }
static uint32_t address(const uint8_t* r, int at) { return (word(r, at) & 0xFF) << 16 | word(r, at + 2); }
static void setAddress(uint8_t* r, int at, uint32_t v) { setWord(r, at, v >> 16 & 0xFF), setWord(r, at + 2, v & 0xFFFE); }
static uint32_t moved(uint32_t at, unsigned step) { return (at + (uint32_t) (int32_t) (int16_t) step) & 0xFFFFFE; }

uint8_t stBlitGet(const struct St* st, unsigned reg) { return st->m.blitter.r[reg & 63]; }

void stBlitPut(struct St* st, unsigned reg, uint8_t v) {
	struct StBlitter* const b = &st->m.blitter;
	static uint8_t const bits[] = { [HALFTONE] = 3, [OPERATION] = 15, [CONTROL] = 0xEF, [SHIFT] = 0xCF };
	reg &= 63;
	if (reg > SHIFT) {
		return;
	}
	bool const even = reg == X_STEP + 1 || reg == Y_STEP + 1 || reg == SOURCE + 3 || reg == TO_X_STEP + 1 || reg == TO_Y_STEP + 1 || reg == TARGET + 3;
	b->r[reg] = reg >= HALFTONE ? v & bits[reg] : even ? v & 0xFE : reg == SOURCE || reg == TARGET ? 0 : v;
	if (reg == WIDTH || reg == WIDTH + 1) {
		b->wide = (uint16_t) word(b->r, WIDTH);
		b->within = 0;
	} else if (reg == CONTROL) {
		if (!word(b->r, HEIGHT)) {
			b->r[CONTROL] &= (uint8_t) ~BUSY;
		}
		b->at = st->m.clock;   // (told again that it's to run, it does at once)
		stBlitChanged(st);
	}
}

bool stBlitBusy(const struct St* st) { return st->m.blitter.r[CONTROL] & BUSY; }

static uint16_t load(struct St* st, uint32_t at) {
	st->m.clock += 4;
	return st->m.blitter.bus = stDmaRead(st, at);
}

// The bus is the blitter's: a turn of it
void stBlitRun(struct St* st) {
	struct StBlitter* const b = &st->m.blitter;
	uint8_t* const r = b->r;
	unsigned const op = r[OPERATION], shift = r[SHIFT] & 15, halftone = r[HALFTONE];
	bool const smudge = r[CONTROL] & SMUDGE, hog = r[CONTROL] & HOG;
	// What it's no use reading isn't read: with the result the same whatever the source is, or the target
	bool const takes = (op & 3) != op >> 2 && (halftone & 2 || (halftone && smudge)), mixes = (op & 5) != (op >> 1 & 5);
	bool const back = r[X_STEP] & 0x80;
	uint32_t from = address(r, SOURCE), to = address(r, TARGET);
	unsigned left = word(r, WIDTH), lines = word(r, HEIGHT), line = r[CONTROL] & 15;
	st->m.clock = (st->m.clock + 3) & ~3ull;
	uint64_t const until = st->m.clock + 4 * TURN;
	while (lines && st->m.clock < until) {
		bool const first = !b->within, last = left == 1;
		if (first) {
			b->reads = (uint32_t) (b->wide ? b->wide : 65536) + (r[SHIFT] & EXTRA ? 1 : 0) - (r[SHIFT] & NOT_LAST && b->wide != 1 ? 1 : 0);
			b->within = 1;
		}
		// The word that isn't to be read is instead what was on the bus last, the target's if that's read. A line's only word is both
		// its first, which is always read, and its last
		bool const stale = takes && last && r[SHIFT] & NOT_LAST;
		if (takes && !(stale && !first)) {
			for (int i = first && r[SHIFT] & EXTRA ? 2 : 1; i; i--) {
				b->words = b->words << 16 | load(st, from);
				from = moved(from, word(r, --b->reads ? X_STEP : Y_STEP));
			}
		}
		unsigned const mask = word(r, MASKS + (first ? 0 : last ? 4 : 2));
		unsigned const d = mixes || mask != 0xFFFF ? load(st, to) : 0;
		if (stale) {
			b->words = b->words << 16 | b->bus;
		}
		uint32_t const words = back ? b->words >> 16 | b->words << 16 : b->words;
		unsigned const source = words >> shift & 0xFFFF, pattern = word(r, (int) (smudge ? source & 15 : line) * 2);
		unsigned const s = (halftone & 2 ? source : 0xFFFF) & (halftone & 1 ? pattern : 0xFFFF);
		unsigned const v = (op & 1 ? s & d : 0) | (op & 2 ? s & ~d : 0) | (op & 4 ? ~s & d : 0) | (op & 8 ? ~s & ~d : 0);
		st->m.clock += 4;
		b->bus = (uint16_t) ((v & mask) | (d & ~mask));
		stDmaWrite(st, to, b->bus);
		to = moved(to, word(r, last ? TO_Y_STEP : TO_X_STEP));
		left = (left - 1) & 0xFFFF;
		if (last) {
			left = b->wide;
			b->within = 0;
			line = (line + (r[TO_Y_STEP] & 0x80 ? 15 : 1)) & 15;
			lines = (lines - 1) & 0xFFFF;
		}
	}
	setAddress(r, SOURCE, from), setAddress(r, TARGET, to);
	setWord(r, WIDTH, left), setWord(r, HEIGHT, lines);
	r[CONTROL] = (uint8_t) ((r[CONTROL] & (lines ? 0xE0 : 0xE0 & ~BUSY)) | line);
	b->at = hog ? st->m.clock : st->m.clock + 4 * TURN;
	if (!lines) {
		stBlitChanged(st);
	}
}
