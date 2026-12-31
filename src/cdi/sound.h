/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
// The sound, as the Green Book's audio decoder model makes it (chapter IV.5 and IV.6): ADPCM sectors, from
// a soundmap or straight off the disc, decoded to 16 bits, through the four attenuators, to left and right.
#ifndef CDI_SOUND_H
#define CDI_SOUND_H

#include <stddef.h>
#include <stdint.h>

// What comes out: so many pairs of left and right a second.
enum { CDI_SOUND_RATE = 44100 };

void cdiSoundPower(void);
// A sector of sound for the decoder: 18 sound groups of 128 bytes, and its coding byte (bit 0 stereo,
// bit 2 half the sampling rate, bit 4 eight bits a sample).
void cdiSoundSector(const uint8_t* groups, uint8_t coding);
// What is waiting to be decoded and heard is dropped: output stopped.
void cdiSoundStop(void);
// The four attenuators, a byte each from the top: left to left, left to right, right to right, right to
// left; 0 to 127 decibels down, or muted with bit 7.
void cdiSoundAttenuation(uint32_t values);
// The Digital Video cartridge's sound, already decoded, to be heard with the rest: pairs of left and
// right at the output's own rate, through four attenuators of its own. How many wait to be heard.
void cdiSoundMpeg(const int16_t* pairs, int count);
int cdiSoundMpegWaiting(void);
void cdiSoundMpegStop(void);
void cdiSoundMpegAttenuation(uint32_t values);
// A hundredth of a second of output made and kept for cdiSoundTake.
void cdiSoundRun(void);
// Up to so many pairs taken out, oldest first; returns how many.
int cdiSoundTake(int16_t* pairs, int most);
// The sound's part of a save state.
size_t cdiSoundStateSize(void);
void cdiSoundStateSave(uint8_t* out);
void cdiSoundStateLoad(const uint8_t* in);

#endif
