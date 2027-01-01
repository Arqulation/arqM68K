/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "computer.h"
#include "files.h"
#include "harddisk.h"
#include "options.h"
#include "st/st.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static struct St st;
static char game[64];            // the file's name, when its program is to be started
static bool driverless;          // the hard disk has no driver for TOS
static bool given;               // there's a hard disk's image

static void look(retro_environment_t environ, struct ArqDisk* disk, const char* path) {
	const char* const slash = strrchr(path, '/');
	char program[13];
	snprintf(game, sizeof(game), "%s", slash ? slash + 1 : path);
	if (!disk || optionIs(environ, "arq_m68k_st_start", "disabled") || !stStarts(disk, game, program)) {
		game[0] = 0;
	}
}

// The ST's scan code for each of the Amiga's keys, by where they are and what they're for; its Undo and Insert are the Amiga keys
static uint8_t const scan[0x68] = {
	[0x00] = 0x29, [0x01] = 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x2B, [0x0F] = 0x70,
	[0x10] = 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, [0x1D] = 0x6D, 0x6E, 0x6F,
	[0x20] = 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, [0x2D] = 0x6A, 0x6B, 0x6C,
	[0x30] = 0x60, 0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, [0x3C] = 0x71, 0x67, 0x68, 0x69,
	[0x40] = 0x39, 0x0E, 0x0F, 0x72, 0x1C, 0x01, 0x53, [0x4A] = 0x4A, [0x4C] = 0x48, 0x50, 0x4D, 0x4B,
	[0x50] = 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x63, 0x64, 0x65, 0x66, 0x4E, 0x62,
	[0x60] = 0x2A, 0x36, 0x3A, 0x1D, 0x38, 0x38, 0x61, 0x52,
};

