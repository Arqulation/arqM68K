/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// CD-RTOS, answered from here: what a player's ROM does for a disc's programs, by Microware's OS-9
// Technical Manual (2.4) and the Green Book's chapter VII. A disc's program is loaded and started as the
// manuals say a process is, and its system calls are answered below, one function a call, as far as they
// go; a call nothing answers yet is logged and stops the run.
#include "cdi/machine.h"

#include "cdi/files.h"
#include "disc.h"
#include "cdi/module.h"
#include "cdi/mpegsound.h"
#include "cdi/mpegvideo.h"
#include "cdi/picture.h"
#include "cdi/sound.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void (*logLine)(const char* line);
static struct Disc* disc;
// The types the state is made of, and the state: all of it that a save state keeps, in one struct.
enum { BLOCK = 16, MAX_FREE = 256 };
enum { MAX_MODULES = 64 };
enum { MAX_PROCESSES = 8, MAX_SIGNALS = 16 };
struct Context {
	uint32_t d[8], a[7], usp, pc;
	uint16_t sr;
};
struct Process {
	int state;
	int parent;                         // its number, or 0
	uint32_t priority;
	uint32_t status;                    // what it ended with, until its parent asks
	uint64_t wake;                      // the tick a sleeper wakes at, or 0 for a signal only
	struct Context context;             // its registers while another runs
	uint32_t intercepts;                // how many intercept routines it is inside, one in the other
	uint32_t signalMask;                // F$Sigmask's level: none come to it while it isn't 0
	uint16_t signals[MAX_SIGNALS];      // those still to come to it
	int signalCount;
	uint32_t intercept, interceptData;  // F$Icpt's routine and its a6
	uint32_t trapStack;                 // F$STrap's stack, or 0 for the process's own
	int event;                          // the event it waits on, the range it waits for, and its turn
	int32_t eventLow, eventHigh;
	uint64_t eventOrder;
	uint32_t traps[12];                 // and its routines, by vector (2 to 11), or 0
	uint32_t data, dataSize;            // its data area
	uint32_t module;                    // its program
	uint32_t used;                      // the clock's ticks that came while it ran
	char directory[2][64];              // where its paths without a device start from on the disc: for data, and for programs
	struct { uint32_t module, storage, size; } handlers[16];  // F$TLink's trap handlers, by trap
};
enum { MAX_EVENTS = 32 };
enum { MAX_ALARMS = 16 };
enum { MAX_SENDS = 64 };
enum { NVR_SIZE = 8192, NVR_NAME = 28 };
enum { MAX_PATHS = 32, PATH_NONE = 0, PATH_TERMINAL, PATH_NVR, PATH_DISC, PATH_DEVICE, PATH_NVR_DIRECTORY };
enum { MAX_SOUNDMAPS = 32, SOUND_GROUP = 128, SOUNDMAP_DESCRIPTOR = 48 };
enum { MAX_MOVIE_MAPS = 8, MOVIE_DESCRIPTOR = 64 };
enum { MAX_TABLES = 32, FCT_MOST = 1024, LCT_LINES = 1024, LCT_COLUMNS = 8, DCP_NOP = 0x10000000 };
enum { MAX_LINE_LINKS = 64 };
struct Sounding {
	uint32_t id;          // 0 for none
	int64_t whole;        // sample periods it takes
	int64_t sector;       // and one of its sectors takes
	uint32_t block;       // the status block
	struct Process* owner;
	uint32_t data;        // where its first sector to play is
	uint32_t sectors;     // how many are played before it starts over, for a loop
	uint32_t sent;        // how many the decoder has had
	uint8_t coding;
};

static struct Rtos {
	struct CdiLabel label;
	struct { uint32_t start, end; } freeMemory[MAX_FREE];
	int freeCount;
	struct { uint32_t address, size; int links; char name[32]; } modules[MAX_MODULES];
	struct Process processes[MAX_PROCESSES];
	struct Process* current;
	struct Process idle;          // what runs when none of them can: see nextProcess
	struct Process* turn;         // the last of them that ran
	uint64_t ticks;
	uint32_t fieldPart;   // hundredths of a field gone by since the last
	struct {
		char name[12];          // empty when free
		uint32_t id;
		int32_t value;
		int16_t waitStep, signalStep;
		uint32_t links;
	} events[MAX_EVENTS];
	uint32_t eventCount;   // how many have been made
	uint64_t eventOrders;  // and how many waits, to keep a queue's order
	struct {
		uint32_t id;              // 0 when free
		struct Process* owner;
		uint32_t signal;
		uint64_t due;
		uint32_t every;           // 0 for one that comes once
	} alarms[MAX_ALARMS];
	uint32_t alarmCount;
	uint8_t nvram[NVR_SIZE];   // the battery RAM, as its file manager lays it out: see nvrFormat
	struct {
		int kind;
		char file[NVR_NAME];   // the battery RAM's file, by its name
		struct CdiFile disc;   // or the disc's
		uint32_t position;
		uint8_t mode;
		int owner;             // the process that opened it
	} paths[MAX_PATHS];
	struct {
		bool active, paused;
		int path;
		struct Process* owner;
		uint32_t pcb;
		uint32_t sector, end;   // the next to come, and the one after the file's last
		uint32_t due;           // hundredths of a sector's time gone by
	} play;
	struct {
		uint32_t descriptor;   // 0 when free; the soundmap itself follows it
		uint32_t size;
	} soundmaps[MAX_SOUNDMAPS];
	uint32_t attenuation;
	struct {
		bool used, lines, high;
		uint8_t plane;
		uint16_t length;            // instructions, or lines as the program counts them
		uint16_t link, linkLine;    // a field table's line table, and the line of it to start at
		uint32_t data[LCT_LINES * LCT_COLUMNS];
	} tables[MAX_TABLES];
	struct {
		uint16_t from, line, to, toLine;   // from is 0 when free
	} lineLinks[MAX_LINE_LINKS];
	uint16_t executing[2];   // the field tables running in planes A and B; 0 for the system's own
	uint32_t videoSignal, videoSignalSkips;
	struct Process* videoAsker;
	uint32_t interlace;
	struct {
		int16_t x, y, originX, originY;
		uint16_t buttons;
		uint32_t signal;          // 0 when none is asked for
		struct Process* asker;
	} pointer;
	struct {
		bool shown;
		int16_t x, y, originX, originY, hitX, hitY;
		uint16_t width, height, resolution, blink;
		uint32_t color, blinkFields;   // the fields gone by since the blinking was set
		uint16_t pattern[16];
	} cursor;
	bool cartridge;   // the Digital Video cartridge is fitted: its memory, and its two decoders
	// The Digital Video cartridge's two decoders, as the Full Motion Manager's calls leave them
	struct Movie {
		uint32_t descriptor[MAX_MOVIE_MAPS];   // where each map's descriptor is, 0 for none
		bool playing, paused, shown;
		uint16_t events;                         // the events a signal is asked for (MV_Trigger, MA_Trigger)
		uint8_t owner;                           // the process that started the play, as its place among them
		uint32_t due;                            // toward the next picture: a thousandth of a picture a field's part
		bool started, starved, ending;           // sound decoded since the play began; none left to decode; the last picture is up
		uint16_t quiet;                          // ticks since any of its stream came from the disc
		uint16_t map;                            // the map being played
		uint32_t list, status;                   // the play control list or the map in memory, and the ASY block
		bool stamped;                            // a time stamp of its stream has come since the play began
		int64_t stamp;                           // the first one, and
		uint32_t units;                          // the pictures or samples presented since
		uint32_t header;                         // the sound's last frame header
	} movie[2];
	// The decoders' system clock, in 90,000ths of a second, set by the packs as they come from the disc
	int64_t movieClock, movieReference;
	bool movieClocked;
	struct Sounding sounding, soundNext;
	int64_t soundAt;
	struct { uint32_t routine, storage; } services[256];   // F$SSvc's: a program's own routines for calls
	uint32_t serviceFrame;   // the frame of the call that entered one
	bool serviceOwn;         // or of the tick, when it was entered for a signal of the system's own
	struct { uint8_t to; uint16_t signal; } sends[MAX_SENDS];   // the system's signals waiting for it
	int sendCount;
	uint32_t systemFrame;   // the frame of the call that entered a system state routine
	uint32_t callFrame;   // the exception frame of the call or tick being answered
	enum { SWITCH_NONE, SWITCH_SAVE, SWITCH_LOAD } switching;
} os;

// The request codes, the word after a TRAP #0. Microware's manual names the calls and leaves their
// numbers to the usr.l library that comes with OS-9; these are that library's as widely listed. The
// first calls of the programs tried agree with them.
enum {
	F_Link = 0x00, F_Load, F_UnLink, F_Fork, F_Wait, F_Chain, F_Exit, F_Mem, F_Send, F_Icpt, F_Sleep, F_SSpd, F_ID, F_SPrior, F_STrap,
	F_Time = 0x15, F_GPrDsc = 0x18, F_GBlkMp, F_UnLoad = 0x1d, F_RTE, F_TLink = 0x21, F_DatMod = 0x25, F_SetSys = 0x27, F_SRqMem = 0x28, F_SRtMem = 0x29, F_SSvc = 0x32, F_Event = 0x53, F_Alarm = 0x56, F_Sigmask = 0x57, F_SRqCMem = 0x5c,
	I_Create = 0x83, I_Open, I_ChgDir = 0x86, I_Delete, I_Seek, I_Read, I_Write, I_ReadLn, I_WritLn, I_GetStt, I_SetStt, I_Close,
};
static const char* const callNames[256] = {
	[0x00] = "F$Link", "F$Load", "F$UnLink", "F$Fork", "F$Wait", "F$Chain", "F$Exit", "F$Mem",
	[0x08] = "F$Send", "F$Icpt", "F$Sleep", "F$SSpd", "F$ID", "F$SPrior", "F$STrap", "F$PErr",
	[0x10] = "F$PrsNam", "F$CmpNam", "F$SchBit", "F$AllBit", "F$DelBit", "F$Time", "F$STime", "F$CRC",
	[0x18] = "F$GPrDsc", "F$GBlkMp", "F$GModDr", "F$CpyMem", "F$SUser", "F$UnLoad", "F$RTE", "F$GPrDBT",
	[0x20] = "F$Julian", "F$TLink", "F$DFork", "F$DExec", "F$DExit", "F$DatMod", "F$SetCRC", "F$SetSys",
	[0x28] = "F$SRqMem", "F$SRtMem", "F$IRQ", "F$IOQu", "F$AProc", "F$NProc", "F$VModul", "F$FindPD",
	[0x30] = "F$AllPD", "F$RetPD", "F$SSvc", "F$IODel",
	[0x37] = "F$GProcP", "F$Move", "F$AllRAM", "F$Permit", "F$Protect",
	[0x3f] = "F$AllTsk", "F$DelTsk",
	[0x4b] = "F$AllPrc", "F$DelPrc",
	[0x4e] = "F$FModul",
	[0x52] = "F$SysDbg", "F$Event", "F$Gregor", "F$SysID", "F$Alarm", "F$Sigmask", "F$ChkMem", "F$UAcct",
	[0x5a] = "F$CCtl", "F$GSPUMp", "F$SRqCMem", "F$POSK", "F$Panic", "F$MBuf", "F$Trans",
	[0x80] = "I$Attach", "I$Detach", "I$Dup", "I$Create", "I$Open", "I$MakDir", "I$ChgDir", "I$Delete",
	[0x88] = "I$Seek", "I$Read", "I$Write", "I$ReadLn", "I$WritLn", "I$GetStt", "I$SetStt", "I$Close",
	[0x92] = "I$SGetSt",
};

// The error codes used (the manual's appendix of them)
enum {
	E_PthFul = 200, E_BPNum = 201, E_BMode = 203, E_BMID = 205, E_MemFul = 207, E_UnkSvc = 208, E_BPAddr = 210, E_EOF = 211, E_PNNF = 216, E_CEF = 218, E_Write = 245,
	E_MNF = 221, E_Abort = 0x060a, E_NoPlay = 0x0609, E_KwnMod = 231, E_EvntID = 167, E_EvNF = 168, E_EvBusy = 169, E_IPrcID = 224, E_NoChld = 226, E_ITrap = 227, E_PrcFul = 229, E_BNam = 235, E_NotRdy = 246, E_DevBsy = 250,
};

enum { D0, D1, D2, D3, D4, D5, D6, D7, A0, A1, A2, A3, A4, A5, A6, A7 };

// Memory: what is free, as stretches in address order, in the blocks of 16 bytes F$SRqMem rounds to. A
// request is met from the highest address that fits, as the manual says of F$SRqMem and of F$Load, and
// from one bank, never across the two, which on a player are apart. A color keeps a request to one bank:
// $80 the first, $81 the second (a guess at the two the Green Book has programs ask for their two planes'
// pictures by). 0 is either, the one with more free first, as the manual has it for areas of one
// priority. No memory has any other color here: one program asks for most of a megabyte of color 1 and
// then, refused, for each bank's.

static uint32_t allocateIn(uint32_t size, uint32_t low, uint32_t high) {
	size = (size + BLOCK - 1) & ~(uint32_t) (BLOCK - 1);
	if (!size || size > CDI_RAM_SIZE) return 0;
	for (int n = os.freeCount - 1; n >= 0; n--) {
		uint32_t start = os.freeMemory[n].start > low ? os.freeMemory[n].start : low;
		uint32_t end = os.freeMemory[n].end < high ? os.freeMemory[n].end : high;
		if (end <= start || end - start < size) continue;
		uint32_t at = end - size;
		// What is left of the stretch: under the block, above it, both or neither
		uint32_t above = os.freeMemory[n].end;
		if (at > os.freeMemory[n].start) {
			os.freeMemory[n].end = at;
			if (above > end) {
				if (os.freeCount == MAX_FREE) return 0;
				memmove(&os.freeMemory[n + 2], &os.freeMemory[n + 1], (size_t) (os.freeCount - n - 1) * sizeof(os.freeMemory[0]));
				os.freeMemory[n + 1].start = end;
				os.freeMemory[n + 1].end = above;
				os.freeCount++;
			}
		} else if (above > end) {
			os.freeMemory[n].start = end;
		} else {
			memmove(&os.freeMemory[n], &os.freeMemory[n + 1], (size_t) (os.freeCount - n - 1) * sizeof(os.freeMemory[0]));
			os.freeCount--;
		}
		memset(cdiRam + at, 0, size);
		return at;
	}
	return 0;
}

static uint32_t freeIn(uint32_t low, uint32_t high) {
	uint32_t total = 0;
	for (int n = 0; n < os.freeCount; n++) {
		uint32_t start = os.freeMemory[n].start > low ? os.freeMemory[n].start : low;
		uint32_t end = os.freeMemory[n].end < high ? os.freeMemory[n].end : high;
		if (end > start) total += end - start;
	}
	return total;
}

static uint32_t allocate(uint32_t size, uint32_t color) {
	if (color == 0x80) return allocateIn(size, CDI_SYSTEM_STACK, CDI_BANK_SIZE);
	if (color == 0x81) return allocateIn(size, CDI_BANK_SIZE, CDI_BASE_SIZE);
	// The cartridge's MPEG video buffer is color $90 (the Green Book's IX.7.4), less the 32 KiB of it a
	// program doesn't get (IX.7.2). Guess: color 1, which one program asks most of a megabyte by and then
	// half a megabyte of $90 beside it, is the cartridge's own megabyte
	if (color == 0x90) return allocateIn(size, CDI_VIDEO_BUFFER, CDI_RAM_SIZE - 0x8000);
	if (color == 1) return allocateIn(size, CDI_BASE_SIZE, CDI_VIDEO_BUFFER);
	if (color) return 0;
	// Any memory: the cartridge's megabyte first, being the highest (which leaves the two banks to the planes)
	uint32_t const extra = allocateIn(size, CDI_BASE_SIZE, CDI_VIDEO_BUFFER);
	if (extra) return extra;
	bool second = freeIn(CDI_BANK_SIZE, CDI_BASE_SIZE) >= freeIn(CDI_SYSTEM_STACK, CDI_BANK_SIZE);
	uint32_t at = second ? allocateIn(size, CDI_BANK_SIZE, CDI_BASE_SIZE) : allocateIn(size, CDI_SYSTEM_STACK, CDI_BANK_SIZE);
	if (!at) at = second ? allocateIn(size, CDI_SYSTEM_STACK, CDI_BANK_SIZE) : allocateIn(size, CDI_BANK_SIZE, CDI_BASE_SIZE);
	return at;
}

// false when the block isn't whole blocks of memory that are all in use.
static bool release(uint32_t at, uint32_t size) {
	size = (size + BLOCK - 1) & ~(uint32_t) (BLOCK - 1);
	if (at % BLOCK || at < CDI_SYSTEM_STACK || !size || size > CDI_RAM_SIZE - at) return false;
	int n = 0;
	while (n < os.freeCount && os.freeMemory[n].end <= at) n++;
	if (n < os.freeCount && os.freeMemory[n].start < at + size) return false;
	bool under = n > 0 && os.freeMemory[n - 1].end == at, over = n < os.freeCount && os.freeMemory[n].start == at + size;
	if (under && over) {
		os.freeMemory[n - 1].end = os.freeMemory[n].end;
		memmove(&os.freeMemory[n], &os.freeMemory[n + 1], (size_t) (os.freeCount - n - 1) * sizeof(os.freeMemory[0]));
		os.freeCount--;
	} else if (under) {
		os.freeMemory[n - 1].end = at + size;
	} else if (over) {
		os.freeMemory[n].start = at;
	} else {
		if (os.freeCount == MAX_FREE) return false;
		memmove(&os.freeMemory[n + 1], &os.freeMemory[n], (size_t) (os.freeCount - n) * sizeof(os.freeMemory[0]));
		os.freeMemory[n].start = at;
		os.freeMemory[n].end = at + size;
		os.freeCount++;
	}
	return true;
}

// The module directory: the modules in memory, each with how many links there are to it.

// The processes. A process's number is its place here and 2. That the disc's program is 2 is a guess: a
// player's own start-up and its shell come before it.
enum { PROCESS_NONE, PROCESS_READY, PROCESS_SLEEPING, PROCESS_WAITING, PROCESS_EVENT, PROCESS_DEAD };
#define process (*os.current)

// Alarms (F$Alarm): a signal for a process when a tick comes, once or every so many ticks.

static bool sameName(const char* a, const char* b) {
	for (; *a || *b; a++, b++) {
		if (tolower((unsigned char) *a) != tolower((unsigned char) *b)) return false;
	}
	return true;
}

// A name or a path at an address in the program's memory, up to its end: a null, or anything that isn't
// a letter, a digit or one of the marks a name may have. Returns the address after it.
static uint32_t readName(uint32_t at, char* name, size_t size, bool path) {
	size_t length = 0;
	for (;; at++) {
		uint32_t c = cdiRead8(at);
		if (!(isalnum((int) c) || c == '_' || c == '.' || c == '$' || (path && c == '/'))) break;
		if (length + 1 < size) name[length++] = (char) c;
	}
	name[length] = 0;
	return at;
}

static int findModule(const char* name) {
	for (int n = 0; n < MAX_MODULES; n++) {
		if (os.modules[n].address && sameName(os.modules[n].name, name)) return n;
	}
	return -1;
}

// A file's modules read into memory and put in the directory with no links yet: the first one's place in
// it, or -1 with the error.
// A path on the disc from the disc's root: one that names the device /cd as it is, one with no device from
// the process's directory (0 the one for data, 1 the one for programs). false for another device's.
static bool onDisc(const char* path, int which, char* whole, size_t size) {
	if (path[0] == '/') {
		if (!(tolower((unsigned char) path[1]) == 'c' && tolower((unsigned char) path[2]) == 'd' && (path[3] == '/' || !path[3]))) return false;
		snprintf(whole, size, "%s", path + 3);
	} else {
		snprintf(whole, size, "%s/%s", os.current->directory[which], path);
	}
	return true;
}

static int loadFile(const char* path, uint32_t* error) {
	struct CdiFile file;
	struct CdiModule module;
	uint8_t header[72];
	// The disc is the device /cd, and a path without a device starts from the process's directory for programs
	char whole[160];
	*error = E_PNNF;
	if (!onDisc(path, 1, whole, sizeof(whole)) || !cdiFindFile(disc, &os.label, whole, &file)) return -1;
	int first = -1;
	for (uint32_t offset = 0; offset + sizeof(header) <= file.size;) {
		*error = E_BMID;
		if (cdiReadFile(disc, &file, offset, header, sizeof(header)) != sizeof(header) || !cdiModuleHeader(header, sizeof(header), &module) ||
			!module.parityGood || module.size < 48 || module.size > file.size - offset) {
			break;
		}
		int slot = 0;
		while (slot < MAX_MODULES && os.modules[slot].address) slot++;
		uint32_t address = slot < MAX_MODULES ? allocate(module.size, 0) : 0;
		*error = E_MemFul;
		if (!address) return first;
		cdiReadFile(disc, &file, offset, cdiRam + address, module.size);
		cdiModuleHeader(cdiRam + address, module.size, &module);  // with its name
		os.modules[slot].address = address;
		os.modules[slot].size = module.size;
		os.modules[slot].links = 0;
		snprintf(os.modules[slot].name, sizeof(os.modules[slot].name), "%s", module.name);
		if (first < 0) first = slot;
		offset += module.size;
		*error = 0;
	}
	return first;
}

// What F$Link and F$Load give back for a module: its type and language, its attributes and revision,
// where it starts and where it is.
static void linked(int n) {
	uint32_t at = os.modules[n].address;
	os.modules[n].links++;
	cdiSetReg(D0, (cdiReg(D0) & 0xffff0000) | cdiRead16(at + 18));
	cdiSetReg(D1, (cdiReg(D1) & 0xffff0000) | cdiRead16(at + 20));
	cdiSetReg(A1, at + cdiRead32(at + 48));
	cdiSetReg(A2, at);
}

static void unlinkModule(int n) {
	if (--os.modules[n].links <= 0) {
		release(os.modules[n].address, os.modules[n].size);
		os.modules[n].address = 0;
		os.modules[n].links = 0;
	}
}

// Each call returns 0, or its error code. -1: nothing answers it yet.

static int f_link(void) {
	char name[32];
	uint32_t after = readName(cdiReg(A0), name, sizeof(name), false);
	if (!*name) return E_BNam;
	int n = findModule(name);
	if (n < 0) return E_MNF;
	uint32_t wanted = cdiReg(D0) & 0xffff, has = cdiRead16(os.modules[n].address + 18);
	if ((wanted & 0xff00 && (wanted ^ has) & 0xff00) || (wanted & 0xff && (wanted ^ has) & 0xff)) return E_MNF;
	linked(n);
	cdiSetReg(A0, after);
	return 0;
}

