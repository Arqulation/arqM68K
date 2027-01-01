/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The X68000's picture: the CRTC (the beam, the scrolling and what it does to the memories by itself), the sprite controller and the
// video controller that puts them together. A line is drawn when its display begins, with the registers as they are then.
#include "x68k.h"

#include <pthread.h>
#include <string.h>

enum { PIN_SHOWN = 0x10, PIN_RASTER = 0x40, PIN_SYNC = 0x80 };
enum { RASTER_COPY = 8, FAST_CLEAR = 2 };

// --- The beam

static unsigned dotClocks(const struct X68State* m, uint64_t* hz) {
	bool const high = m->crtc[20] & 0x10, slow = m->keyControl & 2;
	unsigned const wide = m->crtc[20] & 3;
	*hz = high ? 69551990 : 38863630;
	return high ? (wide >= 2 ? 2 : wide ? (slow ? 4 : 3) : slow ? 8 : 6) : wide ? 4 : 8;
}

// So many characters of eight dots, in 65536ths of the processor's clocks
static uint64_t across(const struct X68* x, unsigned characters) {
	uint64_t hz;
	unsigned const by = dotClocks(&x->m, &hz);
	return characters * 8ull * by * ((uint64_t) x->hz << 16) / hz;
}

static bool lineShown(const struct X68State* m, unsigned line) { return line > m->crtc[6] && line <= m->crtc[7]; }

static bool doubled(const struct X68State* m) { return (m->crtc[20] & 0x1C) == 0x10; }
static bool interlaced(const struct X68State* m) { return (m->crtc[20] & 0x1C) == 0x04; }

static void rasterCopy(struct X68* x) {
	struct X68State* const m = &x->m;
	unsigned const from = (unsigned) (m->crtc[22] >> 8) * 256, to = (m->crtc[22] & 0xFFu) * 256;
	for (int plane = 0; plane < 4; plane++) {
		if (m->crtc[21] >> plane & 1) {
			memmove(&x->text[plane][to], &x->text[plane][from], 512);
		}
	}
}

// The clear goes with the beam: what's shown of each line, and all of a big screen's or a wide one's width
static void clearLine(struct X68* x, unsigned y) {
	struct X68State* const m = &x->m;
	uint16_t keep = 0;
	for (int n = 0; n < 4; n++) {
		keep |= m->crtc[21] >> n & 1 ? 0 : (uint16_t) (15 << (n * 4));
	}
	unsigned const row = (m->crtc[13] + y) & 511, first = m->crtc[12] & 511;
	unsigned const width = m->crtc[20] & 3 ? 512 : 256;
	for (unsigned i = 0; i < width; i++) {
		x->graphics[row << 9 | ((first + i) & 511)] &= keep;
	}
}

// --- Sprites and backgrounds: a line of color codes, 0 where there's nothing

// All that a line's dots are made of. Drawn at once it points into the machine; drawn by the second core, at its own copies.
struct Line {
	uint32_t* out;
	const uint32_t* colors;
	int width, from;             // the dots before that one stay as they are
	unsigned y;
	uint16_t crtc[24], video[3];
	bool spritesOn;
	const uint16_t* graphicPalette;
	const uint16_t* textPalette;
	const uint16_t* text[4];     // each plane's row
	const uint16_t* pages[4];    // each page's row; for one page of 1024 by 1024, the first is all of it
	uint8_t spriteRoom[X68_WIDTH + 32];
	uint16_t graphicPaletteCopy[256], textPaletteCopy[256], textCopy[4][64], pagesCopy[4][512];
};

// The lines of codes have room on both sides, so that what's half outside needs no care
enum { MARGIN = 16 };

// A tile's eight dots on a line, a byte each with the leftmost first (these machines are all little-endian)
static inline uint64_t dotsOf(const struct X68* x, unsigned tile, unsigned row, bool flipped) {
	const uint16_t* const p = &x->patterns[(tile * 16 + row * 2) & 16383];
	uint64_t v = (uint64_t) p[0] << 16 | p[1];
	v = (v | v << 16) & 0x0000FFFF0000FFFF;
	v = (v | v << 8) & 0x00FF00FF00FF00FF;
	v = (v | v << 4) & 0x0F0F0F0F0F0F0F0F;
	return flipped ? v : __builtin_bswap64(v);
}

// They go on the line where they aren't 0
static inline void putDots(uint8_t* to, uint64_t dots, unsigned color) {
	uint64_t was;
	uint64_t const mask = ((dots + 0x7F7F7F7F7F7F7F7F) >> 7 & 0x0101010101010101) * 255;
	memcpy(&was, to, 8);
	was = (was & ~mask) | ((dots | color * 0x0101010101010101) & mask);
	memcpy(to, &was, 8);
}

