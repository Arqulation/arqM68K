/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The keyboard, with its mouse, sticks and clock, by Atari's protocol for it. Its processor's own program isn't run: this answers
// each command as the protocol says it does. A program sent to it is taken in and not run.
#include "st.h"

#include <string.h>

enum { BYTE = ST_HZ / 7812 * 10, TEST = ST_HZ / 1000 * 60, HUNDREDTH = ST_HZ / 100 };
enum { EVENTS = 0x14, ASKED = 0x15, WATCHED = 0x17, BUTTON_WATCHED = 0x18 };

static void send(struct StKeyboard* k, const uint8_t* bytes, unsigned n) {
	if (k->count + n > sizeof(k->out)) {
		return;   // (full: the whole of it's lost)
	}
	for (unsigned i = 0; i < n; i++) {
		k->out[(uint8_t) (k->first + k->count++)] = bytes[i];
	}
}
static void sendByte(struct StKeyboard* k, uint8_t v) { send(k, &v, 1); }

static void defaults(struct StKeyboard* k) {
	k->got = k->wants = 0;
	k->loading = 0;
	k->first = k->count = 0;
	k->paused = 0;
	k->mouseMode = 8;
	k->stickMode = EVENTS;
	k->mousePort = 1;
	k->buttonAction = k->bottom = 0;
	k->thresholdX = k->thresholdY = k->scaleX = k->scaleY = 1;
	k->moveX = k->moveY = k->partX = k->partY = 0;
	k->x = k->y = 0;
	k->buttonsSeen = 0;
}

void stKeyboardReset(struct St* st) {
	struct StKeyboard* const k = &st->m.keyboard;
	defaults(k);
	k->byteAt = 0;
	k->readyAt = st->m.clock + TEST;
}

static uint8_t bcd(int64_t n) { return (uint8_t) (n / 10 % 10 << 4 | n % 10); }
static unsigned plain(uint8_t v) { return (v >> 4) * 10u + (v & 15); }
static unsigned daysOf(unsigned month, unsigned year) {
	static uint8_t const days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	return month - 1 < 12 ? days[month - 1] + (month == 2 && year % 4 == 0) : 31;
}

void stKeyboardPower(struct St* st) {
	struct StKeyboard* const k = &st->m.keyboard;
	memset(k, 0, sizeof(*k));
	int64_t seconds = st->startTime > 0 ? st->startTime : 0, days = seconds / 86400;
	seconds %= 86400;
	unsigned year = 0, month = 1;
	while (days >= 365 + (year % 4 == 0)) {
		days -= 365 + (year % 4 == 0);
		year++;
	}
	while (days >= daysOf(month, year)) {
		days -= daysOf(month, year);
		month++;
	}
	uint8_t const now[6] = { bcd(year), bcd(month), bcd(days + 1), bcd(seconds / 3600), bcd(seconds / 60 % 60), bcd(seconds % 60) };
	memcpy(k->clock, now, sizeof(now));
	k->secondAt = st->m.clock + ST_HZ;
	stKeyboardReset(st);
}

static void second(struct StKeyboard* k) {
	uint8_t* const c = k->clock;
	unsigned const limits[6] = { 100, 13, daysOf(plain(c[1]), plain(c[0])) + 1, 24, 60, 60 };
	for (int i = 5; i >= 0; i--) {
		unsigned const n = plain(c[i]) + 1;
		if (n < limits[i]) {
			c[i] = bcd(n);
			return;
		}
		c[i] = i == 1 || i == 2 ? 1 : 0;
	}
}

// --- What's sent

static void sendMoves(struct StKeyboard* k, bool all) {
	while (all || k->moveX <= -k->thresholdX || k->moveX >= k->thresholdX || k->moveY <= -k->thresholdY || k->moveY >= k->thresholdY) {
		int const x = k->moveX < -128 ? -128 : k->moveX > 127 ? 127 : k->moveX, y = k->moveY < -127 ? -127 : k->moveY > 127 ? 127 : k->moveY;
		uint8_t const record[3] = { (uint8_t) (0xF8 | k->buttons), (uint8_t) x, (uint8_t) (k->bottom ? -y : y) };
		if (k->count + 3u > sizeof(k->out)) {
			return;
		}
		send(k, record, 3);
		k->moveX -= x, k->moveY -= y;
		all = false;
		if (!k->moveX && !k->moveY) {
			return;
		}
	}
}