// F$DatMod: a data module made, its data all zero, and entered in the module directory with one link.
// The header is the manual's (chapter 1): the data comes after it, then the name, then the CRC's place.
// Not done: the CRC itself, which is left zero, as no module's is checked here yet.
static int f_datmod(void) {
	enum { HEADER = 0x34 };
	char name[32];
	uint32_t after = readName(cdiReg(A0), name, sizeof(name), false), size = cdiReg(D0);
	if (!*name) return E_BNam;
	if (findModule(name) >= 0) return E_KwnMod;
	int n = 0;
	while (n < MAX_MODULES && os.modules[n].address) n++;
	if (n == MAX_MODULES || size > CDI_RAM_SIZE) return E_MemFul;
	uint32_t nameAt = HEADER + ((size + 1) & ~1u), length = (uint32_t) strlen(name);
	uint32_t whole = (nameAt + length + 1 + 1) & ~1u;
	whole += 4;
	uint32_t total = (whole + BLOCK - 1) & ~(uint32_t) (BLOCK - 1);
	uint32_t at = allocate(total, cdiReg(D4) & 0xffff);
	if (!at) return E_MemFul;
	uint32_t type = cdiReg(D3) & 0xffff ? cdiReg(D3) & 0xffff : 0x0400;
	memset(cdiRam + at, 0, total);
	cdiWrite16(at, 0x4afc);
	cdiWrite16(at + 2, 1);
	cdiWrite32(at + 4, whole);
	cdiWrite32(at + 12, nameAt);
	cdiWrite16(at + 16, cdiReg(D2) & 0xffff);
	cdiWrite16(at + 18, type);
	cdiWrite16(at + 20, cdiReg(D1) & 0xffff);
	cdiWrite32(at + 48, HEADER);
	memcpy(cdiRam + at + nameAt, name, length);
	// The header's parity: the complement of its words' exclusive or
	uint32_t parity = 0xffff;
	for (uint32_t i = 0; i < 0x2e; i += 2) parity ^= cdiRead16(at + i);
	cdiWrite16(at + 0x2e, parity);
	os.modules[n].address = at;
	os.modules[n].size = total;
	os.modules[n].links = 1;
	snprintf(os.modules[n].name, sizeof(os.modules[n].name), "%s", name);
	cdiSetReg(D0, (cdiReg(D0) & 0xffff0000) | type);
	cdiSetReg(A0, after);
	cdiSetReg(A1, at + HEADER);
	cdiSetReg(A2, at);
	return 0;
}

// F$Time. A player's clock is a chip with a battery; here the time starts at midnight on 1 January 1994,
// a Saturday, whenever the machine is switched on, and goes on with the ticks. The Julian day number of
// that date is 2449354.
static int f_time(void) {
	static const uint8_t days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	uint32_t format = cdiReg(D0) & 0xffff;
	if (format > 3) return -1;
	uint64_t seconds = os.ticks / 100;
	uint32_t day = (uint32_t) (seconds / 86400), second = (uint32_t) (seconds % 86400);
	if (format & 1) {
		cdiSetReg(D0, second);
		cdiSetReg(D1, 2449354 + day);
	} else {
		uint32_t year = 1994, month = 0, left = day;
		for (;;) {
			uint32_t length = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0) ? 366 : 365;
			if (left < length) break;
			left -= length;
			year++;
		}
		bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
		for (;;) {
			uint32_t length = (uint32_t) days[month] + (month == 1 && leap);
			if (left < length) break;
			left -= length;
			month++;
		}
		cdiSetReg(D0, second / 3600 << 16 | second / 60 % 60 << 8 | second % 60);
		cdiSetReg(D1, year << 16 | (month + 1) << 8 | (left + 1));
	}
	cdiSetReg(D2, (cdiReg(D2) & 0xffff0000) | (6 + day) % 7);
	if (format & 2) cdiSetReg(D3, 100u << 16 | (uint32_t) (os.ticks % 100));
	return 0;
}

static int f_load(void) {
	char path[96];
	uint32_t error, after = readName(cdiReg(A0), path, sizeof(path), true);
	if (!*path) return E_BNam;
	int n = loadFile(path, &error);
	if (n < 0) return (int) error;
	linked(n);
	cdiSetReg(A0, after);
	return 0;
}

static int f_unlink(void) {
	for (int n = 0; n < MAX_MODULES; n++) {
		if (os.modules[n].address && os.modules[n].address == cdiReg(A2)) {
			unlinkModule(n);
			return 0;
		}
	}
	return E_MNF;
}

static int f_unload(void) {
	char name[32];
	uint32_t after = readName(cdiReg(A0), name, sizeof(name), false);
	int n = findModule(name);
	if (n < 0) return E_MNF;
	unlinkModule(n);
	cdiSetReg(A0, after);
	return 0;
}

static int f_icpt(void) {
	process.intercept = cdiReg(A0);
	process.interceptData = cdiReg(A6);
	return 0;
}

// The table: a vector's offset (its number times 4) and the routine's address from the word after the
// pair, to a pair of -1. The exceptions aren't passed on yet; the routines are kept for when they are.
static int f_strap(void) {
	process.trapStack = cdiReg(A0);
	for (uint32_t at = cdiReg(A1); cdiRead16(at) != 0xffff; at += 4) {
		uint32_t vector = cdiRead16(at) / 4;
		if (vector < 2 || vector > 11) return E_ITrap;
		process.traps[vector] = at + 4 + (uint32_t) (int16_t) cdiRead16(at + 2);
	}
	return 0;
}

static int f_id(void) {
	// The process's number fills d0: a program here takes all 32 bits for it, and finds it negative otherwise
	cdiSetReg(D0, (uint32_t) (os.current - os.processes + 2));
	cdiSetReg(D1, 0);
	cdiSetReg(D2, (cdiReg(D2) & 0xffff0000) | os.current->priority);
	return 0;
}

static int f_srqmem(bool colored) {
	uint32_t size = cdiReg(D0), color = colored ? cdiReg(D1) & 0xff : 0;
	if (size == 0xffffffff) {
		// The largest free block of the kind asked for, which is in one bank or the other
		size = 0;
		for (int bank = 0; bank < 2; bank++) {
			uint32_t const low = bank ? CDI_BANK_SIZE : CDI_SYSTEM_STACK, high = bank ? CDI_BASE_SIZE : CDI_BANK_SIZE;
			if (color == (bank ? 0x80u : 0x81u)) continue;
			for (int n = 0; n < os.freeCount; n++) {
				uint32_t const start = os.freeMemory[n].start > low ? os.freeMemory[n].start : low, end = os.freeMemory[n].end < high ? os.freeMemory[n].end : high;
				if (end > start && end - start > size) size = end - start;
			}
		}
		size &= ~(uint32_t) (BLOCK - 1);
		if (!size) return E_MemFul;
	}
	size = (size + BLOCK - 1) & ~(uint32_t) (BLOCK - 1);
	uint32_t at = allocate(size, color);
	if (!at) return E_MemFul;
	cdiSetReg(D0, size);
	cdiSetReg(A2, at);
	return 0;
}

// F$GBlkMp: the free blocks' addresses and sizes, from an address on, as many as the buffer takes with the
// zero that ends them; the smallest piece of memory given, how many free blocks there are, and the memory
// in all and free. A block is counted from the address asked for when that is inside it. Not said by the
// manual: whether the blocks are in the order of their addresses, as they are here.
static int f_gblkmp(void) {
	uint32_t from = cdiReg(D0), room = cdiReg(D1), at = cdiReg(A0), free = 0, count = 0;
	for (uint32_t low = 0;;) {
		// The lowest block above the last
		int next = -1;
		for (int n = 0; n < os.freeCount; n++) {
			if (os.freeMemory[n].start >= low && (next < 0 || os.freeMemory[n].start < os.freeMemory[next].start)) next = n;
		}
		if (next < 0) break;
		uint32_t const start = os.freeMemory[next].start, end = os.freeMemory[next].end;
		low = start + 1;
		free += end - start;
		count++;
		if (end > from && room >= 12) {
			cdiWrite32(at, start > from ? start : from);
			cdiWrite32(at + 4, end - (start > from ? start : from));
			at += 8;
			room -= 8;
		}
	}
	if (room >= 4) cdiWrite32(at, 0);
	cdiSetReg(D0, BLOCK);
	cdiSetReg(D1, count);
	cdiSetReg(D2, CDI_BASE_SIZE);
	cdiSetReg(D3, free);
	return 0;
}

static int f_srtmem(void) {
	return release(cdiReg(A2), cdiReg(D0)) ? 0 : E_BPAddr;
}

// Only the question is answered: how big the data area is and where it ends.
static int f_mem(void) {
	if (cdiReg(D0)) return -1;
	cdiSetReg(D0, process.dataSize);
	cdiSetReg(A1, process.data + process.dataSize);
	return 0;
}

// The battery RAM's files (/nvr), kept here whole. A player has 8 KiB for all of them. They aren't kept
// from one run to the next yet.

// The configuration status descriptor, /nvr/csd (the Green Book's appendix VII.2.4 and 2.6): a line for
// each device, its type, its name and its parameters. A player's start-up makes it from modules in its
// ROM; this is arqCDI's player: a base case one, with 525 lines and a television. The names of the
// devices but /nvr are the system's to choose, and are the ones programs will be answered by.
static const char csd[] =
	"0:/sys:RV=\"1.1\":\r"
	"1:/cd:SP#27:DV#0:\r"
	"2:/ap:AM:AD#27:\r"
	"3:/vid:PL#2:CS#16,16:LI=\"525\":TV:DV#0:\r"
	"4:/nvr:SZ#8:\r"
	"5:/ptr:CL=\"c\":\r"
	"6:/cdplayer:SK#3:ND#1:DV#0:\r"
	"7:/audioset:\r"
	"8:/monitor:LI=\"525\":DV#0:\r"
	"9:/pipe:\r";
static const char csdCartridge[] =
	// The Digital Video cartridge's two decoders (the Green Book's IX.4.6.4 and IX.5.6.4): a megabyte of
	// video buffer, which is 8 megabits. Their names are the system's to choose too
	"90:/mv:SZ#8:SD#0:DV#0:SP#1:RV=\"CTP1\":\r"
	"91:/ma:SD#0:DV#0:\r";

// Paths. The first three are the terminal a program starts with, which a player doesn't have: what is
// written to it goes to the log, and there is nothing to read. A path to a disc file reads its data
// sectors, without the time a drive takes, for now.

static bool startsWith(const char* path, const char* device) {
	size_t length = strlen(device);
	for (size_t i = 0; i < length; i++) {
		if (tolower((unsigned char) path[i]) != device[i]) return false;
	}
	return path[length] == '/' || !path[length];
}

// The battery RAM's files, kept as the Green Book lays the area out (VII.3.3.4.1): a long that says it has
// been made ready, the address of the free block, then the files' blocks one after another and the free
// block last. A block has a header of 62 bytes (the name in 28, the next and the last block's addresses
// at 32 and 36, the block's size with its header at 40, the data's size at 54) and then the data. The
// free block's name begins with $FF. Guesses: the long is $DEADC0DE, the Green Book's "$dead code"; the
// first block is at 8; the last block's next is 0; a block's size is kept even; the dates stay zero.
// Every look at it checks that the blocks hold together, since a save file or a save state may bring
// anything: one that doesn't is made empty again, with the configuration file a player puts there.
enum { NVR_FIRST = 8, NVR_HEADER = 62, NVR_NEXT = 32, NVR_LAST = 36, NVR_BLOCK = 40, NVR_SIZE_AT = 54 };

static uint32_t nvrLong(uint32_t at) {
	return (uint32_t) os.nvram[at] << 24 | (uint32_t) os.nvram[at + 1] << 16 | (uint32_t) os.nvram[at + 2] << 8 | os.nvram[at + 3];
}

static void nvrSetLong(uint32_t at, uint32_t value) {
	for (int i = 0; i < 4; i++) os.nvram[at + (uint32_t) i] = (uint8_t) (value >> (24 - i * 8));
}

// The blocks' links and the free block's place written again from the blocks' sizes, which say it all.
static void nvrLink(void) {
	uint32_t at = NVR_FIRST, last = 0;
	for (;;) {
		uint32_t const size = nvrLong(at + NVR_BLOCK);
		nvrSetLong(at + NVR_LAST, last);
		if (os.nvram[at] == 0xff) break;
		nvrSetLong(at + NVR_NEXT, at + size);
		last = at;
		at += size;
	}
	nvrSetLong(at + NVR_NEXT, 0);
	nvrSetLong(4, at);
}

static bool nvrAdd(const char* name, const uint8_t* data, uint32_t size);

static void nvrFormat(void) {
	memset(os.nvram, 0, sizeof(os.nvram));
	nvrSetLong(0, 0xdeadc0de);
	os.nvram[NVR_FIRST] = 0xff;
	nvrSetLong(NVR_FIRST + NVR_BLOCK, NVR_SIZE - NVR_FIRST);
	nvrLink();
	nvrAdd("csd", (const uint8_t*) csd, (uint32_t) strlen(csd));
}

// Whether the area holds together: files' blocks of sizes that fit, each with a name that ends and data
// no bigger than its block, up to a free block that ends where the area does.
static void nvrCheck(void) {
	bool good = nvrLong(0) == 0xdeadc0de;
	for (uint32_t at = NVR_FIRST; good;) {
		uint32_t const size = at <= NVR_SIZE - NVR_HEADER ? nvrLong(at + NVR_BLOCK) : 0;
		good = size >= NVR_HEADER && !(size & 1) && size <= NVR_SIZE - at;
		if (!good || os.nvram[at] == 0xff) {
			good = good && at + size == NVR_SIZE;
			break;
		}
		good = os.nvram[at] && memchr(os.nvram + at, 0, NVR_NAME) && nvrLong(at + NVR_SIZE_AT) <= size - NVR_HEADER;
		at += size;
	}
	if (!good) nvrFormat();
}

// A file's block by its name, or the free block for a name that isn't there (and for none).
static uint32_t nvrFind(const char* name) {
	nvrCheck();
	uint32_t at = NVR_FIRST;
	while (os.nvram[at] != 0xff && !(name && sameName((const char*) os.nvram + at, name))) at += nvrLong(at + NVR_BLOCK);
	return at;
}

static uint32_t nvrFree(void) {
	uint32_t const at = nvrFind(NULL);
	return nvrLong(at + NVR_BLOCK) - NVR_HEADER;
}

// A file's block made so many bytes of data big, the blocks after it moved and the free block taking up
// the difference: false when there isn't the room.
static bool nvrResize(uint32_t at, uint32_t data) {
	uint32_t const old = nvrLong(at + NVR_BLOCK), size = NVR_HEADER + ((data + 1) & ~1u), free = nvrFind(NULL), room = nvrLong(free + NVR_BLOCK);
	if (size > old && size - old > room - NVR_HEADER) return false;
	memmove(os.nvram + at + size, os.nvram + at + old, free + NVR_HEADER - (at + old));
	nvrSetLong(at + NVR_BLOCK, size);
	nvrSetLong(free + size - old + NVR_BLOCK, room + old - size);
	nvrLink();
	return true;
}

// A new file, empty or with what is given: false when its name is no name, or taken, or there isn't the room.
static bool nvrAdd(const char* name, const uint8_t* data, uint32_t size) {
	size_t const length = strlen(name);
	uint32_t const at = nvrFind(name);
	if (!length || length >= NVR_NAME || os.nvram[at] != 0xff) return false;
	uint32_t const room = nvrLong(at + NVR_BLOCK), block = NVR_HEADER + ((size + 1) & ~1u);
	if (room < block + NVR_HEADER) return false;
	memset(os.nvram + at, 0, block);
	memcpy(os.nvram + at, name, length);
	nvrSetLong(at + NVR_BLOCK, block);
	nvrSetLong(at + NVR_SIZE_AT, size);
	if (data) memcpy(os.nvram + at + NVR_HEADER, data, size);
	memset(os.nvram + at + block, 0, NVR_HEADER);
	os.nvram[at + block] = 0xff;
	nvrSetLong(at + block + NVR_BLOCK, room - block);
	nvrLink();
	return true;
}

static void nvrRemove(uint32_t at) {
	uint32_t const size = nvrLong(at + NVR_BLOCK), free = nvrFind(NULL), room = nvrLong(free + NVR_BLOCK);
	memmove(os.nvram + at, os.nvram + at + size, free + NVR_HEADER - (at + size));
	nvrSetLong(free - size + NVR_BLOCK, room + size);
	memset(os.nvram + free - size + NVR_HEADER, 0, size);
	nvrLink();
}

// The block of the file a path has open, or 0 if it is gone.
static uint32_t nvrOf(uint32_t path) {
	uint32_t const at = nvrFind(os.paths[path].file);
	return os.nvram[at] == 0xff ? 0 : at;
}

static bool nvrOpen(const char* name);

// The configuration is this player's, whatever the battery RAM had kept from another start: with the
// cartridge's lines when it is fitted, and without them when it isn't. (A player makes it anew at each
// start.) Left as it is while a path has it open, or if what else is kept leaves it no room.
static void nvrConfigure(void) {
	char whole[sizeof(csd) + sizeof(csdCartridge)];
	snprintf(whole, sizeof(whole), "%s%s", csd, os.cartridge ? csdCartridge : "");
	uint32_t const at = nvrFind("csd"), size = (uint32_t) strlen(whole);
	bool const there = os.nvram[at] != 0xff;
	if (there && nvrLong(at + NVR_SIZE_AT) == size && !memcmp(os.nvram + at + NVR_HEADER, whole, size)) return;
	if (nvrOpen("csd")) return;
	if (there) nvrRemove(at);
	if (!nvrAdd("csd", (const uint8_t*) whole, size)) nvrAdd("csd", (const uint8_t*) csd, (uint32_t) strlen(csd));
}

static bool nvrOpen(const char* name) {
	for (int n = 0; n < MAX_PATHS; n++) {
		if (os.paths[n].kind == PATH_NVR && sameName(os.paths[n].file, name)) return true;
	}
	return false;
}

// I$Create and I$Delete, for the battery RAM's files only (the Green Book's VII.2.4.2 and 2.4.4). A file
// that is open isn't deleted; that error's number, E$Busy's, isn't in the manuals here, and stops the run.
static int i_create(void) {
	char path[96];
	uint32_t after = readName(cdiReg(A0), path, sizeof(path), true);
	if (!startsWith(path, "/nvr") || !path[4] || !path[5]) return *path ? -1 : E_BNam;
	int n = 0;
	while (n < MAX_PATHS && os.paths[n].kind) n++;
	if (n == MAX_PATHS) return E_PthFul;
	if (strlen(path + 5) >= NVR_NAME) return E_BNam;
	if (os.nvram[nvrFind(path + 5)] != 0xff) return E_CEF;
	if (!nvrAdd(path + 5, NULL, 0)) return E_Write;
	memset(&os.paths[n], 0, sizeof(os.paths[n]));
	os.paths[n].kind = PATH_NVR;
	os.paths[n].mode = (uint8_t) cdiReg(D0);
	os.paths[n].owner = (int) (os.current - os.processes) + 2;
	snprintf(os.paths[n].file, sizeof(os.paths[n].file), "%s", path + 5);
	cdiSetReg(D0, (cdiReg(D0) & 0xffff0000) | (uint32_t) n);
	cdiSetReg(A0, after);
	return 0;
}

static int i_delete(void) {
	char path[96];
	uint32_t after = readName(cdiReg(A0), path, sizeof(path), true);
	if (!startsWith(path, "/nvr") || !path[4] || !path[5]) return *path ? -1 : E_BNam;
	uint32_t const at = strlen(path + 5) < NVR_NAME ? nvrFind(path + 5) : nvrFind(NULL);
	if (os.nvram[at] == 0xff) return E_PNNF;
	if (nvrOpen(path + 5)) return -1;
	nvrRemove(at);
	cdiSetReg(A0, after);
	return 0;
}

// I$ChgDir: the directory a process's paths without a device start from, for data (the mode's read or
// write bit) or for programs (its execute bit, 4), on the disc only.
static int i_chgdir(void) {
	char path[96], whole[160];
	struct CdiFile file;
	uint32_t after = readName(cdiReg(A0), path, sizeof(path), true), mode = cdiReg(D0);
	if (!*path) return E_BNam;
	if (!onDisc(path, mode & 4 ? 1 : 0, whole, sizeof(whole))) return -1;
	const char* from = whole;
	while (*from == '/') from++;
	if (*from && (!cdiFindFile(disc, &os.label, from, &file) || !(file.attributes >> 8 & CDI_FILE_DIRECTORY))) return E_PNNF;
	if (strlen(from) >= sizeof(os.current->directory[0])) return E_BNam;
	if (mode & 3) snprintf(os.current->directory[0], sizeof(os.current->directory[0]), "%s", from);
	if (mode & 4) snprintf(os.current->directory[1], sizeof(os.current->directory[1]), "%s", from);
	cdiSetReg(A0, after);
	return 0;
}

static int i_open(void) {
	char path[96];
	uint32_t after = readName(cdiReg(A0), path, sizeof(path), true);
	if (!*path) return E_BNam;
	int n = 0;
	while (n < MAX_PATHS && os.paths[n].kind) n++;
	if (n == MAX_PATHS) return E_PthFul;
	memset(&os.paths[n], 0, sizeof(os.paths[n]));
	os.paths[n].mode = (uint8_t) cdiReg(D0);
	os.paths[n].owner = (int) (os.current - os.processes) + 2;
	if (startsWith(path, "/nvr") && !path[4]) {
		// The device itself, which is read as a directory (the Green Book's VII.2.4.11)
		if (!(os.paths[n].mode & 0x80)) return E_PNNF;
		os.paths[n].kind = PATH_NVR_DIRECTORY;
	} else if (startsWith(path, "/nvr")) {
		const char* name = path[4] ? path + 5 : "";
		if (sameName(name, "csd")) nvrConfigure();
		if (strlen(name) >= NVR_NAME || os.nvram[nvrFind(name)] == 0xff) return E_PNNF;
		os.paths[n].kind = PATH_NVR;
		snprintf(os.paths[n].file, sizeof(os.paths[n].file), "%s", name);
	} else if (path[0] != '/' || startsWith(path, "/cd")) {
		char whole[160];
		if (!onDisc(path, 0, whole, sizeof(whole)) || !cdiFindFile(disc, &os.label, whole, &os.paths[n].disc)) return E_PNNF;
		os.paths[n].kind = PATH_DISC;
	} else if (startsWith(path, "/ap") || startsWith(path, "/vid") || startsWith(path, "/ptr") || (os.cartridge && (startsWith(path, "/mv") || startsWith(path, "/ma")))) {
		// A device of the configuration's: the path is given, and what is asked of it isn't answered yet.
		os.paths[n].kind = PATH_DEVICE;
	} else {
		return E_MNF;  // a device this player hasn't: its descriptor, a module, isn't found
	}
	cdiSetReg(D0, (cdiReg(D0) & 0xffff0000) | (uint32_t) n);
	cdiSetReg(A0, after);
	return 0;
}

// A play (the Green Book's SS_Play, VII.2.2.3.2): the file's sectors come off the disc one at a time, 75 a
// second, from the path's place on. One whose subheader has the file's number and a channel the play
// control block selects goes where its kind's channel list says: into the buffer of the play control
// list there, which when full gives way to the next. The program is signaled as it asked. The drive
// plays one file at a time. Not here yet: sound sent on to the audio processor (it is dropped), the time
// a seek takes, and errors, a disc image having none.
enum {
	SUBHEADER_FILE = 16, SUBHEADER_CHANNEL, SUBHEADER_SUBMODE, SUBHEADER_CODING, SECTOR_AT = 24,
	SM_EOR = 0x01, SM_VIDEO = 0x02, SM_AUDIO = 0x04, SM_DATA = 0x08, SM_TRIGGER = 0x10, SM_FORM2 = 0x20, SM_EOF = 0x80,
	PCB_Stat = 0, PCB_Sig = 2, PCB_Rec = 4, PCB_Chan = 8, PCB_AChan = 12, PCB_Video = 14, PCB_Audio = 18, PCB_Data = 22,
	PCL_Ctrl = 0, PCL_SMode = 2, PCL_Type = 3, PCL_Sig = 4, PCL_Nxt = 6, PCL_Buf = 10, PCL_BufSz = 14, PCL_Cnt = 24,
	PLAY_DONE = 0x100,
};

