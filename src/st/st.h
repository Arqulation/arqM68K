/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQM68K_ST_H
#define ARQM68K_ST_H

// The Atari ST: a 68000 at 8 MHz, the MMU and GLUE that share its memory with the Shifter's picture, a 68901, a YM2149, a WD1772
// behind a DMA chip, two 6850s and a keyboard with a processor of its own. From Atari's Engineering Hardware Specification of
// 7 January 1986, the Intelligent Keyboard Protocol of 26 February 1985 and the chips' data sheets. The Mega ST has a blitter and a
// clock besides; the STE the blitter, 4,096 colours, scrolling and sampled sound (Atari's STE Developer Addendum of 1989).

#include "../hard.h"
#include "ay8910.h"
#include "mc68901.h"
#include "rp5c01.h"
#include "wd179x.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { ST_RAM_MOST = 4 << 20, ST_ROM_MOST = 512 << 10, ST_WIDTH = 832, ST_HEIGHT = 400, ST_SOUND_HZ = 48000, ST_SOUND_MOST = 2048 };

struct StInput {
	uint8_t keys[16];            // a bit for each key held, by its scan code
	int mouseX, mouseY;          // how far the mouse has moved since the last frame: right and down
	bool left, right;            // its buttons
	uint8_t stick[2];            // bits 0 to 3 up, down, left and right, and 7 the button; stick 0 shares the mouse's port
	bool stick0;                 // a stick is in that port, not the mouse
	// The Jaguar's pads in the STE's two ports, by the four rows a program asks for: bits 0 to 3 the row's
	// (up, down, left, right; * 7 4 1; 0 8 5 2; # 9 6 3), 4 pause (the first row's) and 5 A, B, C or option
	uint8_t pads[2][4];
	// Or a pair of paddles in each: how far X's and Y's are turned, and bits 0 and 1 their buttons
	bool paddles;
	uint8_t paddle[2][2], paddleButtons[2];
	// Or a light gun in the first: where it last saw the picture, in low resolution's dots
	bool gun, gunTrigger;
	uint16_t gunX, gunY;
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

struct StBlitter {
	uint8_t r[64];               // its registers, as they're in memory
	uint16_t wide;               // the words of a line
	uint8_t within;              // a line's begun
	uint16_t bus;                // what was on it last
	uint32_t reads, words;       // the line's reads to come, and the last two words, the newest low
	uint64_t at;                 // when it has the bus again
};

// The STE's sampled sound, and the chip its volumes are in
struct StSamples {
	uint8_t control, mode;       // bits 0 and 1: on, for ever; bits 0 and 1 the rate, 7 one channel
	uint32_t start, end, at, stop;   // what's asked for next, and what's playing
	uint8_t fifo[8], count;      // the bytes read ahead
	int8_t now[2];
	uint8_t active;              // a frame's being read
	uint8_t wait;                // steps until the next
	uint16_t data, mask;         // the volume chip's wires
	uint64_t sentAt;
	uint8_t master, left, right, mix, bass, treble;
	int64_t tone[2][2][2];       // a side's bass and treble: what went in and came out last, in 4096ths
};

enum { ST_HARDS = 2 };
struct StHard {
	uint8_t state, asks, status;
	uint8_t which;               // the disk the command's for, by its controller's number
	uint8_t error[ST_HARDS];     // each one's last
	uint8_t command[12], count, needs;
	uint8_t out;                 // to the disk
	uint16_t at, length;         // in the buffer
	uint32_t sector, left;       // and the sectors still to go, with this one
	uint64_t readyAt;
	uint8_t buffer[512];
};

enum StModel { ST_ST, ST_MEGA, ST_STE };

struct St {
	enum StModel model;          // set before power
	uint8_t rom[ST_ROM_MOST];
	uint32_t romSize, romAt;
	uint32_t ramSize;            // 512 KB, 1, 2 or 4 MB: set before power
	bool mono;                   // the monochrome monitor: set before power
	struct ArqDisk* disks[2];
	bool protect[2];
	bool locks;                  // stLocks was so of the game's disk
	struct Hard hard[ST_HARDS];  // on the DMA port, the first ones there are: set before power
	int64_t startTime;           // the keyboard's clock at power, seconds since 2000 began
	struct StInput input;
	struct StStart start;