static void sendPlace(struct StKeyboard* k) {
	uint8_t const record[6] = { 0xF7, k->buttonsSeen, (uint8_t) (k->x >> 8), (uint8_t) k->x, (uint8_t) (k->y >> 8), (uint8_t) k->y };
	k->buttonsSeen = 0;
	send(k, record, 6);
}

static void sendSticks(struct StKeyboard* k) {
	uint8_t const record[3] = { 0xFD, k->stick[0], k->stick[1] };
	send(k, record, 3);
}

static void cursor(struct StKeyboard* k, uint8_t key) {
	uint8_t const pair[2] = { key, (uint8_t) (key | 0x80) };
	send(k, pair, 2);
}

static void moved(struct StKeyboard* k, int dx, int dy) {
	if (k->mouseMode == 8) {
		k->moveX += dx, k->moveY += dy;
		return;
	}
	bool const keys = k->mouseMode == 10;
	int const sx = k->scaleX ? k->scaleX : 1, sy = k->scaleY ? k->scaleY : 1;
	k->partX += dx, k->partY += k->bottom && !keys ? -dy : dy;
	int const x = k->partX / sx, y = k->partY / sy;
	k->partX -= x * sx, k->partY -= y * sy;
	if (keys) {
		for (int i = x < 0 ? -x : x; i > 0; i--) {
			cursor(k, x < 0 ? 0x4B : 0x4D);
		}
		for (int i = y < 0 ? -y : y; i > 0; i--) {
			cursor(k, y < 0 ? 0x48 : 0x50);
		}
	} else if (k->mouseMode == 9) {
		int const nx = k->x + x, ny = k->y + y;
		k->x = (uint16_t) (nx < 0 ? 0 : nx > k->mostX ? k->mostX : nx);
		k->y = (uint16_t) (ny < 0 ? 0 : ny > k->mostY ? k->mostY : ny);
	}
}

void stKeyboardInput(struct St* st) {
	struct StKeyboard* const k = &st->m.keyboard;
	const struct StInput* const in = &st->input;
	if (k->readyAt) {
		return;
	}
	bool const watching = k->stickMode == WATCHED || k->stickMode == BUTTON_WATCHED;
	for (int n = 1; n < 0x76; n++) {
		uint8_t const bit = (uint8_t) (1u << (n & 7));
		if ((k->keys[n >> 3] ^ in->keys[n >> 3]) & bit) {
			k->keys[n >> 3] ^= bit;
			if (!watching) {
				sendByte(k, (uint8_t) (in->keys[n >> 3] & bit ? n : n | 0x80));
			}
		}
	}
	// The left button's pin is stick 0's button, and the right one's stick 1's
	bool const left = in->left || (in->stick0 && in->stick[0] & 0x80), right = in->right || in->stick[1] & 0x80;
	uint8_t const buttons = (uint8_t) (left << 1 | right), changed = buttons ^ k->buttons;
	if (k->mouseMode && k->mousePort) {
		if (!in->stick0 && (in->mouseX || in->mouseY)) {
			moved(k, in->mouseX, in->mouseY);
		}
		if (changed && k->mouseMode == 8 && k->moveX | k->moveY && !(k->buttonAction & 4)) {
			sendMoves(k, true);   // (what it had moved goes with the buttons as they were)
		}
		k->buttons = buttons;
		if (changed && (k->buttonAction & 4 || k->mouseMode == 10)) {
			for (int i = 0; i < 2; i++) {
				if (changed >> (1 - i) & 1) {
					sendByte(k, (uint8_t) (0x74 + i + (buttons >> (1 - i) & 1 ? 0 : 0x80)));
				}
			}
		} else if (changed && k->mouseMode == 8) {
			sendMoves(k, true);
		} else if (changed) {
			k->buttonsSeen |= (uint8_t) ((changed & 1 ? (buttons & 1 ? 1 : 2) : 0) | (changed & 2 ? (buttons & 2 ? 4 : 8) : 0));
			if ((k->buttonAction & 1 && changed & buttons) || (k->buttonAction & 2 && changed & ~buttons)) {
				sendPlace(k);
			}
		}
		if (k->mouseMode == 8) {
			sendMoves(k, false);
		}
	}
	k->buttons = buttons;
	uint8_t const now[2] = { (uint8_t) ((in->stick0 ? in->stick[0] & 15 : 0) | (left ? 0x80 : 0)), (uint8_t) ((in->stick[1] & 15) | (right ? 0x80 : 0)) };
	for (int i = 0; i < 2; i++) {
		// (With the mouse in port 0 both buttons are its own)
		uint8_t const mask = k->mousePort && k->mouseMode ? 15 : 0xFF;
		bool const differs = (k->stick[i] ^ now[i]) & mask;
		k->stick[i] = now[i];
		if (differs && k->stickMode == EVENTS && (i || !k->mousePort)) {
			uint8_t const record[2] = { (uint8_t) (0xFE | i), now[i] & mask };
			send(k, record, 2);
		}
	}
}