static void signalProcess(struct Process* p, uint32_t signal);

// A signal from the system itself: the disc's, a sound's, the picture's, an alarm's, the pointer's. A
// player's drivers send theirs through the system's own table of calls, so a program that has put its own
// routine in F$Send's place (F$SSvc) gets them there first, in system state, at once, and may keep them
// from the process: one program reads each of the disc's sectors that way, sooner than any process could
// be given the processor. With such a routine the signal waits here for the clock's next tick, where the
// routine is entered (sendNext); without one it goes straight to the process.
enum { F_SendCode = 8 };
static void systemSend(struct Process* p, uint32_t signal) {
	if (!os.services[F_SendCode].routine) {
		signalProcess(p, signal);
	} else if (os.sendCount < MAX_SENDS) {
		os.sends[os.sendCount].to = (uint8_t) (p - os.processes);
		os.sends[os.sendCount++].signal = (uint16_t) signal;
	}
}
static bool alive(const struct Process* p);

static bool soundmapPlaying(void);

static void playSignal(uint32_t signal) {
	if (signal && alive(os.play.owner)) systemSend(os.play.owner, signal);
}

enum { MPEG_SOUND_CODING = 0x7f };
static bool movieTakes(uint32_t pcl);
static void movieDrain(void);

static void playSector(void) {
	uint8_t raw[2352 + 96];
	uint32_t pcb = os.play.pcb;
	if (os.play.sector >= os.play.end) {
		// The disc's end without a sector that ends the play
		os.play.active = false;
		cdiWrite16(pcb + PCB_Stat, cdiRead16(pcb + PCB_Stat) | PLAY_DONE);
		playSignal(cdiRead16(pcb + PCB_Sig));
		return;
	}
	discReadRaw(disc, (int32_t) os.play.sector++, raw);
	uint32_t channel = raw[SUBHEADER_CHANNEL], submode = raw[SUBHEADER_SUBMODE];
	bool selected = raw[SUBHEADER_FILE] == os.paths[os.play.path].disc.number && channel < 32 && (cdiRead32(pcb + PCB_Chan) >> channel & 1);
	if (!selected) {
		if (submode & SM_EOF && raw[SUBHEADER_FILE] == os.paths[os.play.path].disc.number) {
			os.play.active = false;
			cdiWrite16(pcb + PCB_Stat, cdiRead16(pcb + PCB_Stat) | SM_EOF | PLAY_DONE);
			playSignal(cdiRead16(pcb + PCB_Sig));
		}
		return;
	}
	os.paths[os.play.path].position = (os.play.sector - os.paths[os.play.path].disc.sector) * 2048;   // after this sector
	// Where it goes: sound of a channel for the audio processor to the decoder, unless a soundmap is being
	// played, which is heard in its place (SM_Out); the rest by its kind's list
	uint32_t list = 0, size = 2048, signal = 0;
	if (submode & SM_AUDIO && submode & SM_FORM2 && raw[SUBHEADER_CODING] == MPEG_SOUND_CODING) {
		// An MPEG sound sector (the Green Book's IX.5.2.4.2): all of a Form 2 sector, for the channel's list
		size = 2324;
		list = channel < 16 ? cdiRead32(pcb + PCB_Audio) : 0;
	} else if (submode & SM_AUDIO) {
		size = 2304;
		if (channel < 16 && (cdiRead16(pcb + PCB_AChan) >> channel & 1)) {
			if (!soundmapPlaying()) cdiSoundSector(raw + SECTOR_AT, raw[SUBHEADER_CODING]);
		} else {
			list = channel < 16 ? cdiRead32(pcb + PCB_Audio) : 0;
		}
	} else if (submode & SM_VIDEO) {
		if (submode & SM_FORM2) size = 2324;
		list = cdiRead32(pcb + PCB_Video);
	} else if (submode & SM_DATA) {
		if (submode & SM_FORM2) size = 2324;
		list = cdiRead32(pcb + PCB_Data);
	}
	uint32_t pcl = list ? cdiRead32(list + channel * 4) : 0;
	if (logLine && pcl && getenv("CDI_SECTORS")) {
		char line[120];
		snprintf(line, sizeof(line), "sector %u: channel %u, submode %02x, to list %06x (control %02x), at tick %llu", (unsigned) os.play.sector - 1, (unsigned) channel,
			(unsigned) submode, (unsigned) pcl, (unsigned) cdiRead8(pcl + PCL_Ctrl), (unsigned long long) os.ticks);
		logLine(line);
	}
	if (pcl) {
		if (cdiRead8(pcl + PCL_Ctrl) & 1) {
			// The buffer is still full: an overrun ends the play, done and in error, with its signal (the
			// Green Book's PCL_Ctrl). The error's code, which a player has for the program to read, isn't in
			// the manuals here.
			os.play.active = false;
			cdiWrite16(pcb + PCB_Stat, cdiRead16(pcb + PCB_Stat) | 0x8000 | PLAY_DONE);
			if (logLine) {
				char line[200];
				snprintf(line, sizeof(line), "a play overran its buffer and is ended: sector %u, channel %u, submode %02x, coding %02x, list %06x (control %02x, buffer %06x, room %u, has %u, next %06x), at tick %llu",
					(unsigned) os.play.sector - 1, (unsigned) channel, (unsigned) submode, (unsigned) raw[SUBHEADER_CODING], (unsigned) pcl, (unsigned) cdiRead8(pcl + PCL_Ctrl),
					(unsigned) cdiRead32(pcl + PCL_Buf), (unsigned) cdiRead32(pcl + PCL_BufSz), (unsigned) cdiRead32(pcl + PCL_Cnt), (unsigned) cdiRead32(pcl + PCL_Nxt), (unsigned long long) os.ticks);
				logLine(line);
			}
			playSignal(cdiRead16(pcb + PCB_Sig));
			return;
		}
		uint32_t buffer = cdiRead32(pcl + PCL_Buf), count = cdiRead32(pcl + PCL_Cnt);
		cdiWrite8(pcl + PCL_SMode, submode);
		cdiWrite8(pcl + PCL_Type, raw[SUBHEADER_CODING]);
		if (buffer) {
			if (buffer <= CDI_RAM_SIZE - size && count <= CDI_RAM_SIZE - size - buffer) memcpy(cdiRam + buffer + count, raw + SECTOR_AT, size);
			count += size;
			cdiWrite32(pcl + PCL_Cnt, count);
			// Full when it holds the sectors it has room for. With no buffer nothing is counted, and it never is.
			if (count / size >= cdiRead32(pcl + PCL_BufSz)) {
				cdiWrite8(pcl + PCL_Ctrl, cdiRead8(pcl + PCL_Ctrl) | 1);
				cdiWrite32(list + channel * 4, cdiRead32(pcl + PCL_Nxt));
				// A buffer an MPEG decoder empties has its signal sent when it is emptied
				if (!movieTakes(pcl)) playSignal(cdiRead16(pcl + PCL_Sig));
				movieDrain();
			}
		}
	}
	// The play's status is the sector's submode, bit for bit. A record's end counts the records down.
	uint32_t status = submode, records = cdiRead32(pcb + PCB_Rec);
	bool done = false;
	if (submode & (SM_EOR | SM_TRIGGER)) signal = cdiRead16(pcb + PCB_Sig);
	if (submode & SM_EOR && records) cdiWrite32(pcb + PCB_Rec, --records);
	if (!records || submode & SM_EOF) done = true;
	if (done) {
		status |= PLAY_DONE;
		signal = cdiRead16(pcb + PCB_Sig);
		os.play.active = false;
	}
	cdiWrite16(pcb + PCB_Stat, status);
	if (done && logLine) {
		char line[64];
		snprintf(line, sizeof(line), "play ended before sector %u, status %04x", (unsigned) os.play.sector, (unsigned) status);
		logLine(line);
	}
	playSignal(signal);
}

static void playTick(void) {
	if (!os.play.active || os.play.paused) return;
	os.play.due += 75;
	while (os.play.due >= 100 && os.play.active) {
		os.play.due -= 100;
		playSector();
	}
}

static int startPlay(int path) {
	if (os.play.active) return E_DevBsy;
	uint32_t pcb = cdiReg(A0);
	if (logLine) {
		char line[200];
		snprintf(line, sizeof(line), "play of %.32s from sector %u: signal %u, records %u, channels %08x, to the audio processor %04x, lists %06x %06x %06x",
			os.paths[path].disc.name, (unsigned) (os.paths[path].position / 2048), (unsigned) cdiRead16(pcb + PCB_Sig), (unsigned) cdiRead32(pcb + PCB_Rec),
			(unsigned) cdiRead32(pcb + PCB_Chan), (unsigned) cdiRead16(pcb + PCB_AChan), (unsigned) cdiRead32(pcb + PCB_Video),
			(unsigned) cdiRead32(pcb + PCB_Audio), (unsigned) cdiRead32(pcb + PCB_Data));
		logLine(line);
	}
	os.play.active = true;
	os.play.paused = false;
	os.play.path = path;
	os.play.owner = os.current;
	os.play.pcb = pcb;
	os.play.sector = os.paths[path].disc.sector + os.paths[path].position / 2048;
	// A play goes on past the file it was started in, to a record's or a file's end among the sectors that
	// come: a program here starts one far beyond a small file's last byte. Only the disc's end stops it
	os.play.end = os.label.sectors;
	os.play.due = 0;
	return 0;
}

static int i_close(void) {
	uint32_t n = cdiReg(D0) & 0xffff;
	if (n >= MAX_PATHS || !os.paths[n].kind) return E_BPNum;
	os.paths[n].kind = PATH_NONE;
	if (os.play.active && os.play.path == (int) n) os.play.active = false;
	return 0;
}

// I$Read, and I$ReadLn, which stops after a carriage return.
static int i_read(bool line) {
	uint32_t n = cdiReg(D0) & 0xffff, want = cdiReg(D1), to = cdiReg(A0), done = 0;
	if (n >= MAX_PATHS || !os.paths[n].kind) return E_BPNum;
	if (!(os.paths[n].mode & 1)) return E_BMode;
	if (os.paths[n].kind == PATH_TERMINAL) return E_EOF;
	if (os.paths[n].kind == PATH_DEVICE) return -1;
	if (os.paths[n].kind == PATH_NVR_DIRECTORY) {
		// A record of 32 bytes for each file, as a disk's directory has them (the manual's chapter 7): the
		// name in 28, the last character's top bit set, and the file's number in the last three.
		uint8_t record[32];
		while (done + 32 <= want) {
			// The file whose turn it is, counting the blocks from the first
			uint32_t at = nvrFind(NULL) == NVR_FIRST ? 0 : NVR_FIRST, file = os.paths[n].position / 32;
			for (uint32_t skip = file; at && skip; skip--) {
				at += nvrLong(at + NVR_BLOCK);
				if (os.nvram[at] == 0xff) at = 0;
			}
			if (!at) break;
			memset(record, 0, sizeof(record));
			size_t length = strlen((const char*) os.nvram + at);
			memcpy(record, os.nvram + at, length);
			record[length - 1] |= 0x80;
			record[31] = (uint8_t) (file + 1);
			for (int i = 0; i < 32; i++) cdiWrite8(to + done + (uint32_t) i, record[i]);
			done += 32;
			os.paths[n].position = (file + 1) * 32;
		}
		if (!done && want) return E_EOF;
		cdiSetReg(D1, done);
		return 0;
	}
	uint32_t const block = os.paths[n].kind == PATH_NVR ? nvrOf(n) : 0;
	if (os.paths[n].kind == PATH_NVR && !block) return E_EOF;
	uint32_t size = os.paths[n].kind == PATH_NVR ? nvrLong(block + NVR_SIZE_AT) : os.paths[n].disc.size;
	if (want && os.paths[n].position >= size) return E_EOF;
	while (done < want && os.paths[n].position < size) {
		uint8_t bytes[2048];
		uint32_t count = want - done < sizeof(bytes) ? want - done : (uint32_t) sizeof(bytes);
		if (count > size - os.paths[n].position) count = size - os.paths[n].position;
		if (os.paths[n].kind == PATH_NVR) memcpy(bytes, os.nvram + block + NVR_HEADER + os.paths[n].position, count);
		else if (cdiReadFile(disc, &os.paths[n].disc, os.paths[n].position, bytes, count) != count) break;
		bool ended = false;
		for (uint32_t i = 0; i < count && !ended; i++) {
			cdiWrite8(to + done, bytes[i]);
			done++;
			os.paths[n].position++;
			ended = line && bytes[i] == '\r';
		}
		if (ended) break;
	}
	cdiSetReg(D1, done);
	return 0;
}

// To the terminal, whose text goes to the log, or to a file of the battery RAM, which grows to take what
// is written past its end (the Green Book's VII.2.4.7).
static int i_write(bool line) {
	uint32_t n = cdiReg(D0) & 0xffff, count = cdiReg(D1), from = cdiReg(A0);
	if (n >= MAX_PATHS || !os.paths[n].kind) return E_BPNum;
	if (os.paths[n].kind == PATH_NVR) {
		uint32_t const at = nvrOf(n), position = os.paths[n].position;
		if (!(os.paths[n].mode & 2)) return E_BMode;
		if (line) {
			for (uint32_t i = 0; i < count; i++) {
				if (cdiRead8(from + i) == '\r') count = i + 1;
			}
		}
		if (!at || position > NVR_SIZE || count > NVR_SIZE) return E_Write;
		if (position + count > nvrLong(at + NVR_SIZE_AT)) {
			if (!nvrResize(at, position + count)) return E_Write;
			nvrSetLong(at + NVR_SIZE_AT, position + count);
		}
		for (uint32_t i = 0; i < count; i++) os.nvram[at + NVR_HEADER + position + i] = (uint8_t) cdiRead8(from + i);
		os.paths[n].position += count;
		cdiSetReg(D1, count);
		return 0;
	}
	if (os.paths[n].kind != PATH_TERMINAL) return -1;
	char text[200];
	size_t length = (size_t) snprintf(text, sizeof(text), "the program says: ");
	uint32_t done = 0;
	for (; done < count; done++) {
		uint32_t c = cdiRead8(from + done);
		if (length + 1 < sizeof(text)) text[length++] = c >= 0x20 && c < 0x7f ? (char) c : ' ';
		if (line && c == '\r') {
			done++;
			break;
		}
	}
	text[length] = 0;
	if (logLine) logLine(text);
	cdiSetReg(D1, done);
	return 0;
}

static int i_seek(void) {
	uint32_t n = cdiReg(D0) & 0xffff;
	if (n >= MAX_PATHS || !os.paths[n].kind) return E_BPNum;
	os.paths[n].position = cdiReg(D1);
	return 0;
}

static uint32_t soundmapDescriptor(uint32_t id) {
	return id >= 1 && id <= MAX_SOUNDMAPS ? os.soundmaps[id - 1].descriptor : 0;
}

// The status codes every file manager answers, as OS-9's library numbers them: a file's size (2), the
// place in it (5) and whether that is its end (6). The others aren't answered yet.
// The Full Motion Manager (the Green Book's IX.8.2): the Digital Video cartridge's video and sound
// decoders, each a device with maps a program makes, plays and closes. Every call has a code of its own
// in d1. The Green Book gives no numbers: they are read from a program's library routines, each of which
// loads the registers the Green Book gives its call. Those seen (the video's $100, $101, $103, $107, $10C,
// $10E to $114, $130, $131; the sound's $11E to $120, $124 to $126, $138) are in the Green Book's
// alphabetical order with MV_Next, MV_SLink, MA_Pause and MA_SLink left out, and the ones between them
// are taken to follow it too. Where the four left out are isn't known.
enum {
	MV_Abort = 0x100, MV_BColor, MV_ChSpeed, MV_Close, MV_Conceal, MV_Continue, MV_Freeze, MV_Hide, MV_ImgSize, MV_Jump, MV_Loop,
	MV_Off, MV_Org, MV_Pause, MV_Play, MV_Pos, MV_Release, MV_SelStrm, MV_Show, MV_Trigger, MV_Window,
	MA_Abort = 0x11e, MA_Close, MA_Cntrl, MA_Continue, MA_Jump, MA_Loop, MA_Play, MA_Release, MA_Trigger,
	MV_Create = 0x130, MV_Info, MV_Status, MA_Create = 0x138, MA_Info, MA_Status,
};
enum { MOVIE_VIDEO, MOVIE_SOUND };
// The descriptors' fields the two kinds share (Figures IX.8.6 and IX.8.15), the video's, and the sound's
enum { MD_Id = 0, MD_Type = 2, MD_Stream = 4, MD_ImgSz = 18, MD_DecWin = 22, MD_DecOff = 26, MD_ScrOrg = 30, MD_ScrOff = 34, MD_BCol = 38, MD_Speed = 42, MD_TimeCd = 46, MD_TmpRef = 50, MD_PicRt = 52, MD_LCntr = 16, MD_At_LL = 18 };
// What MV_Status and MA_Status fill in (Figures IX.8.8 and IX.8.16)
enum { MVS_LCntr = 0, MVS_CurAdr = 2, MVS_Speed = 6, MVS_ImgSz = 10, MVS_TimeCd = 14, MVS_TmpRef = 18, MVS_Stream = 20, MVS_PicRt = 22, MVS_DSC = 24, MVS_SIZE = 32 };
enum { MAS_Stream = 0, MAS_Att = 2, MAS_Head = 6, MAS_CurAdr = 10, MAS_DSC = 14, MAS_SIZE = 32 };
enum { ASY_Stat = 0, ASY_Sig = 2 };

static struct Process* movieOwner(const struct Movie* m);

// The time stamps are 33 bits of a clock of 90,000 a second (the Green Book's IX.4.3.1.2): how far one is
// past another, around the clock's end
enum { STAMPS_A_SECOND = 90000 };
static int64_t movieGap(int64_t stamp, int64_t from) {
	return (int64_t) ((uint64_t) (stamp - from) << 31) >> 31;
}

static int64_t stampAt(const uint8_t* bytes) {
	return (int64_t) (bytes[0] >> 1 & 7) << 30 | (int64_t) bytes[1] << 22 | (int64_t) (bytes[2] >> 1) << 15 | (int64_t) bytes[3] << 7 | bytes[4] >> 1;
}

// The time stamp of a play's next picture or its next sample: the first one its stream gave, and what
// has been presented since. Guess: no stamp after the first is looked at, so a stream with a part missing
// would be out of step from there on.
static int64_t movieStamp(int kind) {
	const struct Movie* const m = &os.movie[kind];
	if (kind == MOVIE_SOUND) return m->stamp + (int64_t) m->units * STAMPS_A_SECOND / 44100;
	int const rate = cdiMpegVideoRate();
	return m->stamp + (int64_t) m->units * STAMPS_A_SECOND * 1000 / (rate ? rate : 30000);
}
static uint32_t movieMap(int kind, uint32_t id) {
	return id >= 1 && id <= MAX_MOVIE_MAPS ? os.movie[kind].descriptor[id - 1] : 0;
}

// What gives something back: a map made (its number in d0), where its descriptor is, the play's state
static int movieGet(uint32_t code) {
	int const kind = code >= MA_Create ? MOVIE_SOUND : MOVIE_VIDEO;
	struct Movie* const m = &os.movie[kind];
	uint32_t const d2 = cdiReg(D2) & 0xffff;
	switch (code) {
	case MV_Create:
	case MA_Create: {
		int id = 0;
		while (id < MAX_MOVIE_MAPS && m->descriptor[id]) id++;
		if (id == MAX_MOVIE_MAPS) return E_MemFul;
		uint32_t const at = allocate(MOVIE_DESCRIPTOR, 0);
		if (!at) return E_MemFul;
		m->descriptor[id] = at;
		cdiWrite16(at + MD_Id, (uint32_t) id + 1);
		cdiWrite16(at + MD_Type, d2);
		// The attenuators begin with no attenuation straight across, none of it across, and all muted
		if (kind == MOVIE_SOUND) cdiWrite32(at + MD_At_LL, 0x80ff80ff);
		cdiSetReg(D0, (cdiReg(D0) & 0xffff0000) | (uint32_t) (id + 1));
		return 0;
	}
	case MV_Info:
	case MA_Info:
		if (!movieMap(kind, d2)) return -1;   // E$UnID, whose number no manual here gives
		cdiSetReg(A0, movieMap(kind, d2));
		return 0;
	// The map being played, and when a block is given the play's state in it. Until the decoder has
	// presented something its fields are all ones; a play from the disc has no address in a map. The
	// clock is given without its two lowest bits.
	case MV_Status:
	case MA_Status: {
		if (!m->playing) return E_NoPlay;
		uint32_t const block = cdiReg(A0), map = movieMap(kind, m->map);
		cdiSetReg(D0, (cdiReg(D0) & 0xffff0000) | m->map);
		if (!block || !map) return 0;
		bool const begun = kind == MOVIE_SOUND ? m->started : m->units != 0;
		uint32_t const clock = os.movieClocked ? (uint32_t) (os.movieClock >> 2) & 0x7fffffff : 0xffffffff;
		if (kind == MOVIE_SOUND) {
			for (uint32_t n = 0; n < MAS_SIZE; n += 2) cdiWrite16(block + n, 0);
			cdiWrite16(block + MAS_Stream, begun ? cdiRead16(map + MD_Stream) : 0xffff);
			cdiWrite32(block + MAS_Att, cdiRead32(map + MD_At_LL));
			// The header as Figure IX.8.17 has it: all of it below its twelve one bits
			cdiWrite32(block + MAS_Head, begun ? m->header & 0xfffff : 0xffffffff);
			cdiWrite32(block + MAS_DSC, begun ? clock : 0xffffffff);
			return 0;
		}
		for (uint32_t n = MVS_Speed; n < MVS_SIZE; n += 2) cdiWrite16(block + n, begun ? 0 : 0xffff);
		cdiWrite16(block + MVS_LCntr, cdiRead16(map + MD_LCntr));
		cdiWrite32(block + MVS_CurAdr, 0);
		if (!begun) return 0;
		cdiWrite32(block + MVS_Speed, cdiRead32(map + MD_Speed));
		cdiWrite32(block + MVS_ImgSz, cdiRead32(map + MD_ImgSz));
		cdiWrite32(block + MVS_TimeCd, cdiRead32(map + MD_TimeCd));
		cdiWrite16(block + MVS_TmpRef, cdiRead16(map + MD_TmpRef));
		cdiWrite16(block + MVS_Stream, cdiRead16(map + MD_Stream));
		cdiWrite8(block + MVS_PicRt, cdiRead8(map + MD_PicRt));
		cdiWrite32(block + MVS_DSC, clock);
		return 0;
	}
	}
	return -1;
}

