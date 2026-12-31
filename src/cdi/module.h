/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CDI_MODULE_H
#define CDI_MODULE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// An OS-9 memory module's header (Microware's OS-9/68000 Technical Manual, "Memory modules"): every
// program, subroutine library and data module a disc holds begins with one.
enum { CDI_MODULE_SYNC = 0x4AFC };
enum { CDI_MODULE_PROGRAM = 1, CDI_MODULE_SUBROUTINE = 2, CDI_MODULE_DATA = 4, CDI_MODULE_TRAPLIB = 11 };

struct CdiModule {
	uint32_t size;
	char name[32];
	uint8_t type, language, attributes, revision;
	uint16_t edition, access;
	bool parityGood;        // the header's words XOR to FFFF
	// A program's:
	uint32_t exec;          // where it starts, from the module's start
	uint32_t exception;     // its own trap handler's entry, or 0
	uint32_t memory;        // its data area's size
	uint32_t stack;         // its stack's size
	uint32_t initData;      // the offset of its data area's initial values, or 0
	uint32_t initRefs;      // and of the list of pointers in them to adjust
};

// false when the bytes aren't a module's start (48 are needed, 72 for a program's fields).
bool cdiModuleHeader(const uint8_t* bytes, size_t size, struct CdiModule* module);

#endif
