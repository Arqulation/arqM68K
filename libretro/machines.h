/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Amiga a floppy game needs, for those that the 500 isn't right for
#ifndef ARQM68K_MACHINES_H
#define ARQM68K_MACHINES_H

#include "ami.h"

// By the CRC-32 of its first disk's image: AMI_A500 for one that isn't known
enum AmiModel machineFor(uint32_t crc);

#endif
