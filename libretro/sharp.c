/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "computer.h"
#include "files.h"
#include "options.h"
#include "x68k/x68k.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct X68 x68;

// The X68000's code for each of the Amiga's keys, by where they are and what they're for: its option keys are the Amiga keys, its
// kana and input-mode keys aren't needed
static uint8_t const codes[0x68] = {
	[0x00] = 0x0D, [0x01] = 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, [0x0F] = 0x4F,
	[0x10] = 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, [0x1D] = 0x4B, 0x4C, 0x4D,
	[0x20] = 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, [0x2D] = 0x47, 0x48, 0x49,
	[0x30] = 0x34, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x32, 0x33, [0x3C] = 0x51, 0x43, 0x44, 0x45,
	[0x40] = 0x35, 0x0F, 0x10, 0x4E, 0x1D, 0x01, 0x37, [0x4A] = 0x42, [0x4C] = 0x3C, 0x3E, 0x3D, 0x3B,
	[0x50] = 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x29, 0x3F, 0x40, 0x41, 0x46, 0x54,
	[0x60] = 0x70, 0x70, 0x5D, 0x71, 0x55, 0x56, 0x72, 0x73,
};

static const struct OskKey keys[] = {
	{ "ESC", 0, 0, 3, 0, 0x45 }, { "F1", 0, 3, 3, 0, 0x50 }, { "F2", 0, 6, 3, 0, 0x51 }, { "F3", 0, 9, 3, 0, 0x52 },
	{ "F4", 0, 12, 3, 0, 0x53 }, { "F5", 0, 15, 3, 0, 0x54 }, { "F6", 0, 18, 3, 0, 0x55 }, { "F7", 0, 21, 3, 0, 0x56 },
	{ "F8", 0, 24, 3, 0, 0x57 }, { "F9", 0, 27, 3, 0, 0x58 }, { "F10", 0, 30, 4, 0, 0x59 },
	{ "1", 1, 0, 2, 0, 0x01 }, { "2", 1, 2, 2, 0, 0x02 }, { "3", 1, 4, 2, 0, 0x03 }, { "4", 1, 6, 2, 0, 0x04 },
	{ "5", 1, 8, 2, 0, 0x05 }, { "6", 1, 10, 2, 0, 0x06 }, { "7", 1, 12, 2, 0, 0x07 }, { "8", 1, 14, 2, 0, 0x08 },
	{ "9", 1, 16, 2, 0, 0x09 }, { "0", 1, 18, 2, 0, 0x0A }, { "-", 1, 20, 2, 0, 0x0B }, { "HAT", 1, 22, 3, 0, 0x0C },
	{ "YEN", 1, 25, 3, 0, 0x0D }, { "BS", 1, 28, 3, 0, 0x41 }, { "DEL", 1, 31, 3, 0, 0x46 },
	{ "TAB", 2, 0, 3, 0, 0x42 }, { "Q", 2, 3, 2, 0, 0x10 }, { "W", 2, 5, 2, 0, 0x11 }, { "E", 2, 7, 2, 0, 0x12 },
	{ "R", 2, 9, 2, 0, 0x13 }, { "T", 2, 11, 2, 0, 0x14 }, { "Y", 2, 13, 2, 0, 0x15 }, { "U", 2, 15, 2, 0, 0x16 },
	{ "I", 2, 17, 2, 0, 0x17 }, { "O", 2, 19, 2, 0, 0x18 }, { "P", 2, 21, 2, 0, 0x19 }, { "@", 2, 23, 2, 0, 0x1A },
	{ "[", 2, 25, 2, 0, 0x1B }, { "RETURN", 2, 27, 7, 0, 0x44 },
	{ "CTRL", 3, 0, 4, 0, 0x63 }, { "A", 3, 4, 2, 0, 0x20 }, { "S", 3, 6, 2, 0, 0x21 }, { "D", 3, 8, 2, 0, 0x22 },
	{ "F", 3, 10, 2, 0, 0x23 }, { "G", 3, 12, 2, 0, 0x24 }, { "H", 3, 14, 2, 0, 0x25 }, { "J", 3, 16, 2, 0, 0x26 },
	{ "K", 3, 18, 2, 0, 0x27 }, { "L", 3, 20, 2, 0, 0x28 }, { ";", 3, 22, 2, 0, 0x29 }, { ":", 3, 24, 2, 0, 0x2A },
	{ "]", 3, 26, 2, 0, 0x5A }, { "HELP", 3, 28, 3, 0, 0x5F }, { "CLR", 3, 31, 3, 0, 0x5B },
	{ "SHIFT", 4, 0, 5, 0, 0x60 }, { "Z", 4, 5, 2, 0, 0x31 }, { "X", 4, 7, 2, 0, 0x32 }, { "C", 4, 9, 2, 0, 0x33 },
	{ "V", 4, 11, 2, 0, 0x34 }, { "B", 4, 13, 2, 0, 0x35 }, { "N", 4, 15, 2, 0, 0x36 }, { "M", 4, 17, 2, 0, 0x37 },
	{ ",", 4, 19, 2, 0, 0x38 }, { ".", 4, 21, 2, 0, 0x39 }, { "/", 4, 23, 2, 0, 0x3A }, { "_", 4, 25, 3, 0, 0x30 },
	{ "^", 4, 28, 2, 0, 0x4C }, { "OPT1", 4, 30, 4, 0, 0x66 },
	{ "XF1", 5, 0, 3, 0, 0x64 }, { "XF2", 5, 3, 3, 0, 0x65 }, { "SPACE", 5, 6, 12, 0, 0x40 }, { "CAPS", 5, 18, 4, 0, 0x62 },
	{ "OPT2", 5, 22, 4, 0, 0x67 }, { "{", 5, 26, 2, 0, 0x4F }, { "~", 5, 28, 2, 0, 0x4D }, { "}", 5, 30, 2, 0, 0x4E },
};
static const struct OskPage page = { "KEYBOARD", keys, sizeof(keys) / sizeof(*keys) };

