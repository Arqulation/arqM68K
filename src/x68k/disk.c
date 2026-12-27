/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The X68000's disk images: a .dim (a header of 256 bytes that begins with the disk's kind, then its sectors) and an .xdf or .hdm (the
// sectors alone of the usual 77 cylinders of 8 sectors of 1 KB a side), put as a .d88 for Arqulators to open
#include "disk.h"
#include "x68k.h"

#include <stdlib.h>
#include <string.h>

enum { HEADER = 256, D88_HEADER = 0x2B0, D88_TRACKS = 164, SECTOR_HEADER = 16 };

static const struct Kind { uint8_t kind, sectors, code; } kinds[] = { { 0, 8, 3 }, { 1, 9, 3 }, { 2, 15, 2 }, { 3, 9, 3 }, { 9, 18, 2 }, { 17, 26, 1 } };

static void put32(uint8_t* p, uint32_t v) {
	for (int i = 0; i < 4; i++) {
		p[i] = (uint8_t) (v >> (i * 8));
	}
}

static struct ArqDisk* fromSectors(const uint8_t* data, size_t size, const struct Kind* k) {
	size_t const sector = 128u << k->code, track = sector * k->sectors;
	size_t tracks = size / track;
	tracks = tracks < D88_TRACKS ? tracks : D88_TRACKS;
	size_t const whole = D88_HEADER + tracks * k->sectors * (SECTOR_HEADER + sector);
	uint8_t* const out = tracks ? calloc(1, whole) : NULL;
	if (!out) {
		return NULL;
	}
	out[0x1B] = 0x20;   // high density
	put32(out + 0x1C, (uint32_t) whole);
	uint8_t* p = out + D88_HEADER;
	for (size_t t = 0; t < tracks; t++) {
		put32(out + 0x20 + t * 4, (uint32_t) (p - out));
		for (unsigned s = 0; s < k->sectors; s++) {
			p[0] = (uint8_t) (t >> 1);
			p[1] = t & 1;
			// (The nine-sector disks' are numbered from 10, but for the one the machine starts from)
			p[2] = (uint8_t) (k->kind == 1 && (t > 1 || s) ? s + 10 : s + 1);
			p[3] = k->code;
			p[4] = k->sectors;
			p[14] = (uint8_t) sector;
			p[15] = (uint8_t) (sector >> 8);
			memcpy(p + SECTOR_HEADER, data, sector);
			data += sector;
			p += SECTOR_HEADER + sector;
		}
	}
	struct ArqDisk* const disk = arqDiskOpenHigh(out, whole);
	free(out);
	return disk;
}

struct ArqDisk* x68DiskOpen(const uint8_t* data, size_t size) {
	if (size > HEADER && !memcmp(data + 0xAB, "DIFC HEADER", 11)) {
		for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
			if (kinds[i].kind == data[0]) {
				return fromSectors(data + HEADER, size - HEADER, &kinds[i]);
			}
		}
		return NULL;
	}
	if (size == 77 * 2 * 8 * 1024) {
		return fromSectors(data, size, &kinds[0]);
	}
	return arqDiskOpenHigh(data, size);
}
