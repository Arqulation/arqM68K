/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CDI_FILES_H
#define CDI_FILES_H

#include "cdi/label.h"

// A CD-i disc's directories and files (the Green Book's chapter on the disc's file structure): the path
// table names each directory, and a directory holds a record for each of its files.

enum { CDI_FILE_DIRECTORY = 0x80 };  // in attributes (the high byte of the record's attributes word)

struct CdiFile {
	char name[32];
	uint32_t sector;     // its first sector
	uint32_t size;       // in bytes
	uint8_t flags;       // the record's file flags
	uint16_t attributes; // owner, group and world permissions, and what kind of file it is
	uint8_t number;      // its file number, which its sectors' subheaders carry
};

// The directory at a sector (the root's is cdiRootDirectory's), a file at a time: index counts from 0, past
// the directory's own two records. false at its end.
uint32_t cdiRootDirectory(struct Disc* d, const struct CdiLabel* label);
bool cdiDirectoryEntry(struct Disc* d, uint32_t directory, int index, struct CdiFile* file);
// A file by its path from the root ("cdi_app", "/dir/file"), names compared without regard to case.
bool cdiFindFile(struct Disc* d, const struct CdiLabel* label, const char* path, struct CdiFile* file);
// A file's data: size bytes from offset, out of its Form 1 data sectors (empty ones and those of sound, pictures
// or Form 2 between them are passed over). Returns how many were read.
uint32_t cdiReadFile(struct Disc* d, const struct CdiFile* file, uint32_t offset, uint8_t* to, uint32_t size);

#endif
