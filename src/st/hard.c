/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The hard disks on the ST's DMA port, as controllers 0 and 1 with one drive each. Atari's Engineering Hardware Specification has the port and its
// six-byte commands, which are SCSI's; its longer ones come after a first byte of $1F, as disks bigger than 1 GB have them. Sectors are 512 bytes.
// (How long a drive takes is a guess at one of the time: nothing's known to depend on it.)
#include "st.h"

#include <string.h>

enum { SECTOR = 512, BLOCKS = SECTOR / HARD_BLOCK, OFF = 0x40, FLOPPY = 0x80, WRITE = 0x100, BAD = 2 };
enum { UNKNOWN = 0x20, PAST_END = 0x21, NO_DRIVE = 0x25 };
enum { IDLE, COMMAND, RUNS };
static char const name[] = "arqM68K hard disk   ";

static uint32_t get32(const uint8_t* p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }
static void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t) (v >> 24), p[1] = (uint8_t) (v >> 16), p[2] = (uint8_t) (v >> 8), p[3] = (uint8_t) v; }

static struct Hard* disk(struct St* st) { return &st->hard[st->m.hard.which]; }

static void later(struct St* st, uint32_t microseconds) { st->m.hard.readyAt = st->m.clock + (uint64_t) microseconds * ST_HZ / 1000000; }

static void ends(struct St* st, uint8_t error) {
	struct StHard* const h = &st->m.hard;
	h->status = error ? BAD : 0;
	h->error[h->which] = error;
	h->left = h->length = 0;
	later(st, 20);
}

// So many bytes of the buffer to the computer, or from it
static void moves(struct St* st, unsigned length, bool out) {
	struct StHard* const h = &st->m.hard;
	h->length = (uint16_t) length, h->at = 0, h->out = out;
	h->left = 0;
	later(st, 20);
}

static void sectors(struct St* st, uint32_t from, uint32_t count, bool out) {
	struct StHard* const h = &st->m.hard;
	uint32_t const all = disk(st)->blocks / BLOCKS, was = h->sector;
	h->sector = from;
	if (from >= all || count > all - from) {
		ends(st, PAST_END);
		return;
	}
	h->left = count, h->length = count ? SECTOR : 0, h->at = 0, h->out = out;
	// (The head's there already, or it moves and waits for the disk to turn)
	later(st, from == was ? 500 : 12000);
}

static void starts(struct St* st) {
	struct StHard* const h = &st->m.hard;
	const uint8_t* const c = h->command;
	uint8_t* const b = h->buffer;
	uint32_t const all = disk(st)->blocks / BLOCKS, from = (uint32_t) (c[1] & 0x1F) << 16 | (uint32_t) c[2] << 8 | c[3];
	bool const there = !(c[1] >> 5);
	h->state = RUNS;
	h->status = 0;
	if (c[0] != 3 && c[0] != 0x12 && !there) {
		ends(st, NO_DRIVE);
		return;
	}
	switch (c[0]) {
	case 3: {        // what was wrong: in the first controllers' four bytes, or SCSI's longer ones
		uint8_t const error = there ? h->error[h->which] : NO_DRIVE;
		unsigned const most = c[4] ? c[4] : 4;
		memset(b, 0, 256);
		if (most <= 4) {
			b[0] = error;
			b[1] = (uint8_t) (h->sector >> 16 & 0x1F), b[2] = (uint8_t) (h->sector >> 8), b[3] = (uint8_t) h->sector;
		} else {
			b[0] = 0x70, b[2] = error ? 5 : 0, b[7] = 10, b[12] = error;
		}
		h->error[h->which] = 0;
		moves(st, most, false);
		break;
	}
	case 8: case 10: sectors(st, from, c[4] ? c[4] : 256, c[0] == 10); break;
	case 0x28: case 0x2A: sectors(st, get32(c + 2), (uint32_t) c[7] << 8 | c[8], c[0] == 0x2A); break;
	case 0x12:
		memset(b, 0, 256);
		b[0] = there ? 0 : 0x7F, b[2] = 1, b[3] = 1, b[4] = 31;
		memcpy(b + 8, "Arq     ", 8);
		memcpy(b + 16, name, 16);
		memcpy(b + 32, "1.0 ", 4);
		moves(st, c[4], false);
		break;
	case 0x15: moves(st, c[4], true); break;
	case 0x1A:       // the block's description
		memset(b, 0, 256);
		b[0] = 11, b[3] = 8;
		put32(b + 4, all < 1u << 24 ? all : 0), put32(b + 8, SECTOR);
		moves(st, c[4], false);
		break;
	case 0x25:
		put32(b, all - 1), put32(b + 4, SECTOR);
		memset(b + 8, 0, 8);
		moves(st, 8, false);
		break;
	// Ready, to track 0, format, verify, format a track, seek, turn, and verify: nothing to do
	case 0: case 1: case 4: case 5: case 6: case 0x0B: case 0x1B: case 0x2F: ends(st, 0); break;
	default: ends(st, UNKNOWN); break;
	}
}

