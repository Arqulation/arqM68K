/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: cdirun <disc image> [clocks [memory file [picture file [clocks between pictures [pad [sound file [state at]]]]]]]
// Starts the disc's program and runs it for so many of the processor's clocks (15 million, a second,
// when not said), printing every system call it makes, and why it stopped with the registers then. The
// memory file gets the memory as the program left it, and the picture file the picture then, as a PPM
// with each line twice. A file named - isn't written. With clocks between pictures, one is written each
// time so many have gone by, with its number before the file's ending (0 for none). The pad is what is
// held from when, as fields and letters: 600:1,610:,900:R,960: holds button 1 for ten fields from the
// 600th and right for sixty from the 900th. U, D, L and R move the pointer 4 pixels a field, a speed that
// is this runner's own; 1 and 2 are the buttons. The sound file gets all that was heard, as a WAV.
// With a last number, nothing else is done but this: the disc is run for so many clocks, a save state
// is made, two seconds more are run, the state is put back and they are run again, and it says whether
// the memory, the picture and the sound came out the same.
#include "cdi/machine.h"
#include "cdi/picture.h"
#include "cdi/sound.h"

#include "disc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print(const char* line) {
	printf("  %s\n", line);
}

// A WAV file's first 44 bytes, for so many bytes of 16 bit stereo at the sound's rate.
static const uint8_t* wavHeader(uint32_t bytes) {
	static uint8_t header[44];
	static const uint32_t longs[][2] = { { 4, 36 }, { 16, 16 }, { 24, CDI_SOUND_RATE }, { 28, CDI_SOUND_RATE * 4 }, { 40, 0 } };
	memcpy(header, "RIFF\0\0\0\0WAVEfmt ", 16);
	memcpy(header + 36, "data", 4);
	header[20] = 1;
	header[22] = 2;
	header[32] = 4;
	header[34] = 16;
	for (int n = 0; n < 5; n++) {
		uint32_t value = longs[n][1] + (n == 0 || n == 4 ? bytes : 0);
		for (int i = 0; i < 4; i++) header[longs[n][0] + (uint32_t) i] = (uint8_t) (value >> (i * 8));
	}
	return header;
}

// The picture as it is now, to the file named, or to that name with a number before its ending.
static void writePicture(const char* name, int number) {
	static uint32_t pixels[CDI_PICTURE_WIDTH * CDI_PICTURE_LINES];
	char numbered[512];
	const char* dot = strrchr(name, '.');
	if (!strcmp(name, "-")) return;
	if (number >= 0) {
		snprintf(numbered, sizeof(numbered), "%.*s-%03d%s", (int) (dot ? dot - name : (long) strlen(name)), name, number, dot ? dot : "");
		name = numbered;
	}
	cdiRtosPicture(pixels);
	FILE* f = fopen(name, "wb");
	if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", CDI_PICTURE_WIDTH, CDI_PICTURE_LINES * 2);
	for (int y = 0; y < CDI_PICTURE_LINES * 2; y++) {
		for (int x = 0; x < CDI_PICTURE_WIDTH; x++) {
			uint32_t pixel = pixels[(y / 2) * CDI_PICTURE_WIDTH + x];
			fputc((int) (pixel >> 16 & 255), f);
			fputc((int) (pixel >> 8 & 255), f);
			fputc((int) (pixel & 255), f);
		}
	}
	fclose(f);
}