static const struct OskKey keys[] = {
	{ "ESC", 0, 0, 3, 0, 0x45 }, { "F1", 0, 3, 3, 0, 0x50 }, { "F2", 0, 6, 3, 0, 0x51 }, { "F3", 0, 9, 3, 0, 0x52 },
	{ "F4", 0, 12, 3, 0, 0x53 }, { "F5", 0, 15, 3, 0, 0x54 }, { "F6", 0, 18, 3, 0, 0x55 }, { "F7", 0, 21, 3, 0, 0x56 },
	{ "F8", 0, 24, 3, 0, 0x57 }, { "F9", 0, 27, 3, 0, 0x58 }, { "F10", 0, 30, 4, 0, 0x59 },
	{ "`\n\4", 1, 0, 2, 0, 0x00 }, { "1\n!", 1, 2, 2, 0, 0x01 }, { "2\n@", 1, 4, 2, 0, 0x02 }, { "3\n#", 1, 6, 2, 0, 0x03 },
	{ "4\n$", 1, 8, 2, 0, 0x04 }, { "5\n%", 1, 10, 2, 0, 0x05 }, { "6\n\3", 1, 12, 2, 0, 0x06 }, { "7\n&", 1, 14, 2, 0, 0x07 },
	{ "8\n*", 1, 16, 2, 0, 0x08 }, { "9\n(", 1, 18, 2, 0, 0x09 }, { "0\n)", 1, 20, 2, 0, 0x0A }, { "-\n_", 1, 22, 2, 0, 0x0B },
	{ "=\n+", 1, 24, 2, 0, 0x0C }, { "\\\n|", 1, 26, 2, 0, 0x0D }, { "BS", 1, 28, 3, 0, 0x41 }, { "DEL", 1, 31, 3, 0, 0x46 },
	{ "TAB", 2, 0, 3, 0, 0x42 }, { "Q", 2, 3, 2, 0, 0x10 }, { "W", 2, 5, 2, 0, 0x11 }, { "E", 2, 7, 2, 0, 0x12 },
	{ "R", 2, 9, 2, 0, 0x13 }, { "T", 2, 11, 2, 0, 0x14 }, { "Y", 2, 13, 2, 0, 0x15 }, { "U", 2, 15, 2, 0, 0x16 },
	{ "I", 2, 17, 2, 0, 0x17 }, { "O", 2, 19, 2, 0, 0x18 }, { "P", 2, 21, 2, 0, 0x19 }, { "[\n\5", 2, 23, 2, 0, 0x1A },
	{ "]\n\6", 2, 25, 2, 0, 0x1B }, { "RETURN", 2, 27, 7, 0, 0x44 },
	{ "CTRL", 3, 0, 4, 0, 0x63 }, { "A", 3, 4, 2, 0, 0x20 }, { "S", 3, 6, 2, 0, 0x21 }, { "D", 3, 8, 2, 0, 0x22 },
	{ "F", 3, 10, 2, 0, 0x23 }, { "G", 3, 12, 2, 0, 0x24 }, { "H", 3, 14, 2, 0, 0x25 }, { "J", 3, 16, 2, 0, 0x26 },
	{ "K", 3, 18, 2, 0, 0x27 }, { "L", 3, 20, 2, 0, 0x28 }, { ";\n:", 3, 22, 2, 0, 0x29 }, { "'\n\"", 3, 24, 2, 0, 0x2A },
	{ "HELP", 3, 26, 4, 0, 0x5F }, { "UNDO", 3, 30, 4, 0, 0x66 },
	{ "SHIFT\n\1", 4, 0, 5, 0, 0x60 }, { "Z", 4, 5, 2, 0, 0x31 }, { "X", 4, 7, 2, 0, 0x32 }, { "C", 4, 9, 2, 0, 0x33 },
	{ "V", 4, 11, 2, 0, 0x34 }, { "B", 4, 13, 2, 0, 0x35 }, { "N", 4, 15, 2, 0, 0x36 }, { "M", 4, 17, 2, 0, 0x37 },
	{ ",\n<", 4, 19, 2, 0, 0x38 }, { ".\n>", 4, 21, 2, 0, 0x39 }, { "/\n?", 4, 23, 2, 0, 0x3A }, { "SHIFT\n\1", 4, 25, 3, 0, 0x61 },
	{ "^", 4, 28, 2, 0, 0x4C }, { "INS", 4, 30, 4, 0, 0x67 },
	{ "ALT", 5, 0, 4, 0, 0x64 }, { "SPACE", 5, 4, 18, 0, 0x40 }, { "CAPS", 5, 22, 4, 0, 0x62 }, { "{", 5, 26, 2, 0, 0x4F },
	{ "~", 5, 28, 2, 0, 0x4D }, { "}", 5, 30, 2, 0, 0x4E },
};
static const struct OskPage page = { "KEYBOARD", keys, sizeof(keys) / sizeof(*keys), "BS", "RETURN" };

// --- TOS, by what each version's header says of it whatever the file is called

enum { TOS_BEST = 1000 };

// EmuTOS, the free one, which has a hard disk's driver in it; TOS takes the disk's own, and finds nothing on one without
static bool isEmuTos(const uint8_t* d) { return !memcmp(d + 0x2C, "ETOS", 4); }

// A file's size as a ROM's: some copies have a byte or a few more at the end
static size_t romSize(size_t size) { return size % 0x10000 < 16 ? size & ~(size_t) 0xFFFF : size; }

// How well a file does as the TOS asked for (0 for any), and in which country's: 0 when it isn't one this machine can have
static int suits(const uint8_t* d, size_t size, int wanted, bool ntsc) {
	size = romSize(size);
	if ((size != 192 << 10 && size != 256 << 10 && size != 512 << 10) || d[0] != 0x60) {
		return 0;
	}
	if (isEmuTos(d)) {
		return wanted ? 0 : driverless ? TOS_BEST : 1;
	}
	if (size == 512 << 10) {
		return 0;
	}
	int const version = d[2] << 8 | d[3], country = d[0x1D] >> 1;
	uint32_t const at = (uint32_t) d[8] << 24 | (uint32_t) d[9] << 16 | (uint32_t) d[10] << 8 | d[11];
	if (at != (size == 192 << 10 ? 0xFC0000u : 0xE00000u) || version > 0x206 || (wanted && version != wanted)) {
		return 0;
	}
	// The STE's own are 1.06 and 1.62, and 2.05 and 2.06 are for any
	bool const later = version >= 0x200, its = version == 0x106 || version == 0x162;
	if (!later && its != (st.model == ST_STE)) {
		return 0;
	}
	int const age = version == 0x102 || version == 0x162 ? 40 : version == 0x104 ? 30 : version == 0x206 ? 25 : version == 0x100 ? 20 : 10;
	// English first: 0 is the United States' and 3 the United Kingdom's; the header's lowest bit is PAL
	return 100 + age * 5 + (country == 0 || country == 3 ? 50 : 0) + (!(d[0x1D] & 1) == ntsc ? 25 : 0);
}

