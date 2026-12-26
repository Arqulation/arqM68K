# arqM68K

An emulator of the Commodore Amiga and the Atari ST, for ARM and x86 handhelds and desktops: a libretro core and a
standalone app. One core for every Amiga, with the machine as a setting. The Sharp X68000 is to follow. The Amiga 500, 500+, 600, 1200, 3000 and
4000/030 run games from floppy disks (.adf, .ipf), the 600, 1200, 3000 and 4000 hard-disk games (.lha), and the CDTV
and CD32 their CDs (.chd, .cue, .iso, .ccd, .mds). The Atari ST, which is new here, runs games from floppy disks (.ipf, .st, .msa).

## System ROMs

It needs the machine's Kickstart in the system folder. The file is known by its contents, so its name
doesn't matter; `kick34005.A500` is the usual one for the Amiga 500's Kickstart 1.3, `kick37175.A500`
for the 500+'s 2.04, `kick37350.A600` for the 600's 2.05, `kick40068.A1200` for the 1200's 3.1 and
`kick40068.A4000` for the 4000's, and `kick40068.A3000` for the 3000's.
The CD32 has two: `kick40060.CD32` and its extended ROM, `kick40060.CD32.ext`. So has the CDTV:
`kick34005.A500`, the Amiga 500's, and `kick34005.CDTV`.

The Atari ST needs its TOS: version 1.00, 1.02 or 1.04, known by its contents too. 1.02 suits the most games. The STE
needs its own, 1.06 or 1.62, or 2.06, which any of them can have.

## The Atari ST

A disk that says it's an Atari ST's starts one by itself. Many games start from their disk; the others open on the ST's
desktop, where the game's program has to be double-clicked. With TOS 1.04 in the system folder that's done for you
(an option turns it off). The core options also have the memory, the TOS version and the monitor.

The model is an option too: the ST, the Mega ST with its blitter and clock, or the STE with its 4,096 colours, scrolling, blitter and
sampled sound. Still missing are the STE's extra controller ports and its tone controls, and hard disks.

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
other buttons are keys, which the options choose.

## Building

```sh
git submodule update --init
cmake -B build && make -C build
```

This makes `arq_m68k_libretro.so`. `-DARQ_M68K_APP=ON` builds the app too.

## Testing

- `amirun` runs the machine without a screen and prints checksums (`tests/amirun.c` lists what it can do).
- `strun` does the same with the Atari ST.
- `amitest` checks the machine on a small program made in the test.
- `coretest` drives the libretro core and checks that save states replay exactly.

## Licence

GPL-2.0-or-later. Arqulators lists its own parts' licences.