static int movieSet(uint32_t code) {
	int const kind = code >= MA_Abort ? MOVIE_SOUND : MOVIE_VIDEO;
	struct Movie* const m = &os.movie[kind];
	uint32_t const d2 = cdiReg(D2) & 0xffff, map = movieMap(kind, d2);
	switch (code) {
	case MV_Close:
	case MA_Close:
		if (!map) return -1;
		release(map, MOVIE_DESCRIPTOR);
		m->descriptor[d2 - 1] = 0;
		return 0;
	case MV_BColor:
		if (!map) return -1;
		cdiWrite32(map + MD_BCol, cdiReg(D3));
		return 0;
	case MV_Pos:
		if (!map) return -1;
		cdiWrite32(map + MD_ScrOff, cdiReg(D3));
		return 0;
	case MV_Org:
		if (!map) return -1;
		cdiWrite32(map + MD_ScrOrg, cdiReg(D3));
		return 0;
	case MV_Window:
		if (!map) return -1;
		cdiWrite32(map + MD_DecOff, cdiReg(D3));
		cdiWrite32(map + MD_DecWin, cdiReg(D4));
		return 0;
	case MV_Trigger:
	case MA_Trigger:
		m->events = (uint16_t) cdiReg(D3);
		return 0;
	case MV_SelStrm:
		if (!map) return -1;
		cdiWrite16(map + MD_Stream, cdiReg(D3) & 0xff);
		cdiWrite32(map + MD_ImgSz, cdiReg(D4));
		cdiWrite8(map + MD_PicRt, cdiReg(D5) & 0xff);
		return 0;
	case MA_Cntrl:
		if (!map) return -1;
		cdiWrite32(map + MD_At_LL, cdiReg(D3));
		cdiWrite16(map + MD_Stream, cdiReg(D4) & 0xffff);
		if (m->playing && m->map == d2) cdiSoundMpegAttenuation(cdiReg(D3));
		return 0;
	case MV_Show:
	case MV_Hide:
	case MV_Off:
		m->shown = code == MV_Show;
		return 0;
	case MV_Play:
	case MA_Play:
		if (!map) return -1;
		if (m->playing) return E_DevBsy;
		m->playing = true;
		m->paused = false;
		m->map = (uint16_t) d2;
		m->list = cdiReg(A1);
		m->status = cdiReg(A4);
		m->owner = (uint8_t) (os.current - os.processes);
		m->due = 0;
		m->started = m->starved = m->ending = false;
		m->quiet = 0;
		m->stamped = false;
		m->units = 0;
		if (!os.movie[!kind].playing) os.movieClocked = false;
		if (kind == MOVIE_SOUND) {
			cdiMpegSoundFlush();
			cdiSoundMpegAttenuation(cdiRead32(map + MD_At_LL));
		}
		// A play begins with the decoder empty, and the picture it showed still there
		if (kind == MOVIE_VIDEO) cdiMpegVideoFlush();
		return 0;
	case MV_Pause:
		m->paused = true;
		return 0;
	case MV_Continue:
	case MA_Continue:
		// Guess: what was waiting is presented from now on, not caught up with
		if (m->paused && m->stamped) m->stamp = movieGap(os.movieClock, movieStamp(kind)) + m->stamp;
		m->paused = false;
		return 0;
	case MV_Abort:
	case MA_Abort:
		if (!m->playing) return E_Abort;
		m->playing = false;
		if (kind == MOVIE_SOUND) cdiSoundMpegStop();
		// The play's signal is sent, and then the error E$Abort is in its place, with the play marked done
		// (IX.8.2.3.3.4), as the disc's own abort leaves a play
		if (m->status) {
			uint32_t const signal = cdiRead16(m->status + ASY_Sig);
			if (signal && movieOwner(m) && alive(movieOwner(m))) systemSend(movieOwner(m), signal);
			cdiWrite16(m->status + ASY_Sig, E_Abort);
			cdiWrite16(m->status + ASY_Stat, cdiRead16(m->status + ASY_Stat) | 1);
		}
		return 0;
	case MV_Release:
	case MA_Release:
		m->playing = false;
		return 0;
	}
	return -1;
}

// The process a play's signals go to
static struct Process* movieOwner(const struct Movie* m) {
	return m->owner < MAX_PROCESSES ? &os.processes[m->owner] : NULL;
}

// Whether a play control list's buffers are an MPEG decoder's to empty
static bool movieTakes(uint32_t pcl) {
	for (int kind = 0; kind < 2; kind++) {
		const struct Movie* const m = &os.movie[kind];
		if (!m->playing || !(cdiRead16(movieMap(kind, m->map) + MD_Type) & 1)) continue;
		// Anywhere in the play's chain of lists
		uint32_t at = m->list;
		for (int n = 0; n < 64 && at; n++) {
			if (at == pcl) return true;
			at = cdiRead32(at + PCL_Nxt);
			if (at == m->list) break;
		}
	}
	return false;
}

// A sector of an ISO 11172 stream: a pack, and in it packets, each with a stream's number, its length,
// and a header of stuffing, buffer sizes and time stamps before its data. The video's data goes to the
// video decoder when the packet is the selected stream's. (The system layer's syntax is ISO/IEC
// 11172-1's, which isn't among the manuals here: it is written as it is widely known.)
static void moviePack(int kind, const uint8_t* data, uint32_t size, uint32_t stream) {
	if (size < 12 || data[0] || data[1] || data[2] != 1 || data[3] != 0xba) return;
	// The pack's clock reference: the clock's time as the pack comes
	os.movieReference = stampAt(data + 4);
	for (uint32_t at = 12; at + 6 <= size;) {
		if (data[at] || data[at + 1] || data[at + 2] != 1) break;
		uint32_t const id = data[at + 3], end = at + 6 + ((uint32_t) data[at + 4] << 8 | data[at + 5]);
		uint32_t from = at + 6;
		if (end > size) break;
		if (id >= 0xc0 && id <= 0xef) {
			while (from < end && data[from] == 0xff) from++;
			if (from < end && data[from] >> 6 == 1) from += 2;
			bool const mine = id == (kind == MOVIE_VIDEO ? 0xe0 + (stream & 15) : 0xc0 + (stream & 31));
			if (mine && !os.movie[kind].stamped && from + 5 <= end && data[from] >> 5 == 1) {
				os.movie[kind].stamped = true;
				os.movie[kind].stamp = stampAt(data + from);
				os.movie[kind].units = 0;
			}
			if (from < end && data[from] >> 4 == 2) from += 5;
			else if (from < end && data[from] >> 4 == 3) from += 10;
			else from++;
			if (from > end) from = end;
			if (kind == MOVIE_VIDEO && id == 0xe0 + (stream & 15)) cdiMpegVideoData(data + from, end - from);
			if (kind == MOVIE_SOUND && id == 0xc0 + (stream & 31)) cdiMpegSoundData(data + from, end - from);
			os.movie[kind].quiet = 0;
		}
		at = end;
	}
}

// The decoders take what the disc has put in their plays' buffers: a full buffer's sectors go to the
// decoder, its signal is sent, and the play goes on to the list after it. Guesses: an emptied list
// is left with nothing counted and not full, for the disc to fill again; and a buffer waits, full, while
// the decoder has no room for it.
//
// The decoders' clock is set by the last pack of a buffer, which has only just come from the disc: "the
// play function that first receives data from the disc will supply synchronization information for the
// other" (IX.4.6.2.2). After that it runs by itself, and is set again only when a pack's reference is
// more than half a second from it, as another stream's is; the stamps are then taken anew. Guess: the
// half second, and that what the decoders still held of the stream before is presented by the new stamps.
static void movieDrain(void) {
	for (int kind = 0; kind < 2; kind++) {
		struct Movie* const m = &os.movie[kind];
		uint32_t const map = movieMap(kind, m->map);
		if (!m->playing || !map || !(cdiRead16(map + MD_Type) & 1)) continue;
		for (int n = 0; n < 16 && m->list && cdiRead8(m->list + PCL_Ctrl) & 1; n++) {
			uint32_t const buffer = cdiRead32(m->list + PCL_Buf), count = cdiRead32(m->list + PCL_Cnt);
			if (kind == MOVIE_VIDEO && cdiMpegVideoWaiting() + count > 0x58000) break;
			if (buffer < CDI_RAM_SIZE && count <= CDI_RAM_SIZE - buffer) {
				for (uint32_t at = 0; at + 2324 <= count; at += 2324) moviePack(kind, cdiRam + buffer + at, 2324, cdiRead16(map + MD_Stream));
				int64_t const gap = movieGap(os.movieReference, os.movieClock);
				if (count >= 2324 && (!os.movieClocked || gap > STAMPS_A_SECOND / 2 || gap < -STAMPS_A_SECOND / 2)) {
					if (os.movieClocked) {
						for (int other = 0; other < 2; other++) {
							if (os.movie[other].stamped && os.movie[other].units) os.movie[other].stamped = false;
						}
					}
					os.movieClock = os.movieReference;
					os.movieClocked = true;
				}
			}
			cdiWrite32(m->list + PCL_Cnt, 0);
			cdiWrite8(m->list + PCL_Ctrl, cdiRead8(m->list + PCL_Ctrl) & ~1u);
			uint32_t const signal = cdiRead16(m->list + PCL_Sig);
			if (signal && movieOwner(m) && alive(movieOwner(m))) systemSend(movieOwner(m), signal);
			m->list = cdiRead32(m->list + PCL_Nxt);
		}
	}
}

// What has happened in a play, told to its program: the bits in its asynchronous status block (Figure
// IX.8.10), and a signal when any of them is one it asked for (MV_Trigger): the five bits it chose, over
// the events' own bits.
enum { EVENT_PICTURE = 2, EVENT_GROUP = 4, EVENT_SEQUENCE = 8, EVENT_LAST = 16, EVENT_END = 128, EVENT_UNDERFLOW = 256, EVENT_NEW = 512 };
// The sound's (Figure IX.8.14): a frame header that isn't the one before's, no data left to decode, and
// decoding begun
enum { SOUND_EVENT_UPDATED = 4, SOUND_EVENT_UNDERFLOW = 8, SOUND_EVENT_DECODING = 16, SOUND_QUIET = 50 };
static void movieEvents(struct Movie* m, uint32_t events) {
	if (m->status) cdiWrite16(m->status + ASY_Stat, (cdiRead16(m->status + ASY_Stat) & 0x8001) | events);
	uint32_t const asked = events & m->events & 0x7fe;
	if (asked && m->events >> 11 && movieOwner(m) && alive(movieOwner(m))) systemSend(movieOwner(m), (m->events & 0xf800u) | asked);
}

// A field has gone by: the video decoder shows its next picture when the clock has come to its time stamp:
// "decoding starts after a certain start-up delay. The length of this delay depends on the time required
// for the decoder system clock to reach the Time Stamp value" (IX.4.6.2.2). A stream that has given no
// stamp is shown by its picture rate alone. Each picture's events are told as it is shown.
static void movieField(void) {
	movieDrain();
	struct Movie* const m = &os.movie[MOVIE_VIDEO];
	if (!m->playing || m->paused) return;
	if (!m->stamped) {
		int const rate = cdiMpegVideoRate();
		m->due += rate ? (uint32_t) rate : 30000;
		if (m->due < CDI_FIELDS_A_SECOND * 1000) return;
		m->due -= CDI_FIELDS_A_SECOND * 1000;
	}
	// Pictures that are late, as after the disc kept the decoder waiting, are gone through quickly. Guess:
	// up to three in a field.
	for (int n = 0; n < 3; n++) {
		// Within half a field of its time
		if (m->stamped && movieGap(movieStamp(MOVIE_VIDEO), os.movieClock) > STAMPS_A_SECOND / CDI_FIELDS_A_SECOND / 2) break;
		int const came = cdiMpegVideoPicture();
		uint32_t events = 0;
		if (came & CDI_MPEG_PICTURE) events |= EVENT_PICTURE;
		if (came & CDI_MPEG_GROUP) events |= EVENT_GROUP;
		if (came & CDI_MPEG_SEQUENCE) events |= EVENT_SEQUENCE;
		// The picture shown after the sequence's end is its last one. Guess: that is told with the end itself
		if (came & CDI_MPEG_END) events |= EVENT_END | EVENT_LAST;
		if (came & CDI_MPEG_NEW_SIZE) events |= EVENT_NEW;
		// The descriptor has what the stream says of the picture shown (IX.8.2.3.3.1): its time code and
		// temporal reference, and when a sequence header has changed them the size and the picture rate.
		// Guess: the size is in the screen's coordinates as the window's is, two to a pixel each way.
		uint32_t const map = movieMap(MOVIE_VIDEO, m->map);
		if (map && came & CDI_MPEG_PICTURE) {
			const uint8_t *y, *cb, *cr;
			int width, height, temporal;
			uint32_t timeCode;
			cdiMpegVideoShownTimes(&timeCode, &temporal);
			cdiWrite32(map + MD_TimeCd, timeCode);
			cdiWrite16(map + MD_TmpRef, (uint32_t) temporal);
			if (came & CDI_MPEG_NEW_SIZE && cdiMpegVideoShown(&y, &cb, &cr, &width, &height)) {
				cdiWrite32(map + MD_ImgSz, (uint32_t) width * 2 << 16 | (uint32_t) height * 2);
				cdiWrite8(map + MD_PicRt, (uint32_t) cdiMpegVideoRate() / 1000);
			}
		}
		if (events) movieEvents(m, events);
		if (!(came & CDI_MPEG_PICTURE) || !m->stamped) break;
		m->units++;
	}
	movieDrain();
}

// A tick has gone by: the sound decoder keeps a little decoded sound ahead of what is heard, and says
// when it begins and when it has nothing left to decode.
static void movieSound(void) {
	os.movieClock += STAMPS_A_SECOND / 100;
	struct Movie* const m = &os.movie[MOVIE_SOUND];
	if (!m->playing || m->paused) return;
	if (m->quiet < 0xffff) m->quiet++;
	static int16_t pairs[CDI_MPEG_SOUND_FRAME * 2];
	while (cdiSoundMpegWaiting() < CDI_MPEG_SOUND_FRAME * 2) {
		// A frame's first sample is heard after the samples waiting before it, and that is to be at its time
		// stamp: so a frame waits in the decoder for the clock, and one that is more than a frame late is
		// decoded and not heard
		int64_t const early = m->stamped ? movieGap(movieStamp(MOVIE_SOUND), os.movieClock) - (int64_t) cdiSoundMpegWaiting() * STAMPS_A_SECOND / 44100 : 0;
		if (early > STAMPS_A_SECOND / 200) return;
		int rate;
		uint32_t header;
		int const count = cdiMpegSoundFrame(pairs, &rate, &header);
		if (!count) {
			// The stream comes from the disc a buffer at a time, and the decoder here doesn't wait as its time
			// stamps would have it wait: so it is out of data only when none has come for half a second
			if (m->started && !m->starved && !cdiSoundMpegWaiting() && m->quiet >= SOUND_QUIET) {
				m->starved = true;
				movieEvents(m, SOUND_EVENT_UNDERFLOW);
			}
			return;
		}
		if (m->stamped) m->units += (uint32_t) count;
		if (early < -(int64_t) count * STAMPS_A_SECOND / 44100) continue;
		cdiSoundMpeg(pairs, count);
		// Its header is kept for MA_Status, and a change in it told (all but the padding, which comes and goes)
		uint32_t events = !m->started || (header ^ m->header) & ~0x200u ? SOUND_EVENT_UPDATED : 0;
		if (!m->started) events |= SOUND_EVENT_DECODING;
		m->header = header;
		m->starved = false;
		m->started = true;
		if (events) movieEvents(m, events);
	}
}

// The MPEG picture on a line of the screen (the Green Book's IX.4.4): the window of the decoded picture
// the program chose, where it put it, on the color it gave the rest of the plane. The places and sizes
// are the whole screen's coordinates, of which a pixel of the picture is two across and a line two down.
// false when the decoder shows nothing.
static bool movieLine(uint32_t* pixels, int y) {
	const struct Movie* const m = &os.movie[MOVIE_VIDEO];
	uint32_t const map = movieMap(MOVIE_VIDEO, m->map);
	if (!m->shown || !map) return false;
	uint32_t const border = cdiRead32(map + MD_BCol) & 0xffffff;
	for (int x = 0; x < CDI_PICTURE_WIDTH; x++) pixels[x] = border;
	const uint8_t *luma, *cb, *cr;
	int width, height;
	if (!cdiMpegVideoShown(&luma, &cb, &cr, &width, &height)) return true;
	int const left = ((int16_t) cdiRead16(map + MD_ScrOff) + (int16_t) cdiRead16(map + MD_ScrOrg)) / 2;
	int const top = ((int16_t) cdiRead16(map + MD_ScrOff + 2) + (int16_t) cdiRead16(map + MD_ScrOrg + 2)) / 2;
	int const fromX = (int16_t) cdiRead16(map + MD_DecOff) / 2, fromY = (int16_t) cdiRead16(map + MD_DecOff + 2) / 2;
	int across = cdiRead16(map + MD_DecWin) / 2, down = cdiRead16(map + MD_DecWin + 2) / 2;
	// With no window given, all of the picture
	if (!across || !down) across = width, down = height;
	int const row = y - top + fromY;
	if (y < top || y >= top + down || row < 0 || row >= height) return true;
	for (int n = 0; n < across; n++) {
		int const column = fromX + n, x = (left + n) * 2;
		if (column < 0 || column >= width || x < 0 || x + 1 >= CDI_PICTURE_WIDTH) continue;
		// To red, green and blue with black at 16 and white at 235, as the planes' own pixels are
		int const l = luma[row * CDI_MPEG_WIDTH + column], u = cb[(row / 2) * (CDI_MPEG_WIDTH / 2) + column / 2] - 128, v = cr[(row / 2) * (CDI_MPEG_WIDTH / 2) + column / 2] - 128;
		int red = l + (1371 * v) / 1000, green = l - (336 * u + 698 * v) / 1000, blue = l + (1732 * u) / 1000;
		red = red < 0 ? 0 : red > 255 ? 255 : red;
		green = green < 0 ? 0 : green > 255 ? 255 : green;
		blue = blue < 0 ? 0 : blue > 255 ? 255 : blue;
		pixels[x] = pixels[x + 1] = (uint32_t) red << 16 | (uint32_t) green << 8 | (uint32_t) blue;
	}
	return true;
}

static void pointerCoordinates(void);
static int i_getstt(void) {
	uint32_t n = cdiReg(D0) & 0xffff, code = cdiReg(D1) & 0xffff;
	if (n >= MAX_PATHS || !os.paths[n].kind) return E_BPNum;
	uint32_t size = os.paths[n].kind == PATH_NVR ? (nvrOf(n) ? nvrLong(nvrOf(n) + NVR_SIZE_AT) : 0) : os.paths[n].kind == PATH_DISC ? os.paths[n].disc.size : 0;
	if (os.paths[n].kind == PATH_DEVICE && code >= MV_Create && code <= MA_Status) return movieGet(code);
	if (os.paths[n].kind == PATH_DEVICE && code == 0x3b && (cdiReg(D2) & 0xffff) == 0) {
		// SM_Info: where a soundmap's descriptor is. The numbers are i_setstt's guesses, further down.
		uint32_t at = soundmapDescriptor(cdiReg(D3) & 0xffff);
		if (!at) return -1;   // E$UnID, whose number no manual here gives
		cdiSetReg(A0, at);
		return 0;
	}
	if (os.paths[n].kind == PATH_DEVICE && code == 0x59 && (cdiReg(D2) & 0xffff) == 0) {
		// PT_Coord: the buttons, with the bit of a pointer that is always active, and the place from its origin
		pointerCoordinates();
		return 0;
	}
	if ((os.paths[n].kind == PATH_NVR || os.paths[n].kind == PATH_NVR_DIRECTORY) && code == 0x43) {
		// SS_Free, numbered as the later system's list has it (the roadmap): what a new file's data could
		// take, which is the free block's size without the header a block has
		uint32_t const room = nvrFree();
		// The OS-9 manual has the answer in d0; a program here takes it from d2. Both get it (the roadmap).
		cdiSetReg(D0, room >= NVR_HEADER ? room - NVR_HEADER : 0);
		cdiSetReg(D2, cdiReg(D0));
		return 0;
	}
	if (os.paths[n].kind == PATH_TERMINAL || os.paths[n].kind == PATH_DEVICE || os.paths[n].kind == PATH_NVR_DIRECTORY) return -1;
	if (code == 2) cdiSetReg(D2, size);
	else if (code == 5) cdiSetReg(D2, os.paths[n].position);
	else if (code == 6) return os.paths[n].position >= size ? E_EOF : 0;
	else return -1;
	return 0;
}

// What is asked of a device, by I$SetStt. The Green Book gives each function's registers and not its
// number (see the roadmap's "What no document says"): soundmaps are taken as $3B and sound control as
// $3D, and the functions under each as counted from 0 in the Green Book's order.
enum { SS_Play = 0x2d, SS_Seek = 0x30, SS_Abort, SS_Pause = 0x33, SS_Stop = 0x36, SS_Cont, SS_Disable, SS_Enable, SS_CChan = 0x91 };
enum { SS_SM = 0x3b, SS_SD = 0x3c, SS_SC = 0x3d, SM_Creat = 0, SM_Out, SM_Off, SM_Cncl, SM_Close, SD_MMix = 0, SD_SMix, SD_Loop, SC_Atten = 0 };
// Display control is $56, and its functions all go through I$SetStt, those that read too. Their numbers
// are told by the programs' own library routines, each of which loads its function's registers:
enum {
	SS_DC = 0x56,
	DC_CrFCT = 0, DC_RdFCT, DC_WrFCT, DC_RdFI, DC_WrFI, DC_DlFCT, DC_CrLCT, DC_RdLCT, DC_WrLCT, DC_RdLI, DC_WrLI, DC_DlLCT,
	DC_FLnk, DC_LLnk, DC_Exec, DC_Intl, DC_NOP, DC_SSig, DC_Relea, DC_SetCmp, DC_PRdLCT = 0x1b, DC_PWrLCT
};
// Display control (the Green Book's VII.2.3.5.9). A field control table is a list of instructions for the
// time between fields, a line control table eight for each line. They are kept here as written, for the
// picture to run, which isn't made yet. An error whose number no manual here gives stops the program.
// A line table going on into another from one of its lines. On a player this is an instruction in the
// line's last place, with the other table's address; here it is kept apart until the picture runs them.

static int createTable(bool lines) {
	uint32_t plane = cdiReg(D3) & 0xffff, length = cdiReg(D4) & 0xffff;
	if (plane > 1 || !length || length > (lines ? LCT_LINES : FCT_MOST)) return -1;
	int id = 0;
	while (id < MAX_TABLES && os.tables[id].used) id++;
	if (id == MAX_TABLES) return -1;
	os.tables[id].used = true;
	os.tables[id].lines = lines;
	os.tables[id].high = cdiReg(D5) & 1;
	os.tables[id].plane = (uint8_t) plane;
	os.tables[id].length = (uint16_t) length;
	os.tables[id].link = os.tables[id].linkLine = 0;
	for (int i = 0; i < LCT_LINES * LCT_COLUMNS; i++) os.tables[id].data[i] = DCP_NOP;
	cdiSetReg(D0, (cdiReg(D0) & 0xffff0000) | (uint32_t) (id + 1));
	return 0;
}

