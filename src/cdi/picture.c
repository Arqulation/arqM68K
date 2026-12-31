/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cdi/picture.h"

#include "cdi/machine.h"

#include <stdbool.h>
#include <string.h>

// Not made yet: the high resolution of the extended case with its QHY coding.

// The coding methods (Figure V.48) and what a line's bytes are (Figure V.49)
enum { CODING_OFF = 0, CODING_CLUT8 = 1, CODING_RGB555 = 1, CODING_CLUT7 = 3, CODING_CLUT7_DUAL = 4, CODING_DYUV = 5, CODING_CLUT4 = 11 };
enum { RMS_RUNLENGTH = 2, RMS_MOSAIC = 3 };
enum { NORMAL_PIXELS = CDI_PICTURE_WIDTH / 2, MATTE_REGISTERS = 8 };

static struct {
	uint8_t coding[2];
	bool clutSelect;             // CS: path 0's seven bit pictures use banks 2 and 3
	uint8_t bits[2];             // BP
	uint8_t repeat[2];           // PRF
	uint8_t select[2];           // RMS
	uint32_t pointer[2];         // where each plane's next line starts
	uint8_t start[2][3];         // DYUV's absolute Y, U and V
	uint32_t clut[256];
	uint8_t bank[2];
	uint32_t key[2], mask[2];    // the transparent color and the mask color
	uint8_t transparency[2];     // TA and TB
	bool noMix;
	uint8_t order;
	uint8_t contribution[2];     // ICF, 0 to 63
	uint8_t backdrop;
	bool twoMattes;              // NM: the matte registers are two sets of four, one for each flag
	bool external;               // EV: external video is behind the planes, in the backdrop's place
	uint32_t matte[MATTE_REGISTERS];
	uint8_t hold[2];             // the pixel hold factor, 0 when the mosaic is off
} picture;

// A decoded pixel: the color in the low 24 bits, a flag for one the color key finds, and RGB555's own
// transparency bit.
enum { KEYED = 0x80000000, BIT = 0x40000000 };

void cdiPicturePower(void) {
	memset(&picture, 0, sizeof(picture));
	picture.transparency[0] = picture.transparency[1] = 8;
	picture.contribution[0] = picture.contribution[1] = 63;
	picture.start[0][0] = picture.start[1][0] = 16;
	picture.start[0][1] = picture.start[0][2] = picture.start[1][1] = picture.start[1][2] = 128;
}

void cdiPictureOff(int path) {
	picture.coding[path] = CODING_OFF;
}

void cdiPictureInstruction(int path, uint32_t instruction) {
	uint32_t code = instruction >> 24, parameter = instruction & 0xffffff;
	if (code >= 0x80 && code <= 0xbf) {
		picture.clut[picture.bank[path] * 64 + (code & 63)] = parameter;
		return;
	}
	switch (code) {
	case 0x40: picture.pointer[path] = parameter; return;
	case 0x78:
		picture.bits[path] = (parameter >> 8) & 3;
		picture.repeat[path] = (parameter >> 2) & 3;
		picture.select[path] = parameter & 3;
		return;
	case 0xc3: picture.bank[path] = parameter & 3; return;
	}
	// The matte registers are both paths' to load (V.5.10.3)
	if (code >= 0xd0 && code <= 0xd7) {
		picture.matte[code & 7] = parameter;
		return;
	}
	if (path == 0) {
		switch (code) {
		case 0xc0:
			picture.clutSelect = parameter >> 22 & 1;
			picture.twoMattes = parameter >> 19 & 1;
			picture.external = parameter >> 18 & 1;
			picture.coding[1] = (parameter >> 8) & 15;
			picture.coding[0] = parameter & 15;
			return;
		case 0xc1:
			picture.noMix = parameter >> 23 & 1;
			picture.transparency[1] = (parameter >> 8) & 15;
			picture.transparency[0] = parameter & 15;
			return;
		case 0xc2: picture.order = parameter & 7; return;
		case 0xc4: picture.key[0] = parameter; return;
		case 0xc7: picture.mask[0] = parameter; return;
		case 0xca: picture.start[0][0] = (uint8_t) (parameter >> 16); picture.start[0][1] = (uint8_t) (parameter >> 8); picture.start[0][2] = (uint8_t) parameter; return;
		case 0xd8: picture.backdrop = parameter & 15; return;
		case 0xd9: picture.hold[0] = parameter >> 23 & 1 ? (uint8_t) parameter : 0; return;
		case 0xdb: picture.contribution[0] = parameter & 63; return;
		}
	} else {
		switch (code) {
		case 0xc6: picture.key[1] = parameter; return;
		case 0xc9: picture.mask[1] = parameter; return;
		case 0xda: picture.hold[1] = parameter >> 23 & 1 ? (uint8_t) parameter : 0; return;
		case 0xcb: picture.start[1][0] = (uint8_t) (parameter >> 16); picture.start[1][1] = (uint8_t) (parameter >> 8); picture.start[1][2] = (uint8_t) parameter; return;
		case 0xdc: picture.contribution[1] = parameter & 63; return;
		}
	}
}