static void lookIn(const char* folder, int wanted, bool ntsc, int* best, char* bestPath, size_t room) {
	DIR* const files = opendir(folder);
	for (const struct dirent* e; files && (e = readdir(files));) {
		char path[4096];
		struct stat about;
		int const n = snprintf(path, sizeof(path), "%s/%s", folder, e->d_name);
		if (n >= (int) sizeof(path) || stat(path, &about) || !S_ISREG(about.st_mode) || about.st_size < 192 << 10 || about.st_size >= (512 << 10) + 16) {
			continue;
		}
		uint8_t head[64];
		FILE* const f = fopen(path, "rb");
		bool const read = f && fread(head, 1, sizeof(head), f) == sizeof(head);
		if (f) {
			fclose(f);
		}
		int const suited = read ? suits(head, (size_t) about.st_size, wanted, ntsc) : 0;
		// (The same twice: the first by name, whatever order the folder's in)
		if (suited > *best || (suited && suited == *best && strcmp(path, bestPath) < 0)) {
			*best = suited;
			snprintf(bestPath, room, "%s", path);
		}
	}
	if (files) {
		closedir(files);
	}
}

static bool findTos(retro_environment_t environ, retro_log_printf_t log) {
	enum { STARTS = 0x104 };        // the first whose desktop starts a program
	const char* folder = NULL;
	if (!environ(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &folder) || !folder) {
		return false;
	}
	const char* const option = optionValue(environ, "arq_m68k_tos");
	int const wanted = option && strchr(option, '.') ? (int) strtol(option, NULL, 10) << 8 | (int) strtol(strchr(option, '.') + 1, NULL, 16) : 0;
	bool const ntsc = optionIs(environ, "arq_m68k_region", "ntsc");
	char path[4096] = "", inner[4096];
	int best = 0;
	snprintf(inner, sizeof(inner), "%s/st-tos", folder);
	if (game[0] && st.model != ST_STE && (!wanted || wanted == STARTS)) {
		lookIn(folder, STARTS, ntsc, &best, path, sizeof(path));
		lookIn(inner, STARTS, ntsc, &best, path, sizeof(path));
	}
	if (!best) {
		if (st.model != ST_STE && wanted < 0x200) {
			game[0] = 0;
		}
		lookIn(folder, wanted, ntsc, &best, path, sizeof(path));
		lookIn(inner, wanted, ntsc, &best, path, sizeof(path));
	}
	if (!best && wanted) {
		// (The version asked for isn't there, or isn't one for this model: whichever is)
		game[0] = st.model == ST_STE ? game[0] : 0;
		lookIn(folder, 0, ntsc, &best, path, sizeof(path));
		lookIn(inner, 0, ntsc, &best, path, sizeof(path));
	}
	size_t size = 0;
	uint8_t* const data = best ? arqReadFile(path, &size) : NULL;
	bool const good = data && stSetRom(&st, data, romSize(size));
	free(data);
	if (good && log) {
		log(RETRO_LOG_INFO, "arqM68K: TOS %s\n", path);
	}
	return good;
}

// --- The machine

static void readSetup(retro_environment_t environ) {
	st.model = optionIs(environ, "arq_m68k_st_model", "ste") ? ST_STE : optionIs(environ, "arq_m68k_st_model", "megast") ? ST_MEGA : ST_ST;
	const char* const ram = optionValue(environ, "arq_m68k_st_memory");
	int const kb = ram ? atoi(ram) : 0;
	st.ramSize = (uint32_t) (kb == 512 || kb == 2048 || kb == 4096 ? kb : 1024) << 10;
	st.mono = optionIs(environ, "arq_m68k_st_monitor", "mono");
}

