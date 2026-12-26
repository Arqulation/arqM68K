/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// An .msa image, the sectors of an ST's disk packed a track at a time: five big-endian words ($0E0F, a track's sectors, the sides
// less one, the first and last tracks), then each track's length and its bytes, where $E5 begins a run: the byte, and how many
#include "st.h"

#include <stdlib.h>
#include <string.h>

uint8_t* stMsaUnpack(const uint8_t* data, size_t size, size_t* outSize) {
	enum { MARK = 0x0E0F, RUN = 0xE5, HEADER = 10, TRACKS_MOST = 86, SECTORS_MOST = 21 };
	unsigned head[5];
	for (int i = 0; i < 5 && size >= HEADER; i++) {
		head[i] = (unsigned) data[i * 2] << 8 | data[i * 2 + 1];
	}
	if (size < HEADER || head[0] != MARK || !head[1] || head[1] > SECTORS_MOST || head[2] > 1 || head[3] > head[4] || head[4] >= TRACKS_MOST) {
		return NULL;
	}
	size_t const track = head[1] * 512u, whole = track * (head[2] + 1) * (head[4] + 1);
	uint8_t* const out = calloc(1, whole);
	size_t in = HEADER;
	for (size_t at = track * (head[2] + 1) * head[3]; out && at < whole; at += track) {
		size_t const length = in + 2 <= size ? (size_t) data[in] << 8 | data[in + 1] : size;
		in += 2;
		size_t const end = in + length;
		if (length > track || end > size) {
			free(out);
			return NULL;
		}
		size_t n = 0;
		if (length == track) {
			memcpy(out + at, data + in, track);
			n = track;
		}
		for (size_t i = in; length != track && i < end && n < track;) {
			if (data[i] == RUN && i + 4 <= end) {
				size_t const asks = (size_t) data[i + 2] << 8 | data[i + 3], times = asks > track - n ? track - n : asks;
				memset(out + at + n, data[i + 1], times);
				n += times, i += 4;
			} else {
				out[at + n++] = data[i++];
			}
		}
		if (n != track) {
			free(out);
			return NULL;
		}
		in = end;
	}
	*outSize = whole;
	return out;
}