// The table an identifier names, of the kind wanted, or -1.
static int table(uint32_t id, bool lines) {
	id &= 0xffff;
	return id >= 1 && id <= MAX_TABLES && os.tables[id - 1].used && os.tables[id - 1].lines == lines ? (int) id - 1 : -1;
}

// Where a line of a line table is kept. A table for normal resolution has one line for each two the
// program counts; one for high resolution has them all.
static uint32_t* tableLine(int t, uint32_t line) {
	return os.tables[t].data + (os.tables[t].high ? line : line / 2) * LCT_COLUMNS;
}

// The same for a line counted as the table is laid out: the even lines before the odd, for high resolution.
static uint32_t* physicalLine(int t, uint32_t line) {
	uint32_t half = (os.tables[t].length + 1u) / 2;
	if (!os.tables[t].high) return os.tables[t].data + line * LCT_COLUMNS;
	return os.tables[t].data + (line < half ? line * 2 : (line - half) * 2 + 1) * LCT_COLUMNS;
}

// A stretch of a line table read, written or filled with no-operations.
enum { LCT_READ, LCT_WRITE, LCT_FILL, PHYSICAL_LINES = 512 };
static int tableBlock(int what, bool physical) {
	int t = table(cdiReg(D3), true);
	uint32_t line = cdiReg(D4) & 0xffff, column = cdiReg(D5) & 0xffff, count = cdiReg(D6) & 0xffff, columns = cdiReg(D7) & 0xffff;
	uint32_t at = cdiReg(A0), most = physical && !os.tables[t < 0 ? 0 : t].high ? (os.tables[t < 0 ? 0 : t].length + 1u) / 2 : os.tables[t < 0 ? 0 : t].length;
	// A physical table's lines are counted as the display's own, up to 512 (the Green Book's note to
	// DC_PWrLCT), of which a 525 line player shows fewer than a 625 line one: a program written for both
	// turns a matte on at line 0 and off at line 280. What is written to lines this player's table doesn't
	// have is taken and goes nowhere; read, they are no-operations
	if (physical && t >= 0 && line < PHYSICAL_LINES && count <= PHYSICAL_LINES - line && column < LCT_COLUMNS && columns <= LCT_COLUMNS - column && line + count > most) {
		for (uint32_t i = 0; i < count; i++) {
			for (uint32_t c = 0; c < columns; c++, at += 4) {
				if (line + i >= most) {
					if (what == LCT_READ) cdiWrite32(at, DCP_NOP);
				} else if (what == LCT_READ) {
					cdiWrite32(at, physicalLine(t, line + i)[column + c]);
				} else {
					physicalLine(t, line + i)[column + c] = what == LCT_WRITE ? cdiRead32(at) : DCP_NOP;
				}
			}
		}
		if (what == LCT_READ) cdiSetReg(D0, (cdiReg(D0) & 0xffff0000) | ((count * columns) & 0xffff));
		return 0;
	}
	if (t < 0 || line >= most || count > most - line || column >= LCT_COLUMNS || columns > LCT_COLUMNS - column) return -1;
	for (uint32_t i = 0; i < count; i++) {
		uint32_t* row = physical ? physicalLine(t, line + i) : tableLine(t, line + i);
		for (uint32_t c = 0; c < columns; c++, at += what == LCT_FILL ? 0 : 4) {
			if (what == LCT_READ) cdiWrite32(at, row[column + c]);
			else row[column + c] = what == LCT_WRITE ? cdiRead32(at) : DCP_NOP;
		}
	}
	if (what == LCT_READ) cdiSetReg(D0, (cdiReg(D0) & 0xffff0000) | ((count * columns) & 0xffff));
	return 0;
}

static int displayControl(uint32_t function) {
	uint32_t d4 = cdiReg(D4) & 0xffff, d5 = cdiReg(D5) & 0xffff, at = cdiReg(A0);
	int t;
	switch (function) {
	case DC_CrFCT: return createTable(false);
	case DC_CrLCT: return createTable(true);
	case DC_DlFCT:
	case DC_DlLCT:
		if ((t = table(cdiReg(D3), function == DC_DlLCT)) < 0) return -1;
		os.tables[t].used = false;
		for (int i = 0; i < MAX_LINE_LINKS; i++) {
			if (os.lineLinks[i].from == t + 1 || os.lineLinks[i].to == t + 1) os.lineLinks[i].from = 0;
		}
		return 0;
	case DC_RdFCT:
	case DC_WrFCT:
		if ((t = table(cdiReg(D3), false)) < 0 || !d5 || d4 >= os.tables[t].length || d5 > os.tables[t].length - d4) return -1;
		for (uint32_t i = 0; i < d5; i++, at += 4) {
			if (function == DC_RdFCT) cdiWrite32(at, os.tables[t].data[d4 + i]);
			else os.tables[t].data[d4 + i] = cdiRead32(at);
		}
		return 0;
	case DC_RdFI:
	case DC_WrFI:
		if ((t = table(cdiReg(D3), false)) < 0 || d4 >= os.tables[t].length) return -1;
		if (function == DC_RdFI) cdiSetReg(D0, os.tables[t].data[d4]);
		else os.tables[t].data[d4] = cdiReg(D5);
		return 0;
	case DC_RdLI:
	case DC_WrLI:
		if ((t = table(cdiReg(D3), true)) < 0 || d4 >= os.tables[t].length || d5 >= LCT_COLUMNS) return -1;
		if (function == DC_RdLI) cdiSetReg(D0, tableLine(t, d4)[d5]);
		else tableLine(t, d4)[d5] = cdiReg(D6);
		return 0;
	case DC_RdLCT: return tableBlock(LCT_READ, false);
	case DC_WrLCT: return tableBlock(LCT_WRITE, false);
	case DC_PRdLCT: return tableBlock(LCT_READ, true);
	case DC_PWrLCT: return tableBlock(LCT_WRITE, true);
	case DC_NOP: return tableBlock(LCT_FILL, false);
	case DC_FLnk: {
		int lct = table(d4, true);
		if ((t = table(cdiReg(D3), false)) < 0 || lct < 0 || d5 >= os.tables[lct].length) return -1;
		os.tables[t].link = (uint16_t) d4;
		os.tables[t].linkLine = (uint16_t) d5;
		return 0;
	}
	case DC_LLnk: {
		int to = table(d5, true), n = 0;
		uint32_t toLine = cdiReg(D6) & 0xffff;
		if ((t = table(cdiReg(D3), true)) < 0 || to < 0 || d4 >= os.tables[t].length || toLine >= os.tables[to].length) return -1;
		// A line's link is replaced by a new one
		while (n < MAX_LINE_LINKS && !(os.lineLinks[n].from == t + 1 && os.lineLinks[n].line == d4)) n++;
		for (int i = 0; n == MAX_LINE_LINKS && i < MAX_LINE_LINKS; i++) {
			if (!os.lineLinks[i].from) n = i;
		}
		if (n == MAX_LINE_LINKS) return -1;
		os.lineLinks[n].from = (uint16_t) (t + 1);
		os.lineLinks[n].line = (uint16_t) d4;
		os.lineLinks[n].to = (uint16_t) d5;
		os.lineLinks[n].toLine = (uint16_t) toLine;
		return 0;
	}
	case DC_Exec:
		// 0 is the system's own table, which turns the plane's picture off
		if (((cdiReg(D3) & 0xffff) && table(cdiReg(D3), false) < 0) || (d4 && table(d4, false) < 0)) return -1;
		os.executing[0] = (uint16_t) cdiReg(D3);
		os.executing[1] = (uint16_t) d4;
		return 0;
	case DC_Intl:
		os.interlace = cdiReg(D3) & 0xffff;
		return 0;
	case DC_SSig:
		if (os.videoSignal) return E_NotRdy;
		os.videoSignal = cdiReg(D3) & 0xffff;
		os.videoSignalSkips = d4;
		os.videoAsker = os.current;
		return 0;
	case DC_Relea:
		os.videoSignal = 0;
		return 0;
	case DC_SetCmp:
		// Pictures made for this player's own display: none of the offset there is for the other's
		if (cdiReg(D3) & 0xffff) return -1;
		cdiSetReg(D0, 0);
		return 0;
	}
	return -1;   // DC_SetAR: not answered yet
}

// The pointer ($59) and the graphics cursor ($52), numbered as the programs' library routines load them
// (the roadmap has how they were read). The pointer's place is kept in high resolution coordinates from
// the screen's top left, and given and set from its origin. Its signal is sent once, at the next change,
// and asked for again by the program (the Green Book's VII.1.1.3).
enum { SS_GC = 0x52, GC_Pos = 0, GC_Show, GC_Hide, GC_Ptn, GC_Col, GC_Blnk, GC_Org };
enum { SS_PT = 0x59, PT_Coord = 0, PT_SSig = 1, PT_Relea, PT_Pos, PT_Org };
// The cursor as it was last set, for the picture to draw, which isn't made yet. The base case's is 16
// by 16; a larger pattern is refused, with an error whose number no manual here gives.

static int pointerSet(uint32_t function) {
	uint32_t d3 = cdiReg(D3);
	switch (function) {
	case PT_SSig:
		if (os.pointer.signal) return E_NotRdy;
		os.pointer.signal = d3 & 0xffff;
		os.pointer.asker = os.current;
		return 0;
	case PT_Relea:
		os.pointer.signal = 0;
		return 0;
	case PT_Pos:
		os.pointer.x = (int16_t) ((int16_t) (d3 >> 16) + os.pointer.originX);
		os.pointer.y = (int16_t) ((int16_t) d3 + os.pointer.originY);
		return 0;
	case PT_Org:
		os.pointer.originX = (int16_t) (d3 >> 16);
		os.pointer.originY = (int16_t) d3;
		return 0;
	}
	return -1;
}

static int cursorSet(uint32_t function) {
	uint32_t d3 = cdiReg(D3), d4 = cdiReg(D4);
	switch (function) {
	case GC_Pos:
		os.cursor.x = (int16_t) (d3 >> 16);
		os.cursor.y = (int16_t) d3;
		return 0;
	case GC_Show:
	case GC_Hide:
		os.cursor.shown = function == GC_Show;
		return 0;
	case GC_Ptn: {
		// The size is in the coordinates of the whole screen (UCM's), of which a normal resolution pixel is
		// two across, and a line of any but high resolution two down: the base case's 16 by 16 pattern is
		// 32 by 32 there at normal resolution. A bigger one is refused, with an error whose number no
		// manual here gives.
		uint32_t const resolution = cdiReg(D5) & 0xffff, across = (d4 >> 16) / (resolution ? 1 : 2), down = (d4 & 0xffff) / (resolution == 2 ? 1 : 2);
		if (resolution > 2 || !across || across > 16 || !down || down > 16) return -1;
		os.cursor.hitX = (int16_t) (d3 >> 16);
		os.cursor.hitY = (int16_t) d3;
		os.cursor.width = (uint16_t) across;
		os.cursor.height = (uint16_t) down;
		os.cursor.resolution = (uint16_t) resolution;
		for (uint32_t i = 0; i < down; i++) os.cursor.pattern[i] = (uint16_t) cdiRead16(cdiReg(A0) + i * 2);
		return 0;
	}
	case GC_Col:
		os.cursor.color = d3;
		return 0;
	case GC_Blnk:
		os.cursor.blink = (uint16_t) d3;
		os.cursor.blinkFields = 0;
		return 0;
	case GC_Org:
		os.cursor.originX = (int16_t) (d3 >> 16);
		os.cursor.originY = (int16_t) d3;
		return 0;
	}
	return -1;
}

// The graphics cursor on a line of the picture, in front of both planes (V.5.7.1). Its place is its hit
// point's, from its origin, in the whole screen's coordinates, of which a line here is two down; a pattern
// pixel is two of the line's 768 across at normal resolution and one at double. Its color has a bit for
// each of red, green and blue and one for full or half brightness (GC_Col, the base case). Guesses: the
// hit point is counted in the pattern's own pixels. It blinks (GC_Blnk): on for 12 fields times BON, then
// for 12 times BOFF either not there or in its complementary color, which is taken as each of red, green
// and blue turned over at the same brightness.
static void cursorLine(uint32_t* pixels, int y) {
	if (!os.cursor.shown || !os.cursor.width || !os.cursor.height) return;
	uint32_t const on = 12 * (os.cursor.blink >> 4 & 7), offTime = 12 * (os.cursor.blink & 7);
	bool const isOff = offTime && os.cursor.blinkFields % (on + offTime) >= on;
	if (isOff && !(os.cursor.blink >> 15)) return;
	int const wide = os.cursor.resolution ? 1 : 2, tall = os.cursor.resolution == 2 ? 1 : 2;
	int const top = (os.cursor.originY + os.cursor.y) / 2 - os.cursor.hitY * tall / 2, row = (y - top) * 2 / tall;
	if (y < top || row >= os.cursor.height) return;
	int const left = os.cursor.originX + os.cursor.x - os.cursor.hitX * wide, level = os.cursor.color >> 31 ? 255 : 127;
	uint32_t const lit = (uint32_t) (os.cursor.color >> 23 & 1 ? level : 0) << 16 | (uint32_t) (os.cursor.color >> 15 & 1 ? level : 0) << 8 | (uint32_t) (os.cursor.color >> 7 & 1 ? level : 0);
	uint32_t const color = isOff ? lit ^ ((uint32_t) level << 16 | (uint32_t) level << 8 | (uint32_t) level) : lit;
	for (int n = 0; n < os.cursor.width; n++) {
		if (!(os.cursor.pattern[row] >> (15 - n) & 1)) continue;
		for (int x = left + n * wide; x < left + (n + 1) * wide; x++) {
			if (x >= 0 && x < CDI_PICTURE_WIDTH) pixels[x] = color;
		}
	}
}

// A field of the picture: each plane's field control table carried out, then for each line the row of
// the line control table it is linked to, and the line made when pixels are wanted. Returns how many
// times an instruction asked for the video interrupt (V.5.6). A plane running no table of the program's
// shows nothing.
static int runField(uint32_t* pixels) {
	int interrupts = 0, at[2] = { -1, -1 };
	uint32_t line[2] = { 0, 0 };
	for (int plane = 0; plane < 2; plane++) {
		int f = os.executing[plane] ? table(os.executing[plane], false) : -1;
		if (f < 0) {
			cdiPictureOff(plane);
			continue;
		}
		for (uint32_t i = 0; i < os.tables[f].length; i++) {
			if (os.tables[f].data[i] >> 24 == 0x60) interrupts++;
			else cdiPictureInstruction(plane, os.tables[f].data[i]);
		}
		if (os.tables[f].link) {
			at[plane] = table(os.tables[f].link, true);
			line[plane] = os.tables[f].linkLine;
		}
	}
	for (int y = 0; y < CDI_PICTURE_LINES; y++) {
		for (int plane = 0; plane < 2; plane++) {
			int t = at[plane];
			if (t < 0 || line[plane] >= os.tables[t].length) continue;
			const uint32_t* row = tableLine(t, line[plane]);
			for (int column = 0; column < LCT_COLUMNS; column++) {
				if (row[column] >> 24 == 0x60) interrupts++;
				else cdiPictureInstruction(plane, row[column]);
			}
			// The next line of the field is two on as the program counts them, or where this one links to
			uint32_t shift = os.tables[t].high ? 0 : 1;
			int link = 0;
			while (link < MAX_LINE_LINKS && !(os.lineLinks[link].from == t + 1 && (uint32_t) os.lineLinks[link].line >> shift == line[plane] >> shift)) link++;
			if (link < MAX_LINE_LINKS) {
				at[plane] = table(os.lineLinks[link].to, true);
				line[plane] = os.lineLinks[link].toLine;
			} else {
				line[plane] += 2;
			}
		}
		if (pixels) {
			static uint32_t behind[CDI_PICTURE_WIDTH];
			cdiPictureLine(pixels + y * CDI_PICTURE_WIDTH, movieLine(behind, y) ? behind : NULL);
			cursorLine(pixels + y * CDI_PICTURE_WIDTH, y);
		}
	}
	return interrupts;
}

void cdiRtosPicture(uint32_t* pixels) {
	runField(pixels);
}

// A field has gone by: the process that asked for a signal on a video interrupt gets it, once, after the
// interrupts it said to let pass.
static void eventSearch(int n, bool all);

static void passField(void) {
	int const made = runField(NULL);
	os.cursor.blinkFields++;
	movieField();
	// The video driver's event (VII.2.3.2.4): made when the driver is, and pulsed to one at each video
	// interrupt, for the programs that wait on it. Whether one waiter is woken or all isn't said: all are
	for (int n = 0; n < MAX_EVENTS; n++) {
		if (!made || strcmp(os.events[n].name, "line_event")) continue;
		int32_t const before = os.events[n].value;
		for (int interrupts = made; interrupts; interrupts--) {
			os.events[n].value = 1;
			eventSearch(n, true);
		}
		os.events[n].value = before;
	}
	for (int interrupts = made; interrupts && os.videoSignal; interrupts--) {
		if (os.videoSignalSkips) {
			os.videoSignalSkips--;
			continue;
		}
		if (alive(os.videoAsker)) systemSend(os.videoAsker, os.videoSignal);
		os.videoSignal = 0;
	}
	// For the log, once: a signal is waited for and the tables that run make no interrupt. Where the
	// instructions for one are, in any table, is said with it
	static int waited;
	waited = os.videoSignal && !made ? waited + 1 : 0;
	if (waited == 2 * CDI_FIELDS_A_SECOND && logLine) {
		char line[200];
		snprintf(line, sizeof(line), "a video signal is waited for, and the tables running (%u and %u) ask for no interrupt", (unsigned) os.executing[0], (unsigned) os.executing[1]);
		logLine(line);
		for (int t = 0; t < MAX_TABLES; t++) {
			for (uint32_t n = 0; os.tables[t].used && n < LCT_LINES * LCT_COLUMNS; n++) {
				if (os.tables[t].data[n] >> 24 != 0x60) continue;
				snprintf(line, sizeof(line), "  table %d (%s, plane %u, length %u, linked to %u at %u) has one at %u", t + 1, os.tables[t].lines ? "lines" : "field", (unsigned) os.tables[t].plane,
					(unsigned) os.tables[t].length, (unsigned) os.tables[t].link, (unsigned) os.tables[t].linkLine, (unsigned) (os.tables[t].lines ? n / LCT_COLUMNS : n));
				logLine(line);
			}
		}
	}
}

// A soundmap played (SM_Out, VII.2.2.4.1): each of its sectors goes to the decoder when its time comes,
// and the status block is marked finished and its signal sent when the last is through. The time is counted
// in sample periods at 37800 a second; a sound group holds 112 samples of eight bits or 224 of four, for
// one channel or shared between two (the coding byte: bit 0 stereo, bit 2 half the rate, bit 4 eight bits).
enum { SAMPLE_RATE = 37800, GROUPS_A_SECTOR = 18 };
// What plays, how far it is, and what was asked for while it played: that one starts when the sector
// being played is done, and the one before it is finished then.

static bool soundmapPlaying(void) {
	return os.sounding.id;
}

static void soundDone(struct Sounding* sound) {
	uint32_t block = sound->block;
	struct Process* owner = sound->owner;
	bool was = sound->id;
	sound->id = 0;
	if (!was || !block) return;
	cdiWrite16(block, cdiRead16(block) | 1);
	uint32_t signal = cdiRead16(block + 2);
	if (signal && alive(owner)) systemSend(owner, signal);
}

// Output stopped at once: SM_Off, a soundmap closed.
static void soundEnd(void) {
	soundDone(&os.soundNext);
	soundDone(&os.sounding);
	cdiSoundStop();
}

// The sectors whose time has come given to the decoder, as they are in memory now.
static void soundFeed(void) {
	while (os.sounding.id && os.sounding.sector && os.sounding.sectors && (int64_t) os.sounding.sent * os.sounding.sector <= os.soundAt && (int64_t) os.sounding.sent * os.sounding.sector < os.sounding.whole) {
		uint32_t at = os.sounding.data + os.sounding.sent % os.sounding.sectors * GROUPS_A_SECTOR * SOUND_GROUP;
		if (at <= CDI_RAM_SIZE - GROUPS_A_SECTOR * SOUND_GROUP) cdiSoundSector(cdiRam + at, os.sounding.coding);
		os.sounding.sent++;
	}
}

static void soundTick(void) {
	if (!os.sounding.id) return;
	int64_t before = os.soundAt;
	os.soundAt += SAMPLE_RATE / 100;
	// A sector's end passed with another soundmap waiting: that one goes on from there
	if (os.soundNext.id && os.sounding.sector && before / os.sounding.sector != os.soundAt / os.sounding.sector) {
		int64_t over = os.soundAt % os.sounding.sector;
		soundDone(&os.sounding);
		os.sounding = os.soundNext;
		os.soundNext.id = 0;
		os.soundAt = over;
	}
	while (os.sounding.id && os.soundAt >= os.sounding.whole) {
		int64_t over = os.soundAt - os.sounding.whole;
		soundDone(&os.sounding);
		os.sounding = os.soundNext;
		os.soundNext.id = 0;
		os.soundAt = os.sounding.id ? over : 0;
	}
	soundFeed();
}

static int soundOut(void) {
	uint32_t id = cdiReg(D3) & 0xffff, at = soundmapDescriptor(id);
	if (!at) return -1;   // E$UnID, whose number no manual here gives
	uint32_t coding = cdiRead8(at + 30), groups = cdiRead16(at + 26), loops = cdiRead16(at + 6);
	if (loops) {
		// Only the sectors from the one with the loop's first group to the one with its last, so many times
		uint32_t first = cdiRead16(at + 2) / GROUPS_A_SECTOR, last = cdiRead16(at + 4) / GROUPS_A_SECTOR;
		groups = last >= first ? (last - first + 1) * GROUPS_A_SECTOR * loops : 0;
	}
	int64_t group = coding & 0x10 ? 112 : 224;
	if (coding & 4) group *= 2;
	uint32_t first = loops ? cdiRead16(at + 2) / GROUPS_A_SECTOR : 0;
	struct Sounding sound = { id, groups * group / (coding & 1 ? 2 : 1), GROUPS_A_SECTOR * group / (coding & 1 ? 2 : 1), cdiReg(A0), os.current,
		cdiRead32(at + 10) + first * GROUPS_A_SECTOR * SOUND_GROUP, loops ? groups / loops / GROUPS_A_SECTOR : groups / GROUPS_A_SECTOR, 0, (uint8_t) coding };
	cdiWrite32(at + 22, sound.block);
	if (os.sounding.id) {
		// One waiting already gives way to this one
		soundDone(&os.soundNext);
		os.soundNext = sound;
	} else {
		os.sounding = sound;
		os.soundAt = 0;
		if (!sound.whole) soundDone(&os.sounding);
		soundFeed();
	}
	return 0;
}

