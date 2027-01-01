/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The A1200's 68EC020: Arqulators' core on the Amiga's bus, at twice the 68000's clock, with its instruction cache.
// The chips' memory and the ROM are 32 bits wide, the registers and the CIAs 16. With AMI_CPU30, for cpu30.c, it's the
// A4000's 68EC030, at a clock of its own, with 32 bits of address and a cache for data too.
#include "m68020.h"
#include "ami.h"

#include <string.h>

#ifdef AMI_CPU30
#define ADDRESSES 0xFFFFFFFFu
enum { CLOCK = 25000000, PART = 1 << 16 };   // (PART: of a 68000's clock)
#else
#define ADDRESSES 0xFFFFFFu
enum { PART = 2 };
#endif

// What a save state holds of it
static struct {
	struct M68020 r;
	uint32_t half;          // how far past m.clock it is, in PARTs of a clock
	uint32_t tag[64];       // the instruction cache: the address of each longword with 1 for a supervisor's, 2 for none
	uint32_t data[64];
#ifdef AMI_CPU30
	// The data cache only saves time: nothing but the processor writes the memory it's for, and it writes through
	uint32_t kept[64];
	uint32_t access[7];
	uint16_t accessStatus;
#endif
} cpu20;
static struct Ami* machine;

#ifdef AMI_CPU30
static uint32_t step;       // a clock of its own, in PARTs of the 68000's
#else
enum { step = 1 };
#endif

static inline void idle(uint32_t clocks) {
	uint32_t const all = clocks * step + cpu20.half;
	machine->m.clock += all / PART;
	cpu20.half = all % PART;
}

// A cycle on the chips' bus starts with one of their clocks
static inline void aligned(void) {
	machine->m.clock = (machine->m.clock + (cpu20.half != 0) + 1) & ~UINT64_C(1);
	cpu20.half = 0;
}

#ifdef AMI_CPU30
enum { FAST_CLOCKS = 5 };  // (a guess, for memory of 80 ns with Ramsey. Not measured)
// Jumpers set the ROM's: at 25 MHz 5, 6, 7 or 8 clocks leave it 160, 200, 240 or 280 ns (worked out from the A3000's table
// of access times, which that fits at 16 MHz too). The A4000 comes set to 200, and the A3000's usual ROMs, of 250, need 280
#define ROM_CLOCKS (machine->model == AMI_A3000 ? 8 : 6)
#else
enum { FAST_CLOCKS = 3 };  // (memory of 32 bits that never has it wait)
#define ROM_CLOCKS 3       // (Commodore's functional specification of the A1200: 32 bits, 120 ns and no waits at 14 MHz. The CD32's is taken to be the same)
#endif