// --- Its two ROMs, in the system folder's keropi or beside it

static bool find(const char* folder, const char* name, bool (*use)(struct X68* x, const uint8_t* data, size_t size)) {
	static const char* const places[] = { "keropi/", "" };
	for (unsigned i = 0; i < 2; i++) {
		char path[4096];
		size_t size = 0;
		int const n = snprintf(path, sizeof(path), "%s/%s%s", folder, places[i], name);
		uint8_t* const data = n < (int) sizeof(path) ? arqReadFile(path, &size) : NULL;
		bool const good = data && use(&x68, data, size);
		free(data);
		if (good) {
			return true;
		}
	}
	return false;
}

static bool start(retro_environment_t environ, retro_log_printf_t log, int64_t time) {
	const char* folder = NULL;
	bool const has = environ(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &folder) && folder;
	bool const ipl = has && find(folder, "iplrom.dat", x68SetIpl);
	if (!ipl || !find(folder, "cgrom.dat", x68SetFont)) {
		arqLoadError(environ, log, "arqM68K", "the X68000's %s isn't in the system folder (or its keropi folder)", ipl ? "cgrom.dat" : "iplrom.dat");
		return false;
	}
	const char* const ram = optionValue(environ, "arq_m68k_x68_memory");
	int const mb = ram ? atoi(ram) : 0;
	x68.ramSize = (uint32_t) (mb == 1 || mb == 4 || mb == 8 || mb == 12 ? mb : 2) << 20;
	x68.hz = optionIs(environ, "arq_m68k_x68_clock", "16") ? 16666667 : 10000000;
	x68.disks[0] = x68.disks[1] = NULL;
	x68.startTime = time;
	memset(x68.sram, 0, sizeof(x68.sram));   // (the frontend puts back what it kept)
	x68Power(&x68);
	return true;
}

// --- A hard disk, and what's written on it, which is kept in the save folder: the disk's mark, how many sectors, their numbers and then what they hold

enum { HARD_HEAD = 16 };
static uint8_t const hardMark[8] = { 'a', 'r', 'q', 'X', '6', '8', 'h', 1 };
static char hardPath[4096];
static uint32_t hardSeen, hardSaved;
static int hardQuiet;

static uint32_t get32(const uint8_t* p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }
static void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t) (v >> 24), p[1] = (uint8_t) (v >> 16), p[2] = (uint8_t) (v >> 8), p[3] = (uint8_t) v; }

static bool past(uint32_t n) { return x68.hard.over[n >> 3] >> (n & 7) & 1; }