// SD_MMix and SD_SMix (VII.2.2.4.2): two soundmaps made into one of two channels, the first's sound on the
// left and the second's on the right. A sound group is made of sound units, each 28 samples of one channel
// with the filter and range they were coded with (IV.3.5 and 3.6), and a channel's units follow one another
// whether its group holds one channel or two. So nothing is decoded: the units are put in the order a
// stereo group has them, a mono soundmap's all in turn, a stereo one's of the side asked for. Not said by
// the Green Book: that this is how a player does it; and the mixing takes as many groups as the smallest of
// the three soundmaps has sound for, where "the minimum size of three soundmaps" is all it says.
static uint32_t unitByte(uint32_t group, bool eight, uint32_t unit, int sample) {
	// Where a unit's parameter (sample -1) or one of its 28 samples is; a four bit sample shares its byte
	if (sample < 0) return group + (eight ? unit : 4 + unit);
	return group + 16 + (eight ? unit : unit / 2) + (uint32_t) sample * 4;
}

static void copyUnit(uint32_t to, uint32_t toUnit, uint32_t from, uint32_t fromUnit, bool eight) {
	uint32_t const parameter = cdiRead8(unitByte(from, eight, fromUnit, -1));
	// The parameter is in the group twice or four times over (Figures IV.8 and IV.10)
	if (eight) {
		for (uint32_t copy = 0; copy < 16; copy += 4) cdiWrite8(to + copy + toUnit, parameter);
	} else {
		cdiWrite8(to + (toUnit < 4 ? 0 : 8) + toUnit % 4, parameter);
		cdiWrite8(to + (toUnit < 4 ? 4 : 12) + toUnit % 4, parameter);
	}
	for (int k = 0; k < 28; k++) {
		uint32_t const source = cdiRead8(unitByte(from, eight, fromUnit, k)), at = unitByte(to, eight, toUnit, k);
		if (eight) {
			cdiWrite8(at, source);
		} else {
			uint32_t const nibble = fromUnit & 1 ? source >> 4 : source & 15, was = cdiRead8(at);
			cdiWrite8(at, toUnit & 1 ? (was & 0x0f) | nibble << 4 : (was & 0xf0) | nibble);
		}
	}
}

static int soundMix(bool stereo) {
	uint32_t const first = soundmapDescriptor(cdiReg(D3) & 0xffff), second = soundmapDescriptor(cdiReg(D4) & 0xffff), out = soundmapDescriptor(cdiReg(D5) & 0xffff);
	if (!first || !second || !out) return -1;   // E$UnID, whose number no manual here gives
	bool const eight = cdiRead8(first + 30) & 0x10;
	// The two must be of one level, mono for the one mix and stereo for the other (E$IllPrm, also unnumbered)
	if ((cdiRead8(first + 30) ^ cdiRead8(second + 30)) & 0x14 || (cdiRead8(first + 30) & 1) != stereo || (cdiRead8(second + 30) & 1) != stereo) return -1;
	uint32_t const skip = (cdiReg(D6) & 0xffff) * GROUPS_A_SECTOR, firstGroups = cdiRead16(first + 26), secondGroups = cdiRead16(second + 26);
	uint32_t const firstHas = firstGroups > skip ? firstGroups - skip : 0, units = eight ? 4 : 8, side = cdiReg(D7) & 3;
	// A mono group's units fill two stereo groups' side
	uint32_t groups = cdiRead16(out + 26), most = stereo ? 1 : 2;
	if (groups > firstHas * most) groups = firstHas * most;
	if (groups > secondGroups * most) groups = secondGroups * most;
	uint32_t const firstData = cdiRead32(first + 10) + skip * SOUND_GROUP, secondData = cdiRead32(second + 10), outData = cdiRead32(out + 10);
	for (uint32_t g = 0; g < groups; g++) {
		for (uint32_t pair = 0; pair < units / 2; pair++) {
			if (stereo) {
				// d7's bit 1 takes the first's right side, bit 0 the second's
				copyUnit(outData + g * SOUND_GROUP, pair * 2, firstData + g * SOUND_GROUP, pair * 2 + (side >> 1), eight);
				copyUnit(outData + g * SOUND_GROUP, pair * 2 + 1, secondData + g * SOUND_GROUP, pair * 2 + (side & 1), eight);
			} else {
				uint32_t const unit = g * (units / 2) + pair;
				copyUnit(outData + g * SOUND_GROUP, pair * 2, firstData + unit / units * SOUND_GROUP, unit % units, eight);
				copyUnit(outData + g * SOUND_GROUP, pair * 2 + 1, secondData + unit / units * SOUND_GROUP, unit % units, eight);
			}
		}
	}
	return 0;
}

static int i_setstt(void) {
	uint32_t n = cdiReg(D0) & 0xffff, code = cdiReg(D1) & 0xffff, function = cdiReg(D2) & 0xffff;
	if (n >= MAX_PATHS || !os.paths[n].kind) return E_BPNum;
	// A program here loads a code above $7F with an instruction that also sets the bits above it ($FF91 for
	// $91). Taken as the code: a guess, since a player may as well answer it with an error the program ignores.
	if ((code & 0xff80) == 0xff80) code &= 0xff;
	// The disc's own codes are a public kit's, with no source given for them: see the roadmap
	if (os.paths[n].kind == PATH_DISC && code == SS_Play) return startPlay((int) n);
	if (os.paths[n].kind == PATH_DISC) {
		switch (code) {
		case SS_Seek: {
			// The drive is where it's told to go at once: its status block is finished and the signal sent
			uint32_t block = cdiReg(A0);
			os.paths[n].position = cdiReg(D2);
			cdiWrite16(block, cdiRead16(block) | 1);
			if (cdiRead16(block + 2)) systemSend(os.current, cdiRead16(block + 2));
			return 0;
		}
		case SS_Abort:
			// A play under way ends with its signal; then the error E$Abort (006:010) takes the place of the
			// signal's number and the play is marked done and in error (Green Book VII, SS_Abort).
			if (os.play.active) {
				os.play.active = false;
				playSignal(cdiRead16(os.play.pcb + PCB_Sig));
				cdiWrite16(os.play.pcb + PCB_Sig, E_Abort);
				cdiWrite16(os.play.pcb + PCB_Stat, cdiRead16(os.play.pcb + PCB_Stat) | 0x8000 | PLAY_DONE);
			}
			return 0;
		case SS_Pause:
		case SS_Stop:
			os.play.paused = true;
			return 0;
		case SS_Cont:
			os.play.paused = false;
			return 0;
		case SS_CChan:
			// The play's channel masks have changed: they are read from the play control block for every
			// sector as it is, so there is nothing to do. (With no play a player gives an error, E$NoPlay,
			// whose number isn't in the manuals here.) The code is the later system's list's.
			return 0;
		case SS_Disable:
		case SS_Enable:
			return 0;   // the player's own buttons, of which there are none here
		}
		return -1;
	}
	// The disc's abort asked of another path, as programs do of every one they have: not a service of theirs
	if (code == SS_Abort) return E_UnkSvc;
	if (os.paths[n].kind != PATH_DEVICE) return -1;
	if (code >= MV_Abort && code <= MA_Trigger) return movieSet(code);
	if (code == SS_SM && function == SM_Creat) {
		// The soundmap's descriptor (VII.2.2.4.1) and its sound groups, in one piece of memory
		uint32_t groups = cdiReg(D4) & 0xffff;
		int id = 0;
		while (id < MAX_SOUNDMAPS && os.soundmaps[id].descriptor) id++;
		if (id == MAX_SOUNDMAPS) return E_MemFul;
		uint32_t size = SOUNDMAP_DESCRIPTOR + groups * SOUND_GROUP;
		uint32_t at = allocate(size, 0);
		if (!at) return E_MemFul;
		memset(cdiRam + at, 0, size);
		os.soundmaps[id].descriptor = at;
		os.soundmaps[id].size = size;
		cdiWrite16(at, (uint16_t) (id + 1));
		cdiWrite32(at + 10, at + SOUNDMAP_DESCRIPTOR);
		cdiWrite32(at + 14, groups * SOUND_GROUP);
		cdiWrite16(at + 26, (uint16_t) groups);
		cdiWrite8(at + 30, (uint8_t) cdiReg(D3));
		cdiSetReg(D0, (cdiReg(D0) & 0xffff0000) | (uint32_t) (id + 1));
		cdiSetReg(A0, at + SOUNDMAP_DESCRIPTOR);
		return 0;
	}
	if (code == SS_SM && function == SM_Out) return soundOut();
	if (code == SS_SM && function == SM_Off) {
		soundEnd();
		return 0;
	}
	if (code == SS_SM && function == SM_Cncl) return soundmapDescriptor(cdiReg(D3) & 0xffff) ? 0 : -1;
	if (code == SS_SM && function == SM_Close) {
		uint32_t id = cdiReg(D3) & 0xffff;
		if (!soundmapDescriptor(id)) return -1;
		if (os.sounding.id == id || os.soundNext.id == id) soundEnd();
		release(os.soundmaps[id - 1].descriptor, os.soundmaps[id - 1].size);
		os.soundmaps[id - 1].descriptor = 0;
		return 0;
	}
	if (code == SS_SD && (function == SD_MMix || function == SD_SMix)) return soundMix(function == SD_SMix);
	if (code == SS_SD && function == SD_Loop) {
		uint32_t at = soundmapDescriptor(cdiReg(D3) & 0xffff);
		if (!at) return -1;
		cdiWrite16(at + 2, cdiReg(D4) & 0xffff);
		cdiWrite16(at + 4, cdiReg(D5) & 0xffff);
		cdiWrite16(at + 6, cdiReg(D6) & 0xffff);
		cdiWrite16(at + 8, cdiReg(D6) & 0xffff);
		return 0;
	}
	if (code == SS_DC) return displayControl(function);
	if (code == SS_PT) return pointerSet(function);
	if (code == SS_GC) return cursorSet(function);
	if (code == SS_SC && function == SC_Atten) {
		os.attenuation = cdiReg(D3);
		cdiSoundAttenuation(os.attenuation);
		return 0;
	}
	return -1;
}

// A module's data made ready, a program's or a trap handler's: its initial values copied in (where in the
// area they go, how many bytes, and the bytes), and the pointers among them adjusted (M$IRefs): first
// those into the module, then those into the data. false if they don't fit.
static uint32_t adjust(uint32_t list, uint32_t data, uint32_t base, uint32_t end);
static bool initData(uint32_t code, uint32_t data, uint32_t memory) {
	uint32_t size = cdiRead32(code + 4), values = cdiRead32(code + 64), refs = cdiRead32(code + 68);
	if (values) {
		uint32_t from = code + values;
		uint32_t to = cdiRead32(from), count = cdiRead32(from + 4);
		if (values + 8 > size || count > size - values - 8 || to > memory || count > memory - to) return false;
		memcpy(cdiRam + data + to, cdiRam + from + 8, count);
	}
	if (refs) {
		uint32_t list = adjust(code + refs, data, code, code + size);
		adjust(list, data, data, code + size);
	}
	return true;
}

// The user's stack, which a trap handler is entered on as a subroutine is

// A trap handler's routine entered when the exception returns, as if called as a subroutine: on the stack
// are the address to go back to, a long that tells the routine what is asked, and the program's a6.
// A handler whose module has the supervisor state bit (bit 5 of its attributes) runs in system state (the
// manual's chapters 2 and 5, and its example in appendix A): the three are on the system's stack, the
// user's stack is left as it was, and the routine's RTS comes to RETURN_STUB, where the exception that
// called it returns to the program with the condition codes the routine left. Not from a manual: what a
// player has in the place of the address to go back to, which here is the stub's; and that the program's
// a6 and the system's stack are put back for the routine, which one program's handler needs: its routines
// leave a6 as their own storage and drop the long that holds the program's.
enum { BUILT_MATH = 1 };   // in the place of a trap handler's module: the math module, which is this file's
enum { RETURN_VECTOR = 255, RETURN_STUB = CDI_STUBS + RETURN_VECTOR * 2, ATTRIBUTE_SYSTEM = 0x20 };
static void push32(uint32_t value) {
	cdiSetUsp(cdiUsp() - 4);
	cdiWrite32(cdiUsp(), value);
}

static void enterHandler(uint32_t frame, uint32_t module, uint32_t entry, uint32_t back, uint32_t what) {
	if (!(cdiRead8(module + 20) & ATTRIBUTE_SYSTEM)) {
		push32(back);
		push32(what);
		push32(cdiReg(A6));
		cdiWrite32(frame + 2, entry);
		return;
	}
	// The call's own frame stays, to go back to the program by; under it the routine's three longs, and a
	// frame that returns into the routine without leaving supervisor state
	cdiWrite32(frame + 2, back);
	cdiWrite32(frame - 4, RETURN_STUB);
	cdiWrite32(frame - 8, what);
	cdiWrite32(frame - 12, cdiReg(A6));
	cdiWrite16(frame - 20, cdiRead16(frame) | 0x2000);
	cdiWrite32(frame - 18, entry);
	cdiWrite16(frame - 14, cdiRead16(frame + 6));
	cdiSetReg(A7, frame - 20);
	os.systemFrame = frame;
}

// F$TLink (the manual's chapter 5): the handler's module is linked, or loaded from a file of its name;
// its storage is made as a program's data is; and its initialization routine is entered as if the
// program had called it, with the program's a6 on the stack under two words of 0, and returns to the
// program itself. A name of nothing takes the handler away. The math and I/O handlers a player's ROM
// holds ("math", "cio") aren't written yet.
static int f_tlink(uint32_t frame) {
	uint32_t trap = cdiReg(D0) & 0xffff;
	if (trap < 1 || trap > 15) return E_ITrap;
	char name[32] = "";
	uint32_t after = cdiReg(A0) ? readName(cdiReg(A0), name, sizeof(name), false) : 0;
	if (!*name) {
		if (process.handlers[trap].module == BUILT_MATH) {
			process.handlers[trap].module = 0;
		} else if (process.handlers[trap].module) {
			release(process.handlers[trap].storage, process.handlers[trap].size);
			for (int n = 0; n < MAX_MODULES; n++) {
				if (os.modules[n].address == process.handlers[trap].module) unlinkModule(n);
			}
			process.handlers[trap].module = 0;
		}
		return 0;
	}
	if (process.handlers[trap].module) return E_ITrap;
	int n = findModule(name);
	if (n < 0) {
		uint32_t error;
		n = loadFile(name, &error);
		if (n < 0 && sameName(name, "math")) {
			// The one a player's ROM holds, answered here (mathTrap): no module, no storage, nothing to set up
			process.handlers[trap].module = BUILT_MATH;
			process.handlers[trap].storage = process.handlers[trap].size = 0;
			cdiSetReg(A0, after);
			return 0;
		}
		if (n < 0) return sameName(name, "cio") ? -1 : (int) error;
	}
	uint32_t module = os.modules[n].address;
	if (cdiRead8(module + 18) != CDI_MODULE_TRAPLIB || os.modules[n].size < 80) return E_MNF;
	uint32_t size = (cdiRead32(module + 56) + cdiReg(D1) + BLOCK - 1) & ~(uint32_t) (BLOCK - 1), storage = 0;
	if (size) {
		storage = allocate(size, 0);
		if (!storage) return E_MemFul;
		if (!initData(module, storage, size)) {
			release(storage, size);
			return E_BMID;
		}
	}
	os.modules[n].links++;
	process.handlers[trap].module = module;
	process.handlers[trap].storage = storage;
	process.handlers[trap].size = size;
	enterHandler(frame, module, module + cdiRead32(module + 72), cdiRead32(frame + 2), 0);
	cdiSetReg(A0, after);
	cdiSetReg(A1, module + cdiRead32(module + 48));
	cdiSetReg(A2, module);
	cdiSetReg(A6, storage + 0x8000);
	return 0;
}

// A trap handler called (TRAP #1 to #15 and the function's word after it): the handler is entered as a
// subroutine with, on the stack, the address after that word, the vector and the function, and the
// program's a6, and with its own storage in a6. With no handler for the trap, the program's own routine
// for that (M$Excpt) is entered the same way, and without one the run stops, where a player would end the
// program. Guesses: the vector is given as its offset, as the processor stacks it; a6 for the program's
// own routine is left the program's.
// The math module (the OS-9 manual's chapter 6), which a player has in its ROM: answered here, a function
// at a time, with the result in the registers the manual gives and the carry clear. The manual names the
// functions and leaves their numbers to OS-9's definition files, so each number here is one a program was
// seen to use, told by what the program does with it (the roadmap); any other stops the run.
static void mathTrap(uint32_t frame, uint32_t at, uint32_t function) {
	uint32_t sr = cdiRead16(frame) & ~1u;
	bool known = true;
	switch (function) {
	default: known = false; break;
	}
	if (!known) {
		if (logLine) {
			char line[160];
			snprintf(line, sizeof(line), "%06x math function $%X d0=%08x d1=%08x d2=%08x d3=%08x a0=%08x : not answered yet", (unsigned) at, (unsigned) function,
				(unsigned) cdiReg(D0), (unsigned) cdiReg(D1), (unsigned) cdiReg(D2), (unsigned) cdiReg(D3), (unsigned) cdiReg(A0));
			logLine(line);
		}
		cdiStop();
	}
	cdiWrite16(frame, sr);
}

void cdiRtosTrap(int number) {
	uint32_t frame = cdiReg(A7);
	uint32_t pc = cdiRead32(frame + 2);
	uint32_t function = cdiRead16(pc), entry, storage = cdiReg(A6), module = process.module;
	if (process.handlers[number].module == BUILT_MATH) {
		cdiWrite32(frame + 2, pc + 2);
		mathTrap(frame, pc - 2, function);
		return;
	}
	if (process.handlers[number].module) {
		module = process.handlers[number].module;
		entry = module + cdiRead32(module + 48);
		storage = process.handlers[number].storage + 0x8000;
	} else if (cdiRead32(process.module + 52)) {
		entry = process.module + cdiRead32(process.module + 52);
	} else {
		if (logLine) {
			char line[96];
			snprintf(line, sizeof(line), "%06x trap %d, function %u, with no handler", (unsigned) (pc - 2), number, (unsigned) function);
			logLine(line);
		}
		cdiStop();
		return;
	}
	enterHandler(frame, module, entry, pc + 2, function << 16 | (uint32_t) (32 + number) << 2);
	cdiSetReg(A6, storage);
}

// F$SetSys, to look at one of the system's variables (none can be changed). The manual leaves where each
// is to the definition files that came with OS-9. The one the Green Book has programs look at is the
// processor's type (VI, "D_MPUTyp"), and the one a program's start-up code asks for, at $3C, four bytes,
// is taken to be it: 68070, as OS-9 gives a processor's number. Any other reads as 0 and is logged.
// F$SSvc: a program's own routines put in the place of system calls, from a table of each call's code and
// where its routine is from the word after (the manual's page for it). A routine is entered as the manual
// says a service routine is: in system state, the caller's d0-d4 and a0-a2 as they were, a3 what F$SSvc
// was given, a5 the caller's registers on the stack; it returns with RTS, the carry set and d1 for an
// error, and what it leaves in that image goes back to the caller. Not from the manual: a4 (the process
// descriptor) and a6 (the system's variables) are 0, there being neither here.
// A program may also go on to the call's first routine, which it finds in the system's dispatch tables:
// here those are two tables of 256 addresses (SERVICE_TABLES), each of a word of its own that holds an RTS
// (SERVICE_STUBS), and by where the processor is the call is answered as if it had not been replaced.
// That the tables are at the system variables $3A4 and $3A8, a long for each call, is what one program
// takes them to be.
enum { SERVICE_STUBS = CDI_STUBS + 512, SERVICE_TABLES = 0x1000, SERVICE_RETURN_VECTOR = 254, SERVICE_RETURN_STUB = CDI_STUBS + SERVICE_RETURN_VECTOR * 2 };

static int f_ssvc(void) {
	uint32_t at = cdiReg(A1);
	for (int n = 0; n < 256; n++, at += 4) {
		uint32_t const code = cdiRead16(at);
		if (code == 0xffff) return 0;
		// (One for system state only has no caller here)
		if (code < 256) {
			os.services[code].routine = at + 4 + (uint32_t) (int16_t) cdiRead16(at + 2);
			os.services[code].storage = cdiReg(A3);
		} else if ((code & 0x7fff) >= 256) {
			return -1;
		}
	}
	return -1;
}

static int answer(uint32_t code, uint32_t frame);
static void endTick(void);

// A program's own routine for a call entered, from the exception frame at hand: the registers as they are
// go into an image under the frame, and the exception's return is put off until the routine's.
static void enterService(uint32_t frame, uint32_t code) {
	for (int n = 0; n < 15; n++) cdiWrite32(frame - 64 + (uint32_t) n * 4, cdiReg(n));
	cdiWrite32(frame - 4, cdiUsp());
	cdiWrite32(frame - 68, SERVICE_RETURN_STUB);
	cdiWrite16(frame - 76, cdiRead16(frame) | 0x2000);
	cdiWrite32(frame - 74, os.services[code].routine);
	cdiWrite16(frame - 70, cdiRead16(frame + 6));
	cdiSetReg(A7, frame - 76);
	cdiSetReg(A3, os.services[code].storage);
	cdiSetReg(A4, 0);
	cdiSetReg(A5, frame - 64);
	cdiSetReg(A6, 0);
	os.serviceFrame = frame;
}

// The next of the system's own signals given to the program's routine for F$Send, as a call of it would
// be (the process's number in d0, the signal in d1), from the tick's frame: false when none waits.
static bool sendNext(void) {
	while (os.sendCount) {
		uint32_t const to = os.sends[0].to, signal = os.sends[0].signal;
		os.sendCount--;
		memmove(os.sends, os.sends + 1, (size_t) os.sendCount * sizeof(os.sends[0]));
		if (to >= MAX_PROCESSES || !alive(&os.processes[to])) continue;
		if (!os.services[F_SendCode].routine) {
			signalProcess(&os.processes[to], signal);
			continue;
		}
		enterService(os.callFrame, F_SendCode);
		os.serviceOwn = true;
		cdiSetReg(D0, to + 2);
		cdiSetReg(D1, signal);
		return true;
	}
	return false;
}

// The processor has come to a call's first routine, from a program's own that goes on to it.
void cdiRtosService(int code) {
	uint32_t const frame = os.serviceFrame;
	int const error = frame ? answer((uint32_t) code, frame) : -1;
	if (error < 0) {
		if (logLine) logLine("a call a program's own routine went on to isn't answered yet");
		cdiStop();
		return;
	}
	// (What it gives back is the caller's, unless the caller is the system itself)
	for (int n = 0; n < 11 && !os.serviceOwn; n++) cdiWrite32(frame - 64 + (uint32_t) n * 4, cdiReg(n));
	if (error) cdiSetReg(D1, (cdiReg(D1) & 0xffff0000) | (uint32_t) error);
	cdiSetCcr((cdiCcr() & ~1u) | (error ? 1 : 0));
}

// The system's global variables (the OS-9 Technical Manual's "System Global Memory"): the reset vector's
// stack pointer points at them, and a program may read them there itself as well as ask for one with
// F$SetSys. Only the few that programs here have read are kept. Where each is isn't in the manuals here:
// the processor's kind at $3C and the two tables of calls at $3A4 and $3A8 are as programs ask for them,
// and the count of ticks at $54 as one reads it to tell time.
enum { SYSTEM_GLOBALS = 0x1800, D_MPUType = 0x3c, D_Ticks = 0x54, D_SysDis = 0x3a4, D_UsrDis = 0x3a8 };

