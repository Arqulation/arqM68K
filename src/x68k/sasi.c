/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The hard disks on the X68000's SASI port: the phases of the bus, as its ROM goes through them, and the controller's commands. A sector is 256 bytes and
// goes through the controller's buffer. (How long a drive takes is a guess at one of the time: nothing's known to depend on it.)
#include "x68k.h"

#include <string.h>

enum { REQ = 1, BSY = 2, IN = 4, COMMAND = 8, MESSAGE = 16 };
enum { FREE = 0, SELECTED = BSY, COMMANDS = BSY | COMMAND, DATA_OUT = BSY, DATA_IN = BSY | IN, STATUS = BSY | IN | COMMAND, MESSAGES = BSY | IN | COMMAND | MESSAGE };
enum { SECTOR = X68_HARD_SECTOR, BAD = 2 };
enum { NOT_READY = 0x04, UNKNOWN = 0x20, PAST_END = 0x21 };

static struct X68Hard* driveOf(struct X68* x) {
	return x->hard.data && !(x->m.sasi.command[1] >> 5) ? &x->hard : NULL;
}

static uint32_t keptAt(const struct X68Kept* k, uint32_t sector) {
	uint32_t n = 0;
	while (n < k->count && k->at[n] != sector) {
		n++;
	}
	return n;
}

const uint8_t* x68HardSector(const struct X68* x, uint32_t sector) {
	const struct X68Kept* const k = &x->hard.kept;
	uint32_t const n = keptAt(k, sector);
	return n < k->count ? k->data[n] : x->hard.data + (size_t) sector * X68_HARD_SECTOR;
}

void x68HardStore(struct X68* x, uint32_t sector, const uint8_t* data) {
	struct X68Hard* const h = &x->hard;
	uint32_t const n = keptAt(&h->kept, sector);
	if (n < X68_KEPT) {
		h->kept.count += n == h->kept.count;
		h->kept.at[n] = sector;
		memcpy(h->kept.data[n], data, X68_HARD_SECTOR);
	} else {
		memcpy(h->data + (size_t) sector * X68_HARD_SECTOR, data, X68_HARD_SECTOR);
		h->over[sector >> 3] |= (uint8_t) (1 << (sector & 7));
	}
	h->writes++;
}

static void phase(struct X68* x, uint8_t to, uint32_t microseconds) {
	struct X68Sasi* const s = &x->m.sasi;
	s->phase = to;
	s->at = 0;
	s->ready = false;
	s->readyAt = x->m.clock + (uint64_t) microseconds * x->hz / 1000000;
	x68SasiRun(x);
	x->m.next = x->m.clock;
}

static void ends(struct X68* x, uint8_t error) {
	struct X68Sasi* const s = &x->m.sasi;
	s->status = (uint8_t) (error ? BAD | (s->command[1] & 0x20) : 0);
	if (s->command[0] != 3) {
		s->sense[0] = error;
		s->sense[1] = (uint8_t) ((s->command[1] & 0x20) | (s->sector >> 16 & 0x1F));
		s->sense[2] = (uint8_t) (s->sector >> 8);
		s->sense[3] = (uint8_t) s->sector;
	}
	phase(x, STATUS, 20);
}

// The next sector to read into the buffer, or room for the next to be written
static void sector(struct X68* x, uint32_t microseconds) {
	struct X68Sasi* const s = &x->m.sasi;
	const struct X68Hard* const h = driveOf(x);
	if (!s->left) {
		ends(x, 0);
	} else if (s->sector >= h->sectors) {
		ends(x, PAST_END | 0x80);
	} else {
		s->length = SECTOR;
		if (s->command[0] == 8) {
			memcpy(s->buffer, x68HardSector(x, s->sector), SECTOR);
		}
		phase(x, s->command[0] == 8 ? DATA_IN : DATA_OUT, microseconds);
	}
}