static uint8_t byteAt(uint32_t address) {
	return cdiRam[address % CDI_RAM_SIZE];
}

static uint8_t clip(int value) {
	return (uint8_t) (value < 0 ? 0 : value > 255 ? 255 : value);
}

// The color key (V.5.7.2.2): true when the pixel's color is the transparent color in every bit, of the
// upper six of each part, that the mask color leaves in.
static bool keyed(int path, uint32_t color) {
	return !((color ^ picture.key[path]) & ~picture.mask[path] & 0xfcfcfc);
}

// Whether a pixel is transparent (Figure V.64): the low three bits choose what is asked, and with the
// fourth each thing asked is asked to be false. The pixel has its color key's answer and its own
// transparency bit, which only RGB555 has; flags are the two matte flags where the pixel is.
static bool transparent(int path, uint32_t pixel, const bool* flags) {
	uint8_t control = picture.transparency[path];
	bool want = !(control & 8), key = (pixel & KEYED ? true : false) == want, bit = (pixel & BIT ? true : false) == want;
	switch (control & 7) {
	case 0: return want;
	case 1: return key;
	case 2: return bit;
	case 3: return flags[0] == want;
	case 4: return flags[1] == want;
	case 5: return flags[0] == want || key;
	case 6: return flags[1] == want || key;
	default: return false;       // reserved
	}
}

// The table for delta coding (Figure V.18)
static const uint8_t deltas[16] = { 0, 1, 4, 9, 16, 27, 44, 79, 128, 177, 212, 229, 240, 247, 252, 255 };

// A plane's line as CLUT addresses: how many of the line's pixels a byte or a run gives, and the banks.
static void clutLine(int path, uint32_t* line) {
	uint32_t at = picture.pointer[path];
	uint8_t coding = picture.coding[path];
	bool four = coding == CODING_CLUT4, runs = picture.select[path] == RMS_RUNLENGTH;
	// Path 1's pictures use the upper half of the table, and so do path 0's with CS set
	uint32_t base = path || (coding == CODING_CLUT7_DUAL && picture.clutSelect) ? 128 : 0;
	uint32_t mask = coding == CODING_CLUT8 && !path ? 255 : four ? (runs ? 7 : 15) : 127;
	// One pixel code covers so many of the line's 768: two at normal resolution, one of a four bit pair
	int unit = four ? 1 : picture.bits[path] == 2 ? 1 : 2;
	if (picture.select[path] == RMS_MOSAIC) unit *= 2 << picture.repeat[path];
	int x = 0;
	while (x < CDI_PICTURE_WIDTH) {
		uint8_t byte = byteAt(at++);
		int count = 1;
		if (runs && (byte & 0x80)) {
			count = byteAt(at++);
			if (!count) count = CDI_PICTURE_WIDTH;
		}
		// A four bit byte is a pair of pixels; a run of them has three bits each
		uint32_t first = (four ? byte >> 4 : byte) & mask, second = byte & mask;
		for (; count && x < CDI_PICTURE_WIDTH; count--) {
			for (int half = 0; half < (four ? 2 : 1); half++) {
				uint32_t color = picture.clut[base + (half ? second : first)];
				uint32_t pixel = color | (keyed(path, color) ? KEYED : 0);
				for (int n = 0; n < unit && x < CDI_PICTURE_WIDTH; n++) line[x++] = pixel;
			}
		}
	}
	picture.pointer[path] = at;
}

