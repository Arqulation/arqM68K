/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The picture: the GLUE says when the display is enabled, the MMU fetches a word every four clocks of it, and the Shifter puts
// out sixteen clocks of them at a time. The GLUE compares its counters with the few places below and no others, so a program that
// changes the frequency or the mode as one of them passes opens the borders, here as there.
#include "st.h"

#include <string.h>

enum { LEFT = 24, MONO_LEFT = 20 };   // the clock of a line that's the picture's first
enum { MONO = 2 };

static bool sixty(const struct St* st) { return !(st->m.sync & 2); }

void stVideoColor(struct St* st, int n) {
	uint16_t const c = st->m.palette[n];
	uint32_t const r = c >> 8 & 7, g = c >> 4 & 7, b = c & 7;
	st->colors[n] = (r * 255 / 7) << 16 | (g * 255 / 7) << 8 | b * 255 / 7;
}

// Four clocks' dots
static inline void draw(struct St* st) {
	struct StState* const m = &st->m;
	int const row = m->line - m->top;
	unsigned const drawn = m->drawn, mode = m->shift & 3;
	m->drawn = drawn < 16 ? (uint8_t) (drawn + 4) : 16;
	if (row < 0 || row >= st->height) {
		return;
	}
	if (st->mono) {
		int const x = ((int) m->at - MONO_LEFT) * 4;
		if (x < 0 || x >= st->width) {
			return;
		}
		uint32_t* const out = st->picture + row * ST_WIDTH + x;
		uint32_t const invert = m->palette[0] & 1 ? 0 : 0xFFFFFF;
		uint32_t const bits = drawn < 16 ? m->drawing[drawn >> 2] : 0;
		for (int i = 0; i < 16; i++) {
			out[i] = drawn >= 16 ? 0 : (bits >> (15 - i) & 1 ? 0xFFFFFF : 0) ^ invert ^ 0xFFFFFF;
		}
		return;
	}
	int const x = ((int) m->at - LEFT) * 2;
	if (x < 0 || x >= st->width) {
		return;
	}
	uint32_t* const out = st->picture + row * ST_WIDTH + x;
	if (drawn >= 16 || mode >= MONO) {
		for (int i = 0; i < 8; i++) {
			out[i] = st->colors[0];
		}
	} else if (mode == 0) {
		for (int i = 0; i < 4; i++) {
			unsigned const bit = 15 - drawn - (unsigned) i;
			unsigned const n = (m->drawing[0] >> bit & 1) | (m->drawing[1] >> bit & 1) << 1 | (m->drawing[2] >> bit & 1) << 2 | (m->drawing[3] >> bit & 1) << 3;
			out[i * 2] = out[i * 2 + 1] = st->colors[n];
		}
	} else {
		const uint16_t* const w = m->drawing + (drawn >= 8 ? 2 : 0);
		for (int i = 0; i < 8; i++) {
			unsigned const bit = 15 - (drawn & 7) * 2 - (unsigned) i;
			out[i] = st->colors[(w[0] >> bit & 1) | (w[1] >> bit & 1) << 1];
		}
	}
}

static void lineEnds(struct St* st) {
	struct StState* const m = &st->m;
	bool const mono = m->shift & MONO;
	m->lineAt += m->lineClocks;
	m->at = 0;
	m->line++;
	m->across = 0;
	m->lineClocks = mono ? 224 : 512;
	m->hbl = 1;
	if (m->line >= (mono ? 501 : sixty(st) ? 263 : 313)) {
		m->line = 0;
		m->down = 0;
		m->vbl = 1;
		m->counter = (uint32_t) (m->baseHigh << 16 | m->baseMid << 8) & 0x3FFFFF;
		m->sixty = sixty(st);
		st->frameDone = true;
	}
	if (m->line == (mono || sixty(st) ? 34 : 63)) {
		m->down = 1;
	} else if (m->line == (mono ? 434 : sixty(st) ? 234 : 263)) {
		m->down = 0;
	}
}

static void enable(struct St* st, bool on) {
	struct StState* const m = &st->m;
	if (m->across != on && m->down) {
		m->enableAt[on] = m->lineAt + m->at + 28;
	}
	m->across = on && m->down;
	m->fetched = on ? 0 : m->fetched;
}

void stVideoRun(struct St* st) {
	struct StState* const m = &st->m;
	while (m->lineAt + m->at + 4 <= m->clock) {
		bool const mono = m->shift & MONO;
		switch (m->at) {
		case 4: if (mono) { enable(st, true); } break;
		case 52:
			if (!mono && sixty(st)) {
				m->lineClocks = 508;
				if (!m->across) {
					enable(st, true);
				}
			}
			break;
		case 56: if (!mono && !sixty(st) && !m->across) { enable(st, true); } break;
		case 164: if (mono) { enable(st, false); } break;
		case 372: if (!mono && sixty(st)) { enable(st, false); } break;
		case 376: if (!mono && !sixty(st)) { enable(st, false); } break;
		case 464: enable(st, false); break;
		default: break;
		}
		draw(st);
		if (m->across) {
			uint32_t const at = stRamAt(st, m->counter);
			m->words[m->fetched++] = at == UINT32_MAX ? 0xFFFF : (uint16_t) (st->ram[at] << 8 | st->ram[at + 1]);
			m->counter = (m->counter + 2) & 0x3FFFFE;
			if (m->fetched == 4) {
				memcpy(m->drawing, m->words, sizeof(m->words));
				m->fetched = m->drawn = 0;
			}
		}
		m->at = (uint16_t) (m->at + 4);
		if (m->at >= m->lineClocks) {
			lineEnds(st);
		}
	}
}

// The end of the line, and before it where the display's enable is known to have changed
uint64_t stVideoNext(const struct St* st) {
	const struct StState* const m = &st->m;
	uint16_t const stops[] = { 60, 168, 380, 468 };
	uint64_t next = m->lineAt + m->lineClocks;
	for (int i = 0; i < 4; i++) {
		if (m->at < stops[i] && m->lineAt + stops[i] < next) {
			next = m->lineAt + stops[i];
		}
	}
	for (int i = 0; i < 2; i++) {
		next = m->enableAt[i] && m->enableAt[i] < next ? m->enableAt[i] : next;
	}
	return next;
}
