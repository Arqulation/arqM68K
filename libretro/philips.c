/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CD-i, which takes a disc and no ROM: the system's calls are answered by the machine itself (cdi/rtos.c)
#include "computer.h"
#include "files.h"
#include "cdi/machine.h"
#include "cdi/picture.h"
#include "cdi/sound.h"
#include "disc.h"

#include <stdio.h>
#include <string.h>

enum {
	FIELD = 15000000 / CDI_FIELDS_A_SECOND,   // the processor's clocks in a field
	PAD_SPEED = 4,                            // the pointer's pixels a field with a direction held: this core's own
	SOUND_MOST = 2048,
};

static char image[4096];
static struct Disc* disc;
static uint32_t pixels[CDI_PICTURE_WIDTH * CDI_PICTURE_LINES];
static int16_t samples[SOUND_MOST * 2];
static int frames;

// (The disc is opened at the start: this is only told where it is)
static void look(retro_environment_t environ, struct ArqDisk* disk, const char* path) {
	(void) environ, (void) disk;
	snprintf(image, sizeof(image), "%s", path);
}

static void stop(void) {
	if (disc) {
		discClose(disc);
	}
	disc = NULL;
}

static bool start(retro_environment_t environ, retro_log_printf_t log, int64_t time) {
	(void) time;
	stop();
	disc = discOpen(image);
	if (!disc) {
		arqLoadError(environ, log, "arqM68K", "the disc can't be read");
		return false;
	}
	cdiPower();
	cdiRtosCartridge(!optionIs(environ, "arq_m68k_cdi_cartridge", "disabled"));
	if (!cdiRtosStart(disc, NULL)) {
		arqLoadError(environ, log, "arqM68K", "this CD-i disc has no program the machine can start");
		stop();
		return false;
	}
	frames = 0;
	return true;
}

// (The battery RAM outlasts it)
static void reset(void) {
	static uint8_t battery[8192];
	size_t size;
	if (disc) {
		memcpy(battery, cdiRtosKept(&size), sizeof(battery));
		cdiPower();
		cdiRtosStart(disc, NULL);
		memcpy(cdiRtosKept(&size), battery, sizeof(battery));
	}
}

static void insert(unsigned drive, struct ArqDisk* disk) { (void) drive, (void) disk; }
static const uint8_t* blank(size_t* size) {
	*size = 0;
	return NULL;
}
static unsigned drives(retro_environment_t environ) {
	(void) environ;
	return 1;
}

// A field: the pad's directions and the mouse move the pointer, A or the left button is its first button
// and B or the right one its second
static void run(const struct Held* held) {
	const bool* const pad = held->pads[0];
	int const x = (pad[RETRO_DEVICE_ID_JOYPAD_RIGHT] - pad[RETRO_DEVICE_ID_JOYPAD_LEFT]) * PAD_SPEED + held->mouseX;
	int const y = (pad[RETRO_DEVICE_ID_JOYPAD_DOWN] - pad[RETRO_DEVICE_ID_JOYPAD_UP]) * PAD_SPEED + held->mouseY;
	cdiRtosPointer(x, y, (pad[RETRO_DEVICE_ID_JOYPAD_A] || held->left ? 1u : 0u) | (pad[RETRO_DEVICE_ID_JOYPAD_B] || held->right ? 2u : 0u));
	// A program that ends leaves a player at its own start screen, from where the disc is played again:
	// here the disc starts again at once
	if (cdiRun(FIELD) == CDI_STOPPED) reset();
	cdiRtosPicture(pixels);
	frames = cdiSoundTake(samples, SOUND_MOST);
}

static bool turning(void) { return false; }
static const uint32_t* picture(unsigned* width, unsigned* height, unsigned* stride) {
	*width = CDI_PICTURE_WIDTH, *height = CDI_PICTURE_LINES, *stride = CDI_PICTURE_WIDTH;
	return pixels;
}
static const int16_t* sound(size_t* count) {
	*count = (size_t) frames;
	return samples;
}
static bool sixty(void) { return true; }
static unsigned timing(void) { return CDI_FIELDS_A_SECOND; }

static void info(struct retro_system_av_info* info) {
	info->geometry.base_width = info->geometry.max_width = CDI_PICTURE_WIDTH;
	info->geometry.base_height = info->geometry.max_height = CDI_PICTURE_LINES;
	info->geometry.aspect_ratio = 4.0f / 3.0f;
	info->timing.fps = CDI_FIELDS_A_SECOND;
	info->timing.sample_rate = CDI_SOUND_RATE;
}

static size_t stateSize(void) { return cdiStateSize(); }
static bool save(void* out) { return cdiSaveState(out); }
static bool load(const void* in, size_t size) { return cdiLoadState(in, size); }
static void* ram(size_t* size) {
	*size = CDI_RAM_SIZE;
	return cdiRam;
}

static void* kept(size_t* size) { return cdiRtosKept(size); }

const struct Computer philips = { "a CD-i", NULL, NULL, { "Button 1", "Button 2" }, look, start, NULL, NULL, 0, stop, reset, insert, blank, drives, run, turning, picture, sound,
	info, timing, sixty, stateSize, save, load, ram, kept };