static void starts(struct X68* x) {
	struct X68Sasi* const s = &x->m.sasi;
	const uint8_t* const c = s->command;
	bool const there = driveOf(x) != NULL;
	uint32_t const from = s->sector;
	s->sector = (uint32_t) (c[1] & 0x1F) << 16 | (uint32_t) c[2] << 8 | c[3];
	s->left = c[4] ? c[4] : 256;
	if (c[0] == 3) {
		memcpy(s->buffer, s->sense, sizeof(s->sense));
		memset(s->sense, 0, sizeof(s->sense));
		s->length = sizeof(s->sense);
		phase(x, DATA_IN, 20);
	} else if (!there) {
		ends(x, NOT_READY);
	} else {
		switch (c[0]) {
		case 8:
		case 10:
			// The head's there already, or it moves and waits for the disk to turn
			sector(x, s->sector == from ? 500 : 12000);
			break;
		case 0xC2:   // the drive's shape, and
		case 0x0E:   // a track to use for a bad one: both taken and not needed
			s->length = c[0] == 0xC2 ? 10 : 4;
			phase(x, DATA_OUT, 20);
			break;
		case 0: case 1: case 4: case 6: case 7: case 0x0B: ends(x, 0); break;
		default: ends(x, UNKNOWN); break;
		}
	}
}

static void dataDone(struct X68* x) {
	struct X68Sasi* const s = &x->m.sasi;
	if (s->command[0] == 8 || s->command[0] == 10) {
		if (s->command[0] == 10) {
			x68HardStore(x, s->sector, s->buffer);
		}
		s->sector++;
		s->left--;
		sector(x, 410);
	} else {
		ends(x, 0);
	}
}

static bool isData(const struct X68Sasi* s) { return s->phase == DATA_IN || (s->phase == DATA_OUT && s->started); }

void x68SasiRun(struct X68* x) {
	struct X68Sasi* const s = &x->m.sasi;
	if (s->phase && !s->ready && x->m.clock >= s->readyAt) {
		s->ready = s->phase != SELECTED || s->started;
	}
	x68DmaAsk(x, 1, s->ready && isData(s));
	x68SasiLine(x, s->ready && s->phase == STATUS);
}

uint8_t x68SasiRead(struct X68* x, unsigned reg) {
	struct X68Sasi* const s = &x->m.sasi;
	x68SasiRun(x);
	if (reg == 1) {
		return (uint8_t) (s->phase | (s->ready ? REQ : 0));
	}
	if (reg || !s->ready || !(s->phase & IN)) {
		return reg ? 0xFF : 0;
	}
	if (s->phase == DATA_IN) {
		uint8_t const v = s->buffer[s->at++];
		if (s->at == s->length) {
			dataDone(x);
		}
		return v;
	}
	if (s->phase == STATUS) {
		uint8_t const v = s->status;
		phase(x, MESSAGES, 2);
		return v;
	}
	phase(x, FREE, 0);
	return 0;
}

void x68SasiWrite(struct X68* x, unsigned reg, uint8_t v) {
	struct X68Sasi* const s = &x->m.sasi;
	x68SasiRun(x);
	switch (reg) {
	case 0:
		if (!s->ready || (s->phase & IN)) {
			break;
		}
		if (s->phase == COMMANDS) {
			s->command[s->at++] = v;
			if (s->at == 6) {
				s->started = true;
				starts(x);
			}
		} else {
			s->buffer[s->at++] = v;
			if (s->at == s->length) {
				dataDone(x);
			}
		}
		break;
	case 1:          // lets go of SEL
		if (s->phase == SELECTED && !s->started) {
			phase(x, COMMANDS, 2);
		}
		break;
	case 2:
		s->started = false;
		phase(x, FREE, 0);
		break;
	default:         // SEL, with the controller's bit: only the first is there
		if (!s->phase && v & 1 && x->hard.data) {
			s->started = false;
			phase(x, SELECTED, 0);
		}
		break;
	}
}
