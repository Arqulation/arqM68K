/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CDS_H
#define CDS_H

// The core's CDs: the image it's given, or an .m3u's, and the frontend's disk control to change them.

#include "libretro.h"
#include "ami/ami.h"

#define CD_IMAGES "cue|chd|ccd|iso|mds|ecm"

// The files ("adf|lha") that make a .zip or .7z a game of another kind
void cdsOthers(const char* extensions);
// Whether the path is a CD image, a .zip or .7z with none of those, or an .m3u of either
bool cdsIs(const char* path);
// Opens the first and puts it in the machine, which may not have power yet. When it can't, it has told the player why
bool cdsOpen(retro_environment_t environment, retro_log_printf_t log, struct Ami* ami, const char* path);
bool cdsForCdtv(void);   // whether what it opened is a disc for that machine
void cdsClose(void);

#endif
