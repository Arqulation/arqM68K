/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Amiga a game needs, for floppy games that a PAL 500 with the memory expansion isn't right for, and hard-disk games
// that the 1200 isn't
#ifndef ARQM68K_MACHINES_H
#define ARQM68K_MACHINES_H

#include "ami/ami.h"

struct ArqDisk;

struct Machine {
	uint32_t crc;      // the CRC-32 of the image of one of its disks, or of its .lha archive
	uint8_t model;     // an enum AmiModel
	bool unexpanded;   // it only runs without the 500's memory expansion, or a hard-disk game without the board of fast memory
	bool ntsc;         // it only starts on a 60 Hz one
};

// Zeros (the PAL 500, expanded) for one that isn't known
struct Machine machineFor(uint32_t crc);

// How likely a disk is the one an Amiga game starts from: 0 for one Kickstart wouldn't start, and more for one whose name
// doesn't say it holds something else
unsigned diskStarts(struct ArqDisk* disk, const char* name);

#endif