static void background(const struct X68* x, uint8_t* line, int width, int n, unsigned y) {
	const uint16_t* const r = x->m.background;
	bool const big = r[8] & 3;
	unsigned const area = r[4] >> (n * 3 + 1) & 1, mask = big ? 1023 : 511, shift = big ? 4 : 3;
	unsigned const py = (y + r[n * 2 + 1]) & mask, scroll = r[n * 2] & mask;
	const uint16_t* const map = x->patterns + 0x2000 + area * 0x1000 + (py >> shift << 6);
	unsigned const size = 1u << shift;
	for (int at = -(int) (scroll & (size - 1)); at < width; at += (int) size) {
		uint16_t const e = map[((unsigned) (at + (int) scroll) & mask) >> shift];
		unsigned const row = (e & 0x8000 ? ~py : py) & (size - 1), color = e >> 4 & 0xF0;
		for (unsigned i = 0; i < size; i += 8) {
			unsigned const column = e & 0x4000 ? size - 8 - i : i;
			unsigned const tile = big ? (e & 0xFFu) * 4 + (column >> 3) * 2 + (row >> 3) : e & 0xFFu;
			uint64_t const dots = dotsOf(x, tile, row & 7, e & 0x4000);
			if (dots && at + (int) i < width) {
				putDots(line + at + i, dots, color);
			}
		}
	}
}

struct Row { uint8_t count, list[32]; };

static void spritesOf(const struct X68* x, uint8_t* line, int width, unsigned level, const struct Row* row, unsigned y, int shift) {
	for (int i = row->count - 1; i >= 0; i--) {
		const uint16_t* const s = &x->m.sprite[row->list[i] * 4];
		if ((s[3] & 3) != level) {
			continue;
		}
		int const at = (int) (s[0] & 1023) - 16 + shift;
		unsigned down = (y + 16 - (s[1] & 1023)) & 1023;
		down = s[2] & 0x8000 ? 15 - down : down;
		unsigned const color = s[2] >> 4 & 0xF0, tile = (s[2] & 0xFFu) * 4;
		if (at <= -16 || at >= width) {
			continue;
		}
		bool const flipped = s[2] & 0x4000;
		putDots(line + at, dotsOf(x, tile + (flipped ? 2 : 0) + (down >> 3), down & 7, flipped), color);
		putDots(line + at + 8, dotsOf(x, tile + (flipped ? 0 : 2) + (down >> 3), down & 7, flipped), color);
	}
}

static bool spriteLine(const struct X68* x, uint8_t* line, int width, unsigned y) {
	const struct X68State* const m = &x->m;
	const uint16_t* const r = m->background;
	if (!(r[4] & 0x200) || (r[8] & 2)) {
		return false;
	}
	memset(line, 0, (size_t) width);
	// (Its own beam begins where its registers say; they match the CRTC's when all's well)
	int const right = ((int) (r[6] & 63) - (int) (m->crtc[2] & 255) - 4) * 8;
	struct Row row = { 0 };
	unsigned levels = 0;
	for (unsigned i = 0; i < 128 && row.count < 32; i++) {
		const uint16_t* const s = &m->sprite[i * 4];
		if (s[3] & 3 && ((y + 16 - (s[1] & 1023)) & 1023) < 16) {
			row.list[row.count++] = (uint8_t) i;
			levels |= 1u << (s[3] & 3);
		}
	}
	if (levels & 2) {
		spritesOf(x, line, width, 1, &row, y, right);
	}
	if (r[4] & 8 && !(r[8] & 3)) {
		background(x, line, width, 1, y);
	}
	if (levels & 4) {
		spritesOf(x, line, width, 2, &row, y, right);
	}
	if (r[4] & 1) {
		background(x, line, width, 0, y);
	}
	if (levels & 8) {
		spritesOf(x, line, width, 3, &row, y, right);
	}
	return true;
}

// --- Text

static uint64_t spread[256];     // a byte's bits, one to a byte: the leftmost dot's first
static void textLine(const struct Line* m, uint8_t* line, int width) {
	unsigned const scroll = m->crtc[10] & 1023;
	for (int at = -(int) (scroll & 7), n = (int) (scroll >> 3); at < width; at += 8, n++) {
		unsigned const word = n >> 1 & 63, by = n & 1 ? 0 : 8;
		uint64_t const dots = spread[m->text[0][word] >> by & 255] | spread[m->text[1][word] >> by & 255] << 1 | spread[m->text[2][word] >> by & 255] << 2 |
			spread[m->text[3][word] >> by & 255] << 3;
		memcpy(line + at, &dots, 8);
	}
}

// --- Graphics: up to four pages, each a line of codes, the front one first

