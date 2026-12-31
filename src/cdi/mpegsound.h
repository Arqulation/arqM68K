/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
// MPEG sound as the Digital Video cartridge decodes it: layer II of ISO/IEC 11172-3. That standard isn't
// among the manuals here, and this is written as the layer is widely known; its synthesis window is
// checked for what can be checked without the text (tools/mpegwindow.py). Layer I, the same filter with
// simpler frames, is here too: the cartridge plays both (the Green Book's IX.5.3.2.3).
#ifndef CDI_MPEGSOUND_H
#define CDI_MPEGSOUND_H

#include <stddef.h>
#include <stdint.h>

enum { CDI_MPEG_SOUND_FRAME = 1152 };   // a layer II frame's samples for each channel; layer I's is a third

void cdiMpegSoundPower(void);
// What waits to be decoded is dropped, and the filter is silent again.
void cdiMpegSoundFlush(void);
// More of the sound stream, as it comes out of the packets.
void cdiMpegSoundData(const uint8_t* bytes, size_t count);
size_t cdiMpegSoundWaiting(void);
// The next frame decoded, if all of it has come: its pairs of left and right, and how many they are.
// rate is its samples a second and header its four header bytes.
int cdiMpegSoundFrame(int16_t* pairs, int* rate, uint32_t* header);
size_t cdiMpegSoundStateSize(void);
void cdiMpegSoundStateSave(uint8_t* out);
void cdiMpegSoundStateLoad(const uint8_t* in);

#endif