// A DYUV line (V.4.4.2): two bytes a pair of pixels, each part the one before it plus a difference, the
// color parts at half the pixels and the ones between them halfway.
static void dyuvLine(int path, uint32_t* line) {
	uint32_t at = picture.pointer[path];
	uint8_t y = picture.start[path][0], u = picture.start[path][1], v = picture.start[path][2];
	uint8_t ys[NORMAL_PIXELS], us[NORMAL_PIXELS / 2 + 1], vs[NORMAL_PIXELS / 2 + 1];
	for (int pair = 0; pair < NORMAL_PIXELS / 2; pair++, at += 2) {
		uint8_t high = byteAt(at), low = byteAt(at + 1);
		us[pair] = u = (uint8_t) (u + deltas[high >> 4]);
		ys[pair * 2] = y = (uint8_t) (y + deltas[high & 15]);
		vs[pair] = v = (uint8_t) (v + deltas[low >> 4]);
		ys[pair * 2 + 1] = y = (uint8_t) (y + deltas[low & 15]);
	}
	us[NORMAL_PIXELS / 2] = u;
	vs[NORMAL_PIXELS / 2] = v;
	for (int x = 0; x < NORMAL_PIXELS; x++) {
		int cu = x & 1 ? (us[x / 2] + us[x / 2 + 1]) / 2 : us[x / 2], cv = x & 1 ? (vs[x / 2] + vs[x / 2 + 1]) / 2 : vs[x / 2];
		// B' = Y + (U - 128) * 1.733, R' = Y + (V - 128) * 1.371, G' = (Y - 0.299 R' - 0.114 B') / 0.587
		int blue = ys[x] + ((cu - 128) * 1733 + (cu < 128 ? -500 : 500)) / 1000;
		int red = ys[x] + ((cv - 128) * 1371 + (cv < 128 ? -500 : 500)) / 1000;
		int green = (ys[x] * 1000 - 299 * red - 114 * blue + 293) / 587;
		uint32_t pixel = (uint32_t) clip(red) << 16 | (uint32_t) clip(green) << 8 | clip(blue);
		line[x * 2] = line[x * 2 + 1] = pixel;
	}
	picture.pointer[path] = at;
}

// RGB555 (V.4.4.4): the upper byte of each pixel from plane A's memory and the lower from plane B's, five
// bits a part, times 8, under the transparency bit.
static void rgbLine(uint32_t* line) {
	int unit = picture.select[1] == RMS_MOSAIC ? 2 * (2 << picture.repeat[1]) : 2;
	for (int x = 0; x < CDI_PICTURE_WIDTH;) {
		uint32_t word = (uint32_t) byteAt(picture.pointer[0]++) << 8 | byteAt(picture.pointer[1]++);
		uint32_t pixel = (word >> 10 & 31) << 19 | (word >> 5 & 31) << 11 | (word & 31) << 3;
		if (word >> 15) pixel |= BIT;
		for (int n = 0; n < unit && x < CDI_PICTURE_WIDTH; n++) line[x++] = pixel;
	}
}

// The pixel hold (V.5.11.1.1): every Nth pixel of a decoded line stays for the N - 1 after it. Guess: the
// pixels counted are the plane's own, two of the line's 768 unless its coding is a double resolution one.
static void holdLine(int path, uint32_t* line) {
	int factor = picture.hold[path];
	if (factor < 2) return;
	bool rgb = path && picture.coding[1] == CODING_RGB555;
	bool doubled = !rgb && (picture.coding[path] == CODING_CLUT4 || (picture.bits[path] == 2 && picture.coding[path] != CODING_DYUV));
	int period = factor * (doubled ? 1 : 2);
	for (int x = 0; x < CDI_PICTURE_WIDTH; x++) line[x] = line[x - x % period];
}

// A part weighted by a contribution factor: C = ICF * (C' - 16) + 16
static int weighted(int factor, uint32_t part) {
	return ((int) (part & 255) - 16) * factor / 63 + 16;
}

// The matte registers at one place of a line (V.5.10.1): of each set, the lowest register not yet carried
// out is looked at, and carried out when its place is this one. A command sets or clears a matte flag,
// changes a path's contribution factor, or both (Figure V.67). Guess: a factor changed here is changed
// for the rest of its line, as the flags are, and the next line begins with the loaded one again.
static void matteStep(int x, int* next, bool* flags, int* factors) {
	int sets = picture.twoMattes ? 2 : 1, each = MATTE_REGISTERS / sets;
	for (int set = 0; set < sets; set++) {
		if (next[set] >= each) continue;
		uint32_t command = picture.matte[set * each + next[set]], operation = command >> 20 & 15;
		if (!operation) {
			next[set] = each;
			continue;
		}
		if ((int) (command & 0x3ff) != x) continue;
		next[set]++;
		if (operation & 8) flags[picture.twoMattes ? set : (int) (command >> 16 & 1)] = operation & 1;
		if (operation & 4) factors[operation >> 1 & 1] = command >> 10 & 63;
	}
}

