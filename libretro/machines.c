/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "machines.h"

#include <stddef.h>

// In order, each found by running the game on the 500 and on the others
static const struct { uint32_t crc; uint8_t model; } known[] = {
	{ 0, AMI_A500 },
};

enum AmiModel machineFor(uint32_t crc) {
	size_t from = 0, to = sizeof(known) / sizeof(*known);
	while (from < to) {
		size_t const at = (from + to) / 2;
		if (known[at].crc == crc) {
			return (enum AmiModel) known[at].model;
		}
		if (known[at].crc < crc) {
			from = at + 1;
		} else {
			to = at;
		}
	}
	return AMI_A500;
}