static void put16le(uint8_t* p, unsigned v) { p[0] = (uint8_t) v, p[1] = (uint8_t) (v >> 8); }
static void put32be(uint8_t* p, uint32_t v) { p[0] = (uint8_t) (v >> 24), p[1] = (uint8_t) (v >> 16), p[2] = (uint8_t) (v >> 8), p[3] = (uint8_t) v; }

// Whether a hard disk's first sector is one TOS starts, by its driver's sum
static bool starts(const uint8_t* sector) {
	unsigned sum = 0;
	for (unsigned i = 0; i < 512; i += 2) {
		sum += (unsigned) (sector[i] << 8 | sector[i + 1]);
	}
	return (sum & 0xFFFF) == 0x1234;
}

static uint8_t const hardMark[8] = { 'a', 'r', 'q', 'S', 'T', 0, 'h', 1 };
static bool itsHard(const uint8_t* data, size_t size);

// A new hard disk: one empty partition of 15 MB, as the first TOS has none past 16. Only what's written on it is kept, for whatever's
// started, under a name of its own. (That goes by the sum of what's here, so this can't change.)
static void newHard(retro_environment_t environ, retro_log_printf_t log) {
	enum { START = 2, SECTORS = 30000, FAT = 80, ROOT = 256 };
	size_t const size = (START + SECTORS) * 512;
	uint8_t* const disk = calloc(1, size);
	if (!disk) {
		return;
	}
	put32be(disk + 0x1C2, START + SECTORS);
	memcpy(disk + 0x1C6, "\1GEM", 4);
	put32be(disk + 0x1CA, START);
	put32be(disk + 0x1CE, SECTORS);
	uint8_t* const b = disk + START * 512;
	put16le(b + 11, 512);
	b[13] = 2;                   // sectors to a cluster
	put16le(b + 14, 1);          // before the first table
	b[16] = 2;                   // tables
	put16le(b + 17, ROOT);
	put16le(b + 19, SECTORS);
	b[21] = 0xF8;
	put16le(b + 22, FAT);
	for (int i = 0; i < 2; i++) {
		memcpy(b + (1 + FAT * i) * 512, "\xF8\xFF\xFF\xFF", 4);
	}
	struct retro_game_info const its = { .path = "arqM68K ST hard disk.hdf", .data = disk, .size = size };
	if (hardOpen(environ, log, &its, 0, &st.hard[0], hardMark, itsHard, "a new hard disk can't be made")) {
		uint8_t first[512];
		for (uint32_t i = 0; i < 512 / HARD_BLOCK; i++) {
			memcpy(first + i * HARD_BLOCK, hardBlock(&st.hard[0], i), HARD_BLOCK);
		}
		// (It may have been given a driver)
		driverless = !starts(first);
		game[0] = 0;
	}
	given = false;
	free(disk);
}

static bool start(retro_environment_t environ, retro_log_printf_t log, int64_t time) {
	readSetup(environ);
	if (!given && optionIs(environ, "arq_m68k_st_hard", "new")) {
		newHard(environ, log);
	}
	if (!findTos(environ, log)) {
		hardClose(0, &st.hard[0]);
		arqLoadError(environ, log, "arqM68K", "the Atari ST's TOS (tos102uk.img, say; the STE's is tos162uk.img) isn't in the system folder");
		return false;
	}
	// (Whoever chose a TOS may be about to give the disk its driver)
	const char* const chosen = optionValue(environ, "arq_m68k_tos");
	if (st.hard[0].data && driverless && !isEmuTos(st.rom) && !(chosen && strchr(chosen, '.'))) {
		struct retro_message const m = { "The ST's hard disk needs EmuTOS (etos512k.img) in the system folder, or a driver", 400 };
		environ(RETRO_ENVIRONMENT_SET_MESSAGE, (void*) &m);
	}
	st.disks[0] = st.disks[1] = NULL;
	st.startTime = time;
	stPower(&st);
	return true;
}

