/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "hard.h"

#include <string.h>

static uint32_t keptAt(const struct HardKept* k, uint32_t block) {
	uint32_t n = 0;
	while (n < k->count && k->at[n] != block) {
		n++;
	}
	return n;
}

const uint8_t* hardBlock(const struct Hard* h, uint32_t block) {
	uint32_t const n = keptAt(&h->kept, block);
	return n < h->kept.count ? h->kept.data[n] : h->data + (size_t) block * HARD_BLOCK;
}

void hardStore(struct Hard* h, uint32_t block, const uint8_t* data) {
	uint32_t const n = keptAt(&h->kept, block);
	if (n < HARD_KEPT) {
		h->kept.count += n == h->kept.count;
		h->kept.at[n] = block;
		memcpy(h->kept.data[n], data, HARD_BLOCK);
	} else {
		memcpy(h->data + (size_t) block * HARD_BLOCK, data, HARD_BLOCK);
		h->over[block >> 3] |= (uint8_t) (1 << (block & 7));
	}
	h->writes++;
}

bool hardIts(const struct Hard* h, const uint8_t* state) { return !memcmp(state, &h->kept.disk, sizeof(h->kept.disk)); }

void hardLoad(struct Hard* h, const uint8_t* state) {
	// (Run-ahead loads one every frame, with nothing written in between)
	struct HardKept* const k = &h->kept;
	size_t const head = offsetof(struct HardKept, data);
	if (memcmp(k, state, head) || memcmp(k->data, state + head, k->count * sizeof(*k->data))) {
		memcpy(k, state, sizeof(*k));
		k->count = k->count <= HARD_KEPT ? k->count : 0;
		for (uint32_t i = 0; i < k->count; i++) {
			k->at[i] = k->at[i] < h->blocks ? k->at[i] : 0;
		}
		h->writes++;
	}
}
