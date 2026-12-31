/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CDI_MACHINE_H
#define CDI_MACHINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct Disc;

// The player: an SCC68070 with a megabyte of memory, and CD-RTOS answered from here (rtos.c) in place of
// a player's ROM.
//
// Memory, for now one megabyte from 0: the Green Book's two banks of 512 KiB (VII.1.4) end to end. The
// lowest 16 KiB are the system's, as it says the kernel's are: the exception vectors, the words they
// point at (CDI_STUBS) and the system's stack. A player has its banks apart, and where is its maker's
// choice.
enum {
	CDI_BASE_SIZE = 0x100000,   // the two banks every player has
	// The Digital Video cartridge's memory after them (where a player has it is its maker's choice): a
	// megabyte of its own, and the MPEG video buffer, half a megabyte, which is a program's to use while
	// no MPEG picture plays (the Green Book's IX.7)
	CDI_CARTRIDGE_SIZE = 0x100000,
	CDI_VIDEO_BUFFER = CDI_BASE_SIZE + CDI_CARTRIDGE_SIZE,
	CDI_RAM_SIZE = CDI_VIDEO_BUFFER + 0x80000,
	CDI_BANK_SIZE = 0x80000,
	CDI_STUBS = 0x400,          // 256 words, an RTE each: vector n points at the nth
	CDI_TICK = 150000,          // the processor's clocks between the system clock's ticks, 100 a second
	CDI_TICK_VECTOR = 30,       // the vector its interrupt takes here (a player's is its system's choice)
	CDI_SYSTEM_STACK = 0x4000,  // the supervisor stack's top, and the end of the system's memory
};

// Why cdiRun came back
enum {
	CDI_RAN,          // the clocks asked for went by
	CDI_STOPPED,      // the system stopped it: a call nothing answers yet, or the program's exit
	CDI_EXCEPTION,    // the processor took an exception no program handles (cdiStopVector says which)
	CDI_HALTED,       // the processor halted on a double fault
};

extern uint8_t cdiRam[CDI_RAM_SIZE];

void cdiPower(void);
// Runs the processor for about so many of its clocks.
int cdiRun(uint64_t clocks);
int cdiStopVector(void);
uint64_t cdiClock(void);

// The processor's registers, for the system's calls and the runner: d0-d7 are 0-7, a0-a7 8-15.
uint32_t cdiReg(int n);
void cdiSetReg(int n, uint32_t value);
uint32_t cdiPc(void);
// The condition codes: the status register's low five bits.
uint32_t cdiCcr(void);
void cdiSetCcr(uint32_t value);
// The user's stack pointer while the processor is in supervisor state, as it is in a call.
uint32_t cdiUsp(void);
void cdiSetUsp(uint32_t value);
// A process's first registers: the program counter, the status register (user state) and the user's stack
// pointer in a7.
void cdiStart(uint32_t pc);
// No program has anything to do: the time goes straight to the clock's next tick.
void cdiIdle(void);
// Asks cdiRun to come back after the instruction or call under way.
void cdiStop(void);

// Memory as the processor sees it, for the system: 0 and nothing done outside it.
uint32_t cdiRead8(uint32_t address);
uint32_t cdiRead16(uint32_t address);
uint32_t cdiRead32(uint32_t address);
void cdiWrite8(uint32_t address, uint32_t value);
void cdiWrite16(uint32_t address, uint32_t value);
void cdiWrite32(uint32_t address, uint32_t value);

// rtos.c: the disc's program loaded and made the first process (false when the disc has none that loads),
// and a system call answered, which the processor has just trapped for. log, when set, gets a line for
// every call.
bool cdiRtosStart(struct Disc* d, void (*log)(const char* line));
// Whether the player has the Digital Video cartridge, for the starts after this. It has, until told otherwise.
void cdiRtosCartridge(bool fitted);
void cdiRtosCall(void);
// TRAP #1 to #15, a call of a trap handler's.
void cdiRtosTrap(int number);
// Another exception, by its vector: false when the system has nothing to do for it, and the run stops.
bool cdiRtosException(int vector);
// The processor is at the nth of the words after the vectors' (CDI_STUBS + 512 on): a system call's first
// routine, reached from a program's own.
void cdiRtosService(int code);
// The pointing device moved (in high resolution pixels) or its buttons changed (bit 0 the first, bit 1 the second).
void cdiRtosPointer(int moveX, int moveY, unsigned buttons);
// The picture as the display control programs make it now: CDI_PICTURE_WIDTH by CDI_PICTURE_LINES pixels
// (cdi/picture.h), each 0x00RRGGBB.
void cdiRtosPicture(uint32_t* pixels);
// The battery RAM's 8 KB, which outlast the power: a frontend keeps them as the game's saved file.
uint8_t* cdiRtosKept(size_t* size);
// The system's part of a save state: so many bytes written, or put back and checked.
size_t cdiRtosStateSize(void);
void cdiRtosStateSave(uint8_t* out);
bool cdiRtosStateIts(const uint8_t* in);   // whether one was made with the disc that is in
void cdiRtosStateLoad(const uint8_t* in);

// A save state of the whole machine: its size, which doesn't change; and false from cdiLoadState for one
// that isn't this machine's, or was made with another disc.
size_t cdiStateSize(void);
bool cdiSaveState(void* out);
bool cdiLoadState(const void* in, size_t size);

#endif
