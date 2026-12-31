/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The machine a CD was made for, by what the disc says of itself
#ifndef ARQM68K_CDFOR_H
#define ARQM68K_CDFOR_H

enum CdFor {
	CD_FOR_NONE,   // it can't be read
	CD_FOR_CD32,   // any that says nothing else: the CD32 starts an ISO 9660 disc, and plays one of music
	CD_FOR_CDTV,   // its volume descriptor and root folder have the CDTV's trademark (ami/cd.h)
	CD_FOR_CDI,    // sector 16 is a CD-i disc label (cdi/label.h), which no other machine's disc has
};

// The image's disc, or the first of an .m3u's. A disc with both a CD-i label and an ISO 9660 descriptor is
// a CD-i's: the label is in a Mode 2 sector, where the other machines here look for nothing.
enum CdFor cdFor(const char* path);

#endif