struct Pages {
	int count;
	bool direct;                 // 65,536 colors: the codes are 16 bits
	uint16_t codes[4][X68_WIDTH];
	bool on[4];
};

// A page's four bits of each dot, where they belong in the code
static void gather(uint16_t* restrict out, const uint16_t* restrict from, int count, unsigned at, unsigned to, bool more) {
	uint16_t const keep = more ? 0xFFFF : 0;
	for (int i = 0; i < count; i++) {
		out[i] = (uint16_t) ((out[i] & keep) | ((from[i] >> at & 15) << to));
	}
}

static void pagesOf(const struct Line* m, struct Pages* p, int width) {
	unsigned const order = m->video[1] & 0xFF, shown = m->video[2];
	if (m->video[0] & 4) {
		// One of 1024 by 1024, its quarters the four pages
		p->count = 1;
		p->on[0] = shown & 0x10;
		unsigned const row = (m->crtc[13] + m->y) & 1023, first = m->crtc[12];
		for (int i = 0; p->on[0] && i < width; i++) {
			unsigned const column = (first + (unsigned) i) & 1023, quarter = (row >> 9) * 2 + (column >> 9);
			p->codes[0][i] = m->pages[0][column & 511] >> ((order >> (quarter * 2) & 3) * 4) & 15;
		}
		return;
	}
	unsigned const mode = m->video[0] & 3, each = mode == 0 ? 1 : mode == 1 ? 2 : 4;
	p->count = (int) (4 / each);
	p->direct = mode >= 2;
	for (int n = 0; n < p->count; n++) {
		p->on[n] = shown >> (n * (int) each) & 1;
		if (!p->on[n]) {
			continue;
		}
		uint16_t* const out = p->codes[n];
		bool plain = mode >= 2 && order == 0xE4;
		for (int i = 1; i < 4 && plain; i++) {
			plain = m->crtc[12 + i * 2] == m->crtc[12] && m->crtc[13 + i * 2] == m->crtc[13];
		}
		for (unsigned part = 0; part < (plain ? 1 : each); part++) {
			unsigned const page = order >> ((n * (int) each + (int) part) * 2) & 3;
			const uint16_t* const row = m->pages[page];
			unsigned column = m->crtc[12 + page * 2] & 511;
			for (int i = 0; i < width; column = 0) {
				int const run = width - i < 512 - (int) column ? width - i : 512 - (int) column;
				if (plain) {
					memcpy(out + i, row + column, (size_t) run * sizeof(uint16_t));
				} else {
					gather(out + i, row + column, run, page * 4, part * 4, part != 0);
				}
				i += run;
			}
		}
	}
}

static inline uint16_t mix(uint16_t a, uint16_t b) {
	return (uint16_t) ((((a & b) & 0xFFFE) + (((a ^ b) & 0xF7BC) >> 1)) & 0xFFFE) | (b & 1);
}

static inline uint16_t direct(const struct Line* m, unsigned code) {
	// Each half of the code picks a byte of the palette: the low halves have the even words, the high ones the odd
	uint16_t const low = m->graphicPalette[code & 0xFE], high = m->graphicPalette[(code >> 8 & 0xFE) | 1];
	return (uint16_t) ((code & 0x100 ? high & 0xFF : high >> 8) << 8 | (code & 1 ? low & 0xFF : low >> 8));
}

