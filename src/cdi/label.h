/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CDI_LABEL_H
#define CDI_LABEL_H

#include <stdbool.h>
#include <stdint.h>

struct Disc;

// A CD-i disc's label: the first record of its disc label, in sector 16 of the first track (the Green
// Book's chapter on the disc label). Text fields are as on the disc with the padding spaces taken off.
struct CdiLabel {
	char system[33];       // the system the disc is for ("CD-RTOS")
	char volume[33];       // the disc's name
	char album[129];
	char publisher[129];
	char preparer[129];
	char application[129]; // the path of the program the player starts
	uint32_t sectors;      // the volume's size
	uint32_t pathTable;    // the path table's sector, and its size in bytes
	uint32_t pathTableSize;
};

// false when the disc isn't a CD-i disc: its first track isn't data, or sector 16 has no CD-i label.
bool cdiReadLabel(struct Disc* d, struct CdiLabel* label);

#endif