// Within a longword
static uint32_t cycleRead(unsigned size, uint32_t address) {
	uint32_t const whole = address & ADDRESSES & ~3u;
	unsigned const shift = 8 * (4 - (address & 3) - size);
	const uint8_t* const fast = amiFast(machine, whole);
#ifdef AMI_CPU30
	if (!fast && whole > 0xFFFFFF) {
		// (Nothing there: neither more memory nor a board)
		idle(FAST_CLOCKS);
		return size == 4 ? 0xFFFFFFFF : (1u << 8 * size) - 1;
	}
#endif
	const uint8_t* const p = fast ? fast : amiWide(machine, whole, true);
	if (p) {
		if (fast) {
			idle(FAST_CLOCKS);
		} else if (whole >= 0x200000 || amiOverlaid(machine)) {
			idle(ROM_CLOCKS);
		} else {
			aligned();
			amiWaitChips(machine);
			machine->m.clock += 4;
		}
		uint32_t const v = (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
		return v >> shift & (size == 4 ? 0xFFFFFFFF : (1u << 8 * size) - 1);
	}
	if (machine->model == AMI_CD32 && whole - 0xB80000 < 0x40) {
		// (32 bits wide. How long it takes isn't known: an access to the chips here)
		aligned();
		chipsRun(machine, machine->m.clock / 2);
		uint32_t const v = akikoRead(machine, whole & 0x3C);
		machine->m.clock += 4;
		return v >> shift & (size == 4 ? 0xFFFFFFFF : (1u << 8 * size) - 1);
	}
	uint32_t v = 0;
	aligned();
	while (size) {
		bool const word = !(address & 1) && size >= 2;
		uint16_t const data = amiRead(machine, address & 0xFFFFFE, !(address & 1), word || address & 1);
		machine->m.clock += 4;
		v = word ? v << 16 | data : v << 8 | (address & 1 ? data & 0xFF : data >> 8);
		address += word ? 2 : 1;
		size -= word ? 2 : 1;
	}
	return v;
}

static void cycleWrite(unsigned size, uint32_t address, uint32_t data) {
	uint8_t* const fast = amiFast(machine, address & ADDRESSES & ~3u);
	if (fast) {
		idle(FAST_CLOCKS);
		for (unsigned i = 0; i < size; i++) {
			fast[(address & 3) + i] = (uint8_t) (data >> 8 * (size - 1 - i));
		}
		return;
	}
#ifdef AMI_CPU30
	if (address > 0xFFFFFF) {
		idle(FAST_CLOCKS);
		return;
	}
#endif
	uint8_t* const p = amiWide(machine, address & 0xFFFFFC, false);
	aligned();
	if (p) {
		amiWaitChips(machine);
		for (unsigned i = 0; i < size; i++) {
			p[(address & 3) + i] = (uint8_t) (data >> 8 * (size - 1 - i));
		}
		machine->m.clock += 4;
		return;
	}
	if (machine->model == AMI_CD32 && (address & 0xFFFFFC) - 0xB80000 < 0x40) {
		unsigned const up = 8 * (4 - (address & 3) - size);
		uint32_t const mask = (size == 4 ? 0xFFFFFFFF : (1u << 8 * size) - 1) << up;
		chipsRun(machine, machine->m.clock / 2);
		akikoWrite(machine, address & 0x3C, data << up, mask);
		machine->quietTo = machine->plainTo = 0;
		machine->m.clock += 4;
		return;
	}
	while (size) {
		// (A byte is on both halves of the bus)
		bool const word = !(address & 1) && size >= 2;
		uint32_t const part = word ? data >> 8 * (size - 2) & 0xFFFF : (data >> 8 * (size - 1) & 0xFF) * 0x101;
		amiWrite(machine, address & 0xFFFFFE, (uint16_t) part, !(address & 1), word || address & 1);
		machine->m.clock += 4;
		address += word ? 2 : 1;
		size -= word ? 2 : 1;
	}
}

static uint32_t busRead(unsigned size, uint32_t address) {
	address &= ADDRESSES;
	unsigned const first = 4 - (address & 3);
	if (size <= first) {
		return cycleRead(size, address);
	}
	uint32_t const high = cycleRead(first, address);
	return high << 8 * (size - first) | cycleRead(size - first, (address + first) & ADDRESSES);
}

static void busWrite(unsigned size, uint32_t address, uint32_t data) {
	address &= ADDRESSES;
	unsigned const first = 4 - (address & 3);
	if (size <= first) {
		cycleWrite(size, address, data);
		return;
	}
	cycleWrite(first, address, data >> 8 * (size - first));
	cycleWrite(size - first, (address + first) & ADDRESSES, data);
}

#ifdef AMI_CPU30
// The caches have lines of four longwords, each with its own mark that it's there, under one address: a longword of
// another line takes the whole one's place
static inline void lineTake(uint32_t* tags, unsigned at, uint32_t tag) {
	uint32_t* const line = tags + (at & ~3u);
	for (int i = 0; i < 4; i++) {
		line[i] = (line[i] ^ tag) & ~12u ? 2 : line[i];
	}
	tags[at] = tag;
}

// (The chips' memory and the registers aren't for the data cache, so the only longwords in it are the fast memory's)
static uint32_t dataRead(unsigned size, uint32_t address) {
	const uint8_t* const fast = amiFast(machine, address);
	unsigned const at = address >> 2 & 63;
	if (!(cpu20.r.cacrHigh & 1) || !fast || (address & 3) + size > 4) {
		return busRead(size, address);
	}
	uint32_t const tag = (address & ~3u) | cpu20.r.s;
	if (cpu20.kept[at] != tag) {
		if (!(cpu20.r.cacrHigh & 2)) {
			lineTake(cpu20.kept, at, tag);
		}
		return busRead(size, address);
	}
	idle(1);   // (its manual's 11.4: the two of a read, less one)
	uint32_t v = 0;
	for (unsigned i = 0; i < size; i++) {
		v = v << 8 | fast[i];
	}
	return v;
}

static void dataWrite(unsigned size, uint32_t address, uint32_t data) {
	if ((cpu20.r.cacrHigh & 0x23) == 0x21 && size == 4 && !(address & 3) && amiFast(machine, address)) {
		lineTake(cpu20.kept, address >> 2 & 63, address | cpu20.r.s);   // (WA: it's kept as it's written)
	}
	busWrite(size, address, data);
}
#else
#define dataRead busRead
#define dataWrite busWrite
#endif

static inline uint32_t program(uint32_t address) {
	unsigned const at = address >> 2 & 63;
	uint32_t const tag = address | cpu20.r.s;
	if (cpu20.r.cacr & 1 && cpu20.tag[at] == tag) {
		return cpu20.data[at];
	}
	uint32_t const data = busRead(4, address);
	if ((cpu20.r.cacr & 3) == 1) {
#ifdef AMI_CPU30
		lineTake(cpu20.tag, at, tag);
#endif
		cpu20.tag[at] = tag, cpu20.data[at] = data;
	}
	return data;
}

static void cacheClear(void) {
	for (int i = 0; i < 64; i++) {
		cpu20.tag[i] = 2;
	}
}

#ifdef AMI_CPU30
static void dataClear(void) {
	for (int i = 0; i < 64; i++) {
		cpu20.kept[i] = 2;
	}
}
#endif

static void cacheControl(unsigned bits) {
	if (bits & 8) {
		cacheClear();
	} else if (bits & 4) {
		cpu20.tag[cpu20.r.caar >> 2 & 63] = 2;
	}
#ifdef AMI_CPU30
	if (bits & 0x800) {
		dataClear();
	} else if (bits & 0x400) {
		cpu20.kept[cpu20.r.caar >> 2 & 63] = 2;
	}
#endif
}

// (The chips needn't come along until they may ask for an interrupt, or the bus does)
static unsigned interruptLevel(void) {
	uint64_t const now = machine->m.clock / 2;
	if (now >= machine->quietTo) {
		chipsRun(machine, now);
		machine->quietTo = chipsQuiet(machine);
	}
	while (machine->m.irqWaiting && now >= machine->m.irqAt[0]) {
		irqArrives(machine);
	}
	return machine->m.irq;
}

// Stopped, it goes on to the next look that may find one, 4 clocks at a time
static void stopped(void) {
	uint64_t next = machine->quietTo * 2;
	next = machine->m.irqWaiting && machine->m.irqAt[0] * 2 < next ? machine->m.irqAt[0] * 2 : next;
	next = machine->m.frameEnd < next ? machine->m.frameEnd : next;
	machine->m.clock += next > machine->m.clock ? (next - machine->m.clock + 1) / 2 * 2 : 2;
}

#define m68020 cpu20.r
#define M68020_IDLE(clocks) idle(clocks)
#define M68020_READ(size, address) dataRead((unsigned) (size), (address))
#define M68020_WRITE(size, address, data) dataWrite((unsigned) (size), (address), (data))
#define M68020_FETCH(address) program(address)
#define M68020_LEVEL() interruptLevel()
#define M68020_STOPPED() stopped()
#define M68020_ACKNOWLEDGE(level) (M68020_AUTOVECTOR + (level))
#define M68020_CACHE(bits) cacheControl(bits)
#define M68020_RESETS() amiResetPin(machine)
#ifdef AMI_CPU30
#define M68020_MC68030 1
#define M68020_ACCESS cpu20.access
#define M68020_ACCESS_STATUS cpu20.accessStatus
#endif
#include "m68020.inc"

static void reset(void) {
	cacheClear();
#ifdef AMI_CPU30
	dataClear();
#endif
	m68020Reset();
}

static void power(struct Ami* ami) {
	machine = ami;
	memset(&cpu20, 0, sizeof(cpu20));
	cacheClear();
#ifdef AMI_CPU30
	dataClear();
	step = (uint32_t) (amiClockHz(ami) / CLOCK * PART + 0.5);
#endif
	m68020Power();
}

static void run(void) {
	while (machine->m.clock < machine->m.frameEnd) {
		m68020Instruction();
	}
}

static uint32_t pc(void) { return cpu20.r.pc; }
static void save(uint8_t* out) { memcpy(out, &cpu20, sizeof(cpu20)); }

static void load(const uint8_t* in) {
	memcpy(&cpu20, in, sizeof(cpu20));
	cpu20.half %= PART;
	m68020Loaded();
}

#ifdef AMI_CPU30
const struct AmiCpu32 ami30 = { power, reset, run, pc, sizeof(cpu20), save, load };
#else
const struct AmiCpu32 ami20 = { power, reset, run, pc, sizeof(cpu20), save, load };
#endif
