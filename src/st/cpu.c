/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The ST's 68000: Arqulators' core on the ST's bus
#define M68K_FAULTS
#include "m68k.h"
#include "st.h"

#include <setjmp.h>
#include <string.h>

static struct M68000 cpu;
static struct St* machine;
static jmp_buf faultJump;
enum { LINE_MOST = 512 };        // more than a line's bytes: none further on has been read by an event's time
static bool programs;            // this read is of the program, for a bus error's frame

// The MMU gives the processor every other two clocks of the memory, so one that comes between waits
static inline void align(void) { machine->m.clock = (machine->m.clock + 3) & ~3ull; }

static inline uint16_t busRead(uint32_t address, bool upper, bool lower) {
	address &= 0xFFFFFE;
	if (address < 0x400000) {
		align();
		if (address < 8) {
			if (!cpu.r.s) {
				stBusError(address, true);
			}
			return (uint16_t) (machine->rom[address] << 8 | machine->rom[address + 1]);
		}
		if (address < 0x800 && !cpu.r.s) {
			stBusError(address, true);
		}
		uint32_t const at = stRamAt(machine, address);
		return at == UINT32_MAX ? 0xFFFF : (uint16_t) (machine->ram[at] << 8 | machine->ram[at + 1]);
	}
	if (address - machine->romAt < machine->romSize) {
		const uint8_t* const p = machine->rom + (address - machine->romAt);
		return (uint16_t) (p[0] << 8 | p[1]);
	}
	if (address >= 0xFF8000 && cpu.r.s) {
		return stIoRead(machine, address, upper, lower);
	}
	if (address >= 0xFA0000 && address < 0xFF0000) {
		return 0xFFFF;   // the cartridge's, with none in, and the rest of the ROMs'
	}
	stBusError(address | !upper, true);
}

static inline void busWrite(uint32_t address, uint16_t v, bool upper, bool lower) {
	address &= 0xFFFFFE;
	if (address < 0x400000) {
		align();
		if (address < 8 || (address < 0x800 && !cpu.r.s)) {
			stBusError(address | !upper, false);
		}
		if (__builtin_expect(machine->m.down && address - machine->m.counter < LINE_MOST, 0)) {
			stVideoRun(machine);   // (what's shown before it is as it was)
		}
		uint32_t const at = stRamAt(machine, address);
		if (at != UINT32_MAX) {
			if (upper) {
				machine->ram[at] = (uint8_t) (v >> 8);
			}
			if (lower) {
				machine->ram[at + 1] = (uint8_t) v;
			}
		}
		return;
	}
	if (address >= 0xFF8000 && cpu.r.s) {
		stIoWrite(machine, address, v, upper, lower);
		return;
	}
	stBusError(address | !upper, false);
}

static inline uint16_t fetch(uint32_t address) {
	programs = true;
	uint16_t const v = busRead(address, true, true);
	programs = false;
	return v;
}

#define m68k cpu
#define M68K_IDLE(clocks) (machine->m.clock += (clocks))
#define M68K_WAIT(clocks) (machine->m.clock += (clocks))
#define M68K_READ(upper, lower, address, data) busRead((address), (upper), (lower))
#define M68K_FETCH(address) fetch(address)
#define M68K_WRITE(upper, lower, address, data) busWrite((address), (data), (upper), (lower))
#define M68K_LOCKABLE 1
#define M68K_IACK(level) (machine->m.clock += (level) == 6 ? 8 : 12)
#define M68K_ADDRESS_ERROR() longjmp(faultJump, 1)
#define M68K_SPLIT
#include "m68k.inc"

_Noreturn void stBusError(uint32_t address, bool read) {
	bool const program = programs;
	programs = false;
	m68kBusError(address, read, program);
	__builtin_unreachable();
}

bool stSupervisor(void) { return cpu.r.s; }

void stCpuReset(void) {
	const uint8_t* const r = machine->rom;
	memset(&cpu.r, 0, sizeof(cpu.r));
	cpu.r.s = 1;
	cpu.r.i = 7;
	cpu.r.a[7] = (uint32_t) r[0] << 24 | r[1] << 16 | r[2] << 8 | r[3];
	cpu.r.pc = (uint32_t) r[4] << 24 | r[5] << 16 | r[6] << 8 | r[7];
	if (!setjmp(faultJump)) {
		m_prefetch();
		m_prefetch();
	}
}

void stCpuPower(struct St* st) {
	machine = st;
	m68kPower();
	stCpuReset();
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

void stCpuRun(void) {
	setjmp(faultJump);
	while (!machine->frameDone) {
		if (machine->m.clock >= machine->m.next) {
			stEvents(machine);
		}
		if (__builtin_expect(stBlitBusy(machine), 0) && machine->m.clock >= machine->m.blitter.at) {
			stBlitRun(machine);
			continue;
		}
		if (cpu.r.halt || cpu.r.fault) {
			m68kInstruction();
		} else if (cpu.r.i < 6 && mfpAsks(&machine->m.mfp)) {
			int const vector = mfpAcknowledge(&machine->m.mfp);
			machine->m.next = machine->m.clock;
			m68kInterrupt(vector < 0 ? 24 : (uint32_t) vector, 6);
		} else if (cpu.r.i < 4 && machine->m.vbl) {
			machine->m.vbl = 0;
			m68kInterrupt(Vector_Level1 + 3, 4);
		} else if (cpu.r.i < 2 && machine->m.hbl) {
			machine->m.hbl = 0;
			m68kInterrupt(Vector_Level1 + 1, 2);
		} else if (cpu.r.stop) {
			uint64_t const to = (machine->m.next + 3) & ~3ull;
			machine->m.clock = to > machine->m.clock ? to : machine->m.clock + 4;
		} else if (__builtin_expect(cpu.r.t, 0)) {
			traced();
		} else {
			bool const supervisor = cpu.r.s;
			m68kInstruction();
			if (__builtin_expect(cpu.r.ird == 0x4E70, 0) && supervisor) {
				stResetPin(machine);
			}
		}
	}
}

uint32_t stCpuPc(void) { return cpu.r.pc; }
size_t stCpuStateSize(void) { return sizeof(cpu.r); }
void stCpuStateSave(uint8_t* out) { memcpy(out, &cpu.r, sizeof(cpu.r)); }
void stCpuStateLoad(const uint8_t* in) {
	memcpy(&cpu.r, in, sizeof(cpu.r));
	m68kLoaded();
}
