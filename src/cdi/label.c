/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cdi/label.h"

#include "disc.h"

#include <string.h>

// Where a Mode 2 sector's data starts: after 12 bytes of sync, 4 of header and 8 of subheader.
enum { SECTOR_DATA = 24, LABEL_SECTOR = 16 };

static void text(char* to, const uint8_t* from, int length) {
	while (length && (from[length - 1] == ' ' || !from[length - 1])) length--;
	for (int i = 0; i < length; i++) to[i] = from[i] >= 0x20 && from[i] < 0x7F ? (char) from[i] : '?';
	to[length] = 0;
}

static uint32_t be32(const uint8_t* p) {
	return (uint32_t) p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

bool cdiReadLabel(struct Disc* d, struct CdiLabel* label) {
	struct Toc toc;
	discToc(d, &toc);
	if (!(toc.tracks[toc.first_track].control & SUBQ_CTRLF_DATA)) return false;
	uint8_t raw[2352 + 96];
	discReadRaw(d, LABEL_SECTOR, raw);
	// Mode 2, and a record of type 1 (the disc label's first) that says "CD-I "
	if (raw[15] != 2) return false;
	const uint8_t* r = raw + SECTOR_DATA;
	if (r[0] != 1 || memcmp(r + 1, "CD-I ", 5)) return false;
	memset(label, 0, sizeof(*label));
	text(label->system, r + 8, 32);
	text(label->volume, r + 40, 32);
	label->sectors = be32(r + 84);
	label->pathTableSize = be32(r + 136);
	label->pathTable = be32(r + 148);
	text(label->album, r + 190, 128);
	text(label->publisher, r + 318, 128);
	text(label->preparer, r + 446, 128);
	text(label->application, r + 574, 128);
	return true;
}