// A line without any of the ways to mix colors: each layer's colors, 0 where it's seen through, and then the front one of each dot
static void plainLine(const struct Line* m, uint32_t* restrict out, int width, const uint8_t* text, const uint8_t* sprites, const struct Pages* pages, const int* front, int fronts) {
	static uint16_t t[X68_WIDTH], s[X68_WIDTH], g[X68_WIDTH];
	unsigned const order = m->video[1], graphicAt = order >> 8 & 3, textAt = order >> 10 & 3, spriteAt = order >> 12 & 3;
	if (fronts) {
		memset(g, 0, (size_t) width * sizeof(g[0]));
	}
	for (int n = fronts - 1; n >= 0; n--) {
		const uint16_t* const codes = pages->codes[front[n]];
		if (pages->direct) {
			for (int i = 0; i < width; i++) {
				g[i] = codes[i] ? direct(m, codes[i]) : 0;
			}
		} else {
			for (int i = 0; i < width; i++) {
				uint16_t const color = codes[i] ? m->graphicPalette[codes[i]] : 0;
				g[i] = color ? color : g[i];
			}
		}
	}
	for (int i = 0; text && i < width; i++) {
		t[i] = text[i] ? m->textPalette[text[i]] : 0;
	}
	for (int i = 0; sprites && i < width; i++) {
		s[i] = sprites[i] ? m->textPalette[sprites[i]] : 0;
	}
	// (All ones or all zeros, for the compiler to do many dots at once)
	uint16_t const spriteFirst = spriteAt < textAt ? 0xFFFF : 0, overText = graphicAt <= textAt ? 0xFFFF : 0, overSprite = graphicAt < spriteAt ? 0xFFFF : 0, back = m->textPalette[0];
	static uint16_t shown[X68_WIDTH];
	if (text && sprites) {
		for (int i = 0; i < width; i++) {
			uint16_t const isSprite = (s[i] ? 0xFFFF : 0) & (spriteFirst | (t[i] ? 0 : 0xFFFF));
			uint16_t const over = (isSprite & overSprite) | ((uint16_t) ~isSprite & overText);
			uint16_t const front2 = (isSprite & s[i]) | ((uint16_t) ~isSprite & t[i]), graphic = fronts ? g[i] : 0;
			uint16_t const below = graphic ? graphic : back, first = front2 ? front2 : below;
			shown[i] = over && graphic ? graphic : first;
		}
	} else if (text || sprites) {
		const uint16_t* const layer = text ? t : s;
		uint16_t const over = text ? overText : overSprite;
		for (int i = 0; i < width; i++) {
			uint16_t const graphic = fronts ? g[i] : 0, below = graphic ? graphic : back, first = layer[i] ? layer[i] : below;
			shown[i] = over && graphic ? graphic : first;
		}
	} else if (fronts) {
		for (int i = 0; i < width; i++) {
			shown[i] = g[i] ? g[i] : back;
		}
	} else {
		for (int i = 0; i < width; i++) {
			shown[i] = back;
		}
	}
	for (int i = 0; i < width; i++) {
		out[i] = m->colors[shown[i]];
	}
}

static void drawDots(const struct Line* m, uint32_t* out) {
	static uint8_t textRoom[X68_WIDTH + 2 * MARGIN];
	uint8_t* const text = textRoom + MARGIN;
	const uint8_t* const sprites = m->spriteRoom + MARGIN;
	int const width = m->width;
	static struct Pages pages;
	uint16_t const order = m->video[1], how = m->video[2];
	bool const textOn = how & 0x20, spritesOn = m->spritesOn;
	if (textOn) {
		textLine(m, text, width);
	}
	pages.count = 0, pages.direct = false;
	pagesOf(m, &pages, width);
	int front[4], fronts = 0;
	for (int n = 0; n < pages.count; n++) {
		if (pages.on[n]) {
			front[fronts++] = n;
		}
	}
	unsigned const graphicAt = order >> 8 & 3, textAt = order >> 10 & 3, spriteAt = order >> 12 & 3;
	bool const area = how & 0x400, special = (how & 0x1800) == 0x1000 && area && !(how & 0x4000), half = ((how & 0x1800) == 0x1800 && area) || how & 0x4000;
	bool const halfPage = half && how & 0x200 && !(how & 0x4000), halfText = half && how & 0x100 && !(how & 0x4000);
	bool const spriteFirst = spriteAt < textAt;
	bool const graphicOverText = graphicAt <= textAt, graphicOverSprite = graphicAt < spriteAt;
	if (!special && !half) {
		plainLine(m, out, width, textOn ? text : NULL, spritesOn ? sprites : NULL, &pages, front, fronts);
		return;
	}
	for (int i = 0; i < width; i++) {
		// The front of the text and the sprites, and which of them it is
		// (What's seen through is code 0, and any whose color is 0: programs keep what they load in the text's fourth plane)
		unsigned const t = textOn && m->textPalette[text[i]] ? text[i] : 0, s = spritesOn && m->textPalette[sprites[i]] ? sprites[i] : 0;
		bool const isSprite = s && (spriteFirst || !t);
		unsigned const code = isSprite ? s : t;
		bool graphicOver = isSprite ? graphicOverSprite : graphicOverText;
		unsigned other = 0;                // (behind the graphics when the front one's before them)
		if (s && t && !graphicOver) {
			other = isSprite ? (graphicOverText ? t : 0) : graphicOverSprite ? s : 0;
		}
		uint16_t color = 0;
		bool have = false;
		if (fronts) {
			unsigned g = pages.codes[front[0]][i];
			bool const marked = (special || half) && front[0] == 0 && g & 1;
			if (marked) {
				g &= ~1u;
				color = pages.direct ? direct(m, g) : m->graphicPalette[g];
				have = true;
				if (special) {
					graphicOver = true;
				} else if (how & 0x4000) {
					color = mix(color, m->textPalette[0]);
				} else {
					if (halfPage && fronts > 1) {
						color = mix(color, m->graphicPalette[pages.codes[front[1]][i] | 1]);
					}
					if (halfText && (graphicOver || other)) {
						unsigned const behind = graphicOver ? code : other;
						color = behind ? mix(color, m->textPalette[behind]) : color;
					}
				}
			} else {
				for (int n = 0; n < fronts && !have; n++) {
					g = pages.codes[front[n]][i];
					color = !g ? 0 : pages.direct ? direct(m, g) : m->graphicPalette[g];
					have = color;
				}
			}
		}
		if (code && !(have && graphicOver)) {
			color = m->textPalette[code];
		} else if (!have) {
			color = m->textPalette[0];
		}
		out[i] = m->colors[color];
	}
}