static void moved(struct St* st) {
	struct StHard* const h = &st->m.hard;
	h->at = 0;
	if (!h->left) {
		ends(st, 0);
		return;
	}
	if (h->out) {
		for (unsigned i = 0; i < BLOCKS; i++) {
			hardStore(disk(st), h->sector * BLOCKS + i, h->buffer + i * HARD_BLOCK);
		}
	}
	h->sector++;
	if (--h->left) {
		later(st, 500);
	} else {
		ends(st, 0);
	}
}

void stHardRun(struct St* st) {
	struct StHard* const h = &st->m.hard;
	if (h->state != RUNS || st->m.clock < h->readyAt) {
		return;
	}
	if (!h->length) {
		h->state = IDLE;
		h->asks = 1;
		return;
	}
	uint16_t const mode = st->m.dmaMode;
	if (mode & (OFF | FLOPPY) || (mode & WRITE ? 1 : 0) != h->out) {
		later(st, 50);
		return;
	}
	if (!h->at && h->left && !h->out) {
		for (unsigned i = 0; i < BLOCKS; i++) {
			memcpy(h->buffer + i * HARD_BLOCK, hardBlock(disk(st), h->sector * BLOCKS + i), HARD_BLOCK);
		}
	}
	while (h->at < h->length && stDmaByte(st, &h->buffer[h->at], h->out)) {
		h->at++;
	}
	if (h->at == h->length) {
		moved(st);
	} else {
		later(st, 50);         // (the count's run out: it waits for more)
	}
}

uint8_t stHardRead(struct St* st) {
	st->m.hard.asks = 0;
	return disk(st)->data ? st->m.hard.status : 0xFF;
}

void stHardWrite(struct St* st, bool more, uint8_t v) {
	struct StHard* const h = &st->m.hard;
	h->asks = 0;
	// (TOS 1.00 sends the second byte as another first one, and Atari's drives start with it: once there's a command, it takes the rest)
	if (!more && (h->state != COMMAND || !h->count || v >> 5)) {
		h->state = IDLE;
		if (v >> 5 >= ST_HARDS || !st->hard[v >> 5].data) {
			return;
		}
		h->which = v >> 5, v &= 0x1F;
		h->state = COMMAND;
		h->count = 0, h->needs = 6;
		if (v == 0x1F) {
			h->asks = 1;
			return;
		}
	} else if (h->state != COMMAND) {
		return;
	} else if (!h->count) {
		h->needs = v < 0x20 ? 6 : v < 0x60 ? 10 : 12;
	}
	h->command[h->count++] = v;
	if (h->count < h->needs) {
		h->asks = 1;
	} else {
		starts(st);
	}
}

void stHardReset(struct St* st) {
	uint32_t const sector = st->m.hard.sector;
	memset(&st->m.hard, 0, sizeof(st->m.hard));
	st->m.hard.sector = sector;
}

void stHardLoaded(struct St* st) {
	struct StHard* const h = &st->m.hard;
	h->which = h->which < ST_HARDS ? h->which : 0;
	uint32_t const all = disk(st)->blocks / BLOCKS;
	h->state = h->state > RUNS || !disk(st)->data ? IDLE : h->state;
	h->needs = h->needs == 10 || h->needs == 12 ? h->needs : 6;
	h->count = h->count < h->needs ? h->count : 0;
	h->length = h->length <= SECTOR ? h->length : 0, h->at = h->at < h->length ? h->at : 0;
	h->asks &= 1, h->out &= 1;
	if (h->sector >= all || h->left > all - h->sector) {
		h->sector = h->left = 0;
	}
	h->readyAt = h->readyAt > st->m.clock + ST_HZ ? st->m.clock : h->readyAt;
}
