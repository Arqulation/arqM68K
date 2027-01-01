/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// strun tos frames [disk [disk]]: runs the ST without a screen, and says what it came to. From the environment: MONO=1, RAM=<KB>, MODEL=1 (Mega ST) or 2 (STE),
// PICTURE=<file>.ppm at the end, KEYS="frame:scancode ..." (each held for four frames), STICK="frame:value ...", CLICK="frame ...", MOUSE="frame:x+100y ..." (each a frame's move, eight times; x and y from -49 to 49),
// STATES=1 (saves, runs on, loads and runs again: the same picture and sound?), TRACE=1 (each fifty frames),
// SWAP=<frame> (the second disk goes in the first drive then), THUMBS=<file> with SHOTS, WAV=<file>, PEEK=<address in hex>, 16 bytes at the end,
// and HARD=<file> a hard disk (HARDOUT=<file>: as it is at the end), and HARD2 and HARDOUT2 a second
#include "disk.h"
#include "st/st.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

static struct St st;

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
static FILE* wave;               // (48 kHz, two channels of 16 bits, with no header)
static int loudest;
static void frame(int n) {
	memset(&st.input, 0, sizeof(st.input));
	long const key = at("KEYS", n, 4);
	st.input.keys[key >> 3 & 15] |= (uint8_t) (key ? 1 << (key & 7) : 0);
	st.input.stick[1] = (uint8_t) at("STICK", n, 8);
	// PADS="frame:0x3412...": port A's pad's four rows, a byte each, the first the lowest; port B's has them a row on
	uint32_t const pads = (uint32_t) at("PADS", n, 8);
	for (int i = 0; i < 4; i++) {
		st.input.pads[0][i] = st.input.pads[1][(i + 1) & 3] = (uint8_t) (pads >> i * 8);
	}
	// PADDLES="frame:0x12345678...": the first port's X and Y, then the second's, with the first's X's button and the
	// second's Y's held. GUN="frame:0x123045...": where it points, X then Y, with its trigger pulled
	uint32_t const turned = (uint32_t) at("PADDLES", n, 8), aim = (uint32_t) at("GUN", n, 8);
	st.input.paddles = turned != 0;
	for (int i = 0; i < 4; i++) {
		st.input.paddle[i >> 1][i & 1] = (uint8_t) (turned >> (24 - i * 8));
	}
	st.input.paddleButtons[0] = 1, st.input.paddleButtons[1] = 2;
	st.input.gun = st.input.gunTrigger = aim != 0;
	st.input.gunX = aim >> 12 & 1023, st.input.gunY = aim & 1023;
	st.input.left = at("CLICK", n, 4);
	long const mouse = at("MOUSE", n, 8) + 5050, down = mouse / 100 - 50;
	st.input.mouseX = (int) (mouse % 100 - 50), st.input.mouseY = (int) down;
	stRunFrame(&st);
	for (int y = 0; y < st.height; y++) {
		crcPicture = (uint32_t) crc32(crcPicture, (const uint8_t*) (st.picture + y * ST_WIDTH), (unsigned) st.width * 4);
	}
	crcSound = (uint32_t) crc32(crcSound, (const uint8_t*) st.samples, (unsigned) st.soundFrames * 4);
	if (wave) {
		fwrite(st.samples, 4, (size_t) st.soundFrames, wave);
	}
	for (int i = 0; i < st.soundFrames * 2; i++) {
		int const v = abs(st.samples[i]);
		loudest = v > loudest ? v : loudest;
	}
}

// SHOTS="frame ...": a small picture at each, onto the end of THUMBS
static void thumb(void) {
	FILE* const f = fopen(getenv("THUMBS"), "ab");
	for (int y = 0; f && y < 136; y++) {
		for (int x = 0; x < 208; x++) {
			uint32_t const c = st.picture[y * st.height / 136 * ST_WIDTH + x * st.width / 208];
			fputc((int) (c >> 16 & 255), f), fputc((int) (c >> 8 & 255), f), fputc((int) (c & 255), f);
		}
	}
	if (f) {
		fclose(f);
	}
}

