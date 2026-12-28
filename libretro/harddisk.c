/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A computer's hard disk from its image, and what's written on it, which is kept in the save folder: the disk's mark, how many blocks,
// and each one's number and what it holds
#include "harddisk.h"
#include "computer.h"
#include "files.h"

#include <stdlib.h>
#include <string.h>

enum { HARD_HEAD = 16 };
static uint8_t hardMark[8];
static char hardPath[4096];
static uint32_t hardSeen, hardSaved;
static int hardQuiet;
static retro_log_printf_t hardLog;

static uint32_t get32(const uint8_t* p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }
static void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t) (v >> 24), p[1] = (uint8_t) (v >> 16), p[2] = (uint8_t) (v >> 8), p[3] = (uint8_t) v; }

static bool past(const struct Hard* h, uint32_t n) { return h->over[n >> 3] >> (n & 7) & 1; }

static void keep(const struct Hard* h) {
	hardSaved = h->writes;
	size_t count = h->kept.count;
	for (uint32_t n = 0; n < h->blocks; n++) {
		count += past(h, n);
	}
	size_t const size = HARD_HEAD + count * (4 + HARD_BLOCK);
	uint8_t* const out = hardPath[0] ? malloc(size) : NULL;
	if (!out) {
		return;
	}
	memcpy(out, hardMark, 8);
	put32(out + 8, (uint32_t) h->kept.disk);
	put32(out + 12, (uint32_t) count);
	uint8_t* p = out + HARD_HEAD;
	for (uint32_t i = 0; i < h->kept.count + h->blocks; i++) {
		uint32_t const n = i < h->kept.count ? h->kept.at[i] : i - h->kept.count;
		if (i < h->kept.count || past(h, n)) {
			put32(p, n);
			memcpy(p + 4, i < h->kept.count ? h->kept.data[i] : h->data + (size_t) n * HARD_BLOCK, HARD_BLOCK);
			p += 4 + HARD_BLOCK;
		}
	}
	keptWrite(hardLog, hardPath, out, size);
	free(out);
}

// Once a second has gone by without a write
void hardFrame(const struct Hard* h) {
	if (h->writes != hardSeen) {
		hardSeen = h->writes;
		hardQuiet = 0;
	} else if (h->writes != hardSaved && ++hardQuiet == 55) {
		keep(h);
	}
}

void hardClose(struct Hard* h) {
	if (h->data && h->writes != hardSaved) {
		keep(h);
	}
	free(h->data);
	free(h->over);
	memset(h, 0, sizeof(*h));
}

bool hardOpen(retro_environment_t environ, retro_log_printf_t log, const struct retro_game_info* game, struct Hard* h, const uint8_t mark[8],
	bool (*its)(const uint8_t* data, size_t size), const char* isnt) {
	size_t size = game->size;
	hardLog = log;
	hardPath[0] = 0;
	memcpy(hardMark, mark, sizeof(hardMark));
	if (game->data) {
		h->data = malloc(size ? size : 1);
		if (h->data) {
			memcpy(h->data, game->data, size);
		}
	} else {
		h->data = arqReadFile(game->path, &size);
	}
	h->blocks = h->data ? (uint32_t) (size / HARD_BLOCK) : 0;
	h->over = calloc(1, h->blocks / 8 + 1);
	if (!h->over || !h->data || !its(h->data, size)) {
		hardClose(h);
		arqLoadError(environ, log, "arqM68K", "%s", isnt);
		return false;
	}
	uint32_t sum = 0x811C9DC5;
	for (size_t i = 0; i < size; i++) {
		sum = (sum ^ h->data[i]) * 0x01000193;
	}
	h->kept.disk = sum;
	size_t had = 0;
	uint8_t* const old = keptPath(environ, game->path, "hdsaves", hardPath, sizeof(hardPath)) ? arqReadFile(hardPath, &had) : NULL;
	if (old && (had < HARD_HEAD || memcmp(old, hardMark, 8) || get32(old + 8) != sum)) {
		// (Another disk's, of the same name: it stays as it is)
		if (log) {
			log(RETRO_LOG_ERROR, "arqM68K: %s is another disk's, so nothing's kept of this one\n", hardPath);
		}
		hardPath[0] = 0;
	} else if (old) {
		uint32_t const count = get32(old + 12);
		const uint8_t* p = old + HARD_HEAD;
		for (uint32_t i = 0; i < count && (size_t) (old + had - p) >= 4 + HARD_BLOCK; i++, p += 4 + HARD_BLOCK) {
			if (get32(p) < h->blocks) {
				hardStore(h, get32(p), p + 4);
			}
		}
	}
	free(old);
	hardSeen = hardSaved = h->writes;
	hardQuiet = 0;
	return true;
}
