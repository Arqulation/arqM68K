/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Amiga a floppy game needs, for those that a PAL 500 with the memory expansion isn't right for
#ifndef ARQM68K_MACHINES_H
#define ARQM68K_MACHINES_H

#include "ami/ami.h"

struct Machine {
	uint32_t crc;      // the CRC-32 of its first disk's image
	uint8_t model;     // an enum AmiModel
	bool unexpanded;   // it only starts without the 500's memory expansion
	bool ntsc;         // it only starts on a 60 Hz one
};

// Zeros (the PAL 500, expanded) for one that isn't known
struct Machine machineFor(uint32_t crc);

#endif
