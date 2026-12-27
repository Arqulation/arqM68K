/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQM68K_X68K_H
#define ARQM68K_X68K_H

// The Sharp X68000: a 68000 at 10 MHz (the XVI's at 16.7), Sharp's own three video chips (the CRTC, the video controller and the
// sprite controller), an HD63450 DMA controller, a 68901, a YM2151 and an MSM6258 for sound, a uPD72065 with two 1.2 MB drives, a
// Z8530 with the mouse on it, an 8255 with the joysticks and an RP5C15 clock. From Kuwano's Inside X68000 (1992) and the chips' data
// sheets.

#include "mc68901.h"
#include "opm.h"
#include "rp5c01.h"
#include "upd765.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	X68_RAM_MOST = 12 << 20, X68_IPL_SIZE = 128 << 10, X68_FONT_SIZE = 768 << 10, X68_SRAM_SIZE = 16 << 10,
	X68_WIDTH = 1024, X68_HEIGHT = 1024, X68_SOUND_HZ = 62500, X68_SOUND_MOST = 4096,
	X68_XDF_SIZE = 77 * 2 * 8 * 1024,      // an .xdf's: the sectors of its usual disk
};

struct X68Input {
	uint8_t keys[16];            // a bit for each key held, by its code
	int mouseX, mouseY;          // how far the mouse has moved since the last frame: right and down
	bool left, right;            // its buttons
	uint8_t stick[2];            // bits 0 to 3 up, down, left and right, 5 trigger A and 6 trigger B: 1 for pressed
};

struct X68Dma {
	uint8_t csr, cer, dcr, ocr, scr, ccr, niv, eiv, mfc, cpr, dfc, bfc;
	uint8_t asked;               // the device's request
	uint8_t first;               // the first operand is still to be moved (requests of its own, then the device's)
	uint16_t mtc, btc;
	uint32_t mar, dar, bar;
};

struct X68Scc {
	uint8_t pointer;             // the register the next access is to
	uint8_t wr[2][16];           // channel A (the serial port) and B (the mouse)
	uint8_t fifo[3], count;      // what B's received
	uint8_t vector, master;
	bool inService;        // its interrupt was acknowledged: no other comes until the program ends it with a command
};

struct X68Mouse {
	uint8_t bytes[3], count;     // still to be sent
	uint64_t at;                 // when the next has arrived
	int32_t x, y;                // moved since it was last asked
	uint8_t buttons, line;
};

struct X68Keyboard {
	uint8_t queue[64], first, count;
	uint8_t keys[16];
	uint8_t enabled, leds, delay, repeat;
	uint8_t held;                // the key that repeats, 0 for none
	uint64_t byteAt, repeatAt;
};

struct X68Adpcm {
	uint8_t playing, recording, data, high;   // high: the byte's upper half is next
	int16_t signal;
	uint8_t step;
	uint64_t at;                 // when the next sample's made, in 65536ths of a clock
};

// The hard disk's in memory, the caller's: whole sectors of 256 bytes. What's written is kept apart from it, for the save states to have;
// past so many sectors it goes on the disk itself, with a bit set for each
enum { X68_KEPT = 4096, X68_HARD_SECTOR = 256 };
struct X68Hard {
	uint8_t* data;
	uint8_t* over;               // the bits
	uint32_t sectors;
	uint32_t writes;             // how many there have been
	struct X68Kept {
		uint64_t disk;           // which it is, for the states
		uint32_t count;
		uint32_t at[X68_KEPT];
		uint8_t data[X68_KEPT][X68_HARD_SECTOR];
	} kept;
};

struct X68Sasi {
	uint64_t readyAt;            // in the processor's clocks
	uint32_t sector, left;
	uint16_t at, length;
	uint8_t phase, ready, started, status;
	uint8_t command[6], sense[4], buffer[256];
};

struct X68 {
	uint32_t hz;                 // the processor's clock, 10000000 or 16666667: set before power
	uint32_t ramSize;            // 1 to 12 MB: set before power
	struct ArqDisk* disks[2];    // as they were put in: one that's been ejected isn't in drives until it's back
	struct X68Hard hard;             // on the SASI port: set before power
	struct Upd765Drives drives;  // the disks in, and their holes
	bool alone;                  // draws on the machine's own core, not on a second one
	int64_t startTime;           // the clock's at power, seconds since 2000 began
	struct X68Input input;
	uint16_t ipl[X68_IPL_SIZE / 2], font[X68_FONT_SIZE / 2];
	bool hasIpl, hasFont;

