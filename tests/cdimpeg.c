/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
// cdimpeg <disc image> <first sector> <sectors> <folder> [a picture kept of every so many, or 0 to list the sectors]
// Decodes the MPEG video in a stretch of a disc's sectors and writes its pictures to the folder as
// 0000.ppm and on, with the MPEG sound stream beside them as sound.mp2 and, decoded, as sound.pcm (16 bits,
// left and right, the low byte first). Says how many of each kind of
// sector and picture it came upon.
#include "cdi/mpegsound.h"
#include "cdi/mpegvideo.h"

#include "disc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t clip(int value) {
	return (uint8_t) (value < 0 ? 0 : value > 255 ? 255 : value);
}

static void writePicture(const char* folder, int number) {
	const uint8_t *y, *cb, *cr;
	int width, height;
	if (!cdiMpegVideoShown(&y, &cb, &cr, &width, &height)) return;
	char name[512];
	snprintf(name, sizeof(name), "%s/%04d.ppm", folder, number);
	FILE* f = fopen(name, "wb");
	if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", width, height);
	for (int row = 0; row < height; row++) {
		for (int x = 0; x < width; x++) {
			int const luma = (y[row * CDI_MPEG_WIDTH + x] - 16) * 1164;
			int const u = cb[(row / 2) * (CDI_MPEG_WIDTH / 2) + x / 2] - 128, v = cr[(row / 2) * (CDI_MPEG_WIDTH / 2) + x / 2] - 128;
			uint8_t const rgb[3] = { clip((luma + 1596 * v + 500) / 1000), clip((luma - 392 * u - 813 * v + 500) / 1000), clip((luma + 2017 * u + 500) / 1000) };
			fwrite(rgb, 1, 3, f);
		}
	}
	fclose(f);
}

int main(int argc, char** argv) {
	if (argc < 5) {
		fprintf(stderr, "cdimpeg <disc image> <first sector> <sectors> <folder> [a picture kept of every so many]\n");
		return 2;
	}
	struct Disc* d = discOpen(argv[1]);
	if (!d) {
		fprintf(stderr, "%s can't be opened\n", argv[1]);
		return 1;
	}
	int const first = atoi(argv[2]), count = atoi(argv[3]), every = argc > 5 ? atoi(argv[5]) : 1;
	char name[512];
	snprintf(name, sizeof(name), "%s/sound.mp2", argv[4]);
	FILE* sound = fopen(name, "wb");
	snprintf(name, sizeof(name), "%s/sound.pcm", argv[4]);
	FILE* decoded = fopen(name, "wb");
	cdiMpegVideoPower();
	cdiMpegSoundPower();
	int frames = 0, soundRate = 0;
	int sectors = 0, videoPackets = 0, soundPackets = 0, pictures = 0, kinds[8] = { 0 };
	for (int n = 0; n < count; n++) {
		uint8_t raw[2352 + 96];
		discReadRaw(d, first + n, raw);
		// With 0 for how many pictures to keep, the sectors' subheaders are listed and nothing is decoded
		if (!every) {
			printf("%d: file %u, channel %u, submode %02x, coding %02x\n", first + n, raw[16], raw[17], raw[18], raw[19]);
			continue;
		}
		// Form 2 sectors that are neither CD-i sound nor empty, with a pack at their start
		if (!(raw[18] & 0x20) || memcmp(raw + 24, "\0\0\1\xba", 4)) continue;
		sectors++;
		const uint8_t* const data = raw + 24;
		// The pack's header is 12 bytes; then packets, each a start code, a length and its header
		for (int at = 12; at + 6 <= 2324;) {
			if (data[at] || data[at + 1] || data[at + 2] != 1) break;
			int const id = data[at + 3], length = data[at + 4] << 8 | data[at + 5];
			int from = at + 6, end = at + 6 + length;
			if (end > 2324) break;
			if (id >= 0xc0 && id <= 0xef) {
				while (from < end && data[from] == 0xff) from++;
				if (from < end && data[from] >> 6 == 1) from += 2;
				if (from < end && data[from] >> 4 == 2) from += 5;
				else if (from < end && data[from] >> 4 == 3) from += 10;
				else from++;
				if (from > end) from = end;
				if (id >= 0xe0) {
					videoPackets++;
					cdiMpegVideoData(data + from, (size_t) (end - from));
				} else {
					soundPackets++;
					if (sound) fwrite(data + from, 1, (size_t) (end - from), sound);
					cdiMpegSoundData(data + from, (size_t) (end - from));
					static int16_t pairs[CDI_MPEG_SOUND_FRAME * 2];
					uint32_t header;
					for (int count; (count = cdiMpegSoundFrame(pairs, &soundRate, &header)) != 0;) {
						frames++;
						for (int i = 0; decoded && i < count * 2; i++) {
							fputc(pairs[i] & 255, decoded);
							fputc(pairs[i] >> 8 & 255, decoded);
						}
					}
				}
			}
			at = end;
		}
		for (int events; (events = cdiMpegVideoPicture()) != 0;) {
			if (!(events & CDI_MPEG_PICTURE)) continue;
			if (every && pictures % every == 0) writePicture(argv[4], pictures / every);
			pictures++;
			for (int bit = 0; bit < 5; bit++) kinds[bit] += events >> bit & 1;
		}
	}
	if (sound) fclose(sound);
	if (decoded) fclose(decoded);
	printf("%d sound frames at %d samples a second\n", frames, soundRate);
	printf("%d sectors with packs, %d video packets, %d sound packets\n", sectors, videoPackets, soundPackets);
	printf("%d pictures, %d groups, %d sequence headers; %d.%03d pictures a second; %u bytes left\n", pictures, kinds[1], kinds[2],
		cdiMpegVideoRate() / 1000, cdiMpegVideoRate() % 1000, (unsigned) cdiMpegVideoWaiting());
	discClose(d);
	return 0;
}
