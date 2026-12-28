/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQM68K_HARD_H
#define ARQM68K_HARD_H

// A computer's hard disk: its image, in blocks of 256 bytes, and what's been written since. The first so many blocks written are kept
// beside the image, so that a save state can hold them; any after those go into the copy of the image in memory, and no state has them.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { HARD_KEPT = 4096, HARD_BLOCK = 256 };
struct Hard {
	uint8_t* data;               // NULL: there's none
	uint8_t* over;               // a bit for each block written into it
	uint32_t blocks;
	uint32_t writes;             // how many there have been
	struct HardKept {
		uint64_t disk;           // which it is, for the states
		uint32_t count;
		uint32_t at[HARD_KEPT];
		uint8_t data[HARD_KEPT][HARD_BLOCK];
	} kept;
};

const uint8_t* hardBlock(const struct Hard* h, uint32_t block);
void hardStore(struct Hard* h, uint32_t block, const uint8_t* data);
// A state's part of it, which is the size of kept: whether it's this disk's, and takes it in
bool hardIts(const struct Hard* h, const uint8_t* state);
void hardLoad(struct Hard* h, const uint8_t* state);

#endif
