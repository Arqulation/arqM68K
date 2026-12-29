/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "machines.h"

#include <stddef.h>

// In order, each found by running the game on the 500 and on the others
static const struct Machine known[] = {
	{ 0, AMI_A500, 0, 0 },
};

struct Machine machineFor(uint32_t crc) {
	size_t from = 0, to = sizeof(known) / sizeof(*known);
	while (from < to) {
		size_t const at = (from + to) / 2;
		if (known[at].crc == crc) {
			return known[at];
		}
		if (known[at].crc < crc) {
			from = at + 1;
		} else {
			to = at;
		}
	}
	return (struct Machine) { .model = AMI_A500 };
}
