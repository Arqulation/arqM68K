/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cdi/sound.h"

#include <stdbool.h>
#include <string.h>

// Not made: de-emphasis (the coding byte's bit 6), CD digital audio, and anything better than a straight
// line between samples when the rate is changed to the output's.

enum {
	DECODED_RATE = 37800,       // what the decoder's samples are kept at: the half rate's are given twice
	GROUPS = 18, GROUP = 128,
	WAITING = 1 << 15,          // decoded pairs that can wait: about six sectors of the slowest kind
	KEPT = 1 << 14,             // output pairs kept for cdiSoundTake
	MPEG_WAITING = 1 << 13,
};

static struct {
	int16_t waiting[WAITING][2];
	uint32_t waitingFirst, waitingCount;
	int32_t before[2][2];       // each channel's last two samples, for the filter
	int16_t last[2], next[2];   // the pair the output is between
	uint32_t phase;             // how far between, in DECODED_RATE'ths of an output sample's time
	int32_t gain[4];            // the attenuators, 1 as 1 << 14
	int16_t kept[KEPT][2];
	uint32_t keptFirst, keptCount;
	int16_t mpeg[MPEG_WAITING][2];   // the cartridge's sound, waiting to be heard
	uint32_t mpegFirst, mpegCount;
	int32_t mpegGain[4];
} sound;

// An attenuator's gain: a decibel down is 10 to the power -1/20, 0.891250938, here as a fraction of 1 << 30.
static int32_t gainOf(uint32_t value) {
	if (value & 0x80) return 0;
	uint64_t gain = 1u << 30;
	for (uint32_t n = 0; n < (value & 0x7f); n++) gain = gain * 956973408u >> 30;
	return (int32_t) (gain >> 16);
}

void cdiSoundAttenuation(uint32_t values) {
	for (int n = 0; n < 4; n++) sound.gain[n] = gainOf(values >> (24 - n * 8) & 0xff);
}

void cdiSoundMpegAttenuation(uint32_t values) {
	for (int n = 0; n < 4; n++) sound.mpegGain[n] = gainOf(values >> (24 - n * 8) & 0xff);
}

void cdiSoundMpeg(const int16_t* pairs, int count) {
	for (int n = 0; n < count && sound.mpegCount < MPEG_WAITING; n++) {
		uint32_t const place = (sound.mpegFirst + sound.mpegCount++) % MPEG_WAITING;
		sound.mpeg[place][0] = pairs[n * 2];
		sound.mpeg[place][1] = pairs[n * 2 + 1];
	}
}

int cdiSoundMpegWaiting(void) {
	return (int) sound.mpegCount;
}

void cdiSoundMpegStop(void) {
	sound.mpegCount = 0;
}

void cdiSoundPower(void) {
	memset(&sound, 0, sizeof(sound));
	cdiSoundMpegAttenuation(0x80ff80ff);   // muted, until a program says otherwise
	cdiSoundAttenuation(0x00800080);   // straight through, until a program says otherwise
}

void cdiSoundStop(void) {
	sound.waitingCount = 0;
}

static void push(int channel, int32_t sample, bool stereo, bool half, uint32_t* at) {
	// A mono sample goes to both sides; a half rate one counts twice
	for (int twice = 0; twice < (half ? 2 : 1); twice++) {
		uint32_t place = (sound.waitingFirst + *at + (uint32_t) twice) % WAITING;
		if (stereo) {
			sound.waiting[place][channel] = (int16_t) sample;
		} else {
			sound.waiting[place][0] = sound.waiting[place][1] = (int16_t) sample;
		}
	}
	*at += half ? 2 : 1;
}

// The filters' gains (Figure IV.16), as 64ths
static const int32_t k0[4] = { 0, 60, 115, 98 }, k1[4] = { 0, 0, -52, -55 };