// --- What it's told

static void status(struct StKeyboard* k, uint8_t v) {
	uint8_t record[8] = { 0xF6, (uint8_t) (v & 0x7F) };
	switch (v) {
	case 0x87: record[2] = k->buttonAction; break;
	case 0x88: case 0x89: case 0x8A:
		record[1] = k->mouseMode ? k->mouseMode : 8;
		if (k->mouseMode == 9) {
			record[2] = (uint8_t) (k->mostX >> 8), record[3] = (uint8_t) k->mostX, record[4] = (uint8_t) (k->mostY >> 8), record[5] = (uint8_t) k->mostY;
		} else if (k->mouseMode == 10) {
			record[2] = k->scaleX, record[3] = k->scaleY;
		}
		break;
	case 0x8B: record[2] = k->thresholdX, record[3] = k->thresholdY; break;
	case 0x8C: record[2] = k->scaleX, record[3] = k->scaleY; break;
	case 0x8F: case 0x90: record[1] = k->bottom ? 0x0F : 0x10; break;
	case 0x92: record[1] = k->mouseMode ? 0 : 0x12; break;
	case 0x94: case 0x95: case 0x99: record[1] = k->stickMode ? k->stickMode : EVENTS; break;
	case 0x9A: record[1] = k->stickMode ? 0 : 0x1A; break;
	default: return;
	}
	send(k, record, 8);
}

static uint8_t wants(uint8_t command) {
	switch (command) {
	case 0x80: case 0x07: case 0x17: return 2;
	case 0x0A: case 0x0B: case 0x0C: case 0x21: case 0x22: return 3;
	case 0x20: return 4;
	case 0x09: return 5;
	case 0x0E: return 6;
	case 0x19: case 0x1B: return 7;
	default: return 1;
	}
}

static void mouse(struct StKeyboard* k, uint8_t mode) {
	k->mouseMode = mode;
	k->mousePort = 1;
	k->moveX = k->moveY = k->partX = k->partY = 0;
}

static void sticks(struct St* st, uint8_t mode) {
	st->m.keyboard.stickMode = mode;
	st->m.keyboard.mousePort = 0;
	st->m.keyboard.watchAt = st->m.clock;
}

