/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
// MPEG video as the Digital Video cartridge decodes it: the video of ISO/IEC 11172, written from ITU-T
// H.262 (07/95), whose annex D.9 names each place the two differ. Pictures of fields, of other chroma
// formats and of any size past the cartridge's are not for here.
#ifndef CDI_MPEGVIDEO_H
#define CDI_MPEGVIDEO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The biggest picture: 384 by 288 covers the Green Book's sizes for both television systems.
enum { CDI_MPEG_WIDTH = 384, CDI_MPEG_HEIGHT = 288 };

// What decoding a picture came upon, as the driver's events have them
enum {
	CDI_MPEG_PICTURE = 1,     // a picture was decoded
	CDI_MPEG_GROUP = 2,       // a group of pictures began before it
	CDI_MPEG_SEQUENCE = 4,    // a sequence header came before it
	CDI_MPEG_END = 8,         // the sequence's end code followed it
	CDI_MPEG_NEW_SIZE = 16,   // the sequence header's size or rate isn't the one before's
};

void cdiMpegVideoPower(void);
// What waits to be decoded is dropped, with the pictures predicted from; the picture shown stays.
void cdiMpegVideoFlush(void);
// More of the video stream, as it comes out of the packets.
void cdiMpegVideoData(const uint8_t* bytes, size_t count);
// How much of the stream waits to be decoded.
size_t cdiMpegVideoWaiting(void);
// The next picture decoded, if all of it has come: the events above, or 0 when there is none yet.
int cdiMpegVideoPicture(void);
// The picture to show now, in display order: its luminance, then its two color differences at half the
// size each way, each row CDI_MPEG_WIDTH (or half of it) apart. false while there is none.
bool cdiMpegVideoShown(const uint8_t** y, const uint8_t** cb, const uint8_t** cr, int* width, int* height);
// The shown picture's group's time code (hours, minutes, seconds and pictures, a byte each) and its own
// temporal reference.
void cdiMpegVideoShownTimes(uint32_t* timeCode, int* temporal);
// Pictures a second, by the sequence header, times 1000 (0 before one has come).
int cdiMpegVideoRate(void);
size_t cdiMpegVideoStateSize(void);
void cdiMpegVideoStateSave(uint8_t* out);
void cdiMpegVideoStateLoad(const uint8_t* in);

#endif
