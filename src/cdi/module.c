/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cdi/module.h"

#include <string.h>

static uint32_t be16(const uint8_t* p) {
	return (uint32_t) p[0] << 8 | p[1];
}

static uint32_t be32(const uint8_t* p) {
	return (uint32_t) p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

// The header: the sync word at 0, the size at 4, the name's offset at 12, the access word at 16, the type
// and language at 18, the attributes and revision at 20, the edition at 22, and the parity of all that at
// 46. A program's goes on: where it starts at 48, its trap entry at 52, its data's size at 56, its
// stack's at 60, and its initial data and their pointers at 64 and 68.
bool cdiModuleHeader(const uint8_t* bytes, size_t size, struct CdiModule* module) {
	if (size < 48 || be16(bytes) != CDI_MODULE_SYNC) return false;
	memset(module, 0, sizeof(*module));
	module->size = be32(bytes + 4);
	uint32_t name = be32(bytes + 12);
	for (size_t i = 0; i + 1 < sizeof(module->name) && name + i < size && bytes[name + i]; i++) {
		module->name[i] = (char) bytes[name + i];
	}
	module->access = (uint16_t) be16(bytes + 16);
	module->type = bytes[18];
	module->language = bytes[19];
	module->attributes = bytes[20];
	module->revision = bytes[21];
	module->edition = (uint16_t) be16(bytes + 22);
	uint32_t parity = 0;
	for (int i = 0; i < 48; i += 2) parity ^= be16(bytes + i);
	module->parityGood = parity == 0xFFFF;
	if (size >= 72 && (module->type == CDI_MODULE_PROGRAM || module->type == CDI_MODULE_TRAPLIB)) {
		module->exec = be32(bytes + 48);
		module->exception = be32(bytes + 52);
		module->memory = be32(bytes + 56);
		module->stack = be32(bytes + 60);
		module->initData = be32(bytes + 64);
		module->initRefs = be32(bytes + 68);
	}
	return true;
}