int main(int argc, char** argv) {
	if (argc < 3) {
		return 2;
	}
	size_t size;
	uint8_t* const rom = load(argv[1], &size);
	if (!stSetRom(&st, rom, size)) {
		printf("not a TOS\n");
		return 1;
	}
	st.mono = getenv("MONO") != NULL;
	st.model = getenv("MODEL") ? (enum StModel) (atoi(getenv("MODEL")) % 3) : ST_ST;
	st.ramSize = (uint32_t) (getenv("RAM") ? atoi(getenv("RAM")) : 1024) << 10;
	static const char* const hards[ST_HARDS] = { "HARD", "HARD2" };
	static const char* const hardsOut[ST_HARDS] = { "HARDOUT", "HARDOUT2" };
	for (int i = 0; i < ST_HARDS; i++) {
		struct Hard* const h = &st.hard[i];
		if (getenv(hards[i])) {
			h->data = load(getenv(hards[i]), &size);
			h->blocks = (uint32_t) (size / HARD_BLOCK);
			h->over = calloc(1, h->blocks / 8 + 1);
		}
	}
	stPower(&st);
	struct ArqDisk* later = NULL;
	for (int i = 3; i < argc && i < 5; i++) {
		uint8_t* const data = load(argv[i], &size);
		size_t unpacked = 0;
		st.locks |= stLocks(data, size);
		uint8_t* const sectors = stMsaUnpack(data, size, &unpacked);
		struct ArqDisk* const disk = sectors ? arqDiskOpen(sectors, unpacked) : arqDiskOpen(data, size);
		free(sectors);
		if (!disk) {
			printf("not a disk: %s\n", argv[i]);
			return 1;
		}
		if (i == 4 && getenv("SWAP")) {
			later = disk;
		} else {
			stInsert(&st, i - 3, disk, false);
		}
	}
	if (getenv("START")) {
		char name[13] = "";
		bool const finds = stStarts(st.disks[0], getenv("START"), name);
		printf("starts %d %s\n", finds && stStart(&st, getenv("START")), name);
	}
	int const frames = atoi(argv[2]);
	wave = getenv("WAV") ? fopen(getenv("WAV"), "wb") : NULL;
	struct timespec a, b;
	clock_gettime(CLOCK_MONOTONIC, &a);
	for (int n = 0; n < frames; n++) {
		if (later && n == atoi(getenv("SWAP"))) {
			stInsert(&st, 0, later, false);
			later = NULL;
		}
		frame(n);
		if (getenv("THUMBS") && at("SHOTS", n, 1)) {
			thumb();
		}
		if (getenv("TRACE") && n % 50 == 49) {
			printf("%d pc %06X line %d shift %d sync %d base %02X%02X track %d busy %d dma %06X loudest %d\n", n + 1, stCpuPc(), st.m.line, st.m.shift, st.m.sync, st.m.baseHigh,
				st.m.baseMid, st.m.fdc.cylinder[0], st.m.fdc.busy, st.m.dmaAt, loudest);
		}
	}
	clock_gettime(CLOCK_MONOTONIC, &b);
	double const ms = ((double) (b.tv_sec - a.tv_sec) * 1e3 + (double) (b.tv_nsec - a.tv_nsec) / 1e6) / (frames ? frames : 1);
	int colors = 0;
	uint32_t seen[64];
	for (int i = 0; i < st.height * ST_WIDTH && colors < 64; i++) {
		int j = 0;
		while (j < colors && seen[j] != st.picture[i]) {
			j++;
		}
		if (j == colors && i % ST_WIDTH < st.width) {
			seen[colors++] = st.picture[i];
		}
	}
	printf("strun %d frames, %.2f ms each, pc %06X, picture %08X, %d colours, sound %08X loudest %d\n", frames, ms, stCpuPc(), crcPicture, colors, crcSound, loudest);
	if (wave) {
		fclose(wave), wave = NULL;
	}
	for (int i = 0; i < ST_HARDS; i++) {
		const struct Hard* const h = &st.hard[i];
		if (!h->data) {
			continue;
		}
		printf("hard disk: %u writes, %u blocks kept\n", h->writes, h->kept.count);
		FILE* const f = getenv(hardsOut[i]) ? fopen(getenv(hardsOut[i]), "wb") : NULL;
		for (uint32_t n = 0; f && n < h->blocks; n++) {
			fwrite(hardBlock(h, n), 1, HARD_BLOCK, f);
		}
		if (f) {
			fclose(f);
		}
	}
	if (getenv("PEEK")) {
		uint32_t const from = (uint32_t) strtoul(getenv("PEEK"), NULL, 16);
		printf("at %06X", from);
		for (uint32_t i = 0; i < 16 && from + i < st.ramSize; i++) {
			printf(" %02X", st.ram[from + i]);
		}
		printf("\n");
	}
	int blits = 0;
	for (int i = 0; i < 64; i++) {
		blits += st.m.blitter.r[i] != 0;
	}
	if (st.model != ST_ST) {
		printf("blitter's registers in use %d\n", blits);
	}
	if (getenv("PICTURE")) {
		FILE* const f = fopen(getenv("PICTURE"), "wb");
		fprintf(f, "P6 %d %d 255\n", st.width, st.height);
		for (int y = 0; y < st.height; y++) {
			for (int x = 0; x < st.width; x++) {
				uint32_t const c = st.picture[y * ST_WIDTH + x];
				fputc((int) (c >> 16 & 255), f), fputc((int) (c >> 8 & 255), f), fputc((int) (c & 255), f);
			}
		}
		fclose(f);
	}
	if (getenv("STATES")) {
		uint8_t* const state = malloc(stStateSize(&st));
		uint32_t was[2];
		stSaveState(&st, state);
		for (int pass = 0; pass < 2; pass++) {
			crcPicture = crcSound = 0;
			for (int n = 0; n < 100; n++) {
				frame(frames + n);
			}
			if (!pass) {
				was[0] = crcPicture, was[1] = crcSound;
				stLoadState(&st, state, stStateSize(&st));
			}
		}
		printf("states: %s\n", was[0] == crcPicture && was[1] == crcSound ? "same" : "DIFFERENT");
	}
	return 0;
}
