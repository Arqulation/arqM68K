/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Starting the program of a disk that has nothing on it to start by itself. TOS 1.04's desktop starts the one that a "#Z" line of
// DESKTOP.INF names, so this makes such a file, and the few sectors that hold it, or say where it is, are given in place of the
// disk's own as they're read. That ends with the first of the program itself, and the disk isn't changed.
#include "st.h"
#include "disk.h"

#include <stdio.h>
#include <string.h>

struct Reader {
	struct ArqDisk* disk;
	unsigned perTrack, heads, perCluster, fat, fatSize, root, rootSize, data;
};

struct Found {
	char name[13];
	unsigned cluster, sector, at;   // its first, and where in the root folder it's listed
	uint32_t size;
};

// One sector of nothing but its bits: false when the track has none of that number
static bool readSector(struct ArqDisk* disk, unsigned cylinder, unsigned head, unsigned sector, uint8_t* out) {
	const struct ArqDiskTrack* const t = arqDiskTrack(disk, cylinder, head);
	if (!t || !t->count) {
		return false;
	}
	uint64_t seen = 0;
	bool wanted = false;
	for (uint32_t i = 0; i < t->count * 2; i++) {
		uint32_t const at = i % t->count;
		seen = seen << 1 | (t->cells[at >> 3] >> (~at & 7) & 1);
		if ((seen & 0xFFFFFFFFFFFFu) != 0x448944894489u) {
			continue;
		}
		uint8_t bytes[513];
		unsigned most = 5;
		for (unsigned n = 0; n < most; n++) {
			unsigned v = 0;
			for (unsigned b = 0; b < 8; b++) {
				uint32_t const cell = (i + 2 + n * 16 + b * 2) % t->count;
				v = v << 1 | (t->cells[cell >> 3] >> (~cell & 7) & 1);
			}
			bytes[n] = (uint8_t) v;
			most = !n && v == 0xFB && wanted ? sizeof(bytes) : most;
		}
		if (bytes[0] == 0xFE) {
			wanted = bytes[1] == cylinder && bytes[3] == sector && bytes[4] == 2;
		} else if (most == sizeof(bytes)) {
			memcpy(out, bytes + 1, 512);
			return true;
		}
	}
	return false;
}

static void place(const struct Reader* r, unsigned n, struct StSector* s) {
	s->cylinder = (uint8_t) (n / (r->perTrack * r->heads));
	s->head = (uint8_t) (n / r->perTrack % r->heads);
	s->sector = (uint8_t) (n % r->perTrack + 1);
}

static bool readAt(const struct Reader* r, unsigned n, struct StSector* s) {
	place(r, n, s);
	return readSector(r->disk, s->cylinder, s->head, s->sector, s->bytes);
}

// Whether its first sector and its AUTO folder leave it to the desktop, and it's laid out as TOS does
static bool open(struct Reader* r, struct ArqDisk* disk) {
	struct StSector s;
	const uint8_t* const b = s.bytes;
	r->disk = disk;
	if (!readSector(disk, 0, 0, 1, s.bytes)) {
		return false;
	}
	unsigned sum = 0;
	for (int i = 0; i < 512; i += 2) {
		sum += (unsigned) b[i] << 8 | b[i + 1];
	}
	r->perTrack = b[24], r->heads = b[26], r->perCluster = b[13];
	r->fat = b[14] | b[15] << 8, r->fatSize = b[22] | b[23] << 8;
	r->root = r->fat + r->fatSize * b[16], r->rootSize = (b[17] | (unsigned) b[18] << 8) / 16;
	r->data = r->root + r->rootSize;
	return (sum & 0xFFFF) != 0x1234 && r->perTrack >= 8 && r->perTrack <= 11 && (r->heads == 1 || r->heads == 2) && (r->perCluster == 1 || r->perCluster == 2) &&
		r->fat >= 1 && r->fat < 4 && r->fatSize >= 1 && r->fatSize < 10 && b[16] == 2 && r->rootSize >= 1 && r->rootSize < 20 && !b[11] && b[12] == 2;
}

static bool ends(const char* name, const char* with) {
	const char* const dot = strrchr(name, '.');
	return dot && !strcmp(dot + 1, with);
}

