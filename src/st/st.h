/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQM68K_ST_H
#define ARQM68K_ST_H

// The Atari ST: a 68000 at 8 MHz, the MMU and GLUE that share its memory with the Shifter's picture, a 68901, a YM2149, a WD1772
// behind a DMA chip, two 6850s and a keyboard with a processor of its own. From Atari's Engineering Hardware Specification of
// 7 January 1986, the Intelligent Keyboard Protocol of 26 February 1985 and the chips' data sheets.

#include "ay8910.h"
#include "mc68901.h"
#include "wd179x.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { ST_RAM_MOST = 4 << 20, ST_ROM_MOST = 256 << 10, ST_WIDTH = 832, ST_HEIGHT = 400, ST_SOUND_HZ = 48000, ST_SOUND_MOST = 2048 };

struct StInput {
	uint8_t keys[16];            // a bit for each key held, by its scan code
	int mouseX, mouseY;          // how far the mouse has moved since the last frame: right and down
	bool left, right;            // its buttons
	uint8_t stick[2];            // bits 0 to 3 up, down, left and right, and 7 the button; stick 0 shares the mouse's port
	bool stick0;                 // a stick is in that port, not the mouse
};

// A 6850, as far as the ST wires it
struct StAcia {
	uint8_t control, status, received, sending, sendBuffer, sendFull;
	uint64_t sentAt;             // when the byte on its way out has gone, 0 for none
};

struct StKeyboard {
	uint8_t command[8], got, wants;
	uint32_t loading;            // the bytes of a program still to come (which nothing runs yet)
	uint8_t out[256], first, count;   // what's waiting to be sent
	uint64_t byteAt;             // when the one on its way arrives, 0 for none
	uint64_t readyAt;            // and when its self-test ends, 0 for no test
	uint8_t paused;
	uint8_t mouseMode;           // 0 off, 8 relative, 9 absolute, 10 as cursor keys
	uint8_t stickMode;           // 0 off, 0x14 events, 0x15 asked for, 0x17 watched, 0x18 the button watched
	uint8_t mousePort;           // port 0 is taken for a mouse's, with both buttons
	uint8_t buttonAction, bottom, thresholdX, thresholdY, scaleX, scaleY;
	uint16_t mostX, mostY, x, y;
	int32_t moveX, moveY, partX, partY;
	uint8_t buttons, buttonsSeen, stick[2], rate;
	uint8_t keys[16];
	uint64_t watchAt;
	uint8_t clock[6];            // year, month, day, hour, minute, second in BCD
	uint64_t secondAt;
};

// Sectors given in place of the disk's own while its program is started (start.c)
struct StSector {
	uint8_t cylinder, head, sector;
	uint8_t bytes[512];
};
struct StStart {
	int count;
	struct StSector sectors[5];
	struct StSector last;        // the program's first
};

struct St {
	uint8_t rom[ST_ROM_MOST];
	uint32_t romSize, romAt;
	uint32_t ramSize;            // 512 KB, 1, 2 or 4 MB: set before power
	bool mono;                   // the monochrome monitor: set before power
	struct ArqDisk* disks[2];
	bool protect[2];
	int64_t startTime;           // the keyboard's clock at power, seconds since 2000 began
	struct StInput input;
	struct StStart start;

	// What a save state holds. Nothing in it points outside.
	struct StState {
		uint64_t clock, next;    // the 68000's clocks, and when something else next happens
		uint8_t hbl, vbl;        // the two autovectored interrupts, waiting
		uint8_t config;          // the memory's
		// The GLUE's and the Shifter's
		uint64_t lineAt;         // when this line began
		uint16_t line, lineClocks, at;   // which it is, how long, and how far it's been drawn
		uint8_t down, across;    // the display's enabled: this line, and here in it
		uint8_t sync, shift;
		uint8_t baseHigh, baseMid;
		uint32_t counter;
		uint16_t palette[16];
		uint16_t words[4], drawing[4];
		uint8_t fetched, drawn;  // words of the next sixteen clocks', and how many of this one's are out (16: none left)
		uint64_t enableAt[2];    // when timer B hears of the enable's end and beginning, 0 for not
		uint8_t top, sixty;
		uint8_t starting;        // the disk's program is still to be started
		// The DMA chip's
		uint16_t dmaMode, dmaBus;   // what last passed between the processor and the disk chip
		uint8_t dmaSectors, dmaFill, dmaError;
		uint16_t dmaBytes;
		uint32_t dmaAt;
		uint8_t dmaFifo[16];
		uint64_t diskAt, diskLeft;
		struct Wd179x fdc;
		struct Mfp mfp;
		uint64_t mfpAt;          // in its own clocks
		uint32_t serialEdges;
		struct Ay8910 psg;
		uint64_t soundAt, soundPhase;
		uint32_t soundSum, soundSteps;
		int32_t soundLow;
		struct StAcia acia[2];   // the keyboard's and MIDI's
		struct StKeyboard keyboard;
	} m;
	uint8_t ram[ST_RAM_MOST];

	bool frameDone;
	int width, height;           // of the picture
	uint32_t picture[ST_WIDTH * ST_HEIGHT];
	uint32_t colors[16];
	int16_t samples[ST_SOUND_MOST * 2];
	int soundFrames;
};

bool stSetRom(struct St* st, const uint8_t* data, size_t size);
void stPower(struct St* st);
void stReset(struct St* st);
void stInsert(struct St* st, int drive, struct ArqDisk* disk, bool protect);
// Whether TOS would leave the disk to its desktop, and the program that's likely its game (of up to 12 letters), by the file's name.
bool stStarts(struct ArqDisk* disk, const char* game, char* name);
// After power and stInsert, with TOS 1.04: has the desktop start it. A reset does again.
bool stStart(struct St* st, const char* game);
uint8_t stStartByte(struct St* st, uint8_t v);
void stRunFrame(struct St* st);
double stClockHz(const struct St* st);
double stFps(const struct St* st);
size_t stStateSize(const struct St* st);
bool stSaveState(const struct St* st, void* out);
bool stLoadState(struct St* st, const void* in, size_t size);

// Between its parts
enum { ST_HZ = 8021247 };
void stVideoRun(struct St* st);              // draws up to the clock
void stVideoColor(struct St* st, int n);
uint64_t stVideoNext(const struct St* st);
void stSoundRun(struct St* st);
void stKeyboardPower(struct St* st);
void stKeyboardReset(struct St* st);
void stKeyboardTakes(struct St* st, uint8_t v);
void stKeyboardInput(struct St* st);         // once a frame
uint64_t stKeyboardRun(struct St* st);       // and when it next does something
void stArrives(struct St* st, int which, uint8_t v);
void stSyncMfp(struct St* st);
void stResetPin(struct St* st);
void stEvents(struct St* st);                // brings everything to the clock, and sets m.next
uint32_t stRamAt(const struct St* st, uint32_t address);   // its place in ram, or UINT32_MAX with none there
uint16_t stIoRead(struct St* st, uint32_t address, bool upper, bool lower);
void stIoWrite(struct St* st, uint32_t address, uint16_t v, bool upper, bool lower);

void stCpuPower(struct St* st);
void stCpuReset(void);
void stCpuRun(void);
_Noreturn void stBusError(uint32_t address, bool read);
bool stSupervisor(void);
uint32_t stCpuPc(void);
size_t stCpuStateSize(void);
void stCpuStateSave(uint8_t* out);
void stCpuStateLoad(const uint8_t* in);

#endif
