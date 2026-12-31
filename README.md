# arqM68K

An emulator of the Commodore Amiga, the Atari ST and the Sharp X68000, for ARM and x86 handhelds and desktops: a libretro core
and a standalone app. One core for all of them, with the machine as a setting. The Amiga 500, 500+, 600, 1200, 3000 and
4000/030 run games from floppy disks (.adf, .ipf), the 600, 1200, 3000 and 4000 hard-disk games (.lha), and the CDTV
and CD32 their CDs (.chd, .cue, .iso, .ccd, .mds). The Atari ST runs games from floppy disks (.ipf, .st, .msa)
or a hard disk (.hdf), and so does the X68000, which is new here (.dim, .xdf, .hdm, .2hd, .d88, and .hdf for a SASI hard disk).
The Philips CD-i is started on here too: it runs its discs (the same CD images) without a ROM, and not all of them yet.

The machine is chosen by itself: the Amiga 500 for most floppy games, or the 1200, the 600, a 60 Hz one or one without the memory
expansion for those that are known to need it, by their disks' checksums. The core options change it. An archive with several
disks starts from the one that Kickstart can start.

## System ROMs

It needs the machine's Kickstart in the system folder. The file is known by its contents, so its name
doesn't matter; `kick34005.A500` is the usual one for the Amiga 500's Kickstart 1.3, `kick37175.A500`
for the 500+'s 2.04, `kick37350.A600` for the 600's 2.05, `kick40068.A1200` for the 1200's 3.1 and
`kick40068.A4000` for the 4000's, and `kick40068.A3000` for the 3000's.
The CD32 has two: `kick40060.CD32` and its extended ROM, `kick40060.CD32.ext`. So has the CDTV:
`kick34005.A500`, the Amiga 500's, and `kick34005.CDTV`.

The Atari ST needs its TOS: version 1.00, 1.02 or 1.04, known by its contents too. 1.02 suits the most games. The STE
needs its own, 1.06 or 1.62, or 2.06, which any of them can have.

The X68000 needs `iplrom.dat`, its ROM, and `cgrom.dat`, its characters, in the system folder or in a folder `keropi` there.
They have to be the first models' (the X68000, ACE, EXPERT and PRO).

## The Atari ST

A disk that says it's an Atari ST's starts one by itself. Many games start from their disk; the others open on the ST's
desktop, where the game's program has to be double-clicked. With TOS 1.04 in the system folder that's done for you
(an option turns it off). The core options also have the memory, the TOS version and the monitor.

The model is an option too: the ST, the Mega ST with its blitter and clock, or the STE with its 4,096 colours, scrolling, blitter and
sampled sound with its volumes and tone controls. Its two extra controller ports take the Jaguar's pads, paddles or a light gun, by an option.

An .hdf with Atari's table of partitions, or a PC's, is a hard disk the ST starts from; an .m3u can list it with floppies, and
with a second hard disk after it. A disk
with its own driver starts with TOS. For one without, put EmuTOS in the system folder (`etos512k.img`): it's used by itself then,
and also when there's no TOS at all. The image isn't changed: what's written on it goes into a file .hdsaves in the save folder,
one for each hard disk by its name.

Without an image, an option gives the ST a new hard disk: 15 MB, empty, and the same one whatever's started. It works with EmuTOS. For
Atari's TOS it has to be given a driver; [HDDRIVER](https://www.hddriver.net/en/demo.html) has a free demo, which its maker's page
says how to install. What's on the disk is `arqM68K ST hard disk.hdsaves` in the save folder: delete that for an empty one.

## The Sharp X68000

An X68000 disk starts one by itself, with a second disk in its second drive if there is one (an .m3u lists them). Some games
have more than two: when one asks for another, the frontend's disk control changes the disk in the first drive. Many smaller programs
stop at the system's prompt, and are started by typing their name. The options have the memory (2 MB, which most games
want at the most, up to 12) and the processor's speed. The settings the machine keeps on a battery are the game's .srm.