static void stop(void) {
	game[0] = 0;
	driverless = given = st.locks = false;
	for (unsigned i = 0; i < ST_HARDS; i++) {
		hardClose(i, &st.hard[i]);
	}
}
// Atari's table of partitions, or a PC's, in the first sector
static bool itsHard(const uint8_t* data, size_t size) {
	bool its = size >= 512 && data[510] == 0x55 && data[511] == 0xAA;
	for (unsigned i = 0; size >= 512 && i < 4; i++) {
		const uint8_t* const p = data + 0x1C6 + i * 12;
		its |= p[0] & 1 && (!memcmp(p + 1, "GEM", 3) || !memcmp(p + 1, "BGM", 3) || !memcmp(p + 1, "XGM", 3));
	}
	driverless = its && !starts(data);
	given = its;
	return its;
}

static bool hard(retro_environment_t environ, retro_log_printf_t log, const struct retro_game_info* game, unsigned which) {
	return hardOpen(environ, log, game, which, &st.hard[which], hardMark, itsHard, "this isn't an Atari ST's hard disk");
}

static void reset(void) { stReset(&st); }
static void insert(unsigned drive, struct ArqDisk* disk) {
	if (drive < 2) {
		stInsert(&st, (int) drive, disk, false);
		// (Only the disk it was started with)
		if (!drive && disk && game[0]) {
			stStart(&st, game);
			game[0] = 0;
		}
	}
}
static unsigned drives(retro_environment_t environ) { return optionIs(environ, "arq_m68k_drives", "1") ? 1 : 2; }

static struct ArqDisk* openDisk(const uint8_t* data, size_t size, const char* name) {
	(void) name;
	size_t unpacked = 0;
	st.locks |= stLocks(data, size);
	uint8_t* const sectors = stMsaUnpack(data, size, &unpacked);
	struct ArqDisk* const disk = sectors ? arqDiskOpen(sectors, unpacked) : arqDiskOpen(data, size);
	free(sectors);
	return disk;
}
static const struct DisksKind disks = { openDisk, arqDiskClose, arqDiskChanged, arqDiskChangesSize, arqDiskChangesMost, arqDiskChangesSave, arqDiskChangesLoad };

// Two sides of 80 tracks of nine sectors, with its two tables of what's free and an empty directory
static const uint8_t* blank(size_t* size) {
	static uint8_t disk[1440 * 512];
	static uint8_t const boot[] = { 0xE9, 0, 'S', 'a', 'v', 'e', ' ', ' ', 1, 2, 3, 0, 2, 2, 1, 0, 2, 0x70, 0, 0xA0, 5, 0xF9, 3, 0, 9, 0, 2, 0, 0, 0 };
	memcpy(disk, boot, sizeof(boot));
	for (int i = 0; i < 2; i++) {
		memcpy(disk + (1 + 3 * i) * 512, "\xF9\xFF\xFF", 3);
	}
	*size = sizeof(disk);
	return disk;
}

static bool sixty(void) { return !st.mono && st.m.sixty; }

// Where the light gun points. Atari has the position in low resolution's dots, half as many in high resolution's width; that it's
// from the display's own corner is a guess. Out in the border it keeps what it last saw
static void aim(const struct Held* held) {
	bool const fast = sixty();
	struct StInput* const in = &st.input;
	static uint16_t lastX, lastY;
	int const dot = held->gunX * st.width >> 16, row = held->gunY * st.height >> 16;
	int const x = st.mono ? dot / 4 : (dot - (fast ? 88 : 96)) / 2, y = st.mono ? row : row - (fast ? 20 : 29);
	if (held->gunSees && dot >= (st.mono ? 0 : fast ? 88 : 96) && y >= 0 && x < (st.mono ? 160 : 320) && y < (st.mono ? 400 : 200)) {
		lastX = (uint16_t) x, lastY = (uint16_t) y;
	}
	in->gun = held->gun, in->gunTrigger = held->gunTrigger;
	in->gunX = lastX, in->gunY = lastY;
}