// How likely it is the game's own: 0 for no program, or one that surely isn't
static int likely(const char* name, const char* game) {
	static const char* const others[] = { "INSTALL", "COPYLOCK", "BACKUP", "SETUP", "README", "CHECKSUM" };
	bool const plain = ends(name, "TOS") || ends(name, "TTP");
	if (!plain && !ends(name, "PRG") && !ends(name, "APP")) {
		return 0;
	}
	for (unsigned i = 0; i < sizeof(others) / sizeof(*others); i++) {
		if (!strncmp(name, others[i], strlen(others[i]))) {
			return 0;
		}
	}
	int same = 0;
	for (; game && name[same] >= 'A' && (name[same] ^ game[same]) % 32 == 0; same++) {
	}
	return 2 + same * 4 + !plain + (strstr(name, "_E") || strstr(name, "_GB") || strstr(name, "ENG") ? 2 : 0);
}

static bool look(const struct Reader* r, const char* game, struct Found* program, struct Found* info, struct Found* empty) {
	int best = 0;
	info->name[0] = 0;
	empty->name[0] = 0;
	for (unsigned n = 0; n < r->rootSize; n++) {
		struct StSector s;
		if (!readAt(r, r->root + n, &s)) {
			return false;
		}
		for (unsigned at = 0; at < 512; at += 32) {
			const uint8_t* const e = s.bytes + at;
			if (!e[0] || e[0] == 0xE5) {
				if (!empty->name[0]) {
					*empty = (struct Found) { .name = "-", .sector = n, .at = at };
				}
				if (!e[0]) {
					return best > 0;
				}
				continue;
			}
			struct Found f = { .cluster = e[26] | (unsigned) e[27] << 8, .sector = n, .at = at, .size = e[28] | (uint32_t) e[29] << 8 | (uint32_t) e[30] << 16 };
			for (int i = 0, k = 0; i < 11; i++) {
				if (i == 8 && e[8] != ' ') {
					f.name[k++] = '.';
				}
				if (e[i] > ' ' && e[i] < 0x7F) {
					f.name[k++] = (char) e[i];
				}
			}
			if (e[11] & 0x18) {
				if (e[11] & 0x10 && !strcmp(f.name, "AUTO")) {
					// (An empty one, or one with nothing to start, still leaves it to the desktop)
					struct StSector in;
					for (unsigned k = 0; k < r->perCluster && f.cluster >= 2 && readAt(r, r->data + (f.cluster - 2) * r->perCluster + k, &in); k++) {
						for (unsigned j = 0; j < 512; j += 32) {
							if (in.bytes[j] && in.bytes[j] != 0xE5 && in.bytes[j] != '.' && !memcmp(in.bytes + j + 8, "PRG", 3)) {
								return false;
							}
						}
					}
				}
				continue;
			}
			int const how = likely(f.name, game);
			if (how > best) {
				best = how;
				*program = f;
			} else if (!strcmp(f.name, "DESKTOP.INF")) {
				*info = f;
			}
		}
	}
	return best > 0;
}

// A cluster no file has, whose entry is within one sector of the table
static unsigned freeCluster(const struct Reader* r, unsigned* sector) {
	struct StSector s;
	unsigned loaded = UINT32_MAX;
	unsigned const count = (80 * r->perTrack * r->heads - r->data) / r->perCluster + 2;
	for (unsigned c = count - 1; c >= 2; c--) {
		unsigned const at = c * 3 / 2;
		if (at / 512 >= r->fatSize || at % 512 == 511) {
			continue;
		}
		if (at / 512 != loaded) {
			loaded = at / 512;
			if (!readAt(r, r->fat + loaded, &s)) {
				return 0;
			}
		}
		unsigned const v = s.bytes[at % 512] | (unsigned) s.bytes[at % 512 + 1] << 8;
		// (A disk may say it has more tracks than were formatted)
		struct StSector there;
		if (!(c & 1 ? v >> 4 : v & 0xFFF) && readAt(r, r->data + (c - 2) * r->perCluster, &there)) {
			*sector = loaded;
			return c;
		}
	}
	return 0;
}

bool stStarts(struct ArqDisk* disk, const char* game, char* name) {
	struct Reader r;
	struct Found program, info, empty;
	if (!disk || !open(&r, disk) || !look(&r, game, &program, &info, &empty)) {
		return false;
	}
	memcpy(name, program.name, sizeof(program.name));
	return true;
}

