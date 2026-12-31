/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// cdiinfo <disc image>...
// Says what each image is: its tracks, its CD-i disc label, the files in its root directory, and the
// program the label names. Returns 1 if any of them couldn't be opened, isn't a CD-i disc or has no program.
#include "cdi/files.h"
#include "cdi/module.h"

#include "disc.h"

#include <stdio.h>

int main(int argc, char** argv) {
	int bad = 0;
	for (int i = 1; i < argc; i++) {
		printf("%s\n", argv[i]);
		struct Disc* d = discOpen(argv[i]);
		if (!d) {
			printf("  can't be opened\n");
			bad = 1;
			continue;
		}
		struct Toc toc;
		discToc(d, &toc);
		int data = 0, audio = 0;
		for (int t = toc.first_track; t <= toc.last_track; t++) {
			if (toc.tracks[t].control & SUBQ_CTRLF_DATA) data++;
			else audio++;
		}
		printf("  tracks: %d data, %d audio; %u sectors\n", data, audio, (unsigned) toc.tracks[100].lba);
		struct CdiLabel label;
		if (!cdiReadLabel(d, &label)) {
			printf("  not a CD-i disc\n");
			bad = 1;
			discClose(d);
			continue;
		}
		printf("  system: %s\n  volume: %s\n  album: %s\n  publisher: %s\n  application: %s\n", label.system, label.volume, label.album,
			label.publisher, label.application);
		printf("  volume size: %u sectors; path table at %u, %u bytes\n", (unsigned) label.sectors, (unsigned) label.pathTable,
			(unsigned) label.pathTableSize);
		uint32_t root = cdiRootDirectory(d, &label);
		printf("  root directory at %u:\n", (unsigned) root);
		struct CdiFile file;
		int count = 0;
		for (; cdiDirectoryEntry(d, root, count, &file); count++) {
			if (count < 40) {
				printf("    %-28s %10u bytes at %7u, attributes %04x, file %u\n", file.name, (unsigned) file.size, (unsigned) file.sector,
					file.attributes, file.number);
			}
		}
		printf("    %d in all\n", count);
		uint8_t header[72];
		struct CdiModule module;
		if (cdiFindFile(d, &label, label.application, &file) && cdiReadFile(d, &file, 0, header, sizeof(header)) == sizeof(header) &&
			cdiModuleHeader(header, sizeof(header), &module)) {
			printf("  program: %u bytes in the file, the module %u; type %u, language %u, edition %u, parity %s\n", (unsigned) file.size,
				(unsigned) module.size, module.type, module.language, module.edition, module.parityGood ? "good" : "bad");
			printf("    starts at %x, data %u bytes, stack %u, initial data at %x, their pointers at %x\n", (unsigned) module.exec,
				(unsigned) module.memory, (unsigned) module.stack, (unsigned) module.initData, (unsigned) module.initRefs);
		} else {
			printf("  no program found by the label's name\n");
			bad = 1;
		}
		discClose(d);
	}
	return bad;
}