static void drawLine(const struct Line* m) {
	static uint32_t rest[X68_WIDTH];
	if (!m->from) {
		drawDots(m, m->out);
		return;
	}
	drawDots(m, rest);
	memcpy(m->out + m->from, rest + m->from, (size_t) (m->width - m->from) * sizeof(uint32_t));
}

// --- The second core

enum { LINES = 32, GIVE = 8 };
static struct {
	pthread_t thread;
	pthread_mutex_t lock;
	pthread_cond_t work, back;
	unsigned given, done;        // under the lock
	unsigned put, free;          // the machine's own: how many it has filled, and how many it may
	bool started, failed, quit;
	struct Line lines[LINES];
} second = { .lock = PTHREAD_MUTEX_INITIALIZER, .work = PTHREAD_COND_INITIALIZER, .back = PTHREAD_COND_INITIALIZER };

static void* secondRun(void* unused) {
	(void) unused;
	pthread_mutex_lock(&second.lock);
	for (;;) {
		while (second.given == second.done && !second.quit) {
			pthread_cond_wait(&second.work, &second.lock);
		}
		if (second.quit) {
			break;
		}
		unsigned const from = second.done, to = second.given;
		pthread_mutex_unlock(&second.lock);
		for (unsigned n = from; n != to; n++) {
			drawLine(&second.lines[n % LINES]);
		}
		pthread_mutex_lock(&second.lock);
		second.done = to;
		pthread_cond_signal(&second.back);
	}
	pthread_mutex_unlock(&second.lock);
	return NULL;
}

// Hands over what's been put, and waits till no more than so many lines are left to draw
static void secondWait(unsigned most) {
	pthread_mutex_lock(&second.lock);
	if (second.given != second.put) {
		second.given = second.put;
		pthread_cond_signal(&second.work);
	}
	while (second.put - second.done > most) {
		pthread_cond_wait(&second.back, &second.lock);
	}
	second.free = second.done + LINES;
	pthread_mutex_unlock(&second.lock);
}

void x68VideoDrawn(void) {
	if (second.started && second.put != second.free - LINES) {
		secondWait(0);
	}
}

void x68VideoEnd(void) {
	if (second.started) {
		secondWait(0);
		pthread_mutex_lock(&second.lock);
		second.quit = true;
		pthread_cond_signal(&second.work);
		pthread_mutex_unlock(&second.lock);
		pthread_join(second.thread, NULL);
		second.started = false;
	}
}

static bool secondThere(const struct X68* x) {
	if (x->alone || second.failed) {
		return false;
	}
	if (!second.started) {
		second.given = second.done = second.put = 0;
		second.free = LINES;
		second.quit = false;
		second.failed = pthread_create(&second.thread, NULL, secondRun, NULL);
		second.started = !second.failed;
	}
	return second.started;
}

static const uint16_t* kept(uint16_t* copy, const uint16_t* from, size_t count, bool own) {
	if (!own) {
		return from;
	}
	memcpy(copy, from, count * sizeof(uint16_t));
	return copy;
}

// The line that's being shown: a color or a layer that changes under way does so from that dot on. The scrolls and the
// sprites stay as they were when it began.
static struct {
	bool on;
	uint64_t at;                 // when its first dot was
	const struct Line* line;     // as last drawn
	int changed;                 // where what's been written since counts from, or its width
} shown;

