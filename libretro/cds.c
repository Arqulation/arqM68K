/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cds.h"

#include "archive.h"
#include "disc.h"
#include "files.h"
#include "options.h"
#include "ami/cd.h"

#include <file/archive_file.h>
#include <file/file_path.h>
#include <lists/string_list.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ADDED_MOST = 16 };

static struct Ami* machine;                 // while it has them
static struct AmiDisc disc;
static char image[8300];                    // what cdOpen opens
static struct Archive* archive;             // that it's in, if it is
static const char* others = "";
static char added[ADDED_MOST][4096];        // and those the frontend adds
static unsigned listed, discs, chosen;
static bool lidOpen;

static void put(void) {
	amiDisc(machine, NULL);
	cdClose(&disc);
	bool const own = chosen < listed;
	if (chosen < discs && (own || added[chosen - listed][0]) && cdOpen(&disc, own ? image : added[chosen - listed], own ? (int) chosen : 0)) {
		amiDisc(machine, &disc);
	}
}

static bool setEject(bool eject) {
	if (machine && eject != lidOpen) {
		if (eject) {
			amiDisc(machine, NULL);
		} else {
			put();
		}
	}
	lidOpen = eject;
	return true;
}
static bool getEject(void) { return lidOpen; }
static unsigned getIndex(void) { return chosen; }
static bool setIndex(unsigned index) {
	if (!lidOpen || index > discs) {   // (one past the last is none)
		return false;
	}
	chosen = index;
	return true;
}
static unsigned getCount(void) { return discs; }
static bool replace(unsigned index, const struct retro_game_info* info) {
	if (index < listed || index >= discs) {
		return false;
	}
	snprintf(added[index - listed], sizeof(*added), "%s", info && info->path ? info->path : "");
	return true;
}
static bool add(void) {
	if (discs - listed >= ADDED_MOST) {
		return false;
	}
	added[discs++ - listed][0] = 0;
	return true;
}

void cdsOthers(const char* extensions) { others = extensions; }

static bool hasOthers(const char* path) {
	struct string_list* const list = file_archive_get_file_list(path, others);
	bool const some = list && list->size;
	if (list) {
		string_list_free(list);
	}
	return some;
}

static bool isImage(const char* path) {
	static const char* const kinds[] = { "cue", "chd", "ccd", "iso", "mds", "ecm" };
	for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); i++) {
		if (arqHasExtension(path, kinds[i])) {
			return true;
		}
	}
	// (One that can't be read too, for the player to be told so)
	return archiveIs(path) && !hasOthers(path);
}

bool cdsIs(const char* path) {
	if (!arqHasExtension(path, "m3u")) {
		return isImage(path);
	}
	size_t size = 0;
	char* const list = (char*) arqReadFile(path, &size);
	bool found = false;
	for (char* line = list; line && *line && !found;) {
		size_t const n = strcspn(line, "\r\n");
		char* const next = line + n + (line[n] != 0);
		line[n] = 0;
		line[strcspn(line, "|")] = 0;   // (a name for it after that)
		char whole[4096];
		int const folder = path_is_absolute(line) ? 0 : (int) (path_basename(path) - path);
		int const length = snprintf(whole, sizeof(whole), "%.*s%s", folder, path, line);
		found = *line && *line != '#' && length > 0 && (size_t) length < sizeof(whole) && isImage(whole);
		line = next;
	}
	free(list);
	return found;
}

// The image in an archive, opened as the option says: false when it can't be
static bool unpack(retro_environment_t environment, retro_log_printf_t log, const char* path) {
	const char* const how = optionValue(environment, "arq_m68k_archives");
	enum ArchiveMode const mode = !how || !strcmp(how, "In Place") ? ARCHIVE_IN_PLACE : !strcmp(how, "RAM, compressed") ? ARCHIVE_RAM_COMPRESSED :
		!strcmp(how, "Storage") ? ARCHIVE_STORAGE : ARCHIVE_RAM;
	const char* folder = NULL;
	if (mode == ARCHIVE_STORAGE && !environment(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder)) {
		folder = NULL;
	}
	char text[512];
	archive = archiveOpen(path, mode, folder, text, sizeof(text));
	if (!archive) {
		arqLoadError(environment, log, "arqM68K", "%s", text);
		return false;
	}
	snprintf(image, sizeof(image), "%s", archiveImage(archive));
	archiveDescribe(archive, text, sizeof(text));
	struct retro_message message = { text, 600 };
	environment(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
	if (log) {
		log(RETRO_LOG_INFO, "arqM68K: %s\n", text);
	}
	return true;
}

bool cdsOpen(retro_environment_t environment, retro_log_printf_t log, struct Ami* ami, const char* path) {
	static struct retro_disk_control_callback control = { setEject, getEject, getIndex, setIndex, getCount, replace, add };
	snprintf(image, sizeof(image), "%s", path);
	// (A frontend may name the file in the archive: the disc's others are in there too)
	char* const hash = strchr(image, '#');
	if (hash) {
		*hash = 0;
		if (!archiveIs(image)) {
			*hash = '#';
		}
	}
	if (archiveIs(image)) {
		char whole[sizeof(image)];
		snprintf(whole, sizeof(whole), "%s", image);
		if (!unpack(environment, log, whole)) {
			return false;
		}
	}
	if (!cdOpen(&disc, image, 0)) {
		arqLoadError(environment, log, "arqM68K", "the disc can't be read");
		cdsClose();
		return false;
	}
	int const count = arqHasExtension(image, "m3u") ? discCount(image) : 1;
	listed = discs = count > 0 ? (unsigned) count : 1;
	chosen = 0;
	lidOpen = false;
	machine = ami;
	amiDisc(ami, &disc);
	environment(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE, &control);
	return true;
}

bool cdsForCdtv(void) { return cdForCdtv(&disc); }

void cdsClose(void) {
	if (machine) {
		amiDisc(machine, NULL);
	}
	machine = NULL;
	cdClose(&disc);
	if (archive) {
		archiveClose(archive);
	}
	archive = NULL;
	listed = discs = chosen = 0;
}