static void run(const struct Held* held) {
	struct StInput* const in = &st.input;
	static const struct { uint8_t id, line; } lines[] = {
		{ RETRO_DEVICE_ID_JOYPAD_UP, 1 }, { RETRO_DEVICE_ID_JOYPAD_DOWN, 2 }, { RETRO_DEVICE_ID_JOYPAD_LEFT, 4 },
		{ RETRO_DEVICE_ID_JOYPAD_RIGHT, 8 }, { RETRO_DEVICE_ID_JOYPAD_A, 0x80 }, { RETRO_DEVICE_ID_JOYPAD_B, 0x80 },
	};
	bool const wasStick = in->stick0;
	memset(in, 0, sizeof(*in));
	for (unsigned n = 0; n < sizeof(scan); n++) {
		if (held->keys[n >> 3] >> (n & 7) & 1 && scan[n]) {
			in->keys[scan[n] >> 3] |= (uint8_t) (1u << (scan[n] & 7));
		}
	}
	for (unsigned port = 0; port < 2; port++) {
		for (unsigned i = 0; i < sizeof(lines) / sizeof(*lines); i++) {
			in->stick[!port] |= held->pads[port][lines[i].id] ? lines[i].line : 0;
		}
	}
	bool const mouse = held->mouseX || held->mouseY || held->left || held->right;
	in->stick0 = held->joystick || (!held->mouse && (in->stick[0] || (wasStick && !mouse)));
	memcpy(in->pads, held->jaguar, sizeof(in->pads));
	in->paddles = held->paddles;
	memcpy(in->paddle, held->paddle, sizeof(in->paddle));
	memcpy(in->paddleButtons, held->paddleButtons, sizeof(in->paddleButtons));
	aim(held);
	in->mouseX = held->mouseX, in->mouseY = held->mouseY;
	in->left = held->left, in->right = held->right;
	stRunFrame(&st);
	for (unsigned i = 0; i < ST_HARDS; i++) {
		if (st.hard[i].data) {
			hardFrame(i, &st.hard[i]);
		}
	}
}

static bool extraPorts(void) { return st.model == ST_STE; }
static bool turning(void) { return st.m.fdc.busy || st.m.hard.state; }
static const uint32_t* picture(unsigned* width, unsigned* height, unsigned* stride) {
	*width = (unsigned) st.width, *height = (unsigned) st.height, *stride = ST_WIDTH;
	return st.picture;
}
static const int16_t* sound(size_t* frames) {
	*frames = (size_t) st.soundFrames;
	return st.samples;
}

static void info(struct retro_system_av_info* info) {
	bool const fast = sixty();
	info->geometry.base_width = st.mono ? 640 : ST_WIDTH;
	info->geometry.base_height = st.mono ? 400 : fast ? 240 : 274;
	info->geometry.max_width = ST_WIDTH;
	info->geometry.max_height = ST_HEIGHT;
	// A medium-resolution dot is 16.04 MHz, two to a line's height; square ones are 14.75 and 12.2727
	info->geometry.aspect_ratio = st.mono ? 1.6f : (float) (ST_WIDTH * (fast ? 12.2727 : 14.75) / (ST_HZ * 2e-6) / (info->geometry.base_height * 2));
	info->timing.fps = stFps(&st);
	info->timing.sample_rate = ST_SOUND_HZ;
}

static size_t stateSize(void) { return stStateSize(&st); }
static bool save(void* out) { return stSaveState(&st, out); }
static bool load(const void* in, size_t size) { return stLoadState(&st, in, size); }
static void* ram(size_t* size) {
	*size = st.ramSize;
	return st.ram;
}

static unsigned timing(void) { return sixty() ? 60 : 50; }

const struct Computer atari = { "an Atari ST", &disks, &page, { "Fire", "Fire" }, look, start, itsHard, hard, ST_HARDS, stop, reset, insert, blank, drives, run, turning, picture, sound,
	info, timing, sixty, stateSize, save, load, ram, NULL, extraPorts };