static void fill(const struct X68* x, struct Line* l, uint32_t* out, int width, unsigned y, int from, bool own) {
	const struct X68State* const m = &x->m;
	bool const sprites = from && shown.line->video[2] & 0x40;
	if (from && l != shown.line) {
		memcpy(l->crtc, shown.line->crtc, sizeof(l->crtc));
		if (sprites) {
			l->spritesOn = shown.line->spritesOn;
			memcpy(l->spriteRoom, shown.line->spriteRoom, sizeof(l->spriteRoom));
		}
	} else if (!from) {
		memcpy(l->crtc, m->crtc, sizeof(l->crtc));
	}
	l->out = out, l->colors = x->colors, l->width = width, l->y = y, l->from = from;
	memcpy(l->video, m->video, sizeof(l->video));
	if (!sprites) {
		l->spritesOn = m->video[2] & 0x40 && spriteLine(x, l->spriteRoom + MARGIN, width, y);
	}
	l->graphicPalette = kept(l->graphicPaletteCopy, m->graphicPalette, 256, own);
	l->textPalette = kept(l->textPaletteCopy, m->textPalette, 256, own);
	if (m->video[2] & 0x20) {
		unsigned const row = ((l->crtc[11] + y) & 1023) << 6;
		for (int n = 0; n < 4; n++) {
			l->text[n] = kept(l->textCopy[n], &x->text[n][row], 64, own);
		}
	}
	if (m->video[2] & 0x1F) {
		unsigned const pages = m->video[0] & 4 ? 1 : 4;
		for (unsigned n = 0; n < pages; n++) {
			unsigned const row = (l->crtc[13 + n * 2] + y) & 511;
			unsigned same = 0;
			while (same < n && ((l->crtc[13 + same * 2] + y) & 511) != row) {
				same++;
			}
			l->pages[n] = same < n ? l->pages[same] : kept(l->pagesCopy[n], &x->graphics[row << 9], 512, own);
		}
	}
}

static void draw(struct X68* x, uint32_t* out, int width, unsigned y, int from) {
	if (secondThere(x)) {
		if (second.put == second.free) {
			secondWait(LINES / 2);
		}
		struct Line* const line = &second.lines[second.put % LINES];
		fill(x, line, out, width, y, from, true);
		shown.line = line;
		if (++second.put - second.given >= GIVE) {
			secondWait(LINES);
		}
	} else {
		static struct Line line;
		fill(x, &line, out, width, y, from, false);
		shown.line = &line;
		drawLine(&line);
	}
}

static void drawRest(struct X68* x) {
	const struct Line* const l = shown.line;
	if (shown.on && shown.changed < l->width) {
		draw(x, l->out, l->width, l->y, shown.changed);
		shown.changed = shown.line->width;
	}
}

// Before a color or a layer changes
static void changes(struct X68* x) {
	if (!shown.on) {
		return;
	}
	uint64_t const now = x->m.clock << 16;
	int const dot = now > shown.at ? (int) ((now - shown.at) * 8 / across(x, 1)) : 0;
	if (dot != shown.changed) {
		drawRest(x);
		shown.changed = dot ? dot : 1;
	}
}

static void colorsNow(struct X68* x) {
	uint32_t level[64];
	for (unsigned i = 0; i < 64; i++) {
		level[i] = (i * 255 * x->m.contrast + 472) / (63 * 15);
	}
	for (unsigned c = 0; c < 65536; c++) {
		unsigned const bright = c & 1;
		x->colors[c] = level[(c >> 5 & 0x3E) | bright] << 16 | level[(c >> 10 & 0x3E) | bright] << 8 | level[(c & 0x3E) | bright];
	}
	x->colorsStale = false;
}

static void showLine(struct X68* x) {
	struct X68State* const m = &x->m;
	int width = ((int) (m->crtc[3] & 255) - (int) (m->crtc[2] & 255)) * 8;
	unsigned y = m->line - m->crtc[6] - 1u, row = y;
	if (doubled(m)) {
		if (y & 1 && !(m->clearing)) {
			return;    // (as the one before)
		}
		row = y >> 1;
	} else if (interlaced(m)) {
		row = y * 2 + m->field;
	}
	if (width <= 0 || row >= X68_HEIGHT) {
		return;
	}
	width = width < X68_WIDTH ? width : X68_WIDTH;
	if (x->colorsStale) {
		x68VideoDrawn();
		colorsNow(x);
	}
	x->nextWidth = width > x->nextWidth ? width : x->nextWidth;
	x->nextHeight = (int) row + 1 > x->nextHeight ? (int) row + 1 : x->nextHeight;
	uint32_t* const out = &x->picture[row * X68_WIDTH];
	draw(x, out, width, row, 0);
	if (m->clearing) {
		clearLine(x, row);
	} else {
		shown.on = true, shown.changed = width;
	}
}

static void lineBegins(struct X68* x) {
	struct X68State* const m = &x->m;
	if (++m->line > (m->crtc[4] & 1023)) {
		m->line = 0;
		m->field ^= 1;
	}
	bool const was = m->mfp.pins & PIN_SHOWN, now = lineShown(m, m->line);
	bool const raster = m->line == (m->crtc[9] & 1023);
	if (now && !was) {
		// A clear waits for the picture's top
		m->clearing = m->operation & FAST_CLEAR ? 1 : 0;
		x->nextWidth = x->nextHeight = 0;
	}
	if (!now && was) {
		if (m->clearing) {
			m->operation &= (uint8_t) ~FAST_CLEAR;
			m->clearing = 0;
		}
		x->width = x->nextWidth;
		x->height = x->nextHeight + (interlaced(m) && x->nextHeight & 1);
		x->frameDone = true;
	} else if (!m->line && (m->crtc[6] >= m->crtc[7] || m->crtc[6] >= m->crtc[4])) {
		x->frameDone = true;   // (nothing's shown at all)
	}
	x68Pins(x, (uint8_t) (PIN_SYNC | (now ? PIN_SHOWN : 0) | (raster ? 0 : PIN_RASTER)), (uint8_t) ((now ? 0 : PIN_SHOWN) | (raster ? PIN_RASTER : 0)));
}

