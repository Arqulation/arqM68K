# Roadmap

arqM68K emulates Commodore's Amigas in one core, the machine being a setting: A500, A500+, A600, A1200, CDTV,
CD32 and A4000/030. Each milestone is done when the hardware tests for its chips pass, or their failures are listed here, and
every game of its kind starts and answers input.

## 1. The A500 and floppies

- [x] The 68000 (Arqulators') running Kickstart from memory
- [x] .adf images as the cells a drive reads (Arqulators, `floppy/`)
- [x] .ipf images: weak cells, long tracks, cells of uneven length
- [x] The two 8520 CIAs (Arqulators, `io/cia`): timers, the clocks, the serial port the keyboard uses
- [x] Agnus: each colour clock of a line given to refresh, disk, sound, sprites, bitplanes, copper, blitter or
      the CPU, which runs the others on while it waits
- [x] The copper; the blitter's copies, fills and lines at their real length
- [x] Denise: bitplanes, dual playfield, HAM, half-bright, sprites, collisions, a colour clock at a time
- [x] Paula: four sound channels and their modulation, interrupts, the disk's DMA, sync and bit clock, the
      potentiometer lines
- [x] Kickstart 1.3 to its insert-disk screen
- [ ] The chips' timing against tests with pictures from real machines (CIA, Agnus, Denise and Paula)
  - [x] The beam's registers, short and long fields, the copper's waits, the CIAs' clocks and alarms
  - [x] When the 68000 sees an interrupt, for each instruction. Left: one of the beam's 12 tables of values is 2 low
    throughout, and a trap or two sees an interrupt a row early
  - [x] The blitter: its slots for each set of channels, lines, its interrupt and busy flag. Left: a few rows of copies
    that use C and write D, and what a line of a width other than two words draws
  - [x] The 68000's trace exception, and what an address error saves
  - [x] Bitplane and sprite fetches, and the display window. Left: a sprite's registers written within a few clocks of
    its own fetch, one collision test, and window edges no beam position meets
  - [x] Sound
- [ ] Speed: only what changes worked out for each colour clock
- [x] Writing to disks, what's written kept beside the saves
- [x] Four drives, each past the first with the game's next disk in it
- [x] Joysticks, mouse, keyboard, the on-screen keyboard (arqZ80's, shared)
- [x] Disk swapping and playlists (arqMSX's, shared)
- [x] The memory expansion as an option, for early games that only start without it
- [x] The machine a game needs, by a table of hashes

## 2. The A500+, A600 and A1200

- [x] The A500+ and A600 to their insert-disk screens (Kickstart 2.04, 2.05 and 3.1), and games on them
- [x] ECS: Agnus's megabyte, big blits and the copper's reach; Denise's super-high resolution, window and border
- [x] ECS: switching between 50 and 60 Hz
- [ ] ECS: programmable timings
- [x] The battery clock of the A500+ and of the A500's memory expansion
- [x] AGA: 8 bitplanes, 256 colours of 24 bits, HAM8, wide fetches, 64-dot sprites, lines doubled, against photos of an A1200
- [x] The 68EC020 (Arqulators): its instructions, cache and the bus of an A1200. How long its ROM takes is a guess
- [x] The A1200 at full speed on the slowest handheld, the picture drawn on a second core. Left: single frames over 20 ms
- [ ] The left edge of a sprite at a line's first bitplane word, which photos of every model have a dot or two sooner
- [x] Gayle's IDE port, and fast memory on an expansion board
- [ ] The battery clock

## 3. Hard-disk games

- [x] .lha archives (Arqulators, `disc/`)
- [x] A disk made in memory from the archive and booted from the machine's own IDE port with Kickstart's
      driver. WHDLoad itself is read from the system folder and never shipped
- [x] A game's own options, from its icon
- [x] What a game writes, in the save states and kept with the saves
- [x] An archive's other programs, such as a game's separate setup, in the frontend's disk control
- [x] More than 8 MB of memory, which the largest installs ask for: on the A4000

## 4. CD32 and CDTV

- [x] Akiko: its chunky-to-planar register, the CD drive and the saved memory, as the machine's own ROM uses them.
  How long the drive takes to seek and to answer, and how loud its sound is beside Paula's, are guesses
- [x] The CD32's pads
- [x] The CDTV's DMAC, drive, kept memory and extended ROM, as its own driver uses them, with the same guesses
- [ ] The CDTV's memory cards
- [x] CD images and CD audio (Arqulators, `disc/`)

## 5. The A4000 and A3000

- [x] The A4000/030's 68EC030 (Arqulators): its caches, and its access control registers without what they do. Its clocks are
  the 68020's but for the few its manual's tables have otherwise; that instructions overlap isn't there
- [x] Its own memory, up to 16 MB, with Ramsey and Fat Gary as its Kickstart uses them. How long the memory
  takes is as Commodore has it for the A3000+ at power-on, without its page mode and bursts, and the ROM as the jumpers
  come set
- [x] Its hard disk
- [x] The clock with a battery, an RP5C01, as arqMSX has it
- [ ] The A4000/040's 68040
- [x] The A3000 and its SCSI disk. Guesses: how long the disk takes to answer, and how fast its data comes
- [ ] Its 68030's memory management, which only the access control registers are there of, and a 68882

## 6. The Atari ST

- [x] The ST with floppy disks: the Shifter, the MMU and GLUE, the 68901, the YM2149 and the disk controller, and the keyboard
  by its protocol; the YM2149's envelope has its finer steps
- [ ] The keyboard's own processor, for programs sent to it. None of 314 games sends one in its first 8,000 frames, and the
  keyboard's ROM is needed too
- [x] The Mega ST: its blitter and clock
- [x] The STE: 4,096 colours, scrolling, wider lines, sampled sound, its volumes and tone controls (between 50 Hz and 15 kHz
  their curve is a guess), and the Jaguar's pads, paddles or a light gun in its extra controller ports. Guesses, as Atari's
  papers don't say: the gun's trigger is low when it's pulled, and its position counts from the display's corner
- [x] One or two hard disks on the DMA port, with floppies beside them, or a new one by an option. Two drivers for Atari's TOS were tried, and
  copy files right with TOS 1.04, 1.62 and 2.06; on 1.00 one does, and Atari's own (AHDI 6.061) crashes: why isn't known yet
- [x] What free test programs with real machines' results check: instruction times, the bus errors of the ST, Mega ST and STE, the
  blitter's source words, and a picture with all four borders open

## 7. The Sharp X68000

- [x] The X68000 with floppy disks: its video chips and sprites, the 68901, the DMA controller, the YM2151, the disk controller,
  the serial chip with the mouse, the clock, and ADPCM sound
- [x] What memory, video memory and sprites make the processor and the DMA controller wait, against a real 10 MHz machine's copying
  speeds. Left: DMA at a limited rate is a tenth to a quarter too fast in main memory
- [x] Colors and layers that change in the middle of a line (when a new scroll counts is still to be measured)
- [x] A hard disk on the SASI port, with floppies beside it
- [ ] SCSI disks with the later models' ROMs. The XVI, the Compact and the 68030
- [ ] MIDI

## 8. The Philips CD-i

Without a ROM: the disc's programs are loaded from the disc and CD-RTOS's calls answered here, by the OS-9 Technical Manual
and the Green Book. Where those give a call's registers and not its number, the number is read from the programs' own
library routines, or is a guess that the comments name. A player's ROM, with the chips it drives, is the last item.

- [x] The SCC68070 as a switch of Arqulators' 68000, by Philips's data sheet: its clocks, its exception frames and RTE.
  Left: its on-chip parts, the instruction carried on after a bus error, where in an instruction its bus cycles fall
- [x] A disc known for a CD-i's by its label, before the CD32 and the CDTV are thought of
- [x] The kernel's calls: memory by its two banks and its map, modules, trap handlers (in system state too), processes
  in turn on a clock of 100 ticks, signals with intercept routines one inside another, events, alarms, the time, a
  program's own system calls (F$SSvc), its going on to the system's, the system's own signals sent through a
  program's F$Send, and the few system globals programs read, in memory where the reset vector points. Left:
  priorities and ages, exceptions passed to a program, a path's number for each process, a module's CRC, the `cio` library a player's ROM holds, and the `math` library's functions: it links, and each
  function waits for a program that uses it to tell its number
- [x] The disc: files and directories to start from, and real-time plays into a program's buffers with their signals,
  at 75 sectors a second, past a file's end and with their channels changed. Left: seek times, the raw device, CD audio
- [x] The picture, by the Green Book's decoder model: the display control tables run each field and line, both planes in
  the CLUT, run-length, DYUV and RGB555 codings, color keys, mattes, pixel hold, mixing, the backdrop, the cursor
  with its blinking, and the video interrupt as a signal or as the driver's event. Left: interlace, the 625 line
  player, the extended case
- [x] Sound: ADPCM of levels A, B and C from soundmaps and straight from the disc, soundmaps mixed into stereo ones,
  and the four attenuators. Left: de-emphasis
- [x] The pointer, from the pad or a mouse. Left: the second player, a keyboard
- [x] Save states, checked when loaded
- [x] The battery RAM as the Green Book lays it out, its files made, written and deleted, kept as the game's .srm
- [x] The Digital Video cartridge, by an option: its megabyte of memory and its video buffer as memory, the Full
  Motion Manager's calls with their numbers read from a program's library, plays from the disc into the two decoders,
  their events as signals, and the MPEG picture behind the planes. MPEG video is written from ITU-T H.262, whose annex
  D.9 names what differs in ISO/IEC 11172-2, with its code tables made from that text (`tools/mpegtables.py`). Layer I
  and layer II sound and the packs and packets are written without ISO/IEC 11172, which isn't among the manuals here.
  Picture and sound are kept in step by the stream's clock references and time stamps. MV_Status and MA_Status are
  written by the Green Book, with no program here to call them. Left: plays from memory, still pictures, speeds other
  than normal, loops, and the calls no program here has made
- [ ] Discs of more than one, in the frontend's disk control
- [ ] A player's own ROM as an option, on the chips it drives: the MCD212, the CDIC, the SLAVE, the SCC68070's own parts

## How the hardware is decided

As Arqulators' docs/STRUCTURE.md says: the makers' manuals first, then tests on the hardware. What isn't
settled is in the comments of the part it's about.
