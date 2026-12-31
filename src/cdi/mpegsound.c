/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cdi/mpegsound.h"

#include <stdbool.h>
#include <string.h>

#include "cdi/mpegsoundtables.inc"

enum { STREAM_SIZE = 0x8000, SUBBANDS = 32 };

static struct {
	uint8_t stream[STREAM_SIZE];
	uint32_t from, to;
	// The synthesis filter's 1024 values for each channel, newest first
	int32_t filter[2][1024];
} sound;

// The frame under way
static struct {
	const uint8_t* data;
	uint32_t at, end;   // in bits
} now;

void cdiMpegSoundPower(void) {
	memset(&sound, 0, sizeof(sound));
}

void cdiMpegSoundFlush(void) {
	cdiMpegSoundPower();
}

void cdiMpegSoundData(const uint8_t* bytes, size_t count) {
	if (sound.from) {
		memmove(sound.stream, sound.stream + sound.from, sound.to - sound.from);
		sound.to -= sound.from;
		sound.from = 0;
	}
	if (count > STREAM_SIZE) {
		bytes += count - STREAM_SIZE;
		count = STREAM_SIZE;
	}
	if (count > STREAM_SIZE - sound.to) {
		uint32_t const lost = (uint32_t) count - (STREAM_SIZE - sound.to);
		memmove(sound.stream, sound.stream + lost, sound.to - lost);
		sound.to -= lost;
	}
	memcpy(sound.stream + sound.to, bytes, count);
	sound.to += (uint32_t) count;
}

size_t cdiMpegSoundWaiting(void) {
	return sound.to - sound.from;
}

static uint32_t bits(int count) {
	uint32_t value = 0;
	for (; count; count--, now.at++) value = value << 1 | (now.at < now.end ? now.data[now.at >> 3] >> (7 - (now.at & 7)) & 1 : 0);
	return value;
}

// Layer II's bit rates, in thousands of bits a second, and the sampling rates. Layer I's are 32 times the
// header's number.
static const uint16_t bitRates[16] = { 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0 };
static const uint16_t sampleRates[4] = { 44100, 48000, 32000, 0 };

// The bit allocation tables: how many steps a subband's samples have for each allocation it can be given.
// 65535 steps are 16 bits; 3, 5 and 9 are the ones whose three samples come in one code.
static const uint16_t stepsHigh0[16] = { 0, 3, 7, 15, 31, 63, 127, 255, 511, 1023, 2047, 4095, 8191, 16383, 32767, 65535 };
static const uint16_t stepsHigh1[16] = { 0, 3, 5, 7, 9, 15, 31, 63, 127, 255, 511, 1023, 2047, 4095, 8191, 65535 };
static const uint16_t stepsHigh2[8] = { 0, 3, 5, 7, 9, 15, 31, 65535 };
static const uint16_t stepsHigh3[4] = { 0, 3, 5, 65535 };
static const uint16_t stepsLow0[16] = { 0, 3, 5, 9, 15, 31, 63, 127, 255, 511, 1023, 2047, 4095, 8191, 16383, 32767 };
static const uint16_t stepsLow1[8] = { 0, 3, 5, 9, 15, 31, 63, 127 };

// A subband's table and the bits of its allocation, by which of the four tables the frame uses: the two
// for the higher bit rates (27 or 30 subbands), and the two for the lower (8 or 12)
static const uint16_t* stepsOf(bool low, int subband, int* allocationBits) {
	if (low) {
		*allocationBits = subband < 2 ? 4 : 3;
		return subband < 2 ? stepsLow0 : stepsLow1;
	}
	*allocationBits = subband < 11 ? 4 : subband < 23 ? 3 : 2;
	return subband < 3 ? stepsHigh0 : subband < 11 ? stepsHigh1 : subband < 23 ? stepsHigh2 : stepsHigh3;
}

