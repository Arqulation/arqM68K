/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef AMI_SCSI_H
#define AMI_SCSI_H

// The A3000's SCSI: its DMA controller, the WD33C93A behind that, and one disk, number 0 on the bus.

#include <stdbool.h>
#include <stdint.h>

struct Ami;

enum { SCSI_REGISTERS = 0x1A, SCSI_BLOCK = 512 };

// In the A3000's save states
struct AmiScsi {
	uint32_t address;                        // where the DMA is to go next
	uint32_t words;                          // the DMA controller's count of words, which nothing here goes by
	uint8_t control, running;                // and its control register; whether it was started
	uint8_t select, reg[SCSI_REGISTERS];     // the WD33C93A's: which register, and them all
	uint8_t asks, queued, queuedStatus;      // its interrupt; and one to come after that's been seen
	uint8_t command;                         // the one it's at, 0 for none
	uint8_t advanced, attention;             // advanced features on; its ATN line
	uint16_t wait;                           // the lines until what's under way is done
	uint8_t waiting;                         // what that is
	uint8_t phase;                           // of the bus, as the disk has it
	uint8_t bytes[12], got, wants;           // a command's or a message's bytes, those that came and all there are
	uint8_t reply, status, sense;            // the message and the status it has to give, and what went wrong last
	uint8_t dataIn;
	uint32_t sector, left;                   // the next of a read or a write, and the bytes to go in this phase
	uint16_t at, size;                       // where in the block, and how much of it is there
	uint8_t block[SCSI_BLOCK];
};

void scsiPower(struct Ami* ami);
bool scsiAt(const struct Ami* ami, uint32_t address);
uint16_t scsiRead(struct Ami* ami, uint32_t address, bool upper, bool lower);
void scsiWrite(struct Ami* ami, uint32_t address, uint16_t data, bool upper, bool lower);
void scsiLine(struct Ami* ami);              // at the start of each of the picture's lines
bool scsiAsks(const struct Ami* ami);        // whether it holds the interrupt line it shares with CIA A
void scsiLoaded(struct Ami* ami);

#endif