void x68VideoRun(struct X68* x) {
	struct X68State* const m = &x->m;
	while (m->phaseAt >> 16 <= m->clock) {
		uint64_t const when = m->phaseAt;
		unsigned const total = (m->crtc[0] & 255) + 1u, sync = (m->crtc[1] & 255) + 1u, first = (m->crtc[2] & 255) + 5u, last = (m->crtc[3] & 255) + 5u;
		m->phase = (m->phase + 1) & 3;
		uint64_t to = 0;
		switch (m->phase) {
		case X68_SYNC:
			m->lineAt = when;
			lineBegins(x);
			to = m->lineAt + across(x, sync);
			break;
		case X68_BACK:
			x68Pins(x, 0, PIN_SYNC);
			to = m->lineAt + across(x, first);
			break;
		case X68_SHOWN:
			if (m->mfp.pins & PIN_SHOWN) {
				shown.at = when;
				showLine(x);
			}
			to = m->lineAt + across(x, last < total ? last : total - 1);
			break;
		default:
			drawRest(x);
			shown.on = false;
			if (m->operation & RASTER_COPY) {
				rasterCopy(x);
			}
			to = m->lineAt + across(x, total < 8 ? 8 : total);
			break;
		}
		m->phaseAt = to > when ? to : when + 65536;
	}
}

// --- What the processor sees

static uint16_t put16(uint16_t was, uint16_t v, bool upper, bool lower) {
	return (uint16_t) ((upper ? v & 0xFF00 : was & 0xFF00) | (lower ? v & 0xFF : was & 0xFF));
}

// A graphics address's word, and where in it its dot is
static uint16_t* dotAt(struct X68* x, uint32_t at, unsigned* shift, uint16_t* mask) {
	uint16_t const mode = x->m.crtc[20];
	uint32_t const n = at >> 1 & 0xFFFFF;
	*shift = 0;
	*mask = 0xFFFF;
	if (mode & 0x800) {
		return &x->graphics[n & 0x3FFFF];    // (as plain memory)
	}
	if (mode & 0x400) {
		*shift = ((n >> 19) * 2 + (n >> 9 & 1)) * 4;
		*mask = 15;
		return &x->graphics[(n >> 10 & 511) << 9 | (n & 511)];
	}
	unsigned const page = n >> 18;
	switch (mode >> 8 & 3) {
	case 0: *shift = page * 4, *mask = 15; break;
	case 1: *shift = (page & 1) * 8, *mask = page < 2 ? 0xFF : 0; break;
	default: *mask = page ? 0 : 0xFFFF; break;
	}
	return &x->graphics[n & 0x3FFFF];
}

static void textWrite(struct X68* x, uint32_t at, uint16_t v, bool upper, bool lower) {
	uint16_t const how = x->m.crtc[21];
	unsigned const word = at >> 1 & 0xFFFF;
	uint16_t change = (uint16_t) ((upper ? 0xFF00 : 0) | (lower ? 0xFF : 0));
	change &= how & 0x200 ? (uint16_t) ~x->m.crtc[23] : 0xFFFF;
	unsigned const planes = how & 0x100 ? how >> 4 & 15 : 1u << (at >> 17 & 3);
	for (int n = 0; n < 4; n++) {
		if (planes >> n & 1) {
			uint16_t* const p = &x->text[n][word];
			*p = (uint16_t) ((*p & ~change) | (v & change));
		}
	}
}

// How long the sprites' chip has the processor wait on average, by a real machine's copying: it's busiest when it's showing them.
// The DMA at a limited rate waits longer, by the same machine's
static unsigned spriteWait(const struct X68* x, bool write) {
	const struct X68State* const m = &x->m;
	return ((m->background[4] & 0x200 ? 6u : 4u) << !(m->crtc[20] & 0x10)) + (x->dmaLimited ? write ? 16 : 10 : 0);
}

