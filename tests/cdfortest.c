/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// cdfortest: the machine a CD is for, on small images made here: a CD-i disc label, an ISO 9660 disc with
// and without the CDTV's trademark, a disc of music, and a file that isn't there.
#include "cdfor.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { SECTOR = 2352, SECTORS = 32 };

static int checks, failures;

static void check(const char* what, long long got, long long want) {
	checks++;
	if (got != want) {
		printf("%s: %lld, not %lld\n", what, got, want);
		failures++;
	}
}

static uint8_t image[SECTORS][SECTOR];

// Every sector's sync and header, in the mode given; returns where sector 16's data is
static uint8_t* blank(int mode) {
	memset(image, 0, sizeof(image));
	for (int n = 0; n < SECTORS; n++) {
		int const frame = n + 150;
		memset(image[n] + 1, 0xff, 10);
		image[n][12] = (uint8_t) (frame / 4500 / 10 << 4 | frame / 4500 % 10);
		image[n][13] = (uint8_t) (frame / 75 % 60 / 10 << 4 | frame / 75 % 60 % 10);
		image[n][14] = (uint8_t) (frame % 75 / 10 << 4 | frame % 75 % 10);
		image[n][15] = (uint8_t) mode;
	}
	return image[16] + (mode == 2 ? 24 : 16);
}

static enum CdFor made(const char* track) {
	FILE* f = fopen("cdfortest.bin", "wb");
	if (f) {
		fwrite(image, 1, sizeof(image), f);
		fclose(f);
	}
	f = fopen("cdfortest.cue", "w");
	if (f) {
		fprintf(f, "FILE \"cdfortest.bin\" BINARY\n  TRACK 01 %s\n    INDEX 01 00:00:00\n", track);
		fclose(f);
	}
	enum CdFor const machine = cdFor("cdfortest.cue");
	remove("cdfortest.bin");
	remove("cdfortest.cue");
	return machine;
}

int main(void) {
	check("no file", cdFor("cdfortest-none.cue"), CD_FOR_NONE);

	uint8_t* p = blank(2);
	p[0] = 1;
	memcpy(p + 1, "CD-I ", 5);
	check("a CD-i disc label", made("MODE2/2352"), CD_FOR_CDI);

	// The same bytes in a Mode 1 sector aren't one
	p = blank(1);
	p[0] = 1;
	memcpy(p + 1, "CD-I ", 5);
	check("the label's words in Mode 1", made("MODE1/2352"), CD_FOR_CD32);

	p = blank(1);
	p[0] = 1;
	memcpy(p + 1, "CD001", 5);
	check("an ISO 9660 disc", made("MODE1/2352"), CD_FOR_CD32);

	// The CDTV's: the application's part of the descriptor says where the trademark is, and the root folder,
	// in sector 18, has the file
	p[884] = 'T';
	p[885] = 'M';
	p[887] = 4;
	p[888] = 1;
	p[158] = 18;
	p[167] = 8;   // 2048 bytes
	check("the trademark's place without its file", made("MODE1/2352"), CD_FOR_CD32);
	uint8_t* const folder = image[18] + 16;
	folder[0] = 40;
	folder[32] = 7;
	memcpy(folder + 33, "CDTV.TM", 7);
	check("a CDTV disc", made("MODE1/2352"), CD_FOR_CDTV);

	blank(1);
	check("music only", made("AUDIO"), CD_FOR_CD32);

	printf("%d checks, %d failed\n", checks, failures);
	return failures != 0;
}