// 32 subband samples of a channel through the synthesis filter, to 32 output samples
static void synthesize(int channel, const int32_t* samples, int16_t* out) {
	int32_t* const v = sound.filter[channel];
	memmove(v + 64, v, 960 * sizeof(int32_t));
	for (int i = 0; i < 64; i++) {
		int64_t sum = 0;
		for (int k = 0; k < SUBBANDS; k++) sum += (int64_t) samples[k] * mpegCosine[(16 + i) * (2 * k + 1) & 127];
		v[i] = (int32_t) (sum >> 15);
	}
	for (int j = 0; j < 32; j++) {
		int64_t sum = 0;
		for (int i = 0; i < 8; i++) {
			sum += (int64_t) v[i * 128 + j] * mpegWindow[i * 64 + j];
			sum += (int64_t) v[i * 128 + 96 + j] * mpegWindow[i * 64 + 32 + j];
		}
		// The samples are 1 as 1 << 20, and the window 1 as 1 << 16: to 16 bits
		int64_t const value = sum >> 21;
		out[j * 2] = (int16_t) (value < -32768 ? -32768 : value > 32767 ? 32767 : value);
	}
}

// A sample from its code: (2 * code - steps + 1) / steps, times its scalefactor
static int32_t sampleOf(uint32_t code, int steps, int scale) {
	return (int32_t) ((2 * (int64_t) code - steps + 1) * mpegScale[scale & 63] / steps >> 8);
}

// A layer I frame, past its header: for each subband how many bits its samples have and a scalefactor,
// then twelve samples of each
static int frameOne(int16_t* pairs, int channels, int bound) {
	static uint8_t allocation[2][SUBBANDS], scale[2][SUBBANDS];
	for (int sb = 0; sb < SUBBANDS; sb++) {
		if (sb < bound) {
			for (int c = 0; c < channels; c++) allocation[c][sb] = (uint8_t) bits(4);
		} else {
			allocation[0][sb] = allocation[1][sb] = (uint8_t) bits(4);
		}
	}
	for (int sb = 0; sb < SUBBANDS; sb++) {
		for (int c = 0; c < channels; c++) {
			if (allocation[c][sb]) scale[c][sb] = (uint8_t) bits(6);
		}
	}
	for (int n = 0; n < 12; n++) {
		int32_t samples[2][SUBBANDS] = { { 0 } };
		for (int sb = 0; sb < SUBBANDS; sb++) {
			for (int c = 0; c < (sb < bound ? channels : 1); c++) {
				// An allocation of n is n + 1 bits; 15 isn't one, and is taken as none
				if (!allocation[c][sb] || allocation[c][sb] == 15) continue;
				int const width = allocation[c][sb] + 1;
				uint32_t const code = bits(width);
				for (int to = c; to < (sb < bound ? c + 1 : channels); to++) samples[to][sb] = sampleOf(code, (1 << width) - 1, scale[to][sb]);
			}
		}
		int16_t* const out = pairs + n * 64;
		synthesize(0, samples[0], out);
		if (channels == 2) synthesize(1, samples[1], out + 1);
		else for (int j = 0; j < 32; j++) out[j * 2 + 1] = out[j * 2];
	}
	return CDI_MPEG_SOUND_FRAME / 3;
}

