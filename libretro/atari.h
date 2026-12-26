/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQM68K_ATARI_H
#define ARQM68K_ATARI_H

// The Atari ST's side of the libretro core: its ROM, its disks and its keys. libretro.c asks here once atariOn() is true.

#include "libretro.h"
#include "disk.h"
#include "disks.h"
#include "osk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct AtariHeld {
	uint8_t keys[16];            // by the Amiga's raw codes, which the options and the keyboards have
	int mouseX, mouseY;
	bool left, right;
	bool pads[2][16];
	bool mouse, joystick;        // what port 0 is told to have; neither: whichever's used
};

bool atariOn(void);
// The game's first disk, before atariStart: whether its program needs starting for it, by the file's name.
void atariLook(retro_environment_t environ, struct ArqDisk* disk, const char* path);
// Starts it, with the player's date and time in seconds since 2000 began: false, with the frontend told why, when it can't.
// (Its disks go in after.)
bool atariStart(retro_environment_t environ, retro_log_printf_t log, int64_t time);
void atariStop(void);
void atariReset(void);
void atariInsert(unsigned drive, struct ArqDisk* disk);
extern const struct DisksKind atariDisks;   // floppy/disk.h's, and .msa
const uint8_t* atariBlank(size_t* size);   // a formatted disk
unsigned atariDrives(retro_environment_t environ);
extern const struct OskPage atariPage;

void atariRun(const struct AtariHeld* held);
bool atariTurning(void);
const uint32_t* atariPicture(unsigned* width, unsigned* height, unsigned* stride);
const int16_t* atariSound(size_t* frames);
void atariInfo(struct retro_system_av_info* info);
bool atariSixty(void);
size_t atariStateSize(void);
bool atariSave(void* out);
bool atariLoad(const void* in, size_t size);
void* atariRam(size_t* size);

#endif