void cdiPictureLine(uint32_t* pixels, const uint32_t* external) {
	static uint32_t lines[2][CDI_PICTURE_WIDTH];
	bool rgb = picture.coding[1] == CODING_RGB555, off[2] = { false, false }, flags[2] = { false, false };
	int next[2] = { 0, 0 }, factors[2] = { picture.contribution[0], picture.contribution[1] };
	for (int path = 0; path < 2; path++) {
		uint8_t coding = picture.coding[path];
		if (path == 1 && rgb) {
			rgbLine(lines[1]);
		} else if (coding == CODING_DYUV) {
			dyuvLine(path, lines[path]);
		} else if ((coding == CODING_CLUT8 && !path) || coding == CODING_CLUT7 || (coding == CODING_CLUT7_DUAL && !path) || coding == CODING_CLUT4) {
			clutLine(path, lines[path]);
		} else {
			off[path] = true;
		}
		if (!off[path]) holdLine(path, lines[path]);
	}
	// The backdrop (Figure V.75): blue, green and red a bit each, at half or full brightness
	int level = picture.backdrop & 8 ? 235 : 125;
	uint32_t backdrop = (uint32_t) (picture.backdrop & 4 ? level : 16) << 16 | (uint32_t) (picture.backdrop & 2 ? level : 16) << 8 | (uint32_t) (picture.backdrop & 1 ? level : 16);
	int front = picture.order & 1, back = !front;
	if (!picture.external) external = NULL;
	for (int x = 0; x < CDI_PICTURE_WIDTH; x++) {
		int part[3];
		matteStep(x, next, flags, factors);
		if (external) backdrop = external[x];
		bool clearA = off[front] || transparent(front, lines[front][x], flags), clearB = off[back] || transparent(back, lines[back][x], flags);
		for (int n = 0; n < 3; n++) {
			int shift = 16 - n * 8;
			int a = clearA ? -1 : weighted(factors[front], lines[front][x] >> shift);
			int b = clearB ? -1 : weighted(factors[back], lines[back][x] >> shift);
			if (!picture.noMix) {
				// Mixed (V.5.9.1): a transparent pixel adds nothing
				part[n] = a < 0 && b < 0 ? (int) (backdrop >> shift & 255) : (a < 0 ? 16 : a) + (b < 0 ? 16 : b) - 16;
			} else {
				part[n] = a >= 0 ? a : b >= 0 ? b : (int) (backdrop >> shift & 255);
			}
			// Black is at 16 and nominal white at 235 (V.4.4.1.2)
			part[n] = clip((clip(part[n]) - 16) * 255 / 219);
		}
		pixels[x] = (uint32_t) part[0] << 16 | (uint32_t) part[1] << 8 | (uint32_t) part[2];
	}
}

size_t cdiPictureStateSize(void) { return sizeof(picture); }
void cdiPictureStateSave(uint8_t* out) { memcpy(out, &picture, sizeof(picture)); }

// Put back, with what chooses among cases held to the cases there are. (The places in memory are used
// through byteAt, which keeps them inside it.)
void cdiPictureStateLoad(const uint8_t* in) {
	memcpy(&picture, in, sizeof(picture));
	for (int path = 0; path < 2; path++) {
		picture.coding[path] &= 15;
		picture.bits[path] &= 3;
		picture.repeat[path] &= 3;
		picture.select[path] &= 3;
		picture.bank[path] &= 3;
		picture.transparency[path] &= 15;
		picture.contribution[path] &= 63;
	}
	picture.twoMattes = *(const uint8_t*) &picture.twoMattes != 0;
	picture.external = *(const uint8_t*) &picture.external != 0;
	picture.clutSelect = *(const uint8_t*) &picture.clutSelect != 0;
	picture.noMix = *(const uint8_t*) &picture.noMix != 0;
	picture.order &= 7;
	picture.backdrop &= 15;
}
