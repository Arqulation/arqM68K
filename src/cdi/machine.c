/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cdi/machine.h"

#include "cdi/mpegsound.h"
#include "cdi/mpegvideo.h"
#include "cdi/picture.h"
#include "cdi/sound.h"

#define M68K_SCC68070
#define M68K_FAULTS
#include "m68k.h"

#include <setjmp.h>
#include <string.h>

uint8_t cdiRam[CDI_RAM_SIZE];
static struct M68000 cpu;
static jmp_buf faulted;
static uint64_t clock;
static uint64_t nextTick;
static bool stop;
static int stopVector;

static void m68kBusError070(u32 address, bool read, u32 data);

// The bus: memory, and a bus error everywhere else.
static inline u16 busRead(u32 address) {
	if (__builtin_expect(address >= CDI_RAM_SIZE, 0)) {
		m68kBusError070(address, true, 0);
	}
	return (u16) (cdiRam[address] << 8 | cdiRam[address + 1]);
}

static inline void busWrite(bool upper, bool lower, u32 address, u16 data) {
	if (__builtin_expect(address >= CDI_RAM_SIZE, 0)) {
		m68kBusError070(address, false, data);
	}
	if (upper) cdiRam[address] = (u8) (data >> 8);
	if (lower) cdiRam[address + 1] = (u8) data;
}

#define m68k cpu
#define M68K_IDLE(clocks) (clock += (clocks))
#define M68K_WAIT(clocks) (clock += (clocks))
#define M68K_READ(upper, lower, address, data) busRead(address)
#define M68K_WRITE(upper, lower, address, data) busWrite((upper), (lower), (address), (data))
#define M68K_LOCKABLE true
#define M68K_ADDRESS_ERROR() longjmp(faulted, 1)
#define M68K_SPLIT
#include "m68k.inc"

uint32_t cdiRead8(uint32_t address) {
	return address < CDI_RAM_SIZE ? cdiRam[address] : 0;
}

uint32_t cdiRead16(uint32_t address) {
	return cdiRead8(address) << 8 | cdiRead8(address + 1);
}

uint32_t cdiRead32(uint32_t address) {
	return cdiRead16(address) << 16 | cdiRead16(address + 2);
}

void cdiWrite8(uint32_t address, uint32_t value) {
	if (address < CDI_RAM_SIZE) cdiRam[address] = (uint8_t) value;
}

void cdiWrite16(uint32_t address, uint32_t value) {
	cdiWrite8(address, value >> 8);
	cdiWrite8(address + 1, value);
}

void cdiWrite32(uint32_t address, uint32_t value) {
	cdiWrite16(address, value >> 16);
	cdiWrite16(address + 2, value);
}

// Every vector points at a word of its own that holds an RTE, so the system is told of an exception by
// where the processor is: before the RTE of TRAP #0's runs the call is answered, the other traps' go to
// the trap handlers, and any other exception stops the run, until programs' own handlers are in
// (F$STrap).
void cdiPower(void) {
	memset(cdiRam, 0, sizeof(cdiRam));
	for (int n = 0; n < 256; n++) {
		cdiWrite32((uint32_t) n * 4, CDI_STUBS + (uint32_t) n * 2);
		cdiWrite16(CDI_STUBS + (uint32_t) n * 2, 0x4e73);
	}
	m68kPower();
	clock = 0;
	nextTick = CDI_TICK;
	stop = false;
	stopVector = 0;
	cpu.r.a[7] = CDI_SYSTEM_STACK;
}

void cdiStart(uint32_t pc) {
	if (setjmp(faulted)) return;
	m_writeSR(0);
	cpu.r.pc = pc;
	m_prefetch();
	m_prefetch();
}

uint32_t cdiReg(int n) {
	return n < 8 ? cpu.r.d[n] : cpu.r.a[n - 8];
}

void cdiSetReg(int n, uint32_t value) {
	if (n < 8) cpu.r.d[n] = value;
	else cpu.r.a[n - 8] = value;
}

uint32_t cdiPc(void) {
	return cpu.r.pc - 4;
}

uint32_t cdiCcr(void) {
	return m_readCCR();
}

void cdiSetCcr(uint32_t value) {
	m_writeCCR(value);
}

uint32_t cdiUsp(void) {
	return cpu.r.sp;
}

void cdiSetUsp(uint32_t value) {
	cpu.r.sp = value;
}

uint64_t cdiClock(void) {
	return clock;
}

int cdiStopVector(void) {
	return stopVector;
}

