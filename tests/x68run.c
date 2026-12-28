/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// x68run ipl font frames [disk [disk]]: runs the X68000 without a screen, and says what it came to. From the environment: RAM=<MB>, FAST=1 (16.7 MHz),
// SRAM=<file> to start with, HARD=<file> a hard disk (HARDOUT=<file>: as it is at the end), PICTURE=<file>.ppm at the end, KEYS="frame:code ..." (each held for four frames), STICK="frame:value ...", CLICK="frame ...",
// MOUSE="frame:x+100y ..." (each a frame's move, eight times; x and y from -49 to 49), STATES=1 (saves, runs on, loads and runs again: the same picture and
// sound?), TRACE=1 (each fifty frames), SWAP=<frame> (the second disk goes in the first drive then), THUMBS=<file> with SHOTS, WAV=<file> (62.5 kHz), and
// PEEK=<address in hex>, 16 bytes at the end
#include "disk.h"
#include "x68k/x68k.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

static struct X68 x68;

static uint8_t* load(const char* path, size_t* size) {
	FILE* const f = fopen(path, "rb");
	if (!f) {
		fprintf(stderr, "%s doesn't open\n", path);
		exit(1);
	}
	fseek(f, 0, SEEK_END);
	*size = (size_t) ftell(f);
	rewind(f);
	uint8_t* const data = malloc(*size + 1);
	*size = fread(data, 1, *size, f);
	fclose(f);
	return data;
}

static long at(const char* name, int frame, int held) {
	const char* s = getenv(name);
	while (s && *s) {
		char* end;
		long const when = strtol(s, &end, 10);
		long const what = *end == ':' ? strtol(end + 1, &end, 0) : 1;
		if (end == s) {
			break;
		}
		if (frame >= when && frame < when + held) {
			return what;
		}
		s = end;
	}
	return 0;
}

static uint32_t crcPicture, crcSound;
static FILE* wave;               // (62.5 kHz, two channels of 16 bits, with no header)
static int loudest;
static void frame(int n) {
	memset(&x68.input, 0, sizeof(x68.input));
	long const key = at("KEYS", n, 4);
	x68.input.keys[key >> 3 & 15] |= (uint8_t) (key ? 1 << (key & 7) : 0);
	x68.input.stick[0] = (uint8_t) at("STICK", n, 8);
	x68.input.left = at("CLICK", n, 4);
	long const mouse = at("MOUSE", n, 8) + 5050, down = mouse / 100 - 50;
	x68.input.mouseX = (int) (mouse % 100 - 50), x68.input.mouseY = (int) down;
	x68RunFrame(&x68);
	static int bare = -1; // NOHASH: no checksums, for timing
	if (bare < 0) {
		bare = getenv("NOHASH") != NULL;
	}
	for (int y = 0; y < x68.height && !bare; y++) {
		crcPicture = (uint32_t) crc32(crcPicture, (const uint8_t*) (x68.picture + y * X68_WIDTH), (unsigned) x68.width * 4);
	}
	if (!bare) {
		crcSound = (uint32_t) crc32(crcSound, (const uint8_t*) x68.samples, (unsigned) x68.soundFrames * 4);
	}
	if (wave) {
		fwrite(x68.samples, 4, (size_t) x68.soundFrames, wave);
	}
	for (int i = 0; i < x68.soundFrames * 2; i++) {
		int const v = abs(x68.samples[i]);
		loudest = v > loudest ? v : loudest;
	}
}

// SHOTS="frame ...": a small picture at each, onto the end of THUMBS
static void thumb(void) {
	FILE* const f = fopen(getenv("THUMBS"), "ab");
	for (int y = 0; f && y < 136; y++) {
		for (int x = 0; x < 208; x++) {
			uint32_t const c = x68.picture[y * x68.height / 136 * X68_WIDTH + x * x68.width / 208];
			fputc((int) (c >> 16 & 255), f), fputc((int) (c >> 8 & 255), f), fputc((int) (c & 255), f);
		}
	}
	if (f) {
		fclose(f);
	}
}

