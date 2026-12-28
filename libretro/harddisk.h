/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQM68K_HARDDISK_H
#define ARQM68K_HARDDISK_H

#include "hard.h"
#include "libretro.h"

// Reads it, with what was kept of it: false, with the frontend told what it isn't, when it isn't the machine's own. The mark's the kept file's.
bool hardOpen(retro_environment_t environ, retro_log_printf_t log, const struct retro_game_info* game, struct Hard* h, const uint8_t mark[8],
	bool (*its)(const uint8_t* data, size_t size), const char* isnt);
void hardFrame(const struct Hard* h);        // once a frame: keeps what's written once a second has gone by without more
void hardClose(struct Hard* h);

#endif