void cdiIdle(void) {
	if (clock < nextTick) clock = nextTick;
}

void cdiStop(void) {
	stop = true;
}

int cdiRun(uint64_t clocks) {
	uint64_t until = clock + clocks;
	stop = false;
	while (clock < until) {
		if (cpu.r.halt) return CDI_HALTED;
		if (__builtin_expect(clock >= nextTick, 0)) {
			// The system's clock: an interrupt that the system answers. One that comes while the processor is
			// in system state waits until it is out of it, so none is lost.
			if (!cpu.r.s && !cpu.r.fault) {
				nextTick += CDI_TICK;
				if (!setjmp(faulted)) m68kInterrupt(CDI_TICK_VECTOR, 6);
			}
		}
		uint32_t stub = cpu.r.pc - 4 - CDI_STUBS;
		if (__builtin_expect(stub < 1024 && !cpu.r.fault, 0)) {
			if (stub >= 512) {
				cdiRtosService((int) (stub - 512) >> 1);
			} else if (stub >> 1 < 32 || stub >> 1 > 47) {
				if (!cdiRtosException((int) (stub >> 1))) {
					stopVector = (int) (stub >> 1);
					return CDI_EXCEPTION;
				}
			} else if (stub >> 1 == 32) {
				cdiRtosCall();
			} else {
				cdiRtosTrap((int) (stub >> 1) - 32);
			}
			if (stop) return CDI_STOPPED;
		}
		if (!setjmp(faulted)) m68kInstruction();
	}
	return CDI_RAN;
}

// A save state: a mark, the memory, the processor, the clock, then the system's, the picture's and the
// sound's parts.
static const char mark[8] = { 'a', 'r', 'q', 'C', 'D', 'I', 0, 1 };

size_t cdiStateSize(void) {
	return sizeof(mark) + sizeof(cdiRam) + sizeof(cpu.r) + sizeof(clock) + sizeof(nextTick) + cdiRtosStateSize() + cdiPictureStateSize() + cdiSoundStateSize() + cdiMpegVideoStateSize() + cdiMpegSoundStateSize();
}

bool cdiSaveState(void* out) {
	uint8_t* p = out;
	memcpy(p, mark, sizeof(mark)), p += sizeof(mark);
	memcpy(p, cdiRam, sizeof(cdiRam)), p += sizeof(cdiRam);
	memcpy(p, &cpu.r, sizeof(cpu.r)), p += sizeof(cpu.r);
	memcpy(p, &clock, sizeof(clock)), p += sizeof(clock);
	memcpy(p, &nextTick, sizeof(nextTick)), p += sizeof(nextTick);
	cdiRtosStateSave(p), p += cdiRtosStateSize();
	cdiPictureStateSave(p), p += cdiPictureStateSize();
	cdiSoundStateSave(p), p += cdiSoundStateSize();
	cdiMpegVideoStateSave(p), p += cdiMpegVideoStateSize();
	cdiMpegSoundStateSave(p);
	return true;
}

bool cdiLoadState(const void* in, size_t size) {
	const uint8_t* p = in;
	size_t const system = sizeof(mark) + sizeof(cdiRam) + sizeof(cpu.r) + sizeof(clock) + sizeof(nextTick);
	if (size < cdiStateSize() || memcmp(p, mark, sizeof(mark)) || !cdiRtosStateIts(p + system)) return false;
	p += sizeof(mark);
	memcpy(cdiRam, p, sizeof(cdiRam)), p += sizeof(cdiRam);
	memcpy(&cpu.r, p, sizeof(cpu.r)), p += sizeof(cpu.r);
	m68kLoaded();
	memcpy(&clock, p, sizeof(clock)), p += sizeof(clock);
	memcpy(&nextTick, p, sizeof(nextTick)), p += sizeof(nextTick);
	// A tick is never further off than one tick's time, nor owed for longer than a second (one waits while
	// the processor is in system state)
	if (nextTick > clock + CDI_TICK || (nextTick < clock && clock - nextTick > 100 * (uint64_t) CDI_TICK)) nextTick = clock;
	cdiRtosStateLoad(p), p += cdiRtosStateSize();
	cdiPictureStateLoad(p), p += cdiPictureStateSize();
	cdiSoundStateLoad(p), p += cdiSoundStateSize();
	cdiMpegVideoStateLoad(p), p += cdiMpegVideoStateSize();
	cdiMpegSoundStateLoad(p);
	stop = false;
	return true;
}