	// What a save state holds. Nothing in it points outside.
	struct StState {
		uint64_t clock, next;    // the 68000's clocks, and when something else next happens
		uint8_t hbl, vbl;        // the two autovectored interrupts, waiting
		uint8_t config;          // the memory's
		uint8_t padRows;         // the STE's ports: a bit for each row asked for, port A's in the low half
		// The GLUE's and the Shifter's
		uint64_t lineAt;         // when this line began
		uint16_t line, lineClocks, at;   // which it is, how long, and how far it's been drawn
		uint8_t down, across;    // the display's enabled: this line, and here in it
		uint8_t sync, shift;
		uint8_t baseHigh, baseMid;
		uint32_t counter, counted[2];   // and what it was four and eight clocks ago
		uint16_t palette[16];
		uint16_t words[4], drawing[4];
		// The STE's: words more to each line, dots it begins in, and how; and the line's words when it does
		uint8_t baseLow, wider, scroll, scrollEarly;
		uint8_t scrolls, streamed;
		uint16_t scrollAt, scrollStop, stream[128];
		uint8_t fetched, drawn;  // words of the next sixteen clocks', and how many of this one's are out (16: none left)
		uint64_t enableAt[2];    // when timer B hears of the enable's end and beginning, 0 for not
		uint8_t top, sixty, sixtyNext;   // (the last by the end of a line)
		uint8_t starting;        // the disk's program is still to be started
		// The DMA chip's
		uint16_t dmaMode, dmaBus;   // what last passed between the processor and the disk chip
		uint8_t dmaSectors, dmaFill, dmaError;
		uint16_t dmaBytes;
		uint32_t dmaAt;
		uint8_t dmaFifo[16];
		uint64_t diskAt, diskLeft;
		struct StHard hard;
		struct Wd179x fdc;
		struct Mfp mfp;
		uint64_t mfpAt;          // in its own clocks
		uint32_t serialEdges;
		struct Ay8910 psg;
		uint64_t soundAt, soundPhase;
		uint32_t soundSum, soundSteps;
		int32_t soundLow, sampleSum[2];
		struct StBlitter blitter;
		struct StSamples samples;
		struct Rp5c01 calendar;
		uint64_t calendarAt;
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
uint16_t stDmaRead(struct St* st, uint32_t address);   // the blitter's: nothing answers with a bus error
void stDmaWrite(struct St* st, uint32_t address, uint16_t v);
// An .msa image's sectors, as an .st has them, for the caller to free; NULL for anything else
// Whether an image, by its fingerprint, is of a game that drives the disk chip itself without setting TOS's flock ($43E), as
// Atari asks of it: TOS's look at the drive in each vertical blank then now and then takes the end of a command the game waits
// for, and it hangs, here on the same settings every time. Its own commands set flock
bool stLocks(const uint8_t* data, size_t size);
uint8_t* stMsaUnpack(const uint8_t* data, size_t size, size_t* outSize);
uint8_t stBlitGet(const struct St* st, unsigned reg);
void stBlitPut(struct St* st, unsigned reg, uint8_t v);
bool stBlitBusy(const struct St* st);
void stBlitRun(struct St* st);
bool stDmaByte(struct St* st, uint8_t* v, bool out);   // a disk's byte through the DMA chip: false when its count's run out
void stHardRun(struct St* st);
void stHardReset(struct St* st);
void stHardLoaded(struct St* st);
uint8_t stHardRead(struct St* st);           // its status
void stHardWrite(struct St* st, bool more, uint8_t v);   // a command's first byte, or one more
void stBlitChanged(struct St* st);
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