int main(int argc, char** argv) {
	if (argc < 4) {
		return 2;
	}
	size_t size;
	uint8_t* const ipl = load(argv[1], &size);
	bool const okIpl = x68SetIpl(&x68, ipl, size);
	uint8_t* const font = load(argv[2], &size);
	if (!okIpl || !x68SetFont(&x68, font, size)) {
		printf("not its ROMs\n");
		return 1;
	}
	x68.alone = getenv("ALONE");
	x68.hz = getenv("FAST") ? 16666667 : 10000000;
	x68.ramSize = (uint32_t) (getenv("RAM") ? atoi(getenv("RAM")) : 2) << 20;
	if (getenv("SRAM")) {
		uint8_t* const sram = load(getenv("SRAM"), &size);
		for (size_t i = 0; i + 1 < size && i < X68_SRAM_SIZE; i += 2) {
			x68.sram[i / 2] = (uint16_t) (sram[i] << 8 | sram[i + 1]);
		}
	}
	if (getenv("HARD")) {
		x68.hard.data = load(getenv("HARD"), &size);
		x68.hard.sectors = (uint32_t) (size / 256);
		x68.hard.over = calloc(1, size / 2048 + 1);
	}
	x68Power(&x68);
	struct ArqDisk* later = NULL;
	for (int i = 4; i < argc && i < 6; i++) {
		uint8_t* const data = load(argv[i], &size);
		struct ArqDisk* const disk = x68DiskOpen(data, size);
		free(data);
		if (!disk) {
			printf("not a disk: %s\n", argv[i]);
			return 1;
		}
		if (i == 5 && getenv("SWAP")) {
			later = disk;
		} else {
			x68Insert(&x68, i - 4, disk, false);
		}
	}
	int const frames = atoi(argv[3]);
	wave = getenv("WAV") ? fopen(getenv("WAV"), "wb") : NULL;
	struct timespec a, b;
	clock_gettime(CLOCK_MONOTONIC, &a);
	for (int n = 0; n < frames; n++) {
		if (later && n == atoi(getenv("SWAP"))) {
			x68Insert(&x68, 0, later, false);
			later = NULL;
		}
		frame(n);
		if (getenv("THUMBS") && at("SHOTS", n, 1)) {
			thumb();
		}
		if (getenv("TRACE") && n % 50 == 49) {
			printf("%d pc %06X %dx%d mode %03X video %03X %04X %04X track %d phase %d dma %02X %02X %02X %02X loudest %d\n", n + 1, x68CpuPc(), x68.width, x68.height,
				x68.m.crtc[20], x68.m.video[0], x68.m.video[1], x68.m.video[2], x68.m.fdc.drives[0].cylinder, x68.m.fdc.phase, x68.m.dma[0].csr, x68.m.dma[1].csr, x68.m.dma[2].csr,
				x68.m.dma[3].csr, loudest);
		}
	}
	clock_gettime(CLOCK_MONOTONIC, &b);
	double const ms = ((double) (b.tv_sec - a.tv_sec) * 1e3 + (double) (b.tv_nsec - a.tv_nsec) / 1e6) / (frames ? frames : 1);
	int colors = 0;
	uint32_t seen[64];
	for (int i = 0; i < x68.height * X68_WIDTH && colors < 64; i++) {
		int j = 0;
		while (j < colors && seen[j] != x68.picture[i]) {
			j++;
		}
		if (j == colors && i % X68_WIDTH < x68.width) {
			seen[colors++] = x68.picture[i];
		}
	}
	printf("x68run %d frames, %.2f ms each, pc %06X, picture %08X, %d colours, sound %08X loudest %d\n", frames, ms, x68CpuPc(), crcPicture, colors, crcSound, loudest);
	if (getenv("HARD")) {
		printf("hard disk: %u writes, %u sectors kept\n", x68.hard.writes, x68.hard.kept.count);
		FILE* const f = getenv("HARDOUT") ? fopen(getenv("HARDOUT"), "wb") : NULL;
		for (uint32_t n = 0; f && n < x68.hard.sectors; n++) {
			fwrite(x68HardSector(&x68, n), 1, X68_HARD_SECTOR, f);
		}
		if (f) {
			fclose(f);
		}
	}
	printf("bus errors %u:", x68.bad);
	for (uint32_t i = x68.bad > 8 ? x68.bad - 8 : 0; i < x68.bad; i++) {
		printf(" %06X", x68.badAt[i & 7]);
	}
	printf("\n");
	if (wave) {
		fclose(wave), wave = NULL;
	}
	if (getenv("DUMP")) {
		// What's on the line DUMP, dots 100 to 131, layer by layer, and the registers behind it
		int const y = atoi(getenv("DUMP"));
		printf("crtc");
		for (int i = 0; i < 24; i++) {
			printf(" %X", x68.m.crtc[i]);
		}
		for (int i = 0; i < 4; i++) {
			const struct X68Dma* const c = &x68.m.dma[i];
			printf("\ndma %d csr %02X cer %02X dcr %02X ocr %02X scr %02X ccr %02X mtc %04X mar %06X dar %06X btc %04X bar %06X cpr %d", i, c->csr, c->cer, c->dcr, c->ocr, c->scr, c->ccr, c->mtc, c->mar, c->dar, c->btc,
				c->bar, c->cpr);
		}
		printf("\ncontrast %d shown %dx%d operation %X video %X %X %X background %X %X\ngraphics", x68.m.contrast, x68.width, x68.height, x68.m.operation, x68.m.video[0], x68.m.video[1], x68.m.video[2], x68.m.background[4], x68.m.background[8]);
		for (int i = 100; i < 132; i++) {
			printf(" %04X", x68.graphics[((y + x68.m.crtc[13]) & 511) << 9 | ((i + x68.m.crtc[12]) & 511)]);
		}
		for (int n = 0; n < 4; n++) {
			printf("\ntext %d", n);
			for (int i = 6; i < 14; i++) {
				printf(" %04X", x68.text[n][((y + x68.m.crtc[11]) & 1023) << 6 | i]);
			}
		}
		int drawn = 0, written = 0;
		for (int i = 0; i < 512 * 512; i++) {
			drawn += x68.graphics[i] != 0, written += x68.text[0][i & 0xFFFF] != 0;
		}
		printf("\n%d words of graphics aren't 0, %d of the first text plane", drawn, written / 4);
		printf("\ngraphics' colours");
		for (int i = 0; i < 16; i++) {
			printf(" %04X", x68.m.graphicPalette[i]);
		}
		printf("\ntext's colours");
		for (int i = 0; i < 16; i++) {
			printf(" %04X", x68.m.textPalette[i]);
		}
		printf("\n");
	}
	if (getenv("GRAPHICS")) {
		FILE* const f = fopen(getenv("GRAPHICS"), "wb");
		if (f) {
			fwrite(x68.graphics, 2, 512 * 512, f), fclose(f);
		}
	}
	if (getenv("PEEK")) {
		uint32_t const from = (uint32_t) strtoul(getenv("PEEK"), NULL, 16);
		printf("at %06X", from);
		for (uint32_t i = 0; i < 16 && from + i < x68.ramSize; i += 2) {
			printf(" %04X", x68.ram[(from + i) / 2]);
		}
		printf("\n");
	}
	if (getenv("PICTURE")) {
		FILE* const f = fopen(getenv("PICTURE"), "wb");
		fprintf(f, "P6 %d %d 255\n", x68.width, x68.height);
		for (int y = 0; y < x68.height; y++) {
			for (int x = 0; x < x68.width; x++) {
				uint32_t const c = x68.picture[y * X68_WIDTH + x];
				fputc((int) (c >> 16 & 255), f), fputc((int) (c >> 8 & 255), f), fputc((int) (c & 255), f);
			}
		}
		fclose(f);
	}
	if (getenv("STATES")) {
		uint8_t* const state = malloc(x68StateSize(&x68));
		uint32_t each[100][2];
		int first = -1, wrong = 0, pictures = 0;
		x68SaveState(&x68, state);
		for (int pass = 0; pass < 2; pass++) {
			for (int n = 0; n < 100; n++) {
				crcPicture = crcSound = 0;
				frame(frames + n);
				if (!pass) {
					each[n][0] = crcPicture, each[n][1] = crcSound;
				} else if (each[n][0] != crcPicture || each[n][1] != crcSound) {
					first = first < 0 ? n : first;
					wrong++;
					pictures += each[n][0] != crcPicture;
				}
			}
			if (!pass) {
				x68LoadState(&x68, state, x68StateSize(&x68));
			}
		}
		if (first < 0) {
			printf("states: same\n");
		} else {
			printf("states: DIFFERENT in %d frames from %d on, %d of them pictures (mode %03X)\n", wrong, first, pictures, x68.m.crtc[20]);
		}
	}
	return 0;
}
