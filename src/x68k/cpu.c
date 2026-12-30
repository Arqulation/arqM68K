/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The X68000's 68000: Arqulators' core on its bus
#define M68K_FAULTS
#include "m68k.h"
#include "x68k.h"

#include <setjmp.h>
#include <string.h>

static struct M68000 cpu;
static struct X68* machine;
static jmp_buf faultJump;
static bool programs;            // this read is of the program, for a bus error's frame

static inline uint16_t busRead(uint32_t address, bool upper, bool lower) {
	address &= 0xFFFFFE;
	if (__builtin_expect(address < machine->ramSize, 1)) {
		if (__builtin_expect(machine->m.low, 0) && address < 0x10000) {
			return machine->ipl[(0x10000 + address) >> 1];
		}
		if (__builtin_expect(!cpu.r.s, 0) && address < (machine->m.area + 1u) << 13) {
			x68BusError(address | !upper, true);
		}
		return machine->ram[address >> 1];
	}
	if (address >= 0xFC0000) {   // (twice over: later machines have a SCSI ROM in the first half)
		if (!cpu.r.s) {
			x68BusError(address | !upper, true);
		}
		machine->m.low &= address < 0xFF0000;
		machine->m.clock++;
		return machine->ipl[(address & 0x1FFFF) >> 1];
	}
	if (address < 0xC00000) {
		x68BusError(address | !upper, true);
	}
	return x68Read(machine, address, upper, lower);
}

static inline void busWrite(uint32_t address, uint16_t v, bool upper, bool lower) {
	address &= 0xFFFFFE;
	if (__builtin_expect(address < machine->ramSize, 1)) {
		if (__builtin_expect(!cpu.r.s, 0) && address < (machine->m.area + 1u) << 13) {
			x68BusError(address | !upper, false);
		}
		uint16_t* const p = &machine->ram[address >> 1];
		*p = upper && lower ? v : upper ? (uint16_t) ((v & 0xFF00) | (*p & 0xFF)) : (uint16_t) ((*p & 0xFF00) | (v & 0xFF));
		return;
	}
	if (address < 0xC00000 || address >= 0xFC0000) {
		x68BusError(address | !upper, false);
	}
	x68Write(machine, address, v, upper, lower);
}

// The DMA takes the bus in the middle of an instruction: a disk's bytes come faster than the longest divide ends
static __attribute__((noinline)) void passSlowly(uint64_t to) {
	struct X68State* const m = &machine->m;
	while (m->next < to && !machine->frameDone) {
		m->clock = m->next > m->clock ? m->next : m->clock;
		uint64_t const at = m->clock;
		x68Events(machine);
		while (x68DmaBusy(machine) && !machine->frameDone) {
			x68DmaRun(machine);
			if (m->clock >= m->next) {
				x68Events(machine);
			}
		}
		to += m->clock - at;
	}
	m->clock = to > m->clock ? to : m->clock;
}

static inline void pass(unsigned clocks) {
	uint64_t const to = machine->m.clock + clocks;
	if (__builtin_expect(to > machine->m.next, 0)) {
		passSlowly(to);
	} else {
		machine->m.clock = to;
	}
}

// A bus cycle ends before a channel at a limited rate has the bus
static inline void passBus(unsigned clocks) {
	uint64_t const to = machine->m.clock + clocks;
	if (__builtin_expect(to > machine->m.next, 0) && (machine->m.next <= machine->m.clock || x68DmaNext(machine) == UINT64_MAX)) {
		passSlowly(to);
	} else {
		machine->m.clock = to;
	}
}

static inline uint16_t fetch(uint32_t address) {
	programs = true;
	uint16_t const v = busRead(address, true, true);
	programs = false;
	return v;
}

#define m68k cpu
#define M68K_IDLE(clocks) pass(clocks)
#define M68K_WAIT(clocks) passBus(clocks)
#define M68K_READ(upper, lower, address, data) busRead((address), (upper), (lower))
#define M68K_FETCH(address) fetch(address)
#define M68K_WRITE(upper, lower, address, data) busWrite((address), (data), (upper), (lower))
#define M68K_LOCKABLE 1
#define M68K_IACK(level) ((void) 0)
#define M68K_ADDRESS_ERROR() longjmp(faultJump, 1)
#define M68K_SPLIT
#include "m68k.inc"

_Noreturn void x68BusError(uint32_t address, bool read) {
	bool const program = programs;
	programs = false;
	machine->badAt[machine->bad++ & 7] = address;
	m68kBusError(address, read, program);
	__builtin_unreachable();
}

bool x68Supervisor(void) { return cpu.r.s; }

void x68CpuReset(void) {
	const uint16_t* const r = machine->ipl + 0x8000;
	memset(&cpu.r, 0, sizeof(cpu.r));
	cpu.r.s = 1;
	cpu.r.i = 7;
	cpu.r.a[7] = (uint32_t) r[0] << 16 | r[1];
	cpu.r.pc = (uint32_t) r[2] << 16 | r[3];
	if (!setjmp(faultJump)) {
		m_prefetch();
		m_prefetch();
	}
}

void x68CpuPower(struct X68* x) {
	machine = x;
	m68kPower();
	x68CpuReset();
}

static void traced(void) {
	bool const wasSupervisor = cpu.r.s;
	m68kInstruction();
	uint16_t const op = cpu.r.ird;
	bool const traps = (op & 0xFFF0) == 0x4E40 || op == 0x4E76 || (op & 0xF1C0) == 0x4180 || (op & 0xF0C0) == 0x80C0;
	bool const setsStatus = op == 0x4E72 || op == 0x4E73 || (op & 0xFFC0) == 0x46C0 || op == 0x027C || op == 0x0A7C;
	if (cpu.r.t || traps || (setsStatus && wasSupervisor)) {
		m_exception(Exception_Trap, Vector_Trace, 0);
	}
}

void x68CpuRun(void) {
	setjmp(faultJump);
	while (!machine->frameDone) {
		if (machine->m.clock >= machine->m.next) {
			x68Events(machine);
		}
		if (__builtin_expect(x68DmaBusy(machine), 0)) {
			x68DmaRun(machine);
			continue;
		}
		int const level = cpu.r.halt || cpu.r.fault ? 0 : x68Interrupt(machine, cpu.r.i);
		if (level) {
			m68kInterrupt((uint32_t) x68Acknowledge(machine, level), (uint8_t) level);
		} else if (cpu.r.halt || cpu.r.fault) {
			m68kInstruction();
		} else if (cpu.r.stop) {
			machine->m.clock = machine->m.next > machine->m.clock ? machine->m.next : machine->m.clock + 4;
		} else if (__builtin_expect(cpu.r.t, 0)) {
			traced();
		} else {
			m68kInstruction();
		}
	}
}

uint32_t x68CpuPc(void) { return cpu.r.pc; }
size_t x68CpuStateSize(void) { return sizeof(cpu.r); }
void x68CpuStateSave(uint8_t* out) { memcpy(out, &cpu.r, sizeof(cpu.r)); }
void x68CpuStateLoad(const uint8_t* in) {
	memcpy(&cpu.r, in, sizeof(cpu.r));
	m68kLoaded();
}