uint16_t x68VideoRead(struct X68* x, uint32_t at) {
	const struct X68State* const m = &x->m;
	if (at < 0xE00000) {
		unsigned shift;
		uint16_t mask;
		const uint16_t* const p = dotAt(x, at, &shift, &mask);
		x->m.clock += 1;
		return *p >> shift & mask;
	}
	if (at < 0xE80000) {
		x->m.clock += 1;
		return x->text[at >> 17 & 3][at >> 1 & 0xFFFF];
	}
	if (at < 0xE82000) {
		unsigned const n = at >> 1 & 0x1F;
		return (at & 0x7FF) >= 0x480 ? (at & 0x7FE) == 0x480 ? m->operation : 0 : n < 24 ? m->crtc[n] : 0;
	}
	if (at < 0xE84000) {
		unsigned const n = at & 0xFFF;
		return n < 0x200 ? m->graphicPalette[n >> 1] : n < 0x400 ? m->textPalette[(n - 0x200) >> 1] : n < 0x700 ? m->video[(n >> 8) - 4] : 0;
	}
	if (at < 0xEB8000) {
		unsigned const n = at & 0x7FFF;
		x->m.clock += spriteWait(x, false);
		return n < 0x400 ? m->sprite[n >> 1] : n >= 0x800 && n < 0x812 ? m->background[(n - 0x800) >> 1] : 0xFFFF;
	}
	x->m.clock += spriteWait(x, false);
	return x->patterns[(at - 0xEB8000) >> 1];
}

void x68VideoWrite(struct X68* x, uint32_t at, uint16_t v, bool upper, bool lower) {
	struct X68State* const m = &x->m;
	if (at < 0xE00000) {
		unsigned shift;
		uint16_t mask;
		uint16_t* const p = dotAt(x, at, &shift, &mask);
		mask &= (uint16_t) ((upper ? 0xFF00 : 0) | (lower ? 0xFF : 0));
		*p = (uint16_t) ((*p & ~(mask << shift)) | (v & mask) << shift);
		m->clock += 1;
		return;
	}
	if (at < 0xE80000) {
		textWrite(x, at, v, upper, lower);
		m->clock += 1;
		return;
	}
	if (at >= 0xEB8000) {
		uint16_t* const p = &x->patterns[(at - 0xEB8000) >> 1];
		*p = put16(*p, v, upper, lower);
		m->clock += spriteWait(x, true);
		return;
	}
	x68VideoRun(x);
	if (at < 0xE82000) {
		unsigned const n = at >> 1 & 0x1F;
		if ((at & 0x7FF) >= 0x480) {
			if ((at & 0x7FE) == 0x480 && lower) {
				m->operation = v & 15;
			}
		} else if (n < 24) {
			static uint16_t const bits[24] = { 0xFF, 0xFF, 0xFF, 0xFF, 0x3FF, 0x3FF, 0x3FF, 0x3FF, 0xFF, 0x3FF, 0x3FF, 0x3FF, 0x3FF, 0x3FF, 0x1FF, 0x1FF,
				0x1FF, 0x1FF, 0x1FF, 0x1FF, 0xF1F, 0x3FF, 0xFFFF, 0xFFFF };
			m->crtc[n] = put16(m->crtc[n], v, upper, lower) & bits[n];
			if (n == 9) {
				bool const raster = m->line == m->crtc[9];
				x68Pins(x, raster ? 0 : PIN_RASTER, raster ? PIN_RASTER : 0);
			}
			m->next = m->clock;
		}
		return;
	}
	if (at < 0xE84000) {
		unsigned const n = at & 0xFFF;
		uint16_t* const p = n < 0x200 ? &m->graphicPalette[n >> 1] : n < 0x400 ? &m->textPalette[(n - 0x200) >> 1] : n < 0x700 ? &m->video[(n >> 8) - 4] : NULL;
		if (p) {
			uint16_t const now = put16(*p, v, upper, lower);
			if (now != *p) {
				changes(x);
				*p = now;
			}
		}
		return;
	}
	unsigned const n = at & 0x7FFF;
	uint16_t* const p = n < 0x400 ? &m->sprite[n >> 1] : n >= 0x800 && n < 0x812 ? &m->background[(n - 0x800) >> 1] : NULL;
	if (p) {
		*p = put16(*p, v, upper, lower);
	}
	m->clock += spriteWait(x, true);
}

void x68VideoPower(struct X68* x) {
	static uint16_t const start[24] = { 0x5B, 0x09, 0x11, 0x51, 0x237, 0x05, 0x28, 0x228, 0x1B };
	struct X68State* const m = &x->m;
	shown.on = false;
	memcpy(m->crtc, start, sizeof(start));
	m->crtc[20] = 0x15;
	m->phase = X68_FRONT;
	m->phaseAt = m->lineAt = m->clock << 16;
	x->colorsStale = true;
	for (unsigned i = 0; i < 256; i++) {
		spread[i] = 0;
		for (int b = 0; b < 8; b++) {
			spread[i] |= (uint64_t) (i >> b & 1) << ((7 - b) * 8);
		}
	}
}
