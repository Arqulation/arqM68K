/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
// The picture, as the Green Book's video decoder model makes it (chapter V.4 and V.5): two image planes
// read from memory in the codings the display control program selects, made transparent, weighted and
// put over each other or mixed, over the backdrop.
#ifndef CDI_PICTURE_H
#define CDI_PICTURE_H

#include <stddef.h>
#include <stdint.h>

// A line is always given at the high resolution's width: a normal resolution pixel is two of them.
// The lines are a 525 line player's, in one field.
enum { CDI_PICTURE_WIDTH = 768, CDI_PICTURE_LINES = 240, CDI_FIELDS_A_SECOND = 60 };

void cdiPicturePower(void);
// One instruction of a display control program carried out, for path 0 (plane A) or 1 (plane B). Those
// that are the system's business (the link to another table and the signal) are not for here.
void cdiPictureInstruction(int path, uint32_t instruction);
// A plane with no display control program: nothing of it is shown.
void cdiPictureOff(int path);
// The next line made from where each plane's display line pointer stands, as 0x00RRGGBB with black at 0
// and nominal white at 255. external, when there is any, is the line of the external video (the Digital
// Video cartridge's picture), as red, green and blue with black at 16 and white at 235: it is seen where
// the backdrop would be, when the display control program has enabled it.
void cdiPictureLine(uint32_t* pixels, const uint32_t* external);
// The picture's part of a save state.
size_t cdiPictureStateSize(void);
void cdiPictureStateSave(uint8_t* out);
void cdiPictureStateLoad(const uint8_t* in);

#endif