int main(int argc, char** argv) {
	if (argc < 2) {
		fprintf(stderr, "cdirun <disc image> [clocks [memory file [picture file]]]\n");
		return 2;
	}
	struct Disc* d = discOpen(argv[1]);
	if (!d) {
		fprintf(stderr, "%s can't be opened\n", argv[1]);
		return 1;
	}
	printf("%s\n", argv[1]);
	cdiPower();
	// (CDI_NO_CARTRIDGE in the environment: a player without the Digital Video cartridge)
	cdiRtosCartridge(!getenv("CDI_NO_CARTRIDGE"));
	if (!cdiRtosStart(d, print)) {
		printf("  no program that loads\n");
		return 1;
	}
	static const char* const whys[] = { "ran its time", "stopped by the system", "exception", "halted" };
	if (argc > 8) {
		static int16_t pairs[2][8192];
		static uint32_t pixels[2][CDI_PICTURE_WIDTH * CDI_PICTURE_LINES];
		static uint8_t memory[CDI_RAM_SIZE];
		int counts[2];
		cdiRun(strtoull(argv[8], NULL, 0));
		while (cdiSoundTake(pairs[0], 4096)) {}
		uint8_t* const state = malloc(cdiStateSize());
		bool same = state && cdiSaveState(state);
		for (int pass = 0; same && pass < 2; pass++) {
			if (pass && !cdiLoadState(state, cdiStateSize())) {
				same = false;
				break;
			}
			cdiRun(30000000);
			cdiRtosPicture(pixels[pass]);
			counts[pass] = cdiSoundTake(pairs[pass], 4096);
			if (!pass) memcpy(memory, cdiRam, sizeof(memory));
			static int16_t rest[4096];
			while (cdiSoundTake(rest, 2048)) {}
		}
		if (same) {
			// What came out otherwise, if anything did: the first byte of memory that differs, the picture, the sound
			size_t at = 0;
			while (at < sizeof(memory) && memory[at] == cdiRam[at]) at++;
			if (at < sizeof(memory)) printf("  memory differs from %06zx\n", at);
			if (memcmp(pixels[0], pixels[1], sizeof(pixels[0]))) printf("  the picture differs\n");
			if (counts[0] != counts[1] || memcmp(pairs[0], pairs[1], (size_t) counts[0] * 4)) printf("  the sound differs\n");
		}
		same = same && !memcmp(memory, cdiRam, sizeof(memory)) && !memcmp(pixels[0], pixels[1], sizeof(pixels[0])) && counts[0] == counts[1] && !memcmp(pairs[0], pairs[1], (size_t) counts[0] * 4);
		printf("  a save state of %zu bytes at %llu clocks %s\n", cdiStateSize(), (unsigned long long) strtoull(argv[8], NULL, 0), same ? "replays the same" : "DIFFERS when replayed");
		free(state);
		discClose(d);
		return same ? 0 : 1;
	}
	uint64_t clocks = argc > 2 ? strtoull(argv[2], NULL, 0) : 15000000, between = argc > 5 ? strtoull(argv[5], NULL, 0) : 0;
	const char* pad = argc > 6 ? argv[6] : "";
	enum { FIELD = 15000000 / CDI_FIELDS_A_SECOND, SPEED = 4 };
	int why = CDI_RAN, number = 0;
	char held[8] = "";
	uint64_t nextPicture = between;
	FILE* wav = argc > 7 ? fopen(argv[7], "wb") : NULL;
	uint32_t wavBytes = 0;
	if (wav) fwrite(wavHeader(0), 1, 44, wav);
	for (uint64_t field = 0; why == CDI_RAN && cdiClock() < clocks; field++) {
		// The next entry of the pad's list, when its field has come
		while (*pad && strtoull(pad, NULL, 10) <= field) {
			const char* letters = strchr(pad, ':');
			size_t length = letters ? strcspn(++letters, ",") : 0;
			snprintf(held, sizeof(held), "%.*s", (int) (length < sizeof(held) ? length : sizeof(held) - 1), letters ? letters : "");
			pad += strcspn(pad, ",");
			if (*pad) pad++;
		}
		cdiRtosPointer(((strchr(held, 'R') != NULL) - (strchr(held, 'L') != NULL)) * SPEED, ((strchr(held, 'D') != NULL) - (strchr(held, 'U') != NULL)) * SPEED,
			(strchr(held, '1') ? 1u : 0u) | (strchr(held, '2') ? 2u : 0u));
		why = cdiRun(clocks - cdiClock() < FIELD ? clocks - cdiClock() : FIELD);
		static int16_t pairs[4096];
		for (int count; (count = cdiSoundTake(pairs, 2048)) > 0;) {
			if (!wav) continue;
			for (int n = 0; n < count * 2; n++) {
				fputc(pairs[n] & 255, wav);
				fputc(pairs[n] >> 8 & 255, wav);
			}
			wavBytes += (uint32_t) count * 4;
		}
		if (between && cdiClock() >= nextPicture) {
			writePicture(argv[4], number++);
			nextPicture += between;
		}
	}
	if (wav) {
		rewind(wav);
		fwrite(wavHeader(wavBytes), 1, 44, wav);
		fclose(wav);
	}
	printf("  %s", whys[why]);
	if (why == CDI_EXCEPTION) {
		printf(" %d", cdiStopVector());
		if (cdiStopVector() == 2 || cdiStopVector() == 3) {
			// The long frame: the instruction's address, the address it couldn't reach, and its first words
			uint32_t frame = cdiReg(15), at = cdiRead32(frame + 2);
			printf(" reaching %08x from %06x (%04x %04x %04x %04x)", (unsigned) cdiRead32(frame + 20), (unsigned) at, (unsigned) cdiRead16(at),
				(unsigned) cdiRead16(at + 2), (unsigned) cdiRead16(at + 4), (unsigned) cdiRead16(at + 6));
		}
	}
	printf(" after %llu clocks, pc=%06x\n ", (unsigned long long) cdiClock(), (unsigned) cdiPc());
	for (int n = 0; n < 16; n++) printf(" %c%d=%08x%s", n < 8 ? 'd' : 'a', n & 7, (unsigned) cdiReg(n), n == 7 ? "\n " : "");
	// The user stack's top, where a routine's return address and arguments are
	printf("\n  usp=%08x:", (unsigned) cdiUsp());
	for (uint32_t n = 0; n < 48 && cdiUsp() + n + 4 <= CDI_RAM_SIZE; n += 4) printf(" %08x", (unsigned) cdiRead32(cdiUsp() + n));
	printf("\n");
	if (argc > 3 && strcmp(argv[3], "-")) {
		// The memory as the program left it, for reading its code
		FILE* f = fopen(argv[3], "wb");
		if (f) {
			fwrite(cdiRam, 1, CDI_RAM_SIZE, f);
			fclose(f);
		}
	}
	if (argc > 4) writePicture(argv[4], -1);

	discClose(d);
	return 0;
}
