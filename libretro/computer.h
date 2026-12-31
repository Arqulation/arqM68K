/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQM68K_COMPUTER_H
#define ARQM68K_COMPUTER_H

// The computers that aren't Amigas, each a table of what libretro.c asks of it: its ROMs, its disks, its keys and its frames

#include "libretro.h"
#include "disk.h"
#include "disks.h"
#include "osk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct Held {
	uint8_t keys[16];            // by the Amiga's raw codes, which the options and the keyboards have
	int mouseX, mouseY;
	bool left, right;
	bool pads[2][16];
	uint8_t jaguar[2][4];        // the Jaguar's pads, as st/st.h has them; nothing held if they aren't in
	bool paddles;                // or a pair of paddles in each: X's and Y's turns, and bits 0 and 1 their buttons
	uint8_t paddle[2][2], paddleButtons[2];
	bool gun, gunSees, gunTrigger;   // or a light gun, and where it points when it sees the picture: 65535ths across and down
	uint16_t gunX, gunY;
	bool mouse, joystick;        // what port 0 is told to have; neither: whichever's used
};

struct Computer {
	const char* disk;            // what's said of a file it can't read
	const struct DisksKind* disks;   // NULL for one that takes a CD, whose image's path look is given
	const struct OskPage* page;
	const char* buttons[2];      // A's and B's names

	// The game's first disk, before the start; NULL if there's nothing to look for
	void (*look)(retro_environment_t environ, struct ArqDisk* disk, const char* path);
	// Starts it, with the player's date and time in seconds since 2000 began: false, with the frontend told why, when it can't.
	// (Its disks go in after.)
	bool (*start)(retro_environment_t environ, retro_log_printf_t log, int64_t time);
	// Whether a hard disk's image is one of its own, by its first 2 KB; NULL if it takes none. It's asked before the start
	bool (*itsHard)(const uint8_t* data, size_t size);
	// A hard disk's image, after the start, and which it is from 0: false, with the frontend told why, if it isn't one of its own.
	// NULL if it takes none
	bool (*hard)(retro_environment_t environ, retro_log_printf_t log, const struct retro_game_info* game, unsigned which);
	unsigned hards;              // the most it takes
	void (*stop)(void);
	void (*reset)(void);
	void (*insert)(unsigned drive, struct ArqDisk* disk);
	const uint8_t* (*blank)(size_t* size);   // a formatted disk
	unsigned (*drives)(retro_environment_t environ);

	void (*run)(const struct Held* held);
	bool (*turning)(void);
	const uint32_t* (*picture)(unsigned* width, unsigned* height, unsigned* stride);
	const int16_t* (*sound)(size_t* frames);
	void (*info)(struct retro_system_av_info* info);
	unsigned (*timing)(void);    // changes when info's frame rate does
	bool (*sixty)(void);

	size_t (*stateSize)(void);
	bool (*save)(void* out);
	bool (*load)(const void* in, size_t size);
	void* (*ram)(size_t* size);
	void* (*kept)(size_t* size); // what it keeps when it's off; NULL if it has none
	bool (*extraPorts)(void);    // whether it has the STE's, for the Jaguar's pads, paddles or a light gun; NULL for no
};

// What a game keeps in the save folder: its path there, with this ending, and the file written whole or not at all
bool keptPath(retro_environment_t environ, const char* game, const char* ending, char* path, size_t size);
bool keptWrite(retro_log_printf_t log, const char* path, const uint8_t* data, size_t size);

extern const struct Computer atari, sharp, philips;

#endif