int cdiMpegSoundFrame(int16_t* pairs, int* rate, uint32_t* header) {
	// The next header: twelve one bits, the standard's own bit, layer I or II, a bit rate and a sampling rate
	for (;; sound.from++) {
		if (sound.to - sound.from < 4) return 0;
		const uint8_t* const h = sound.stream + sound.from;
		if (h[0] == 0xff && (h[1] & 0xfc) == 0xfc && h[2] >> 4 && h[2] >> 4 != 15 && sampleRates[h[2] >> 2 & 3]) break;
	}
	const uint8_t* const h = sound.stream + sound.from;
	bool const one = h[1] & 2;
	int const bitRate = one ? (h[2] >> 4) * 32 : bitRates[h[2] >> 4], sampleRate = sampleRates[h[2] >> 2 & 3], padding = h[2] >> 1 & 1;
	int const mode = h[3] >> 6, extension = h[3] >> 4 & 3, channels = mode == 3 ? 1 : 2;
	// A layer I frame is 384 samples in words of four bytes, a layer II frame 1152 samples in bytes
	uint32_t const size = one ? (uint32_t) (12000 * bitRate / sampleRate + padding) * 4 : (uint32_t) (144000 * bitRate / sampleRate + padding);
	if (sound.to - sound.from < size) return 0;
	now.data = h;
	now.at = 32 + (h[1] & 1 ? 0 : 16);   // past the header, and the check word when there is one
	now.end = size * 8;
	*rate = sampleRate;
	*header = (uint32_t) h[0] << 24 | (uint32_t) h[1] << 16 | (uint32_t) h[2] << 8 | h[3];
	sound.from += size;
	if (one) return frameOne(pairs, channels, mode == 1 ? 4 + extension * 4 : SUBBANDS);

	// Which allocation table, by the bit rate of a channel and the sampling rate
	int const each = bitRate / channels;
	bool const low = each <= 48;
	int const limit = low ? (sampleRate == 32000 ? 12 : 8) : (sampleRate == 48000 || each <= 80) ? 27 : 30;
	int bound = mode == 1 ? 4 + extension * 4 : limit;
	if (bound > limit) bound = limit;

	static uint8_t allocation[2][SUBBANDS], select[2][SUBBANDS], scale[2][SUBBANDS][3];
	memset(allocation, 0, sizeof(allocation));
	for (int sb = 0; sb < limit; sb++) {
		int length;
		stepsOf(low, sb, &length);
		if (sb < bound) {
			for (int c = 0; c < channels; c++) allocation[c][sb] = (uint8_t) bits(length);
		} else {
			allocation[0][sb] = allocation[1][sb] = (uint8_t) bits(length);
		}
	}
	for (int sb = 0; sb < limit; sb++) {
		for (int c = 0; c < channels; c++) {
			if (allocation[c][sb]) select[c][sb] = (uint8_t) bits(2);
		}
	}
	// Three scalefactors for a subband's three parts, of which one, two or three are sent
	for (int sb = 0; sb < limit; sb++) {
		for (int c = 0; c < channels; c++) {
			if (!allocation[c][sb]) continue;
			uint8_t* const s = scale[c][sb];
			switch (select[c][sb]) {
			case 0: s[0] = (uint8_t) bits(6), s[1] = (uint8_t) bits(6), s[2] = (uint8_t) bits(6); break;
			case 1: s[0] = s[1] = (uint8_t) bits(6), s[2] = (uint8_t) bits(6); break;
			case 2: s[0] = s[1] = s[2] = (uint8_t) bits(6); break;
			default: s[0] = (uint8_t) bits(6), s[1] = s[2] = (uint8_t) bits(6); break;
			}
		}
	}
	// Twelve times three samples of each subband
	static int32_t samples[2][3][SUBBANDS];
	for (int group = 0; group < 12; group++) {
		memset(samples, 0, sizeof(samples));
		for (int sb = 0; sb < limit; sb++) {
			for (int c = 0; c < (sb < bound ? channels : 1); c++) {
				if (!allocation[c][sb]) continue;
				int length;
				int const steps = stepsOf(low, sb, &length)[allocation[c][sb]];
				uint32_t codes[3];
				if (steps == 3 || steps == 5 || steps == 9) {
					uint32_t code = bits(steps == 3 ? 5 : steps == 5 ? 7 : 10);
					for (int n = 0; n < 3; n++, code /= (uint32_t) steps) codes[n] = code % (uint32_t) steps;
				} else {
					int width = 0;
					while ((1 << width) - 1 < steps) width++;
					for (int n = 0; n < 3; n++) codes[n] = bits(width);
				}
				// Past the bound both channels have the same samples, each with its own scalefactors
				for (int to = c; to < (sb < bound ? c + 1 : channels); to++) {
					for (int n = 0; n < 3; n++) samples[to][n][sb] = sampleOf(codes[n], steps, scale[to][sb][group / 4]);
				}
			}
		}
		for (int n = 0; n < 3; n++) {
			int16_t* const out = pairs + (group * 3 + n) * 64;
			synthesize(0, samples[0][n], out);
			if (channels == 2) synthesize(1, samples[1][n], out + 1);
			else for (int j = 0; j < 32; j++) out[j * 2 + 1] = out[j * 2];
		}
	}
	return CDI_MPEG_SOUND_FRAME;
}

size_t cdiMpegSoundStateSize(void) { return sizeof(sound); }
void cdiMpegSoundStateSave(uint8_t* out) { memcpy(out, &sound, sizeof(sound)); }

void cdiMpegSoundStateLoad(const uint8_t* in) {
	memcpy(&sound, in, sizeof(sound));
	if (sound.to > STREAM_SIZE) sound.to = STREAM_SIZE;
	if (sound.from > sound.to) sound.from = sound.to;
}
