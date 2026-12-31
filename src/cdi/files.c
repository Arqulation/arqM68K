/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cdi/files.h"

#include "disc.h"

#include <ctype.h>
#include <string.h>

// A Mode 2 sector: 12 bytes of sync, 4 of header, the subheader twice (file, channel, submode, coding),
// then 2048 bytes of data in Form 1.
enum { SUBMODE = 18, SECTOR_DATA = 24, SECTOR_SIZE = 2048 };
enum { SUBMODE_VIDEO = 0x02, SUBMODE_AUDIO = 0x04, SUBMODE_DATA = 0x08, SUBMODE_FORM2 = 0x20 };

static uint32_t be32(const uint8_t* p) {
	return (uint32_t) p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

uint32_t cdiRootDirectory(struct Disc* d, const struct CdiLabel* label) {
	// The path table's first record is the root's: the name's length, the extended attribute record's, and
	// the directory's sector.
	uint8_t raw[2352 + 96];
	discReadRaw(d, (int32_t) label->pathTable, raw);
	return be32(raw + SECTOR_DATA + 2);
}

// A directory record: its length, the extended attribute record's length, the file's sector at 6 and size
// at 14, its flags at 25, the name's length at 32 and the name from 33, padded to an even place, then the
// owner (4 bytes), the attributes (2), two reserved and the file number.
bool cdiDirectoryEntry(struct Disc* d, uint32_t directory, int index, struct CdiFile* file) {
	uint8_t raw[2352 + 96];
	uint32_t size = SECTOR_SIZE;
	int record = 0;
	for (uint32_t sector = 0; sector * SECTOR_SIZE < size; sector++) {
		discReadRaw(d, (int32_t) (directory + sector), raw);
		const uint8_t* data = raw + SECTOR_DATA;
		for (uint32_t at = 0; at + 34 <= SECTOR_SIZE && data[at]; at += data[at]) {
			const uint8_t* r = data + at;
			if (at + r[0] > SECTOR_SIZE || r[0] < 34u + r[32]) {
				return false;
			}
			if (record == 0) {
				size = be32(r + 14);  // the directory's own record says how long it is
			}
			if (record++ - 2 != index) {
				continue;
			}
			uint32_t length = r[32] < sizeof(file->name) ? r[32] : sizeof(file->name) - 1;
			memcpy(file->name, r + 33, length);
			file->name[length] = 0;
			file->sector = be32(r + 6);
			file->size = be32(r + 14);
			file->flags = r[25];
			uint32_t after = 33 + r[32] + !(r[32] & 1);
			file->attributes = 0;
			file->number = 0;
			if (after + 10 <= r[0]) {
				file->attributes = (uint16_t) (r[after + 4] << 8 | r[after + 5]);
				file->number = r[after + 8];
			}
			return true;
		}
	}
	return false;
}

static bool sameName(const char* a, const char* b, size_t length) {
	for (size_t i = 0; i < length; i++) {
		if (tolower((unsigned char) a[i]) != tolower((unsigned char) b[i])) return false;
	}
	return !a[length];
}

bool cdiFindFile(struct Disc* d, const struct CdiLabel* label, const char* path, struct CdiFile* file) {
	uint32_t directory = cdiRootDirectory(d, label);
	for (;;) {
		while (*path == '/') path++;
		size_t length = strcspn(path, "/");
		if (!length) return false;
		bool found = false;
		for (int index = 0; cdiDirectoryEntry(d, directory, index, file); index++) {
			if (sameName(file->name, path, length)) {
				found = true;
				break;
			}
		}
		if (!found) return false;
		path += length;
		if (!*path) return true;
		if (!(file->attributes >> 8 & CDI_FILE_DIRECTORY)) return false;
		directory = file->sector;
	}
}

uint32_t cdiReadFile(struct Disc* d, const struct CdiFile* file, uint32_t offset, uint8_t* to, uint32_t size) {
	uint8_t raw[2352 + 96];
	uint32_t done = 0, place = 0;
	if (offset >= file->size) return 0;
	if (size > file->size - offset) size = file->size - offset;
	// The file's size counts its data sectors alone, so they are counted off from its first sector on.
	for (uint32_t sector = file->sector; done < size && sector < file->sector + 0x100000; sector++) {
		discReadRaw(d, (int32_t) sector, raw);
		// Its data sectors are marked so; a file laid out for seeking has empty ones between them.
		if ((raw[SUBMODE] & (SUBMODE_VIDEO | SUBMODE_AUDIO | SUBMODE_DATA | SUBMODE_FORM2)) != SUBMODE_DATA) continue;
		if (place + SECTOR_SIZE > offset) {
			uint32_t from = offset > place ? offset - place : 0;
			uint32_t count = SECTOR_SIZE - from < size - done ? SECTOR_SIZE - from : size - done;
			memcpy(to + done, raw + SECTOR_DATA + from, count);
			done += count;
			offset += count;
		}
		place += SECTOR_SIZE;
	}
	return done;
}