An .hdf is a hard disk the machine starts from, by itself; an .m3u can list it with
floppies, and then the machine starts from the first of those. The image isn't changed: what's written on it goes into a
file .hdsaves in the save folder.

A is the first button and B the second. MIDI and the later models with a SCSI disk (.hds) aren't there yet.

## The Philips CD-i

A CD-i disc starts a CD-i by itself: the disc says what it is, in the label every CD-i disc has. It needs no ROM. A player's
ROM is its operating system, CD-RTOS, and here the machine answers the disc's programs itself where that would: their system
calls, the disc, the picture and the sound. So a program runs as far as the calls it makes are answered, and one that asks
for something that isn't stops there; `docs/ROADMAP.md` has what is and isn't. A player's own ROM as an option comes last.

The pad's directions or a mouse move the pointer, A is its first button and B its second. The player has the Digital Video
cartridge fitted, for the discs with MPEG video and sound, unless the option takes it out. The player's battery memory, where games save, is kept as the game's .srm.

## Hard-disk games

An .lha archive of a game installed for WHDLoad starts by itself, on the Amiga 1200 (or the 600, 3000 or 4000 if one is chosen)
with 8 MB of fast memory. A game that asks for more, or has a file bigger than that, starts on the 4000 with 16, when its Kickstart is there. It needs these in the
system folder too, by these names:

- `WHDLoad`, the program, or `WHDLoad_usr.lha`, the package it comes in, from whdload.de. It isn't part of
  arqM68K. Its author has the rights to it.
- `kick34005.A500` with `kick34005.A500.RTB` for the many games that run on Kickstart 1.3, and in the same way
  `kick33180.A500`, `kick40063.A600`, `kick40068.A1200` and `kick40068.A4000` for the few that ask for those.
- `xpk_User.lha`, the XPK package from Aminet (util/pack), for the few games whose files are packed with it. It isn't
  part of arqM68K either.

What a game writes is kept in the save folder as `<game>.hdsaves`. The archive isn't changed.

An archive with more programs in it, such as an intro, a data disk or a setup, starts with the game. The frontend's
disk control lists the others by name: eject, choose one and insert it, and the Amiga restarts with it. They share
what's saved.

## CDs

A CD image starts on the CD32 by itself, or on the CDTV if the disc was made for it, and so does an .m3u list of them,
whose discs the frontend's disk control changes. To run a disc on the other one, choose it as the machine. Their own
saved memory is kept as the game's .srm. The CD32's pad has seven buttons: A is the red one,
B blue, X yellow, Y green, L and R the shoulders and Start is play.

## Controls

The D-pad and the left stick are the joystick (an option gives the left stick up), A is fire and B the second button.
The right stick or a mouse moves the mouse, with R2 and L2 its buttons. Select opens the on-screen keyboard, and the
other buttons are keys, which the options choose. On that keyboard each stick moves over half of it and L2 and R2 type,
or the D-pad and A; an option is for controllers without sticks, and a touch screen's keys can be touched.

## Building

```sh
git submodule update --init
cmake -B build && make -C build
```

This makes `arq_m68k_libretro.so`. `-DARQ_M68K_APP=ON` builds the app too.

## Testing

- `amirun` runs the machine without a screen and prints checksums (`tests/amirun.c` lists what it can do).
- `strun` does the same with the Atari ST, and `x68run` with the X68000.
- `cdimpeg` decodes the MPEG video and sound in a stretch of a CD-i disc's sectors to files.
- `cdirun` runs a CD-i disc and prints the system calls its programs make; it can write the picture and the sound to
  files, hold the pad's buttons at set times, and check that a save state replays. `cdiinfo` says what a CD-i disc is.
- `cdfortest` checks which machine a CD is taken to be for, on images made in the test.
- `amitest` checks the machine on a small program made in the test.
- `coretest` drives the libretro core and checks that save states replay exactly.

## Licence

GPL-2.0-or-later. Arqulators lists its own parts' licences.