static void hardKeep(retro_log_printf_t log) {
	const struct X68Hard* const h = &x68.hard;
	hardSaved = h->writes;
	size_t count = h->kept.count;
	for (uint32_t n = 0; n < h->sectors; n++) {
		count += past(n);
	}
	size_t const size = HARD_HEAD + count * (4 + X68_HARD_SECTOR);
	uint8_t* const out = hardPath[0] ? malloc(size) : NULL;
	if (!out) {
		return;
	}
	memcpy(out, hardMark, 8);
	put32(out + 8, (uint32_t) h->kept.disk);
	put32(out + 12, (uint32_t) count);
	uint8_t* p = out + HARD_HEAD;
	for (uint32_t i = 0; i < h->kept.count + h->sectors; i++) {
		uint32_t const n = i < h->kept.count ? h->kept.at[i] : i - h->kept.count;
		if (i < h->kept.count || past(n)) {
			put32(p, n);
			memcpy(p + 4, i < h->kept.count ? h->kept.data[i] : h->data + (size_t) n * X68_HARD_SECTOR, X68_HARD_SECTOR);
			p += 4 + X68_HARD_SECTOR;
		}
	}
	keptWrite(log, hardPath, out, size);
	free(out);
}

static retro_log_printf_t hardLog;

// Once a second has gone by without a write
static void hardFrame(void) {
	if (x68.hard.writes != hardSeen) {
		hardSeen = x68.hard.writes;
		hardQuiet = 0;
	} else if (x68.hard.writes != hardSaved && ++hardQuiet == 55) {
		hardKeep(hardLog);
	}
}

static void hardClose(void) {
	if (x68.hard.data && x68.hard.writes != hardSaved) {
		hardKeep(hardLog);
	}
	free(x68.hard.data);
	free(x68.hard.over);
	memset(&x68.hard, 0, sizeof(x68.hard));
}

static bool hard(retro_environment_t environ, retro_log_printf_t log, const struct retro_game_info* game) {
	struct X68Hard* const h = &x68.hard;
	size_t size = game->size;
	hardLog = log;
	if (game->data) {
		h->data = malloc(size ? size : 1);
		if (h->data) {
			memcpy(h->data, game->data, size);
		}
	} else {
		h->data = arqReadFile(game->path, &size);
	}
	h->sectors = h->data ? (uint32_t) (size / X68_HARD_SECTOR) : 0;
	h->over = calloc(1, h->sectors / 8 + 1);
	// (Its table of partitions; the controller's commands reach no further than 21 bits' worth of sectors)
	if (!h->over || size < 0x800 || h->sectors > 1u << 21 || memcmp(h->data + 0x400, "X68K", 4)) {
		hardClose();
		arqLoadError(environ, log, "arqM68K", "this isn't an X68000's SASI hard disk, the only .hdf it can read");
		return false;
	}
	uint32_t sum = 0x811C9DC5;
	for (size_t i = 0; i < size; i++) {
		sum = (sum ^ h->data[i]) * 0x01000193;
	}
	h->kept.disk = sum;
	size_t had = 0;
	uint8_t* const old = keptPath(environ, game->path, "hdsaves", hardPath, sizeof(hardPath)) ? arqReadFile(hardPath, &had) : NULL;
	if (old && (had < HARD_HEAD || memcmp(old, hardMark, 8) || get32(old + 8) != sum)) {
		// (Another disk's, of the same name: it stays as it is)
		if (log) {
			log(RETRO_LOG_ERROR, "arqM68K: %s is another disk's, so nothing's kept of this one\n", hardPath);
		}
		hardPath[0] = 0;
	} else if (old) {
		uint32_t const count = get32(old + 12);
		const uint8_t* p = old + HARD_HEAD;
		for (uint32_t i = 0; i < count && (size_t) (old + had - p) >= 4 + X68_HARD_SECTOR; i++, p += 4 + X68_HARD_SECTOR) {
			if (get32(p) < h->sectors) {
				x68HardStore(&x68, get32(p), p + 4);
			}
		}
	}
	free(old);
	hardSeen = hardSaved = h->writes;
	hardQuiet = 0;
	return true;
}

static void stop(void) {
	x68VideoEnd();
	hardClose();
}
static void reset(void) { x68Reset(&x68); }
static void insert(unsigned drive, struct ArqDisk* disk) {
	if (drive < 2) {
		x68Insert(&x68, (int) drive, disk, false);
	}
}
// (Most games want their second disk in the second drive)
static unsigned drives(retro_environment_t environ) {
	(void) environ;
	return 2;
}