void cdiSoundSector(const uint8_t* groups, uint8_t coding) {
	bool stereo = coding & 1, half = coding & 4, eight = coding & 0x10;
	int units = eight ? 4 : 8;
	uint32_t pairs = (uint32_t) (GROUPS * units * 28 / (stereo ? 2 : 1)) * (half ? 2 : 1);
	if (sound.waitingCount + pairs > WAITING) return;   // more than can wait: this sector isn't heard
	uint32_t at[2] = { sound.waitingCount, sound.waitingCount };
	for (int g = 0; g < GROUPS; g++, groups += GROUP) {
		for (int unit = 0; unit < units; unit++) {
			// The unit's sound parameter (Figures IV.8 and IV.10): the range and the filter
			uint8_t parameter = groups[eight ? unit : 4 + unit];
			int range = parameter & 15, filter = parameter >> 4 & 3, channel = stereo ? unit & 1 : 0;
			for (int k = 0; k < 28; k++) {
				int32_t data;
				if (eight) {
					data = (int8_t) groups[16 + unit + 4 * k];
					data = range <= 8 ? data * (1 << (8 - range)) : data >> (range - 8);
				} else {
					uint8_t byte = groups[16 + unit / 2 + 4 * k];
					data = (int32_t) ((unit & 1 ? byte >> 4 : byte & 15) ^ 8) - 8;
					data = range <= 12 ? data * (1 << (12 - range)) : data >> (range - 12);
				}
				int32_t sample = data + ((k0[filter] * sound.before[channel][0] + k1[filter] * sound.before[channel][1] + 32) >> 6);
				sample = sample < -32768 ? -32768 : sample > 32767 ? 32767 : sample;
				sound.before[channel][1] = sound.before[channel][0];
				sound.before[channel][0] = sample;
				push(channel, sample, stereo, half, &at[channel]);
			}
		}
	}
	sound.waitingCount += pairs;
}

void cdiSoundRun(void) {
	for (int n = 0; n < CDI_SOUND_RATE / 100; n++) {
		// The output's sample is on the line between two of the decoder's; silence when none waits
		sound.phase += DECODED_RATE;
		while (sound.phase >= CDI_SOUND_RATE) {
			sound.phase -= CDI_SOUND_RATE;
			sound.last[0] = sound.next[0];
			sound.last[1] = sound.next[1];
			if (sound.waitingCount) {
				sound.next[0] = sound.waiting[sound.waitingFirst][0];
				sound.next[1] = sound.waiting[sound.waitingFirst][1];
				sound.waitingFirst = (sound.waitingFirst + 1) % WAITING;
				sound.waitingCount--;
			} else {
				sound.next[0] = sound.next[1] = 0;
			}
		}
		int32_t in[2], out[2];
		for (int c = 0; c < 2; c++) in[c] = sound.last[c] + (sound.next[c] - sound.last[c]) * (int32_t) sound.phase / CDI_SOUND_RATE;
		out[0] = (in[0] * sound.gain[0] + in[1] * sound.gain[3]) >> 14;
		out[1] = (in[1] * sound.gain[2] + in[0] * sound.gain[1]) >> 14;
		if (sound.mpegCount) {
			int32_t const left = sound.mpeg[sound.mpegFirst][0], right = sound.mpeg[sound.mpegFirst][1];
			out[0] += (left * sound.mpegGain[0] + right * sound.mpegGain[3]) >> 14;
			out[1] += (right * sound.mpegGain[2] + left * sound.mpegGain[1]) >> 14;
			sound.mpegFirst = (sound.mpegFirst + 1) % MPEG_WAITING;
			sound.mpegCount--;
		}
		if (sound.keptCount == KEPT) {
			sound.keptFirst = (sound.keptFirst + 1) % KEPT;
			sound.keptCount--;
		}
		uint32_t place = (sound.keptFirst + sound.keptCount++) % KEPT;
		for (int c = 0; c < 2; c++) sound.kept[place][c] = (int16_t) (out[c] < -32768 ? -32768 : out[c] > 32767 ? 32767 : out[c]);
	}
}

int cdiSoundTake(int16_t* pairs, int most) {
	int count = 0;
	for (; count < most && sound.keptCount; count++, sound.keptCount--) {
		pairs[count * 2] = sound.kept[sound.keptFirst][0];
		pairs[count * 2 + 1] = sound.kept[sound.keptFirst][1];
		sound.keptFirst = (sound.keptFirst + 1) % KEPT;
	}
	return count;
}

size_t cdiSoundStateSize(void) { return sizeof(sound); }
void cdiSoundStateSave(uint8_t* out) { memcpy(out, &sound, sizeof(sound)); }

// Put back, with the places in its two queues held inside them.
void cdiSoundStateLoad(const uint8_t* in) {
	memcpy(&sound, in, sizeof(sound));
	sound.waitingFirst %= WAITING;
	sound.keptFirst %= KEPT;
	if (sound.waitingCount > WAITING) sound.waitingCount = WAITING;
	if (sound.keptCount > KEPT) sound.keptCount = KEPT;
	sound.mpegFirst %= MPEG_WAITING;
	if (sound.mpegCount > MPEG_WAITING) sound.mpegCount = MPEG_WAITING;
	sound.phase %= CDI_SOUND_RATE;
}