	// What a save state holds. Nothing in it points outside.
	struct X68State {
		uint64_t clock, next;    // the processor's clocks, and when something else next happens
		uint8_t low;             // the ROM's still at 0
		bool settled;            // the battery-backed settings have been seen to since the reset
		uint8_t area, contrast, port3, keyControl, sramOpen, off;
		// The CRTC
		uint16_t crtc[24];
		uint8_t operation;       // E80480
		uint8_t phase;           // of the line: X68_SYNC and the rest
		uint8_t field, clearing;
		uint16_t line;
		uint64_t lineAt, phaseAt;   // when it began and when its next phase does, in 65536ths of a clock
		// The video controller and the sprites'
		uint16_t graphicPalette[256], textPalette[256];
		uint16_t video[3];
		uint16_t sprite[512], background[9];
		// The rest
		struct Mfp mfp;
		uint64_t mfpAt;          // in its own clocks
		uint32_t serialEdges;
		struct X68Dma dma[4];
		uint8_t dmaRate;         // the general control register
		uint8_t dmaTurn;
		struct Opm opm;
		uint64_t opmAt;          // in its own clocks
		uint8_t opmPins;
		struct X68Adpcm adpcm;
		uint8_t ppiC;
		struct Upd765 fdc;
		uint64_t fdcAt;          // in nanoseconds
		uint64_t backAt[2];      // when an ejected disk is put back; 0 for one that's in
		uint8_t fdcLine, sasiLine, ioWaiting, ioMask, ioVector, driveControl, driveSelect;
		struct X68Sasi sasi;
		struct X68Scc scc;
		struct X68Mouse mouse;
		struct X68Keyboard keyboard;
		struct Rp5c01 calendar;
		uint64_t secondAt;
	} m;
	uint16_t sram[X68_SRAM_SIZE / 2];
	bool sramChanged;
	uint16_t graphics[512 * 512];         // a dot a word: its four pages' four bits
	uint16_t text[4][65536];
	uint16_t patterns[16384];
	uint16_t ram[X68_RAM_MOST / 2];

	bool frameDone, colorsStale;
	uint32_t badAt[8];           // the last addresses nothing answered at, and how many there have been
	uint32_t bad;
	int width, height;           // of the picture
	int nextWidth, nextHeight;
	uint32_t picture[X68_WIDTH * X68_HEIGHT];
	uint32_t colors[65536];
	int16_t samples[X68_SOUND_MOST * 2];
	int soundFrames;
};

enum { X68_SYNC, X68_BACK, X68_SHOWN, X68_FRONT };

bool x68SetIpl(struct X68* x, const uint8_t* data, size_t size);
bool x68SetFont(struct X68* x, const uint8_t* data, size_t size);
void x68Power(struct X68* x);
void x68Reset(struct X68* x);
void x68Insert(struct X68* x, int drive, struct ArqDisk* disk, bool protect);
void x68RunFrame(struct X68* x);
double x68Fps(const struct X68* x);
size_t x68StateSize(const struct X68* x);
bool x68SaveState(const struct X68* x, void* out);
bool x68LoadState(struct X68* x, const void* in, size_t size);
// A disk from an image: .dim, .xdf, .hdm and .2hd, and .d88
struct ArqDisk* x68DiskOpen(const uint8_t* data, size_t size);

// Between its parts
void x68Events(struct X68* x);
uint16_t x68Read(struct X68* x, uint32_t address, bool upper, bool lower);    // from 0xC00000 up; it may end in a bus error
void x68Write(struct X68* x, uint32_t address, uint16_t v, bool upper, bool lower);
_Noreturn void x68BusError(uint32_t address, bool read);
bool x68Supervisor(void);
void x68CpuPower(struct X68* x);
void x68CpuReset(void);
void x68CpuRun(void);
uint32_t x68CpuPc(void);
size_t x68CpuStateSize(void);
void x68CpuStateSave(uint8_t* out);
void x68CpuStateLoad(const uint8_t* in);
int x68Interrupt(struct X68* x, unsigned mask);              // the level of what's asking above the mask, 0 for none
int x68Acknowledge(struct X68* x, int level);                // its vector

void x68VideoPower(struct X68* x);
void x68VideoRun(struct X68* x);                             // brings the beam to the clock
void x68VideoDrawn(void);                                 // waits till every line so far is in the picture
void x68VideoEnd(void);                                   // and lets the second core go
uint16_t x68VideoRead(struct X68* x, uint32_t address);
void x68VideoWrite(struct X68* x, uint32_t address, uint16_t v, bool upper, bool lower);
void x68Pins(struct X68* x, uint8_t set, uint8_t clear);     // the 68901's

uint16_t x68DmaRead(struct X68* x, uint32_t address);
void x68DmaWrite(struct X68* x, uint32_t address, uint16_t v, bool upper, bool lower);
void x68DmaAsk(struct X68* x, int channel, bool asked);
bool x68DmaBusy(const struct X68* x);                        // a channel wants the bus now
void x68DmaRun(struct X68* x);                               // one operand
int x68DmaVector(struct X68* x, bool take);                  // -1 when no channel interrupts
// The DMA controller's accesses: false where nothing answers
bool x68BusGet(struct X68* x, uint32_t address, uint16_t* v, bool upper, bool lower);
bool x68BusPut(struct X68* x, uint32_t address, uint16_t v, bool upper, bool lower);
void x68SasiRun(struct X68* x);
const uint8_t* x68HardSector(const struct X68* x, uint32_t sector);
void x68HardStore(struct X68* x, uint32_t sector, const uint8_t* data);
uint8_t x68SasiRead(struct X68* x, unsigned reg);
void x68SasiWrite(struct X68* x, unsigned reg, uint8_t v);
void x68SasiLine(struct X68* x, bool asks);                  // its interrupt
void x68DiskEnds(struct X68* x);                             // the DMA controller's done with the floppy's block

#endif