static struct ArqDisk* openDisk(const uint8_t* data, size_t size, const char* name) {
	(void) name;
	return x68DiskOpen(data, size);
}
static const struct DisksKind disks = { openDisk, arqDiskClose, arqDiskChanged, arqDiskChangesSize, arqDiskChangesMost, arqDiskChangesSave, arqDiskChangesLoad };

// 77 cylinders of eight sectors of 1 KB a side, with its two tables of what's free and an empty directory
static const uint8_t* blank(size_t* size) {
	static uint8_t disk[X68_XDF_SIZE];
	static uint8_t const boot[] = { 0x60, 0x3C, 'S', 'a', 'v', 'e', ' ', ' ', ' ', ' ', ' ', 0, 4, 1, 1, 0, 2, 0xC0, 0, 0xD0, 4, 0xFE, 2, 0, 8, 0, 2, 0, 0, 0 };
	memcpy(disk, boot, sizeof(boot));
	memcpy(disk + 1024, "\xFE\xFF\xFF", 3);
	memcpy(disk + 3 * 1024, "\xFE\xFF\xFF", 3);
	*size = sizeof(disk);
	return disk;
}

static void run(const struct Held* held) {
	struct X68Input* const in = &x68.input;
	static const struct { uint8_t id, line; } lines[] = {
		{ RETRO_DEVICE_ID_JOYPAD_UP, 1 }, { RETRO_DEVICE_ID_JOYPAD_DOWN, 2 }, { RETRO_DEVICE_ID_JOYPAD_LEFT, 4 },
		{ RETRO_DEVICE_ID_JOYPAD_RIGHT, 8 }, { RETRO_DEVICE_ID_JOYPAD_A, 0x20 }, { RETRO_DEVICE_ID_JOYPAD_B, 0x40 },
	};
	memset(in, 0, sizeof(*in));
	for (unsigned n = 0; n < sizeof(codes); n++) {
		if (held->keys[n >> 3] >> (n & 7) & 1 && codes[n]) {
			in->keys[codes[n] >> 3] |= (uint8_t) (1u << (codes[n] & 7));
		}
	}
	for (unsigned port = 0; port < 2; port++) {
		for (unsigned i = 0; i < sizeof(lines) / sizeof(*lines); i++) {
			in->stick[port] |= held->pads[port][lines[i].id] ? lines[i].line : 0;
		}
	}
	in->mouseX = held->mouseX, in->mouseY = held->mouseY;
	in->left = held->left, in->right = held->right;
	x68RunFrame(&x68);
	if (x68.hard.data) {
		hardFrame();
	}
}

static bool turning(void) { return x68.m.fdc.phase || x68.m.sasi.phase; }
static const uint32_t* picture(unsigned* width, unsigned* height, unsigned* stride) {
	*width = x68.width > 0 ? (unsigned) x68.width : 256, *height = x68.height > 0 ? (unsigned) x68.height : 256, *stride = X68_WIDTH;
	return x68.picture;
}
static const int16_t* sound(size_t* frames) {
	*frames = (size_t) x68.soundFrames;
	return x68.samples;
}
static unsigned timing(void) { return (unsigned) (x68Fps(&x68) * 100); }
static bool sixty(void) { return true; }

static void info(struct retro_system_av_info* info) {
	info->geometry.base_width = 768;
	info->geometry.base_height = 512;
	info->geometry.max_width = X68_WIDTH;
	info->geometry.max_height = X68_HEIGHT;
	info->geometry.aspect_ratio = 4.0f / 3;
	info->timing.fps = x68Fps(&x68);
	info->timing.sample_rate = X68_SOUND_HZ;
}

static size_t stateSize(void) { return x68StateSize(&x68); }
static bool save(void* out) { return x68SaveState(&x68, out); }
static bool load(const void* in, size_t size) { return x68LoadState(&x68, in, size); }
static void* ram(size_t* size) {
	*size = x68.ramSize;
	return x68.ram;
}
static void* kept(size_t* size) {
	*size = sizeof(x68.sram);
	return x68.sram;
}

const struct Computer sharp = { "an X68000", &disks, &page, { "Button A", "Button B" }, NULL, start, hard, stop, reset, insert, blank, drives, run, turning, picture, sound,
	info, timing, sixty, stateSize, save, load, ram, kept };