static int f_setsys(void) {
	uint32_t offset = cdiReg(D0) & 0xffff;
	if (!(cdiReg(D1) & 0x80000000)) return -1;
	if (offset == D_MPUType || offset == D_Ticks || offset == D_SysDis || offset == D_UsrDis) {
		cdiSetReg(D2, cdiRead32(SYSTEM_GLOBALS + offset));
	} else {
		cdiSetReg(D2, 0);
		if (logLine) {
			char line[80];
			snprintf(line, sizeof(line), "system variable $%X isn't known: 0 given", (unsigned) offset);
			logLine(line);
		}
	}
	return 0;
}

// Processes (the OS-9 Technical Manual's chapter 2). Each has the processor's registers as they stood
// when it last ran; one is changed for another only inside an exception, a call's or the clock's, whose
// frame on the system's stack holds the status register and the program counter to go back to. Not as a
// player does it: the processes take turns, two ticks each, whatever their priorities and ages.
enum { TICKS_A_SLICE = 2, SIGNAL_FRAME = 70 };

static int processId(const struct Process* p) {
	return (int) (p - os.processes) + 2;
}

static struct Process* processOf(uint32_t id) {
	id &= 0xffff;
	return id >= 2 && id < 2 + MAX_PROCESSES && os.processes[id - 2].state != PROCESS_NONE ? &os.processes[id - 2] : NULL;
}

static bool signalDue(const struct Process* p) {
	return p->signalCount && !p->signalMask && p->intercept;
}

static void saveContext(struct Process* p) {
	for (int n = 0; n < 8; n++) p->context.d[n] = cdiReg(D0 + n);
	for (int n = 0; n < 7; n++) p->context.a[n] = cdiReg(A0 + n);
	p->context.usp = cdiUsp();
	p->context.sr = (uint16_t) cdiRead16(os.callFrame);
	p->context.pc = cdiRead32(os.callFrame + 2);
}

// A process's registers put back, to run when the exception returns. A signal that waits for it turns it
// to its intercept routine first, with the signal in d1 and the routine's a6; what it was doing is kept
// for F$RTE in 70 bytes on the process's stack, as a player keeps it (the manual's F$RTE): its registers,
// in an order that is this file's own. The routine runs with signals masked (F$SigMask); one that unmasks
// them may be interrupted by the next signal, whose 70 bytes go under its own.
static void loadContext(struct Process* p) {
	if (signalDue(p)) {
		uint32_t const kept = p->context.usp - SIGNAL_FRAME;
		for (int n = 0; n < 8; n++) cdiWrite32(kept + (uint32_t) n * 4, p->context.d[n]);
		for (int n = 0; n < 7; n++) cdiWrite32(kept + 32 + (uint32_t) n * 4, p->context.a[n]);
		cdiWrite32(kept + 60, p->context.usp);
		cdiWrite32(kept + 64, p->context.pc);
		cdiWrite16(kept + 68, p->context.sr);
		p->intercepts++;
		p->signalMask = 1;
		if (logLine) {
			char line[64];
			snprintf(line, sizeof(line), "%d: signal %u", processId(p), (unsigned) p->signals[0]);
			logLine(line);
		}
		// The whole of d1: a program here compares all 32 bits with its signals' numbers
		p->context.d[1] = p->signals[0];
		p->context.a[6] = p->interceptData;
		p->context.pc = p->intercept;
		p->context.usp -= SIGNAL_FRAME;
		p->signalCount--;
		memmove(p->signals, p->signals + 1, (size_t) p->signalCount * sizeof(p->signals[0]));
	}
	for (int n = 0; n < 8; n++) cdiSetReg(D0 + n, p->context.d[n]);
	for (int n = 0; n < 7; n++) cdiSetReg(A0 + n, p->context.a[n]);
	cdiSetUsp(p->context.usp);
	cdiWrite16(os.callFrame, p->context.sr);
	cdiWrite32(os.callFrame + 2, p->context.pc);
	os.current = p;
	if (p == &os.idle) cdiIdle();
}

// A sleeper woken, with the ticks it had left in d0.
static void wake(struct Process* p) {
	if (p->state == PROCESS_SLEEPING) p->context.d[0] = p->wake > os.ticks ? (uint32_t) (p->wake - os.ticks) : 0;
	p->state = PROCESS_READY;
	p->wake = 0;
}

// A tick of the clock gone by: sleepers whose time has come are woken, and the disc turns.
static void passTick(void) {
	os.ticks++;
	cdiWrite32(SYSTEM_GLOBALS + D_Ticks, (uint32_t) os.ticks);
	// The fields come at their own rate, counted against the clock's hundred ticks a second
	os.fieldPart += CDI_FIELDS_A_SECOND;
	if (os.fieldPart >= 100) {
		os.fieldPart -= 100;
		passField();
	}
	for (int n = 0; n < MAX_PROCESSES; n++) {
		if (os.processes[n].state == PROCESS_SLEEPING && os.processes[n].wake && os.processes[n].wake <= os.ticks) wake(&os.processes[n]);
	}
	playTick();
	movieSound();
	soundTick();
	cdiSoundRun();
	for (int n = 0; n < MAX_ALARMS; n++) {
		if (!os.alarms[n].id || os.alarms[n].due > os.ticks) continue;
		if (alive(os.alarms[n].owner)) systemSend(os.alarms[n].owner, os.alarms[n].signal);
		if (os.alarms[n].every) os.alarms[n].due += os.alarms[n].every;
		else os.alarms[n].id = 0;
	}
}

// The next process to run: the first ready one after the last that ran. With none ready the processor
// idles: it runs a loop of one instruction at IDLE_STUB, as no process, and each tick of the clock looks
// again (a signal from the disc, the picture, a sound, an alarm or the pointer may have readied one).
// With no process left at all nothing can happen any more, and the run stops.
enum { IDLE_STUB = CDI_STUBS + 1024 };

static struct Process* nextProcess(void) {
	bool any = false;
	for (int n = 1; n <= MAX_PROCESSES; n++) {
		struct Process* p = &os.processes[(os.turn - os.processes + n) % MAX_PROCESSES];
		if (p->state == PROCESS_READY) return os.turn = p;
		if (alive(p)) any = true;
	}
	return any ? &os.idle : NULL;
}

// At the end of a call or a tick: the process changed for the next, when the call asked for that, or
// turned to its intercept routine when a signal has come for it.
static void switchProcess(void) {
	if (os.switching == SWITCH_NONE && !signalDue(os.current)) return;
	if (cdiReg(A7) != os.callFrame || (cdiRead16(os.callFrame) & 0x2000)) {
		// In system state, or on the way into it: a signal waits for the next call from user state. A call
		// there that gives the processor up needs a system stack for each process, which there isn't yet.
		if (os.switching == SWITCH_NONE) return;
		if (logLine) logLine("a process gave up the processor in system state: not made yet");
		cdiStop();
		return;
	}
	if (os.switching != SWITCH_LOAD) saveContext(os.current);
	struct Process* next = os.switching == SWITCH_NONE ? os.current : nextProcess();
	os.switching = SWITCH_NONE;
	if (!next) {
		if (logLine) logLine("no process is left that anything here would wake");
		cdiStop();
		return;
	}
	loadContext(next);
}

// A process's memory made and its first registers set (the manual's Figure 2-3): the data area with the
// variables, then the stack, then the parameters, copied in from where they are.
static int startProcess(struct Process* p, int module, uint32_t extra, const uint8_t* parameters, uint32_t parameterSize, uint32_t pathCount) {
	uint32_t code = os.modules[module].address;
	if (cdiRead8(code + 18) != CDI_MODULE_PROGRAM || os.modules[module].size < 72) return E_MNF;
	uint32_t need = cdiRead32(code + 56) + cdiRead32(code + 60);
	if (extra > CDI_RAM_SIZE || parameterSize > CDI_RAM_SIZE || need > CDI_RAM_SIZE) return E_MemFul;
	uint32_t memory = (need + extra + parameterSize + BLOCK - 1) & ~(uint32_t) (BLOCK - 1);
	uint32_t data = allocate(memory, 0);
	if (!data) return E_MemFul;
	memset(cdiRam + data, 0, memory);
	memmove(cdiRam + data + memory - parameterSize, parameters, parameterSize);
	if (!initData(code, data, memory)) {
		release(data, memory);
		return E_BMID;
	}
	os.modules[module].links++;
	p->data = data;
	p->dataSize = memory;
	p->module = code;
	memset(&p->context, 0, sizeof(p->context));
	p->context.d[0] = (uint32_t) processId(p);
	p->context.d[1] = 0;             // its group and user
	p->context.d[2] = p->priority;
	p->context.d[3] = pathCount;
	p->context.d[5] = parameterSize;
	p->context.d[6] = memory;
	p->context.a[1] = data + memory;
	p->context.a[3] = code;
	p->context.a[5] = data + memory - parameterSize;
	p->context.a[6] = data + 0x8000;
	p->context.usp = data + memory - parameterSize;
	p->context.pc = code + cdiRead32(code + 48);
	p->context.sr = 0;
	p->state = PROCESS_READY;
	return 0;
}

// The program a name is for, as F$Fork and F$Chain find it: a module in memory, or else the first of a
// file's. Its place among the modules, or -1 with the error.
static int findProgram(uint32_t* after, uint32_t* error) {
	char path[96];
	*after = readName(cdiReg(A0), path, sizeof(path), true);
	*error = E_BNam;
	if (!*path) return -1;
	int n = findModule(path);
	if (n < 0) n = loadFile(path, error);
	return n;
}

// What a process held given back: its memory, its program, its trap handlers and its paths.
static void releaseProcess(struct Process* p) {
	release(p->data, p->dataSize);
	for (int n = 0; n < MAX_ALARMS; n++) {
		if (os.alarms[n].owner == p) os.alarms[n].id = 0;
	}
	for (int n = 0; n < MAX_MODULES; n++) {
		if (os.modules[n].address && os.modules[n].address == p->module) unlinkModule(n);
	}
	for (int trap = 0; trap < 16; trap++) {
		if (!p->handlers[trap].module) continue;
		release(p->handlers[trap].storage, p->handlers[trap].size);
		for (int n = 0; n < MAX_MODULES; n++) {
			if (os.modules[n].address && os.modules[n].address == p->handlers[trap].module) unlinkModule(n);
		}
		p->handlers[trap].module = 0;
	}
	p->data = p->dataSize = p->module = 0;
}

// A process ended, by itself or by a signal: its parent is told now if it waits, or when it does.
static void endProcess(struct Process* p, uint32_t status) {
	releaseProcess(p);
	for (int n = 3; n < MAX_PATHS; n++) {
		if (os.paths[n].kind && os.paths[n].owner == processId(p)) os.paths[n].kind = PATH_NONE;
	}
	for (int n = 0; n < MAX_PROCESSES; n++) {
		if (os.processes[n].parent != processId(p)) continue;
		os.processes[n].parent = 0;
		if (os.processes[n].state == PROCESS_DEAD) os.processes[n].state = PROCESS_NONE;
	}
	struct Process* parent = processOf((uint32_t) p->parent);
	p->status = status & 0xffff;
	p->state = parent ? PROCESS_DEAD : PROCESS_NONE;
	if (parent && parent->state == PROCESS_WAITING) {
		parent->context.d[0] = (parent->context.d[0] & 0xffff0000) | (uint32_t) processId(p);
		parent->context.d[1] = (parent->context.d[1] & 0xffff0000) | p->status;
		parent->state = PROCESS_READY;
		p->state = PROCESS_NONE;
	}
	if (p == os.current) os.switching = SWITCH_LOAD;
}

static int f_fork(void) {
	uint32_t after, error, parameters = cdiReg(A1), size = cdiReg(D2);
	int n = findProgram(&after, &error);
	if (n < 0) return (int) error;
	if (size > CDI_RAM_SIZE || parameters > CDI_RAM_SIZE - size) return E_BPAddr;
	struct Process* p = os.processes;
	while (p < os.processes + MAX_PROCESSES && p->state != PROCESS_NONE) p++;
	if (p == os.processes + MAX_PROCESSES) return E_PrcFul;
	memset(p, 0, sizeof(*p));
	p->parent = processId(os.current);
	memcpy(p->directory, os.current->directory, sizeof(p->directory));
	p->priority = cdiReg(D4) & 0xffff ? cdiReg(D4) & 0xffff : os.current->priority;
	error = (uint32_t) startProcess(p, n, cdiReg(D1), cdiRam + parameters, size, cdiReg(D3) & 0xffff);
	if (error) {
		p->state = PROCESS_NONE;
		return (int) error;
	}
	cdiSetReg(D0, (uint32_t) processId(p));
	cdiSetReg(A0, after);
	return 0;
}

// F$Chain: the process goes on as another program. Its intercept and signals go; so, here, do its trap
// handlers, whose storage was the old program's, which the manual doesn't say.
static int f_chain(void) {
	static uint8_t kept[0x10000];
	uint32_t after, error, parameters = cdiReg(A1), size = cdiReg(D2);
	int n = findProgram(&after, &error);
	if (n < 0) return (int) error;
	if (size > sizeof(kept) || parameters > CDI_RAM_SIZE - size) return E_BPAddr;
	memcpy(kept, cdiRam + parameters, size);   // they are in the memory that is given back first
	os.modules[n].links++;                           // so that the old program's going doesn't take the new one
	releaseProcess(os.current);
	os.modules[n].links--;
	os.current->intercept = os.current->interceptData = os.current->trapStack = 0;
	memset(os.current->traps, 0, sizeof(os.current->traps));
	os.current->signalCount = 0;
	os.current->signalMask = 0;
	os.current->intercepts = 0;
	if (cdiReg(D4) & 0xffff) os.current->priority = cdiReg(D4) & 0xffff;
	error = (uint32_t) startProcess(os.current, n, cdiReg(D1), kept, size, cdiReg(D3) & 0xffff);
	if (error) {
		// Nothing is left to go back to: the process ends with the error
		endProcess(os.current, error);
		return 0;
	}
	os.switching = SWITCH_LOAD;
	return 0;
}

static int f_exit(void) {
	endProcess(os.current, cdiReg(D1));
	return 0;
}

static int f_wait(void) {
	bool children = false;
	for (int n = 0; n < MAX_PROCESSES; n++) {
		struct Process* p = &os.processes[n];
		if (p->state == PROCESS_NONE || p->parent != processId(os.current)) continue;
		children = true;
		if (p->state != PROCESS_DEAD) continue;
		cdiSetReg(D0, (uint32_t) processId(p));
		cdiSetReg(D1, (cdiReg(D1) & 0xffff0000) | p->status);
		p->state = PROCESS_NONE;
		return 0;
	}
	if (!children) return E_NoChld;
	if (os.current->signalCount) {
		cdiSetReg(D0, cdiReg(D0) & 0xffff0000);   // a signal instead of a child's end
		return 0;
	}
	os.current->signalMask = 0;
	os.current->state = PROCESS_WAITING;
	os.switching = SWITCH_SAVE;
	return 0;
}

// F$Sleep: 0 is until a signal, 1 gives up the rest of the turn, more is so many ticks, or with the top
// bit set so many 256ths of a second.
static int f_sleep(void) {
	uint32_t time = cdiReg(D0);
	if (time & 0x80000000) time = (uint32_t) (((uint64_t) (time & 0x7fffffff) * 100 + 255) / 256);
	os.switching = SWITCH_SAVE;
	os.current->signalMask = 0;
	if (time == 1) {
		// Nothing of the one tick is left when the turn comes round again
		cdiSetReg(D0, 0);
		return 0;
	}
	if (os.current->signalCount) return 0;
	os.current->state = PROCESS_SLEEPING;
	os.current->wake = time ? os.ticks + time : 0;
	return 0;
}

// A signal for a process: 1 only wakes it, 0 ends it, and so does any other without an intercept routine,
// to which it otherwise goes, when the process next runs.
static void signalProcess(struct Process* p, uint32_t signal) {
	if (signal == 1) {
		if (p->state == PROCESS_SLEEPING) wake(p);
		return;
	}
	if (!signal || !p->intercept) {
		endProcess(p, signal);
		return;
	}
	if (p->signalCount < MAX_SIGNALS) p->signals[p->signalCount++] = (uint16_t) signal;
	if (p->state == PROCESS_SLEEPING) wake(p);
	if (p->state == PROCESS_WAITING) {
		p->context.d[0] &= 0xffff0000;
		p->state = PROCESS_READY;
	}
	if (p->state == PROCESS_EVENT) {
		// Out of the event's queue without the event: the value it has now, and nothing added to it
		p->context.d[1] = (uint32_t) os.events[p->event].value;
		p->state = PROCESS_READY;
	}
}

// F$Event (the manual's chapter 4 and the call's pages): a value with a name, that processes wait on until
// it comes into the range each asked for. An event's number is its place in the table and a count in the
// upper half, so that one made later in the same place is another. A full table's error number isn't
// among the manual's, and stops the program.
static int32_t eventOf(uint32_t id) {
	uint32_t n = id & 0xffff;
	return n < MAX_EVENTS && os.events[n].name[0] && os.events[n].id == id ? (int32_t) n : -1;
}

// The processes waiting on an event looked through, in the order they came: the first whose range the
// value is in runs again, and the value takes the wait increment; with all, so do the rest in turn.
static void eventSearch(int n, bool all) {
	for (uint64_t order = 0;;) {
		struct Process* first = NULL;
		for (int i = 0; i < MAX_PROCESSES; i++) {
			struct Process* p = &os.processes[i];
			if (p->state != PROCESS_EVENT || p->event != n || p->eventOrder <= order) continue;
			if (!first || p->eventOrder < first->eventOrder) first = p;
		}
		if (!first) return;
		order = first->eventOrder;
		if (os.events[n].value < first->eventLow || os.events[n].value > first->eventHigh) continue;
		first->context.d[1] = (uint32_t) os.events[n].value;
		first->state = PROCESS_READY;
		os.events[n].value += os.events[n].waitStep;
		if (!all) return;
	}
}

static int f_event(void) {
	uint32_t function = cdiReg(D1) & 0x7fff;
	bool all = cdiReg(D1) & 0x8000;
	char name[16];
	int n;
	if (function == 0 || function == 2 || function == 3) {
		uint32_t after = readName(cdiReg(A0), name, sizeof(name), false);
		if (!*name || strlen(name) > 11) return E_BNam;
		n = 0;
		while (n < MAX_EVENTS && !(os.events[n].name[0] && sameName(os.events[n].name, name))) n++;
		if (function == 2) {
			if (n < MAX_EVENTS) return E_EvBusy;
			n = 0;
			while (n < MAX_EVENTS && os.events[n].name[0]) n++;
			if (n == MAX_EVENTS) return -1;
			snprintf(os.events[n].name, sizeof(os.events[n].name), "%s", name);
			os.events[n].id = ++os.eventCount << 16 | (uint32_t) n;
			os.events[n].value = (int32_t) cdiReg(D0);
			os.events[n].waitStep = (int16_t) cdiReg(D2);
			os.events[n].signalStep = (int16_t) cdiReg(D3);
			os.events[n].links = 1;
		} else {
			if (n == MAX_EVENTS) return E_EvNF;
			if (function == 0) os.events[n].links++;
			else if (os.events[n].links) return E_EvBusy;
			else os.events[n].name[0] = 0;
		}
		if (function != 3) cdiSetReg(D0, os.events[n].id);
		cdiSetReg(A0, after);
		return 0;
	}
	if ((n = eventOf(cdiReg(D0))) < 0) return E_EvntID;
	int64_t low = (int32_t) cdiReg(D2), high = (int32_t) cdiReg(D3);
	int32_t before = os.events[n].value;
	switch (function) {
	case 1:
		if (os.events[n].links && !--os.events[n].links) os.events[n].name[0] = 0;
		return 0;
	case 5:
		// The range is from the value as it is, held to what 32 bits take
		low += before;
		high += before;
		low = low < INT32_MIN ? INT32_MIN : low > INT32_MAX ? INT32_MAX : low;
		high = high < INT32_MIN ? INT32_MIN : high > INT32_MAX ? INT32_MAX : high;
		cdiSetReg(D2, (uint32_t) (int32_t) low);
		cdiSetReg(D3, (uint32_t) (int32_t) high);
		// fall through
	case 4:
		if (before >= low && before <= high) {
			cdiSetReg(D1, (uint32_t) before);
			os.events[n].value += os.events[n].waitStep;
			return 0;
		}
		os.current->state = PROCESS_EVENT;
		os.current->event = n;
		os.current->eventLow = (int32_t) low;
		os.current->eventHigh = (int32_t) high;
		os.current->eventOrder = ++os.eventOrders;
		os.switching = SWITCH_SAVE;
		return 0;
	case 6:
		cdiSetReg(D1, (uint32_t) before);
		return 0;
	case 8:
		os.events[n].value += os.events[n].signalStep;
		eventSearch(n, all);
		return 0;
	case 9:
		os.events[n].value = (int32_t) cdiReg(D2);
		eventSearch(n, all);
		os.events[n].value = before;
		return 0;
	case 10:
	case 11:
		os.events[n].value = function == 10 ? (int32_t) cdiReg(D2) : before + (int32_t) cdiReg(D2);
		eventSearch(n, all);
		cdiSetReg(D1, (uint32_t) before);
		return 0;
	}
	return -1;   // Ev$Info
}

static bool alive(const struct Process* p) {
	return p->state != PROCESS_NONE && p->state != PROCESS_DEAD;
}

static int f_send(void) {
	uint32_t id = cdiReg(D0) & 0xffff, signal = cdiReg(D1) & 0xffff;
	if (!id) {
		for (int n = 0; n < MAX_PROCESSES; n++) {
			if (&os.processes[n] != os.current && alive(&os.processes[n])) signalProcess(&os.processes[n], signal);
		}
		return 0;
	}
	struct Process* p = processOf(id);
	if (!p || !alive(p)) return E_IPrcID;
	signalProcess(p, signal);
	return 0;
}

// F$RTE: the intercept routine is done, and the process goes on where the signal found it.
static int f_rte(void) {
	if (!os.current->intercepts) return 0;
	// What the routine interrupted is where the routine found its stack. Only the condition codes of the
	// status register are taken from there: the rest is a process's, always
	uint32_t const kept = cdiUsp();
	for (int n = 0; n < 8; n++) os.current->context.d[n] = cdiRead32(kept + (uint32_t) n * 4);
	for (int n = 0; n < 7; n++) os.current->context.a[n] = cdiRead32(kept + 32 + (uint32_t) n * 4);
	os.current->context.usp = cdiRead32(kept + 60);
	os.current->context.pc = cdiRead32(kept + 64);
	os.current->context.sr = (uint16_t) (cdiRead16(kept + 68) & 0x1f);
	os.current->intercepts--;
	// The routine ran with signals masked, and leaving it unmasks them, whatever the routine did to the
	// mask itself: a program here raises it there and never lowers it. A guess.
	os.current->signalMask = 0;
	os.switching = SWITCH_LOAD;
	return 0;
}