bool stStart(struct St* st, const char* game) {
	struct StStart* const s = &st->start;
	struct Reader r;
	struct Found program, info, empty;
	st->m.starting = 0;
	s->count = 0;
	if (!st->disks[0] || !open(&r, st->disks[0]) || !look(&r, game, &program, &info, &empty)) {
		return false;
	}
	unsigned const most = r.perCluster * 512;
	char text[1100];
	unsigned length = (unsigned) snprintf(text, sizeof(text), "#Z %02d A:\\%s@\r\n", ends(program.name, "PRG") || ends(program.name, "APP"), program.name);
	unsigned cluster = info.cluster;
	if (info.name[0] && cluster >= 2) {
		// The disk's own lines follow, as many as there's room for: they say which resolution it wants
		for (unsigned k = 0; k < r.perCluster && k * 512 < info.size; k++) {
			struct StSector in;
			if (!readAt(&r, r.data + (cluster - 2) * r.perCluster + k, &in)) {
				return false;
			}
			for (unsigned i = 0; i < 512 && k * 512 + i < info.size && in.bytes[i] != 0x1A && length < most; i++) {
				text[length++] = (char) in.bytes[i];
			}
		}
		while (length && text[length - 1] != '\n') {
			length--;
		}
	} else {
		unsigned table;
		cluster = freeCluster(&r, &table);
		if (!cluster || !empty.name[0]) {
			return false;
		}
		length += (unsigned) snprintf(text + length, sizeof(text) - length, "#E 9B 01\r\n#W 00 00 02 06 26 0C 00 @\r\n#M 00 00 00 FF A FLOPPY DISK@ @\r\n#T 00 03 02 FF   TRASH@ @\r\n#F FF 04   @ *.*@\r\n#D FF 01   @ *.*@\r\n#G 03 FF   *.PRG@ @\r\n#F 03 04   *.TOS@ @\r\n");
		for (unsigned copy = 0; copy < 2; copy++) {
			struct StSector* const f = &s->sectors[s->count++];
			if (!readAt(&r, r.fat + copy * r.fatSize + table, f)) {
				return false;
			}
			uint8_t* const e = f->bytes + cluster * 3 / 2 % 512;
			if (cluster & 1) {
				e[0] |= 0xF0, e[1] = 0xFF;
			} else {
				e[0] = 0xFF, e[1] |= 0x0F;
			}
		}
		info = empty;
	}
	struct StSector* const folder = &s->sectors[s->count++];
	if (!readAt(&r, r.root + info.sector, folder)) {
		return false;
	}
	uint8_t* const e = folder->bytes + info.at;
	memset(e, 0, 32);
	memcpy(e, "DESKTOP INF", 11);
	e[26] = (uint8_t) cluster, e[27] = (uint8_t) (cluster >> 8), e[28] = (uint8_t) length, e[29] = (uint8_t) (length >> 8);
	for (unsigned k = 0; k * 512 < length; k++) {
		struct StSector* const d = &s->sectors[s->count++];
		place(&r, r.data + (cluster - 2) * r.perCluster + k, d);
		memset(d->bytes, 0, 512);
		memcpy(d->bytes, text + k * 512, length - k * 512 < 512 ? length - k * 512 : 512);
	}
	place(&r, r.data + (program.cluster - 2) * r.perCluster, &s->last);
	st->m.starting = 1;
	return true;
}

// What a byte of the sector being read is
uint8_t stStartByte(struct St* st, uint8_t v) {
	const struct StStart* const s = &st->start;
	const struct Wd179x* const f = &st->m.fdc;
	if (f->drive || (f->command & 0xE0) != 0x80) {
		return v;
	}
	if (f->cylinder[0] == s->last.cylinder && f->side == s->last.head && f->sector == s->last.sector) {
		st->m.starting = 0;
	}
	for (int i = 0; i < s->count; i++) {
		const struct StSector* const c = &s->sectors[i];
		if (f->cylinder[0] == c->cylinder && f->side == c->head && f->sector == c->sector) {
			return c->bytes[st->m.dmaBytes & 511];
		}
	}
	return v;
}