static void obey(struct St* st) {
	struct StKeyboard* const k = &st->m.keyboard;
	const uint8_t* const c = k->command;
	k->paused = c[0] == 0x13;
	switch (c[0]) {
	case 0x80:
		if (c[1] == 1) {
			stKeyboardReset(st);
		}
		break;
	case 0x07: k->buttonAction = c[1] & 7; break;
	case 0x08: mouse(k, 8); break;
	case 0x09:
		mouse(k, 9);
		k->mostX = (uint16_t) (c[1] << 8 | c[2]), k->mostY = (uint16_t) (c[3] << 8 | c[4]);
		k->x = k->y = 0;
		break;
	case 0x0A: mouse(k, 10), k->scaleX = c[1], k->scaleY = c[2]; break;
	case 0x0B: k->thresholdX = c[1] ? c[1] : 1, k->thresholdY = c[2] ? c[2] : 1; break;
	case 0x0C: k->scaleX = c[1], k->scaleY = c[2]; break;
	case 0x0D: sendPlace(k); break;
	case 0x0E: k->x = (uint16_t) (c[2] << 8 | c[3]), k->y = (uint16_t) (c[4] << 8 | c[5]); break;
	case 0x0F: k->bottom = 1; break;
	case 0x10: k->bottom = 0; break;
	case 0x12: k->mouseMode = 0; break;
	case 0x14: sticks(st, EVENTS); break;
	case 0x15: sticks(st, ASKED); break;
	case 0x16: sendSticks(k); break;
	case 0x17: sticks(st, WATCHED), k->rate = c[1] ? c[1] : 1; break;
	case 0x18: sticks(st, BUTTON_WATCHED); break;
	case 0x1A: k->stickMode = 0; break;
	case 0x1B:
		for (int i = 0; i < 6; i++) {
			uint8_t const v = c[1 + i];
			k->clock[i] = (uint8_t) ((v >> 4 < 10 ? v & 0xF0 : k->clock[i] & 0xF0) | ((v & 15) < 10 ? v & 15 : k->clock[i] & 15));
		}
		break;
	case 0x1C:
		sendByte(k, 0xFC);
		send(k, k->clock, 6);
		break;
	case 0x20: k->loading = c[3]; break;
	case 0x21: {
		uint8_t const record[8] = { 0xF6, 0x20 };
		send(k, record, 8);
		break;
	}
	default: status(k, c[0]); break;
	}
}

void stKeyboardTakes(struct St* st, uint8_t v) {
	struct StKeyboard* const k = &st->m.keyboard;
	if (k->loading) {
		k->loading--;
		return;
	}
	if (!k->got) {
		k->wants = wants(v);
	}
	k->command[k->got++] = v;
	if (k->got >= k->wants) {
		k->got = 0;
		obey(st);
	}
}

uint64_t stKeyboardRun(struct St* st) {
	struct StKeyboard* const k = &st->m.keyboard;
	uint64_t const now = st->m.clock;
	while (now >= k->secondAt) {
		k->secondAt += ST_HZ;
		second(k);
	}
	if (k->readyAt && now >= k->readyAt) {
		k->readyAt = 0;
		sendByte(k, 0xF1);   // (its second release, as every ST's sold is)
	}
	if (k->byteAt && now >= k->byteAt) {
		k->byteAt = 0;
		uint8_t const v = k->out[k->first++];
		k->count--;
		stArrives(st, 0, v);
	}
	if (!k->readyAt && (k->stickMode == WATCHED || k->stickMode == BUTTON_WATCHED) && now >= k->watchAt && !k->paused) {
		if (k->stickMode == WATCHED) {
			uint8_t const record[2] = { (uint8_t) ((k->stick[0] >> 7) << 1 | k->stick[1] >> 7), (uint8_t) (k->stick[0] << 4 | (k->stick[1] & 15)) };
			if (k->count < 4) {
				send(k, record, 2);
			}
			k->watchAt = now + (uint64_t) k->rate * HUNDREDTH;
		} else {
			if (!k->count) {
				sendByte(k, k->stick[1] & 0x80 ? 0xFF : 0);
			}
			k->watchAt = now + BYTE;
		}
	}
	if (!k->byteAt && k->count && !k->paused) {
		k->byteAt = now + BYTE;
	}
	uint64_t next = k->secondAt;
	next = k->byteAt && k->byteAt < next ? k->byteAt : next;
	next = k->readyAt && k->readyAt < next ? k->readyAt : next;
	bool const watching = !k->readyAt && !k->paused && (k->stickMode == WATCHED || k->stickMode == BUTTON_WATCHED);
	return watching && k->watchAt < next ? k->watchAt : next;
}