// F$GPrDsc: a copy of a process's descriptor. The manuals here don't lay the descriptor out (OS-9's
// definition files do). A program here reads its parent's number from the word at 2, so the process's
// own number is put at 0 and its parent's at 2. Another adds the longs at $2B4 and $2B8 for the time the
// process has had, which fits OS-9's counts of its ticks in user and in system state: the first is given
// the ticks it was running at, the second none. The rest is zero.
static int f_gprdsc(void) {
	struct Process* p = processOf(cdiReg(D0));
	uint32_t count = cdiReg(D1) & 0xffff, to = cdiReg(A0);
	if (!p || !alive(p)) return E_IPrcID;
	for (uint32_t i = 0; i < count; i++) cdiWrite8(to + i, 0);
	if (count >= 2) cdiWrite16(to, (uint32_t) processId(p));
	if (count >= 4) cdiWrite16(to + 2, (uint32_t) p->parent);
	if (count >= 0x2b8) cdiWrite32(to + 0x2b4, p->used);
	return 0;
}

// F$Alarm in user state. The manual names its functions and leaves their numbers to OS-9's definition
// files; they are taken in the manual's order, which is also the later system's list: 0 A$Delete, 1 A$Set,
// 2 A$Cycle. The two for a date aren't answered. A time is in ticks, or in 256ths of a second with the top
// bit set, rounded up to a tick.
static int f_alarm(void) {
	uint32_t function = cdiReg(D1) & 0xffff, time = cdiReg(D3);
	if (function == 0) {
		bool found = !cdiReg(D0);
		for (int n = 0; n < MAX_ALARMS; n++) {
			if (os.alarms[n].id && os.alarms[n].owner == os.current && (!cdiReg(D0) || os.alarms[n].id == cdiReg(D0))) {
				os.alarms[n].id = 0;
				found = true;
			}
		}
		return found ? 0 : -1;   // the error for an alarm that isn't there has no number in the manual's list
	}
	if (function != 1 && function != 2) return -1;
	if (time & 0x80000000) time = (uint32_t) (((uint64_t) (time & 0x7fffffff) * 100 + 255) / 256);
	if (!time) time = 1;
	int n = 0;
	while (n < MAX_ALARMS && os.alarms[n].id) n++;
	if (n == MAX_ALARMS) return E_MemFul;
	os.alarms[n].id = ++os.alarmCount;
	os.alarms[n].owner = os.current;
	os.alarms[n].signal = cdiReg(D2) & 0xffff;
	os.alarms[n].due = os.ticks + time;
	os.alarms[n].every = function == 2 ? time : 0;
	cdiSetReg(D0, os.alarms[n].id);
	return 0;
}

static int f_sprior(void) {
	struct Process* p = processOf(cdiReg(D0));
	if (!p || !alive(p)) return E_IPrcID;
	p->priority = cdiReg(D1) & 0xffff;
	return 0;
}

// F$Sigmask: signals held back while the level isn't 0.
static int f_sigmask(void) {
	int32_t change = (int32_t) cdiReg(D1);
	if (!change) os.current->signalMask = 0;
	else if (change > 0) os.current->signalMask++;
	else if (os.current->signalMask) os.current->signalMask--;
	return 0;
}

// The clock's tick: sleepers whose time has come are woken, and the turn passes on when it is used up.
static void endTick(void) {
	if (os.current == &os.idle) os.switching = SWITCH_LOAD;
	else if (!(os.ticks % TICKS_A_SLICE)) os.switching = SWITCH_SAVE;
	switchProcess();
}

static void tick(void) {
	if (os.current != &os.idle) os.current->used++;
	passTick();
	if (!sendNext()) endTick();
}

// An exception that isn't a trap. The one the system answers itself: MOVE from CCR, which the SCC68070
// doesn't have and the Green Book (VI) has the kernel do in its place, here to a data register only.
bool cdiRtosException(int vector) {
	uint32_t frame = cdiReg(A7);
	if (vector == SERVICE_RETURN_VECTOR) {
		// A program's own routine for a call has returned: an error goes into the caller's registers, which
		// are all put back from their image, and the call ends as any does
		frame = os.serviceFrame;
		uint32_t sr = cdiRead16(frame);
		if (!os.serviceOwn) {
			sr &= ~1u;
			if (cdiCcr() & 1) {
				cdiWrite16(frame - 64 + 6, cdiReg(D1));
				sr |= 1;
			}
		}
		for (int n = 0; n < 15; n++) cdiSetReg(n, cdiRead32(frame - 64 + (uint32_t) n * 4));
		cdiSetUsp(cdiRead32(frame - 4));
		cdiSetReg(A7, frame);
		cdiWrite16(frame, sr);
		os.serviceFrame = 0;
		os.callFrame = frame;
		if (os.serviceOwn) {
			// One of the system's own signals: the next, or the tick's end
			os.serviceOwn = false;
			if (!sendNext()) endTick();
			return true;
		}
		switchProcess();
		return true;
	}
	if (vector == RETURN_VECTOR) {
		// A system state trap handler's routine has returned: its condition codes go back to the program
		frame = os.systemFrame;
		cdiSetReg(A7, frame);
		cdiSetReg(A6, cdiRead32(frame - 12));
		cdiWrite16(frame, (cdiRead16(frame) & 0xffe0) | cdiCcr());
		return true;
	}
	if (vector == CDI_TICK_VECTOR) {
		os.callFrame = frame;
		tick();
		return true;
	}
	uint32_t pc = cdiRead32(frame + 2);
	uint32_t op = cdiRead16(pc);
	if (vector == 4 && (op & 0xfff8) == 0x42c0) {
		cdiSetReg((int) (op & 7), (cdiReg((int) (op & 7)) & 0xffff0000) | (cdiRead16(frame) & 0x1f));
		cdiWrite32(frame + 2, pc + 2);
		return true;
	}
	return false;
}

// A system call: the processor has stacked the status register and the address of the word after the
// TRAP #0, which is the request code. The program goes on after that word, with the carry clear, or set
// and the error's code in d1.
// A call answered: 0, or its error's code, or -1 for one nothing here answers.
static int answer(uint32_t code, uint32_t frame) {
	int error = -1;
	switch (code) {
	case F_Link: error = f_link(); break;
	case F_Load: error = f_load(); break;
	case F_UnLink: error = f_unlink(); break;
	case F_UnLoad: error = f_unload(); break;
	case F_Icpt: error = f_icpt(); break;
	case F_STrap: error = f_strap(); break;
	case F_ID: error = f_id(); break;
	case F_Fork: error = f_fork(); break;
	case F_Chain: error = f_chain(); break;
	case F_Exit: error = f_exit(); break;
	case F_Wait: error = f_wait(); break;
	case F_Sleep: error = f_sleep(); break;
	case F_Send: error = f_send(); break;
	case F_RTE: error = f_rte(); break;
	case F_SPrior: error = f_sprior(); break;
	case F_Sigmask: error = f_sigmask(); break;
	case F_Event: error = f_event(); break;
	case F_GPrDsc: error = f_gprdsc(); break;
	case F_GBlkMp: error = f_gblkmp(); break;
	case F_Alarm: error = f_alarm(); break;
	case F_Mem: error = f_mem(); break;
	case F_SRqMem: error = f_srqmem(false); break;
	case F_SRqCMem: error = f_srqmem(true); break;
	case F_SRtMem: error = f_srtmem(); break;
	case F_TLink: error = f_tlink(frame); break;
	case F_SetSys: error = f_setsys(); break;
	case F_SSvc: error = f_ssvc(); break;
	case F_DatMod: error = f_datmod(); break;
	case F_Time: error = f_time(); break;
	case I_Open: error = i_open(); break;
	case I_ChgDir: error = i_chgdir(); break;
	case I_Create: error = i_create(); break;
	case I_Delete: error = i_delete(); break;
	case I_Close: error = i_close(); break;
	case I_Read: error = i_read(false); break;
	case I_ReadLn: error = i_read(true); break;
	case I_Write: error = i_write(false); break;
	case I_WritLn: error = i_write(true); break;
	case I_Seek: error = i_seek(); break;
	case I_GetStt: error = i_getstt(); break;
	case I_SetStt: error = i_setstt(); break;
	}
	return error;
}

void cdiRtosCall(void) {
	uint32_t frame = cdiReg(A7);
	os.callFrame = frame;
	os.switching = SWITCH_NONE;
	uint32_t pc = cdiRead32(frame + 2);
	uint32_t code = cdiRead16(pc);
	char line[360] = "", text[40] = "";
	cdiWrite32(frame + 2, pc + 2);
	if (logLine) {
		// What a0 points at, when it reads as a name
		uint32_t a0 = cdiReg(A0);
		int length = 0;
		while (length < 32 && cdiRead8(a0 + (uint32_t) length) >= 0x20 && cdiRead8(a0 + (uint32_t) length) < 0x7f) length++;
		if (length >= 2) {
			for (int i = 0; i < length; i++) text[i] = (char) cdiRead8(a0 + (uint32_t) i);
		}
		snprintf(line, sizeof(line), "%d: %06x %s (%02x) d0=%08x d1=%08x d2=%08x d3=%08x d4=%08x a0=%08x a1=%08x a2=%08x%s%s%s", (int) (os.current - os.processes) + 2, (unsigned) (pc - 2),
			callNames[code & 255] ? callNames[code & 255] : "?", (unsigned) code, (unsigned) cdiReg(D0), (unsigned) cdiReg(D1),
			(unsigned) cdiReg(D2), (unsigned) cdiReg(D3), (unsigned) cdiReg(D4), (unsigned) a0, (unsigned) cdiReg(A1), (unsigned) cdiReg(A2), *text ? " \"" : "", text, *text ? "\"" : "");
	}
	if (code < 256 && os.services[code].routine) {
		// A program's own routine for this call (F$SSvc): entered in system state, as a subroutine, with the
		// caller's registers also in an image on the system's stack, which the frame they came with ends
		if (logLine) {
			size_t length = strlen(line);
			snprintf(line + length, sizeof(line) - length, " : to the program's own routine at %06x", (unsigned) os.services[code].routine);
			logLine(line);
		}
		enterService(frame, code);
		os.serviceOwn = false;
		return;
	}
	int error = answer(code, frame);
	if (logLine) {
		size_t length = strlen(line);
		if (error < 0) snprintf(line + length, sizeof(line) - length, " : not answered yet");
		else if (error) snprintf(line + length, sizeof(line) - length, " : error %d", error);
		else snprintf(line + length, sizeof(line) - length, " : d0=%08x d1=%08x d2=%08x a2=%08x", (unsigned) cdiReg(D0), (unsigned) cdiReg(D1), (unsigned) cdiReg(D2), (unsigned) cdiReg(A2));
		logLine(line);
	}
	if (error < 0) {
		cdiStop();
		return;
	}
	uint32_t sr = cdiRead16(frame);
	if (error) {
		cdiSetReg(D1, (cdiReg(D1) & 0xffff0000) | (uint32_t) error);
		sr |= 1;
	} else {
		sr &= ~1u;
	}
	cdiWrite16(frame, sr);
	switchProcess();
}

// The lists of pointers in a program's initial data (M$IRefs): a word of the high half of an offset
// into the data area, a count, and so many low halves; each long there has base added. A list ends at a
// high half and a count that are both 0. Returns the address after the list.
static uint32_t adjust(uint32_t list, uint32_t data, uint32_t base, uint32_t end) {
	while (list + 4 <= end) {
		uint32_t high = cdiRead16(list), count = cdiRead16(list + 2);
		list += 4;
		if (!high && !count) break;
		for (; count && list + 2 <= end; count--, list += 2) {
			uint32_t at = data + (high << 16 | cdiRead16(list));
			cdiWrite32(at, cdiRead32(at) + base);
		}
	}
	return list;
}

// The disc's program made a process (the OS-9 Technical Manual's "Process creation", Figure 2-3, and the
// Green Book's VII.1.4): the module at the top of memory, as a player's shell loads it into the top of
// bank B with two links to it, and under it the data area: the variables, then the stack, then the
// parameters.
static void clearState(void);
static bool cartridgeFitted = true;
void cdiRtosCartridge(bool fitted) {
	cartridgeFitted = fitted;
}

bool cdiRtosStart(struct Disc* d, void (*log)(const char* line)) {
	logLine = log;
	disc = d;
	clearState();
	os.cartridge = cartridgeFitted;
	os.current = os.processes;
	memset(os.modules, 0, sizeof(os.modules));
	memset(os.processes, 0, sizeof(os.processes));
	memset(os.events, 0, sizeof(os.events));
	memset(os.alarms, 0, sizeof(os.alarms));
	memset(&os.idle, 0, sizeof(os.idle));
	os.idle.context.pc = IDLE_STUB;
	cdiWrite16(IDLE_STUB, 0x60fe);   // BRA to itself
	for (uint32_t n = 0; n < 256; n++) {
		cdiWrite16(SERVICE_STUBS + n * 2, 0x4e75);   // RTS
		cdiWrite32(SERVICE_TABLES + n * 4, SERVICE_STUBS + n * 2);
		cdiWrite32(SERVICE_TABLES + 0x400 + n * 4, SERVICE_STUBS + n * 2);
	}
	cdiWrite32(0, SYSTEM_GLOBALS);
	cdiWrite32(SYSTEM_GLOBALS + D_MPUType, 68070);
	cdiWrite32(SYSTEM_GLOBALS + D_Ticks, 0);
	cdiWrite32(SYSTEM_GLOBALS + D_SysDis, SERVICE_TABLES);
	cdiWrite32(SYSTEM_GLOBALS + D_UsrDis, SERVICE_TABLES + 0x400);
	os.turn = os.processes;
	os.alarmCount = 0;
	os.eventCount = 0;
	os.eventOrders = 0;
	os.ticks = 0;
	os.fieldPart = 0;
	cdiPicturePower();
	cdiSoundPower();
	cdiMpegVideoPower();
	cdiMpegSoundPower();
	os.switching = SWITCH_NONE;
	memset(os.paths, 0, sizeof(os.paths));
	nvrFormat();
	snprintf(os.events[0].name, sizeof(os.events[0].name), "line_event");   // the video driver's: see passField
	os.events[0].id = ++os.eventCount << 16;
	os.events[0].links = 1;
	for (int n = 0; n < 3; n++) {
		os.paths[n].kind = PATH_TERMINAL;
		os.paths[n].mode = 3;
	}
	os.freeMemory[0].start = CDI_SYSTEM_STACK;
	os.freeMemory[0].end = os.cartridge ? CDI_RAM_SIZE : CDI_BASE_SIZE;
	os.freeCount = 1;
	if (!cdiReadLabel(d, &os.label)) return false;
	uint32_t error;
	int n = loadFile(os.label.application, &error);
	if (n < 0) return false;
	uint32_t code = os.modules[n].address;
	struct CdiModule module;
	cdiModuleHeader(cdiRam + code, os.modules[n].size, &module);
	if (module.type != CDI_MODULE_PROGRAM || module.size < 72) return false;
	// The parameters. What a player's shell gives a disc's program isn't said. The programs' own start-up
	// code takes two forms: a line, or, when the size is even and the last word zero, strings with lists
	// of their offsets after them, read from the end: the environment's, a zero, the arguments', a zero.
	// Only the second gives a program an environment list, which some pass on without a look and so need
	// (with the line form theirs is no list at all). So: no arguments and an empty environment, which is
	// an empty line and three zeros, the last of them the environment list's own end.
	static const uint8_t parameters[14] = { '\r', '\r' };
	os.modules[n].links = 1;   // with the process's own, the two a player's shell leaves it with
	os.current = os.processes;
	os.current->priority = 128;
	if (startProcess(os.current, n, 0, parameters, sizeof(parameters), 3)) return false;
	uint32_t data = os.current->data, memory = os.current->dataSize;
	cdiStart(os.current->context.pc);  // into user state first: a7 is the user's stack pointer from here on
	for (int r = 0; r < 8; r++) cdiSetReg(D0 + r, os.current->context.d[r]);
	for (int r = 0; r < 7; r++) cdiSetReg(A0 + r, os.current->context.a[r]);
	cdiSetReg(A7, os.current->context.usp);
	if (log) {
		char line[200];
		snprintf(line, sizeof(line), "%.40s: module %.32s at %06x, %u bytes; data at %06x, %u bytes; starts at %06x", os.label.application,
			module.name, (unsigned) code, (unsigned) module.size, (unsigned) data, (unsigned) memory, (unsigned) (code + module.exec));
		log(line);
	}
	return true;
}

static void pointerCoordinates(void) {
	cdiSetReg(D0, (cdiReg(D0) & 0xffff0000) | 0x8000 | os.pointer.buttons);
	cdiSetReg(D1, (uint32_t) (uint16_t) (os.pointer.x - os.pointer.originX) << 16 | (uint16_t) (os.pointer.y - os.pointer.originY));
}

// The pointing device moved or its buttons changed (bit 0 the first, bit 1 the second): the place is
// kept on the high resolution screen, and the process that asked is sent its signal, once.
void cdiRtosPointer(int moveX, int moveY, unsigned buttons) {
	int x = os.pointer.x + moveX, y = os.pointer.y + moveY;
	x = x < 0 ? 0 : x > 767 ? 767 : x;
	y = y < 0 ? 0 : y > 559 ? 559 : y;
	if (x == os.pointer.x && y == os.pointer.y && (buttons & 3) == os.pointer.buttons) return;
	os.pointer.x = (int16_t) x;
	os.pointer.y = (int16_t) y;
	os.pointer.buttons = buttons & 3;
	if (os.pointer.signal && alive(os.pointer.asker)) systemSend(os.pointer.asker, os.pointer.signal);
	os.pointer.signal = 0;
}

// The state, for a save state: all of os. The pointers to processes in it are of this run only, so each
// is saved as the process's number in a byte after the struct, and its own place left zero.
enum { FIXED_REFS = 7, REFS = FIXED_REFS + MAX_ALARMS, NO_PROCESS = 0xff };

// The pointers to processes: the one running (which may be the idle one), the last that ran, and who is
// owed a signal by the disc, the pointer, the picture, the sounds and each alarm.
static struct Process** ref(struct Rtos* state, int n) {
	struct Process** const fixed[FIXED_REFS] = { &state->current, &state->turn, &state->play.owner, &state->pointer.asker, &state->videoAsker, &state->sounding.owner, &state->soundNext.owner };
	return n < FIXED_REFS ? fixed[n] : &state->alarms[n - FIXED_REFS].owner;
}

size_t cdiRtosStateSize(void) {
	return sizeof(os) + REFS;
}

void cdiRtosStateSave(uint8_t* out) {
	static struct Rtos copy;
	copy = os;
	for (int r = 0; r < REFS; r++) {
		const struct Process* const p = *ref(&os, r);
		out[sizeof(os) + (size_t) r] = (uint8_t) (!p ? NO_PROCESS : p == &os.idle ? MAX_PROCESSES : p - os.processes);
		*ref(&copy, r) = NULL;
	}
	memcpy(out, &copy, sizeof(copy));
}

static void terminated(char* text, size_t size) {
	text[size - 1] = 0;
}

// Whether a state was made with this disc: the struct begins with the disc's label.
bool cdiRtosStateIts(const uint8_t* in) {
	return !memcmp(in, &os.label, sizeof(os.label));
}

static void clearState(void) {
	memset(&os, 0, sizeof(os));
}

// A state put back, and everything in it that is used as a place in a table, or as a size, held to what
// the table has: a crafted state must not lead outside. Addresses in the machine's memory need no check,
// as every use of one is checked, but for the free memory's, which the system's own writes trust.
void cdiRtosStateLoad(const uint8_t* in) {
	memcpy(&os, in, sizeof(os));
	in += sizeof(os);
	for (int r = 0; r < REFS; r++) *ref(&os, r) = in[r] < MAX_PROCESSES ? &os.processes[in[r]] : in[r] == MAX_PROCESSES && r == 0 ? &os.idle : NULL;
	if (!os.current) os.current = &os.idle;
	if (!os.turn || os.turn == &os.idle) os.turn = os.processes;
	os.idle.context.pc = IDLE_STUB;
	os.idle.context.sr = 0;
	os.freeCount = os.freeCount < 0 ? 0 : os.freeCount > MAX_FREE ? MAX_FREE : os.freeCount;
	for (int n = 0; n < os.freeCount; n++) {
		if (os.freeMemory[n].start < CDI_SYSTEM_STACK || os.freeMemory[n].end > CDI_RAM_SIZE || os.freeMemory[n].start >= os.freeMemory[n].end) os.freeCount = n;
	}
	for (int n = 0; n < MAX_MODULES; n++) terminated(os.modules[n].name, sizeof(os.modules[n].name));
	for (int n = 0; n < MAX_EVENTS; n++) terminated(os.events[n].name, sizeof(os.events[n].name));
	for (int n = 0; n < MAX_PROCESSES; n++) {
		struct Process* const p = &os.processes[n];
		p->state = p->state < PROCESS_NONE || p->state > PROCESS_DEAD ? PROCESS_NONE : p->state;
		p->signalCount = p->signalCount < 0 ? 0 : p->signalCount > MAX_SIGNALS ? MAX_SIGNALS : p->signalCount;
		p->event = p->event < 0 || p->event >= MAX_EVENTS ? 0 : p->event;
		terminated(p->directory[0], sizeof(p->directory[0]));
		terminated(p->directory[1], sizeof(p->directory[1]));
	}
	nvrCheck();
	for (int n = 0; n < MAX_PATHS; n++) {
		os.paths[n].kind = os.paths[n].kind < PATH_NONE || os.paths[n].kind > PATH_NVR_DIRECTORY ? PATH_NONE : os.paths[n].kind;
		terminated(os.paths[n].file, sizeof(os.paths[n].file));
		terminated(os.paths[n].disc.name, sizeof(os.paths[n].disc.name));
	}
	os.play.active = *(const uint8_t*) &os.play.active != 0;
	os.play.paused = *(const uint8_t*) &os.play.paused != 0;
	if (os.play.path < 0 || os.play.path >= MAX_PATHS || os.paths[os.play.path].kind != PATH_DISC) os.play.active = false;
	for (int n = 0; n < MAX_TABLES; n++) {
		os.tables[n].used = *(const uint8_t*) &os.tables[n].used != 0;
		os.tables[n].lines = *(const uint8_t*) &os.tables[n].lines != 0;
		os.tables[n].high = *(const uint8_t*) &os.tables[n].high != 0;
		os.tables[n].plane &= 1;
		uint16_t const most = os.tables[n].lines ? LCT_LINES : FCT_MOST;
		if (os.tables[n].length > most) os.tables[n].length = most;
	}
	os.cursor.shown = *(const uint8_t*) &os.cursor.shown != 0;
	if (os.cursor.height > 16) os.cursor.height = 16;
	if (os.cursor.width > 16) os.cursor.width = 16;
	if (os.sounding.whole < 0 || os.sounding.sector < 0 || os.soundAt < 0) os.sounding.id = 0;
	if (os.soundNext.whole < 0 || os.soundNext.sector < 0) os.soundNext.id = 0;
	os.switching = os.switching < SWITCH_NONE || os.switching > SWITCH_LOAD ? SWITCH_NONE : os.switching;
	os.sendCount = os.sendCount < 0 ? 0 : os.sendCount > MAX_SENDS ? MAX_SENDS : os.sendCount;
	os.serviceOwn = *(const uint8_t*) &os.serviceOwn != 0;
}

// The battery RAM, for a frontend to keep between runs: put back as it was, it is checked at its next use.
uint8_t* cdiRtosKept(size_t* size) {
	*size = sizeof(os.nvram);
	return os.nvram;
}
