/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "libretro.h"
#include "computer.h"
#include "machines.h"
#include "disks.h"
#include "files.h"
#include "keys.h"
#include "cds.h"
#include "options.h"
#include "osk.h"
#include "ami/ami.h"
#include "ami/whdload.h"
#include "programs.h"
#include "stickdpad.h"

#include <file/archive_file.h>
#include <file/file_path.h>
#include <lists/string_list.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>
#include <zlib.h>

static retro_environment_t environ_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static retro_log_printf_t logger;

static struct Ami ami;
enum { BLANK_SIZE = 1760 * 512 };
static bool loaded;
static uint32_t shown[AMI_WIDTH * AMI_HEIGHT];   // the picture with the keyboard over it

#define DISK_EXTENSIONS "adf|ipf|st|msa|dim|xdf|hdm|2hd|d88"
#define ARCHIVED DISK_EXTENSIONS "|hdf|lha"   // what a .zip or .7z may have instead of a CD
#define GAME_FILES DISK_EXTENSIONS "|m3u|hdf|lha|zip|7z|" CD_IMAGES

// --- The options

// The keys, by the raw codes the keyboard sends
static const struct KeysName keyNames[] = {
	{ "Space", 0x40 }, { "Return", 0x44 }, { "Esc", 0x45 }, { "Tab", 0x42 }, { "Backspace", 0x41 },
	{ "Delete", 0x46 }, { "Help", 0x5F }, { "CDTV Stop", 0x72 }, { "CDTV Play/Pause", 0x73 }, { "CDTV Back", 0x74 }, { "CDTV Forward", 0x75 }, { "Left Shift", 0x60 }, { "Right Shift", 0x61 }, { "Ctrl", 0x63 },
	{ "Left Alt", 0x64 }, { "Right Alt", 0x65 }, { "Left Amiga", 0x66 }, { "Right Amiga", 0x67 },
	{ "Cursor Up", 0x4C }, { "Cursor Down", 0x4D }, { "Cursor Left", 0x4F }, { "Cursor Right", 0x4E },
	{ "F1", 0x50 }, { "F2", 0x51 }, { "F3", 0x52 }, { "F4", 0x53 }, { "F5", 0x54 }, { "F6", 0x55 },
	{ "F7", 0x56 }, { "F8", 0x57 }, { "F9", 0x58 }, { "F10", 0x59 }, { "0", 0x0A }, { "1", 0x01 }, { "2", 0x02 },
	{ "3", 0x03 }, { "4", 0x04 }, { "5", 0x05 }, { "6", 0x06 }, { "7", 0x07 }, { "8", 0x08 }, { "9", 0x09 },
	{ "A", 0x20 }, { "B", 0x35 }, { "C", 0x33 }, { "D", 0x22 }, { "E", 0x12 }, { "F", 0x23 }, { "G", 0x24 },
	{ "H", 0x25 }, { "I", 0x17 }, { "J", 0x26 }, { "K", 0x27 }, { "L", 0x28 }, { "M", 0x37 }, { "N", 0x36 },
	{ "O", 0x18 }, { "P", 0x19 }, { "Q", 0x10 }, { "R", 0x13 }, { "S", 0x21 }, { "T", 0x14 }, { "U", 0x16 },
	{ "V", 0x34 }, { "W", 0x11 }, { "X", 0x32 }, { "Y", 0x15 }, { "Z", 0x31 }, { "Pad 0", 0x0F },
	{ "Pad 1", 0x1D }, { "Pad 2", 0x1E }, { "Pad 3", 0x1F }, { "Pad 4", 0x2D }, { "Pad 5", 0x2E },
	{ "Pad 6", 0x2F }, { "Pad 7", 0x3D }, { "Pad 8", 0x3E }, { "Pad 9", 0x3F }, { "Pad Enter", 0x43 },
	{ NULL, -1 },
};
#define KEY_OPTION(key, button, first) { "arq_m68k_key_" key, button " Button's Key", button " Button", \
	"The key this button of controller 1 presses.", NULL, "input_keys", { { NULL, NULL } }, first }
#define SWITCH_VALUES { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }

static struct retro_core_option_v2_definition optionDefinitions[] = {
	{ "arq_m68k_model", "Machine", NULL,
		"Auto: the Amiga 500, which runs most floppy games, or another for those known to need it. Hard-disk games (.lha) always have the 1200, or the 600, the 3000 or the 4000 if that's chosen, and CDs the CD32 or, if they're made for it, the CDTV. The 500+ and the 600 have more of their memory where the chips reach it, "
		"and a newer Kickstart that some older games don't start with. The 1200 is for games marked AGA or A1200, and the 4000 for what needs more speed or memory than it has. The 3000 is as fast, with the 600's graphics. "
		"Disks that are an Atari ST's or an X68000's have that, whatever's chosen. Applies when a game is loaded.",
		NULL, "system", { { "auto", "Auto" }, { "a500", "Amiga 500" }, { "a500plus", "Amiga 500+" }, { "a600", "Amiga 600" }, { "a1200", "Amiga 1200" }, { "cdtv", "Amiga CDTV" }, { "cd32", "Amiga CD32" }, { "a3000", "Amiga 3000" }, { "a4000", "Amiga 4000/030" }, { "st", "Atari ST" }, { "x68000", "Sharp X68000" }, { NULL, NULL } }, "auto" },
	{ "arq_m68k_region", "Region", NULL,
		"PAL: 50 frames a second, as most of these machines and their games are. NTSC: 60. Auto: PAL, or NTSC for the floppy games known to need it. A hard-disk game that asks for one gets it. Applies on Restart.",
		NULL, "system", { { "auto", "Auto" }, { "pal", "PAL (50 Hz)" }, { "ntsc", "NTSC (60 Hz)" }, { NULL, NULL } }, "auto" },
	{ "arq_m68k_drives", "Floppy Drives", NULL,
		"More drives hold the game's next disks, for games that look for them there. Each takes some memory, and a few "
		"games won't start with more than one. Applies on Restart.",
		NULL, "system", { { "1", "1" }, { "2", "2" }, { "3", "3" }, { "4", "4" }, { NULL, NULL } }, "1" },
	{ "arq_m68k_fast", "Fast Memory", NULL,
		"An expansion board of memory that only the processor uses, or the Amiga 3000's and 4000's own. Hard-disk games (.lha) mostly need it; floppy games "
		"don't, and a few won't start with it. Auto: 8 MB for hard-disk games but one known to stop with it, and on those two 16 for those and 4 for the rest. Applies when a game is loaded.",
		NULL, "system", { { "auto", "Auto" }, { "0", "None" }, { "1", "1 MB" }, { "2", "2 MB" }, { "4", "4 MB" }, { "8", "8 MB" }, { "16", "16 MB (3000 and 4000 only)" }, { NULL, NULL } }, "auto" },
	{ "arq_m68k_expansion", "Memory Expansion", NULL,
		"The 512 KB most A500s had added, which later games need. Some early games only start without it: Auto leaves it out for "
		"those that are known. The other machines go without. Applies on Restart.",
		NULL, "system", { { "auto", "Auto" }, { "enabled", "Enabled" }, { "disabled", "Disabled" }, { NULL, NULL } }, "auto" },
	{ "arq_m68k_st_model", "ST: Model", NULL,
		"The ST, which nearly all games were made for; the Mega ST, which has a blitter as well; or the STE, with more colours, scrolling "
		"and sampled sound for the few games that use them. The STE needs TOS 1.06, 1.62 or 2.06. Applies when a game is loaded.",
		NULL, "system", { { "st", "ST" }, { "megast", "Mega ST" }, { "ste", "STE" }, { NULL, NULL } }, "st" },
	{ "arq_m68k_tos", "ST: TOS Version", NULL,
		"The Atari ST's system, from the files in the system folder. Auto: 1.02 if it's there, which most games were made with, or another; 1.62 for the STE. "
		"Some early games need 1.00. Applies when a game is loaded.",
		NULL, "system", { { "auto", "Auto" }, { "1.00", "1.00" }, { "1.02", "1.02" }, { "1.04", "1.04" }, { "1.06", "1.06 (STE)" }, { "1.62", "1.62 (STE)" }, { "2.06", "2.06" }, { NULL, NULL } }, "auto" },
	{ "arq_m68k_st_start", "ST: Start the Game", NULL,
		"Many ST disks only open on the desktop, for their program to be double-clicked. On, it's started for you, with TOS 1.04 if that's in "
		"the system folder. Turn it off for a disk that then goes wrong. Applies when a game is loaded.",
		NULL, "system", { { "enabled", NULL }, { "disabled", NULL }, { NULL, NULL } }, "enabled" },
	{ "arq_m68k_st_memory", "ST: Memory", NULL,
		"A few early games want no more than 512 KB, and some later ones more than 1 MB. Applies when a game is loaded.",
		NULL, "system", { { "512", "512 KB" }, { "1024", "1 MB" }, { "2048", "2 MB" }, { "4096", "4 MB" }, { NULL, NULL } }, "1024" },
	{ "arq_m68k_st_monitor", "ST: Monitor", NULL,
		"Colour, as games mostly need, or Atari's sharper black and white one. Applies when a game is loaded.",
		NULL, "system", { { "color", "Colour" }, { "mono", "Black and White" }, { NULL, NULL } }, "color" },
	{ "arq_m68k_st_hard", "ST: Hard Disk", NULL,
		"A new 15 MB hard disk, C, empty until something's put on it: one for everything the ST runs, kept in the save folder. EmuTOS (etos512k.img in the system "
		"folder) is the system then, unless the disk's given a driver for Atari's TOS. Leave it off for games that start from a floppy. Applies when a game is loaded.",
		NULL, "system", { { "disabled", "None" }, { "new", "New Disk (15 MB)" }, { NULL, NULL } }, "disabled" },
	{ "arq_m68k_x68_memory", "X68000: Memory", NULL,
		"Nearly all its games were made for 2 MB, and run the same with more. A few need 4 MB, or more. Applies when a game is loaded.",
		NULL, "system", { { "1", "1 MB" }, { "2", "2 MB" }, { "4", "4 MB" }, { "8", "8 MB" }, { "12", "12 MB" }, { NULL, NULL } }, "4" },
	{ "arq_m68k_x68_clock", "X68000: Processor Speed", NULL,
		"10 MHz, as the first X68000s had, or 16, as the XVI has: smoother in some later games, and too fast for some early ones. Applies when a game is loaded.",
		NULL, "system", { { "10", "10 MHz" }, { "16", "16.7 MHz" }, { NULL, NULL } }, "10" },
	{ "arq_m68k_port1", "Mouse Port", NULL,
		"What's in the mouse's port. Auto: the mouse, until controller 2 is used as a joystick there. Controller 1 "
		"is always the joystick in port 2, where most games want it.",
		NULL, "input", { { "auto", "Auto" }, { "mouse", "Mouse" }, { "joystick", "Joystick" }, { NULL, NULL } }, "auto" },
	{ "arq_m68k_pads", "Controller Type", NULL,
		"Auto: the CD32 has its own pads and the other machines joysticks. Some hard-disk games use a CD32 pad's buttons too. "
		"A is its red button, B blue, X yellow, Y green, L and R the shoulders and Start is play; with joysticks, those past A and B press keys. "
		"Paddles, or an analog joystick, are an Amiga's or the STE's: the left stick turns them, X's across and Y's up and down, and A and B are their buttons. "
		"Jaguar pads go in the STE's two extra ports, for the few games that read them: Y is C, X option, Start pause, L *, R # and L3 0. "
		"So does a light gun, which a touch or the mouse aims and fires.",
		NULL, "input", { { "auto", "Auto" }, { "joystick", "Joysticks" }, { "cd32", "CD32 Pads" }, { "jaguar", "Jaguar Pads (STE)" },
			{ "paddles", "Paddles (Amiga, STE)" }, { "gun", "Light Gun (STE)" }, { NULL, NULL } }, "auto" },
	{ "arq_m68k_left_stick_dpad", "Left Stick as D-Pad", NULL,
		"The left stick presses the D-pad too. Off: the game ignores the left stick.",
		NULL, "input", SWITCH_VALUES, "enabled" },
	{ "arq_m68k_mouse_stick", "Mouse on the Right Stick", NULL,
		"The right stick moves the mouse. R2 is its left button and L2 its right one, with this on or off.",
		NULL, "input", SWITCH_VALUES, "enabled" },
	{ "arq_m68k_mouse_speed", "Mouse Speed", NULL,
		"How far the mouse goes for a move of yours, or of the right stick.",
		NULL, "input", { { "50", "50%" }, { "75", "75%" }, { "100", "100%" }, { "150", "150%" }, { "200", "200%" }, { NULL, NULL } }, "100" },
	{ "arq_m68k_osk", "On-Screen Keyboard", NULL,
		"Select opens a keyboard over the picture. Each stick moves over half of it and L2 and R2 type, or the D-pad and A. "
		"Y holds a key down, X deletes, Start enters, and L and R change pages. On a touch screen, touch the keys.",
		NULL, "input", SWITCH_VALUES, "enabled" },
	{ "arq_m68k_osk_thumbs", "Two-Thumb Typing", NULL,
		"How two thumbs type on the on-screen keyboard. Buttons, for a controller without sticks: the D-pad moves over the "
		"left half and A, B, X and Y over the right, and L and R type.",
		NULL, "input", { { "sticks", "Sticks" }, { "buttons", "Buttons" }, { NULL, NULL } }, "sticks" },
	{ "arq_m68k_osk_opacity", "Keyboard Opacity", NULL,
		"How much of the picture the on-screen keyboard hides.",
		NULL, "input", { OSK_OPACITY_VALUES, { NULL, NULL } }, "50" },
	{ "arq_m68k_osk_place", "Keyboard Position", NULL,
		"Where the on-screen keyboard opens. Top is for games that show what you type at the bottom. R3, or a touch on the "
		"arrow at its right corner, moves it to the other end.",
		NULL, "input", { { "bottom", "Bottom" }, { "top", "Top" }, { NULL, NULL } }, "bottom" },
	{ "arq_m68k_osk_type", "Keyboard Typing Buttons", NULL,
		"Which buttons type the highlighted keys; the other two do what these did. Auto: L2 and R2 with sticks, L and R with "
		"Two-Thumb Typing on Buttons.",
		NULL, "input", { { "auto", "Auto" }, { "l_r", "L and R" }, { "l2_r2", "L2 and R2" }, { NULL, NULL } }, "auto" },
	{ "arq_m68k_archives", "Archives", NULL,
		"How a CD32 or CDTV disc in a .zip or .7z is read. In Place reads it from the archive as it is (a .7z, or a CHD inside, goes to RAM). "
		"RAM refuses a disc it has no room for; Compressed RAM needs about a quarter less. Applies when a game is loaded.",
		NULL, "media", { { "In Place", NULL }, { "RAM", NULL }, { "RAM, compressed", "Compressed RAM" }, { "Storage", NULL }, { NULL, NULL } }, "In Place" },
	KEY_OPTION("x", "X", "Space"),
	KEY_OPTION("y", "Y", "Return"),
	KEY_OPTION("start", "Start", "P"),
	KEY_OPTION("l", "L", "F1"),
	KEY_OPTION("r", "R", "F2"),
	KEY_OPTION("l3", "L3", "Esc"),
	KEY_OPTION("r3", "R3", "F10"),
	{ NULL, NULL, NULL, NULL, NULL, NULL, { { NULL, NULL } }, NULL },
};

static struct retro_core_option_v2_category categories[] = {
	{ "system", "System", "The computer." },
	{ "media", "Media and Saves", "How discs are read." },
	{ "input", "Input", "The mouse, the joysticks and the keyboard on the screen." },
	{ "input_keys", "Input: Keys", "The keys controller 1's other buttons press." },
	{ NULL, NULL, NULL },
};
static struct retro_core_options_v2 options = { categories, optionDefinitions };

static int drives(void) {
	const char* const value = optionValue(environ_cb, "arq_m68k_drives");
	return value && value[0] >= '1' && value[0] <= '4' ? value[0] - '0' : 1;
}

static const struct Computer* other;   // the one that's on when it isn't an Amiga
static bool sixty, toldNtsc;   // as the frontend was last told: the lines, and the clock
static unsigned pictureHeight(void) { return sixty ? 2 * 240 : AMI_HEIGHT; }

// --- Input

// Controller 1's buttons with a key of their own, until the player picks another
static const struct {
	unsigned id;
	const char* option;
	int key;
} buttons[] = {
	{ RETRO_DEVICE_ID_JOYPAD_X, "arq_m68k_key_x", 0x40 }, { RETRO_DEVICE_ID_JOYPAD_Y, "arq_m68k_key_y", 0x44 },
	{ RETRO_DEVICE_ID_JOYPAD_START, "arq_m68k_key_start", 0x19 }, { RETRO_DEVICE_ID_JOYPAD_L, "arq_m68k_key_l", 0x50 },
	{ RETRO_DEVICE_ID_JOYPAD_R, "arq_m68k_key_r", 0x51 }, { RETRO_DEVICE_ID_JOYPAD_L3, "arq_m68k_key_l3", 0x45 },
	{ RETRO_DEVICE_ID_JOYPAD_R3, "arq_m68k_key_r3", 0x59 },
};
enum { BUTTONS = sizeof(buttons) / sizeof(*buttons) };
static int buttonKeys[BUTTONS];
static bool oskWanted = true, stickMouse = true, stickPad = true;
static int mouseSpeed = 100;

// The player's keyboard: each key where it is on the Amiga's. Help is F11, and the Amiga keys Page Up and Down too
static const struct KeysHeld heldKeys[] = {
	{ RETROK_1, 0x01, -1 }, { RETROK_2, 0x02, -1 }, { RETROK_3, 0x03, -1 }, { RETROK_4, 0x04, -1 }, { RETROK_5, 0x05, -1 },
	{ RETROK_6, 0x06, -1 }, { RETROK_7, 0x07, -1 }, { RETROK_8, 0x08, -1 }, { RETROK_9, 0x09, -1 }, { RETROK_0, 0x0A, -1 },
	{ RETROK_q, 0x10, -1 }, { RETROK_w, 0x11, -1 }, { RETROK_e, 0x12, -1 }, { RETROK_r, 0x13, -1 }, { RETROK_t, 0x14, -1 },
	{ RETROK_y, 0x15, -1 }, { RETROK_u, 0x16, -1 }, { RETROK_i, 0x17, -1 }, { RETROK_o, 0x18, -1 }, { RETROK_p, 0x19, -1 },
	{ RETROK_a, 0x20, -1 }, { RETROK_s, 0x21, -1 }, { RETROK_d, 0x22, -1 }, { RETROK_f, 0x23, -1 }, { RETROK_g, 0x24, -1 },
	{ RETROK_h, 0x25, -1 }, { RETROK_j, 0x26, -1 }, { RETROK_k, 0x27, -1 }, { RETROK_l, 0x28, -1 }, { RETROK_z, 0x31, -1 },
	{ RETROK_x, 0x32, -1 }, { RETROK_c, 0x33, -1 }, { RETROK_v, 0x34, -1 }, { RETROK_b, 0x35, -1 }, { RETROK_n, 0x36, -1 },
	{ RETROK_m, 0x37, -1 }, { RETROK_F1, 0x50, -1 }, { RETROK_F2, 0x51, -1 }, { RETROK_F3, 0x52, -1 }, { RETROK_F4, 0x53, -1 },
	{ RETROK_F5, 0x54, -1 }, { RETROK_F6, 0x55, -1 }, { RETROK_F7, 0x56, -1 }, { RETROK_F8, 0x57, -1 }, { RETROK_F9, 0x58, -1 },
	{ RETROK_F10, 0x59, -1 }, { RETROK_BACKQUOTE, 0x00, -1 }, { RETROK_MINUS, 0x0B, -1 }, { RETROK_EQUALS, 0x0C, -1 },
	{ RETROK_BACKSLASH, 0x0D, -1 }, { RETROK_LEFTBRACKET, 0x1A, -1 }, { RETROK_RIGHTBRACKET, 0x1B, -1 },
	{ RETROK_SEMICOLON, 0x29, -1 }, { RETROK_QUOTE, 0x2A, -1 }, { RETROK_LESS, 0x30, -1 }, { RETROK_OEM_102, 0x30, -1 },
	{ RETROK_COMMA, 0x38, -1 }, { RETROK_PERIOD, 0x39, -1 }, { RETROK_SLASH, 0x3A, -1 }, { RETROK_SPACE, 0x40, -1 },
	{ RETROK_BACKSPACE, 0x41, -1 }, { RETROK_TAB, 0x42, -1 }, { RETROK_RETURN, 0x44, -1 }, { RETROK_ESCAPE, 0x45, -1 },
	{ RETROK_DELETE, 0x46, -1 }, { RETROK_UP, 0x4C, -1 }, { RETROK_DOWN, 0x4D, -1 }, { RETROK_RIGHT, 0x4E, -1 },
	{ RETROK_LEFT, 0x4F, -1 }, { RETROK_F11, 0x5F, -1 }, { RETROK_LSHIFT, 0x60, -1 }, { RETROK_RSHIFT, 0x61, -1 },
	{ RETROK_CAPSLOCK, 0x62, -1 }, { RETROK_LCTRL, 0x63, -1 }, { RETROK_RCTRL, 0x63, -1 }, { RETROK_LALT, 0x64, -1 },
	{ RETROK_RALT, 0x65, -1 }, { RETROK_LSUPER, 0x66, -1 }, { RETROK_RSUPER, 0x67, -1 }, { RETROK_PAGEUP, 0x66, -1 },
	{ RETROK_PAGEDOWN, 0x67, -1 }, { RETROK_INSERT, 0x67, -1 }, { RETROK_KP0, 0x0F, -1 }, { RETROK_KP1, 0x1D, -1 },
	{ RETROK_KP2, 0x1E, -1 }, { RETROK_KP3, 0x1F, -1 }, { RETROK_KP4, 0x2D, -1 }, { RETROK_KP5, 0x2E, -1 },
	{ RETROK_KP6, 0x2F, -1 }, { RETROK_KP_PERIOD, 0x3C, -1 }, { RETROK_KP7, 0x3D, -1 }, { RETROK_KP8, 0x3E, -1 },
	{ RETROK_KP9, 0x3F, -1 }, { RETROK_KP_ENTER, 0x43, -1 }, { RETROK_KP_MINUS, 0x4A, -1 }, { RETROK_KP_DIVIDE, 0x5C, -1 },
	{ RETROK_KP_MULTIPLY, 0x5D, -1 }, { RETROK_KP_PLUS, 0x5E, -1 },
	{ RETROK_UNKNOWN, -1, -1 },
};

// The keyboard on the screen, and its number pad
static const struct OskKey keyboardKeys[] = {
	{ "ESC", 0, 0, 3, 0, 0x45 }, { "F1", 0, 3, 3, 0, 0x50 }, { "F2", 0, 6, 3, 0, 0x51 },
	{ "F3", 0, 9, 3, 0, 0x52 }, { "F4", 0, 12, 3, 0, 0x53 }, { "F5", 0, 15, 3, 0, 0x54 },
	{ "F6", 0, 18, 3, 0, 0x55 }, { "F7", 0, 21, 3, 0, 0x56 }, { "F8", 0, 24, 3, 0, 0x57 },
	{ "F9", 0, 27, 3, 0, 0x58 }, { "F10", 0, 30, 4, 0, 0x59 }, { "`\n\4", 1, 0, 2, 0, 0x00 },
	{ "1\n!", 1, 2, 2, 0, 0x01 }, { "2\n@", 1, 4, 2, 0, 0x02 }, { "3\n#", 1, 6, 2, 0, 0x03 }, { "4\n$", 1, 8, 2, 0, 0x04 },
	{ "5\n%", 1, 10, 2, 0, 0x05 }, { "6\n\3", 1, 12, 2, 0, 0x06 }, { "7\n&", 1, 14, 2, 0, 0x07 },
	{ "8\n*", 1, 16, 2, 0, 0x08 }, { "9\n(", 1, 18, 2, 0, 0x09 }, { "0\n)", 1, 20, 2, 0, 0x0A },
	{ "-\n_", 1, 22, 2, 0, 0x0B }, { "=\n+", 1, 24, 2, 0, 0x0C }, { "\\\n|", 1, 26, 2, 0, 0x0D },
	{ "BS", 1, 28, 3, 0, 0x41 }, { "DEL", 1, 31, 3, 0, 0x46 }, { "TAB", 2, 0, 3, 0, 0x42 },
	{ "Q", 2, 3, 2, 0, 0x10 }, { "W", 2, 5, 2, 0, 0x11 }, { "E", 2, 7, 2, 0, 0x12 }, { "R", 2, 9, 2, 0, 0x13 },
	{ "T", 2, 11, 2, 0, 0x14 }, { "Y", 2, 13, 2, 0, 0x15 }, { "U", 2, 15, 2, 0, 0x16 },
	{ "I", 2, 17, 2, 0, 0x17 }, { "O", 2, 19, 2, 0, 0x18 }, { "P", 2, 21, 2, 0, 0x19 },
	{ "[\n\5", 2, 23, 2, 0, 0x1A }, { "]\n\6", 2, 25, 2, 0, 0x1B }, { "RETURN", 2, 27, 7, 0, 0x44 },
	{ "CTRL", 3, 0, 4, 0, 0x63 }, { "A", 3, 4, 2, 0, 0x20 }, { "S", 3, 6, 2, 0, 0x21 }, { "D", 3, 8, 2, 0, 0x22 },
	{ "F", 3, 10, 2, 0, 0x23 }, { "G", 3, 12, 2, 0, 0x24 }, { "H", 3, 14, 2, 0, 0x25 },
	{ "J", 3, 16, 2, 0, 0x26 }, { "K", 3, 18, 2, 0, 0x27 }, { "L", 3, 20, 2, 0, 0x28 },
	{ ";\n:", 3, 22, 2, 0, 0x29 }, { "'\n\"", 3, 24, 2, 0, 0x2A }, { "CAPS", 3, 26, 4, 0, 0x62 },
	{ "HELP", 3, 30, 4, 0, 0x5F }, { "SHIFT\n\1", 4, 0, 5, 0, 0x60 }, { "Z", 4, 5, 2, 0, 0x31 },
	{ "X", 4, 7, 2, 0, 0x32 }, { "C", 4, 9, 2, 0, 0x33 }, { "V", 4, 11, 2, 0, 0x34 }, { "B", 4, 13, 2, 0, 0x35 },
	{ "N", 4, 15, 2, 0, 0x36 }, { "M", 4, 17, 2, 0, 0x37 }, { ",\n<", 4, 19, 2, 0, 0x38 },
	{ ".\n>", 4, 21, 2, 0, 0x39 }, { "/\n?", 4, 23, 2, 0, 0x3A }, { "SHIFT\n\1", 4, 25, 3, 0, 0x61 },
	{ "^", 4, 28, 2, 0, 0x4C }, { "ALT", 5, 0, 3, 0, 0x64 }, { "AMIGA", 5, 3, 5, 0, 0x66 },
	{ "SPACE", 5, 8, 10, 0, 0x40 }, { "AMIGA", 5, 18, 5, 0, 0x67 }, { "ALT", 5, 23, 3, 0, 0x65 },
	{ "{", 5, 26, 2, 0, 0x4F }, { "~", 5, 28, 2, 0, 0x4D }, { "}", 5, 30, 2, 0, 0x4E },
};
static const struct OskKey numberKeys[] = {
	{ "(", 0, 0, 3, 0, 0x5A }, { ")", 0, 3, 3, 0, 0x5B }, { "/", 0, 6, 3, 0, 0x5C }, { "*", 0, 9, 3, 0, 0x5D },
	{ "7", 1, 0, 3, 0, 0x3D }, { "8", 1, 3, 3, 0, 0x3E }, { "9", 1, 6, 3, 0, 0x3F }, { "-", 1, 9, 3, 0, 0x4A },
	{ "4", 2, 0, 3, 0, 0x2D }, { "5", 2, 3, 3, 0, 0x2E }, { "6", 2, 6, 3, 0, 0x2F }, { "+", 2, 9, 3, 0, 0x5E },
	{ "1", 3, 0, 3, 0, 0x1D }, { "2", 3, 3, 3, 0, 0x1E }, { "3", 3, 6, 3, 0, 0x1F }, { "ENT", 3, 9, 3, 0, 0x43 },
	{ "0", 4, 0, 3, 0, 0x0F }, { ".", 4, 3, 3, 0, 0x3C },
};
static const struct OskPage keyboardPage = { "KEYBOARD", keyboardKeys, sizeof(keyboardKeys) / sizeof(*keyboardKeys), "BS", "RETURN" };
static const struct OskPage numberPage = { "NUMBER PAD", numberKeys, sizeof(numberKeys) / sizeof(*numberKeys), NULL, "ENT" };

static const struct {
	unsigned id;
	uint8_t line;
	const char* name;
} stick[] = {
	{ RETRO_DEVICE_ID_JOYPAD_UP, AMI_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, AMI_DOWN, "Down" },
	{ RETRO_DEVICE_ID_JOYPAD_LEFT, AMI_LEFT, "Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, AMI_RIGHT, "Right" },
	{ RETRO_DEVICE_ID_JOYPAD_A, AMI_FIRE, "Fire" }, { RETRO_DEVICE_ID_JOYPAD_B, AMI_SECOND, "Fire 2" },
};
enum { STICK = sizeof(stick) / sizeof(*stick) };
// A CD32 pad's
static const struct {
	unsigned id;
	uint8_t button;
	const char* name;
} padButtons[] = {
	{ RETRO_DEVICE_ID_JOYPAD_X, AMI_YELLOW, "Yellow Button" }, { RETRO_DEVICE_ID_JOYPAD_Y, AMI_GREEN, "Green Button" },
	{ RETRO_DEVICE_ID_JOYPAD_R, AMI_FORWARD, "Right Shoulder (Forward)" }, { RETRO_DEVICE_ID_JOYPAD_L, AMI_REVERSE, "Left Shoulder (Reverse)" },
	{ RETRO_DEVICE_ID_JOYPAD_START, AMI_PLAY, "Play/Pause" },
};
enum { PAD_BUTTONS = sizeof(padButtons) / sizeof(*padButtons) };
// The Jaguar's, for the STE: which of its four rows, and the row's bit
static const struct {
	uint8_t id, row, line;
	const char* name;
} jaguarButtons[] = {
	{ RETRO_DEVICE_ID_JOYPAD_UP, 0, 1, NULL }, { RETRO_DEVICE_ID_JOYPAD_DOWN, 0, 2, NULL },
	{ RETRO_DEVICE_ID_JOYPAD_LEFT, 0, 4, NULL }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, 0, 8, NULL },
	{ RETRO_DEVICE_ID_JOYPAD_A, 0, 0x20, "A" }, { RETRO_DEVICE_ID_JOYPAD_B, 1, 0x20, "B" }, { RETRO_DEVICE_ID_JOYPAD_Y, 2, 0x20, "C" },
	{ RETRO_DEVICE_ID_JOYPAD_X, 3, 0x20, "Option" }, { RETRO_DEVICE_ID_JOYPAD_START, 0, 0x10, "Pause" },
	{ RETRO_DEVICE_ID_JOYPAD_L, 1, 1, "*" }, { RETRO_DEVICE_ID_JOYPAD_R, 3, 1, "#" }, { RETRO_DEVICE_ID_JOYPAD_L3, 2, 1, "0" },
};
enum { JAGUAR_BUTTONS = sizeof(jaguarButtons) / sizeof(*jaguarButtons) };
static bool jaguarPads, paddles, lightGun;   // chosen, and the machine has their ports

static bool padHas(unsigned id) {
	for (int i = 0; jaguarPads && i < JAGUAR_BUTTONS; i++) {
		if (jaguarButtons[i].id == id) {
			return true;
		}
	}
	for (int i = 0; i < PAD_BUTTONS; i++) {
		if (ami.input.pads && padButtons[i].id == id) {
			return true;
		}
	}
	return false;
}

static void giveDescriptors(void) {
	const struct OskPage* const pages[] = { other ? other->page : &keyboardPage, &numberPage };
	oskUse(pages, oskWanted ? 2 : 0);
	static struct retro_input_descriptor d[2 * STICK + 2 * PAD_BUTTONS + 2 * JAGUAR_BUTTONS + BUTTONS + 10];
	static char names[BUTTONS][24];
	unsigned n = 0;
	for (unsigned port = 0; port < 2; port++) {
		for (int i = 0; i < STICK; i++) {
			if ((jaguarPads && stick[i].line >= AMI_FIRE) || (!other && paddles && stick[i].line < AMI_FIRE)) {
				continue;
			}
			d[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, stick[i].id,
				other && stick[i].line == AMI_FIRE ? other->buttons[0] : other && stick[i].line == AMI_SECOND ? other->buttons[1] : !ami.input.pads ? stick[i].name : stick[i].line == AMI_FIRE ? "Red Button" : stick[i].line == AMI_SECOND ? "Blue Button" : stick[i].name };
		}
		for (int i = 0; jaguarPads && i < JAGUAR_BUTTONS; i++) {
			if (jaguarButtons[i].name) {
				d[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, jaguarButtons[i].id, jaguarButtons[i].name };
			}
		}
		for (int i = 0; ami.input.pads && i < PAD_BUTTONS; i++) {
			d[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, padButtons[i].id, padButtons[i].name };
		}
		if (stickPad || paddles) {
			d[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, paddles ? "X Paddle" : "Left / Right" };
			d[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y, paddles ? "Y Paddle" : "Up / Down" };
		}
	}
	for (int i = 0; i < BUTTONS; i++) {
		for (const struct KeysName* k = keyNames; k->name; k++) {
			if (k->key == buttonKeys[i] && !padHas(buttons[i].id)) {
				snprintf(names[i], sizeof(names[i]), "Key: %s", k->name);
				d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, buttons[i].id, names[i] };
			}
		}
	}
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2, "Left Mouse Button" };
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2, "Right Mouse Button" };
	if (stickMouse) {
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Mouse X" };
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Mouse Y" };
	}
	if (oskHas()) {
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "On-Screen Keyboard" };
	}
	d[n] = (struct retro_input_descriptor) { 0 };
	environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, d);
}

static void readOptions(void) {
	optionsRefresh(environ_cb);
	ami.input.port = optionIs(environ_cb, "arq_m68k_port1", "mouse") ? AMI_PORT_MOUSE :
		optionIs(environ_cb, "arq_m68k_port1", "joystick") ? AMI_PORT_JOYSTICK : AMI_PORT_AUTO;
	jaguarPads = other && other->extraPorts && other->extraPorts() && optionIs(environ_cb, "arq_m68k_pads", "jaguar");
	paddles = (!other || (other->extraPorts && other->extraPorts())) && optionIs(environ_cb, "arq_m68k_pads", "paddles");
	lightGun = other && other->extraPorts && other->extraPorts() && optionIs(environ_cb, "arq_m68k_pads", "gun");
	ami.input.pads = !other && (optionIs(environ_cb, "arq_m68k_pads", "cd32") || (ami.model == AMI_CD32 && !optionIs(environ_cb, "arq_m68k_pads", "joystick")));
	stickMouse = !optionIs(environ_cb, "arq_m68k_mouse_stick", "disabled");
	stickPad = !optionIs(environ_cb, "arq_m68k_left_stick_dpad", "disabled");
	oskWanted = !optionIs(environ_cb, "arq_m68k_osk", "disabled");
	oskPadThumbs(optionIs(environ_cb, "arq_m68k_osk_thumbs", "buttons"));
	oskAtTop(optionIs(environ_cb, "arq_m68k_osk_place", "top"));
	oskTypeWith(optionIs(environ_cb, "arq_m68k_osk_type", "l_r") ? OSK_TYPE_L_R :
		optionIs(environ_cb, "arq_m68k_osk_type", "l2_r2") ? OSK_TYPE_L2_R2 : OSK_TYPE_AUTO);
	const char* const opacity = optionValue(environ_cb, "arq_m68k_osk_opacity");
	oskOpacity(opacity && atoi(opacity) > 0 ? (unsigned) atoi(opacity) : 50);
	const char* const speed = optionValue(environ_cb, "arq_m68k_mouse_speed");
	mouseSpeed = speed && atoi(speed) > 0 ? atoi(speed) : 100;
	for (int i = 0; i < BUTTONS; i++) {
		buttonKeys[i] = keysOption(environ_cb, buttons[i].option, keyNames, buttons[i].key);
	}
	giveDescriptors();
}

static struct Held held;   // the same, for the other computers
static void press(int key) { ami.input.keys[key >> 3] |= (uint8_t) (1u << (key & 7)); }
static void pressOsk(const struct OskKey* key) { press((int) key->code); }

// A move at the speed asked for; the smallest still moves it
static int atSpeed(int move) {
	int const v = move * mouseSpeed / 100;
	return v ? v : (move > 0) - (move < 0);
}

// The stick's, up to 10 counts a frame: finer near the middle
static int stickMove(unsigned axis) {
	int const v = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, axis) / 328;   // to 100
	int const past = v > 15 ? v - 15 : v < -15 ? v + 15 : 0;
	return past ? past * abs(past) * 10 / (85 * 85) + (past > 0 ? 1 : -1) : 0;
}

static void readInput(void) {
	memset(ami.input.keys, 0, sizeof(ami.input.keys));
	keysRead(input_state_cb, heldKeys, press);
	bool pads[2][16];
	for (unsigned port = 0; port < 2; port++) {
		unsigned const pushed = stickPad && !paddles ? stickDpadHeld(input_state_cb, port) : 0;
		for (unsigned id = 0; id < 16; id++) {
			pads[port][id] = input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, id) || (pushed >> id & 1);
		}
	}
	if (oskHas()) {
		oskUpdate(oskButtons(input_state_cb, 0, pads[0][RETRO_DEVICE_ID_JOYPAD_SELECT]));
		oskForEachDown(pressOsk);
	}
	if (oskTakesPad()) {
		memset(pads[0], 0, sizeof(pads[0]));
	}
	memcpy(held.pads, pads, sizeof(pads));
	memset(held.jaguar, 0, sizeof(held.jaguar));
	for (int i = 0; jaguarPads && i < 2 * JAGUAR_BUTTONS; i++) {
		unsigned const port = (unsigned) i / JAGUAR_BUTTONS, b = (unsigned) i % JAGUAR_BUTTONS;
		held.jaguar[port][jaguarButtons[b].row] |= pads[port][jaguarButtons[b].id] ? jaguarButtons[b].line : 0;
	}
	held.paddles = ami.input.paddles = paddles;
	for (unsigned port = 0; paddles && port < 2; port++) {
		held.paddleButtons[port] = (uint8_t) (pads[port][RETRO_DEVICE_ID_JOYPAD_A] | pads[port][RETRO_DEVICE_ID_JOYPAD_B] << 1);
		for (unsigned axis = 0; axis < 2 && !(port == 0 && oskTakesPad()); axis++) {
			held.paddle[port][axis] = (uint8_t) ((input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, axis) + 32768) >> 8);
		}
	}
	held.gun = lightGun, held.gunSees = held.gunTrigger = false;
	if (lightGun && !oskTakesPad()) {
		// (A finger or the mouse, or else a gun of the frontend's own)
		bool const touched = input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED);
		bool const fires = input_state_cb(0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_TRIGGER);
		int const x = touched ? input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_X) : input_state_cb(0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_SCREEN_X);
		int const y = touched ? input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_Y) : input_state_cb(0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_SCREEN_Y);
		held.gunTrigger = touched || fires;
		held.gunSees = touched || (fires && !input_state_cb(0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN));
		held.gunX = (uint16_t) (x + 32768), held.gunY = (uint16_t) (y + 32768);
	}
	// Controller 1 is the joystick in port 2, and controller 2 the one in the mouse's
	for (unsigned port = 0; port < 2; port++) {
		uint8_t lines = 0;
		for (int i = 0; i < STICK; i++) {
			lines |= pads[port][stick[i].id] ? stick[i].line : 0;
		}
		ami.input.lines[!port] = !paddles ? lines : (uint8_t) ((held.paddleButtons[port] & 1 ? AMI_LEFT : 0) | (held.paddleButtons[port] & 2 ? AMI_RIGHT : 0));
		memcpy(ami.input.paddle[!port], held.paddle[port], sizeof(held.paddle[port]));
		ami.input.pad[!port] = 0;
		for (int i = 0; i < PAD_BUTTONS; i++) {
			ami.input.pad[!port] |= pads[port][padButtons[i].id] ? padButtons[i].button : 0;
		}
	}
	for (int i = 0; i < BUTTONS; i++) {
		if (buttonKeys[i] >= 0 && pads[0][buttons[i].id] && !padHas(buttons[i].id)) {
			press(buttonKeys[i]);
		}
	}
	// (A finger on the on-screen keyboard may come as the mouse too, and the light gun's does)
	bool const typed = lightGun || (oskTakesPad() && input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED));
	bool const left = pads[0][RETRO_DEVICE_ID_JOYPAD_R2] || (!typed && input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_LEFT));
	bool const right = pads[0][RETRO_DEVICE_ID_JOYPAD_L2] || (!typed && input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_RIGHT));
	bool const middle = !typed && input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_MIDDLE);
	ami.input.lines[0] |= (uint8_t) ((left ? AMI_FIRE : 0) | (right ? AMI_SECOND : 0) | (middle ? AMI_THIRD : 0));
	bool const byStick = stickMouse && !oskTakesPad();
	ami.input.mouseX = atSpeed((typed ? 0 : input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X)) + (byStick ? stickMove(RETRO_DEVICE_ID_ANALOG_X) : 0));
	ami.input.mouseY = atSpeed((typed ? 0 : input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_Y)) + (byStick ? stickMove(RETRO_DEVICE_ID_ANALOG_Y) : 0));
	memcpy(held.keys, ami.input.keys, sizeof(held.keys));
	held.mouseX = ami.input.mouseX, held.mouseY = ami.input.mouseY;
	held.left = left, held.right = right;
	held.mouse = ami.input.port == AMI_PORT_MOUSE, held.joystick = ami.input.port == AMI_PORT_JOYSTICK;
}

// The keyboard is drawn at half the picture's size each way, and only what it changes is put back
static void drawKeyboard(void) {
	enum { WIDTH = AMI_WIDTH / 2, HEIGHT = AMI_HEIGHT / 2 };
	static uint16_t small[WIDTH * HEIGHT], before[WIDTH * HEIGHT];
	memcpy(shown, ami.picture, sizeof(shown));
	unsigned const height = pictureHeight() / 2;
	for (unsigned y = 0; y < height; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			uint32_t const c = ami.picture[y * 2 * AMI_WIDTH + x * 2];
			small[y * WIDTH + x] = (uint16_t) ((c >> 8 & 0xF800) | (c >> 5 & 0x7E0) | (c >> 3 & 31));
		}
	}
	memcpy(before, small, sizeof(small));
	oskDraw(small, WIDTH, WIDTH, height);
	for (unsigned y = 0; y < height; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			uint32_t const c = small[y * WIDTH + x];
			if (c != before[y * WIDTH + x]) {
				uint32_t* const p = &shown[y * 2 * AMI_WIDTH + x * 2];
				p[0] = p[1] = p[AMI_WIDTH] = p[AMI_WIDTH + 1] = (c >> 11) * 255 / 31 << 16 | (c >> 5 & 63) * 255 / 63 << 8 | (c & 31) * 255 / 31;
			}
		}
	}
}

// --- The frontend

void retro_set_environment(retro_environment_t cb) {
	environ_cb = cb;
	bool noGame = true;  // (a computer starts without a disk)
	cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &noGame);
	arqVfsSetup(cb);
	// (A CD isn't read into memory, and RetroArch 1.22.2 extracts archives despite block_extract unless it's asked for their path)
	static const struct retro_system_content_info_override whole[] = { { CD_IMAGES "|zip|7z", true, false }, { NULL, false, false } };
	cb(RETRO_ENVIRONMENT_SET_CONTENT_INFO_OVERRIDE, (void*) whole);
	cdsOthers(ARCHIVED);
	keysOptions(optionDefinitions, "arq_m68k_key_", keyNames);
	optionsGive(cb, &options);
	struct retro_log_callback log;
	logger = cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log) ? log.log : NULL;
}

void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
void retro_set_audio_sample(retro_audio_sample_t cb) { (void) cb; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }
void retro_init(void) {}
void retro_deinit(void) { amiEnd(); }
unsigned retro_api_version(void) { return RETRO_API_VERSION; }
void retro_set_controller_port_device(unsigned port, unsigned device) { (void) port, (void) device; }

void retro_get_system_info(struct retro_system_info* info) {
	memset(info, 0, sizeof(*info));
	info->library_name = "arqM68K";
	info->library_version = "0.1";
	info->valid_extensions = GAME_FILES;
	info->need_fullpath = false;
	info->block_extract = true;   // (a CD's files belong together)
}

void retro_get_system_av_info(struct retro_system_av_info* info) {
	memset(info, 0, sizeof(*info));
	if (other) {
		other->info(info);
		return;
	}
	info->geometry.base_width = info->geometry.max_width = AMI_WIDTH;
	info->geometry.base_height = pictureHeight();
	info->geometry.max_height = AMI_HEIGHT;
	// A high-resolution dot is 14.1876 MHz (14.31818 in NTSC); square ones are 14.75 and 12.2727
	double const dot = sixty ? 12.2727 / 14.31818 : 14.75 / 14.18758;
	info->geometry.aspect_ratio = (float) (AMI_WIDTH * dot / pictureHeight());
	info->timing.fps = amiFps(&ami);
	info->timing.sample_rate = AMI_SOUND_HZ;
}

unsigned retro_get_region(void) { return (other ? other->sixty() : sixty) ? RETRO_REGION_NTSC : RETRO_REGION_PAL; }

// A program can change the ECS's between 50 and 60 Hz
static void tellSpeed(void) {
	if (sixty != chipsSixty(&ami) || toldNtsc != ami.ntsc) {
		sixty = chipsSixty(&ami);
		toldNtsc = ami.ntsc;
		struct retro_system_av_info info;
		retro_get_system_av_info(&info);
		environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &info);
	}
}

static void hardFrame(void);

// The other computers' frame, with the input as readInput left it
static void otherFrame(void) {
	static unsigned told;
	other->run(&held);
	size_t frames;
	const int16_t* const sound = other->sound(&frames);
	disksFrame(other->turning());
	if (told != other->timing()) {
		told = other->timing();
		struct retro_system_av_info info;
		retro_get_system_av_info(&info);
		environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &info);
	}
	audio_batch_cb(sound, frames);
	unsigned width, height, stride;
	const uint32_t* picture = other->picture(&width, &height, &stride);
	if (oskOpen()) {
		// (Drawn at half its size where that leaves room for it)
		enum { WIDTH = 1024, HEIGHT = 1024 };
		static uint16_t small[WIDTH / 2 * (HEIGHT / 2)], before[WIDTH / 2 * (HEIGHT / 2)];
		static uint32_t over[WIDTH * HEIGHT];
		unsigned const tall = height > 280 ? 2 : 1, wide = width > 400 ? 2 : 1, w = width / wide, h = height / tall;
		for (unsigned y = 0; y < h; y++) {
			for (unsigned x = 0; x < w; x++) {
				uint32_t const c = picture[y * tall * stride + x * wide];
				small[y * w + x] = (uint16_t) ((c >> 8 & 0xF800) | (c >> 5 & 0x7E0) | (c >> 3 & 31));
			}
		}
		memcpy(before, small, sizeof(small));
		oskDraw(small, w, w, h);
		memcpy(over, picture, (size_t) stride * height * sizeof(uint32_t));
		for (unsigned y = 0; y < h * tall; y++) {
			for (unsigned x = 0; x < w * wide; x++) {
				uint32_t const c = small[y / tall * w + x / wide];
				if (c != before[y / tall * w + x / wide]) {
					over[y * stride + x] = (c >> 11) * 255 / 31 << 16 | (c >> 5 & 63) * 255 / 63 << 8 | (c & 31) * 255 / 31;
				}
			}
		}
		picture = over;
	}
	video_cb(picture, width, height, stride * sizeof(uint32_t));
}

void retro_run(void) {
	input_poll_cb();
	bool updated = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
		readOptions();
	}
	readInput();
	if (other) {
		otherFrame();
		return;
	}
	amiRunFrame(&ami);
	tellSpeed();
	bool turning = false;
	for (int i = 0; i < ami.drives; i++) {
		turning |= ami.m.chips.drive[i].motor;
	}
	disksFrame(turning);
	if (ami.hard) {
		hardFrame();
	}
	audio_batch_cb(ami.samples, (size_t) ami.soundFrames);
	if (oskOpen()) {
		drawKeyboard();
	}
	video_cb(oskOpen() ? shown : ami.picture, AMI_WIDTH, pictureHeight(), AMI_WIDTH * sizeof(uint32_t));
}

// --- The Kickstart, by its CRC-32 whatever the file is called

static bool useExtended(const char* path, uint32_t crc) {
	size_t size = 0;
	uint8_t* const data = arqReadFile(path, &size);
	bool const good = data && (size == AMI_ROM_SIZE || size == AMI_ROM_SIZE / 2) && amiRomCrc(data, size) == crc && amiSetExtended(&ami, data, size);
	free(data);
	return good;
}

static bool useRom(const char* path, uint32_t crc) {
	size_t size = 0;
	uint8_t* const data = arqReadFile(path, &size);
	bool const good = data && (size == AMI_ROM_SIZE || size == AMI_ROM_SIZE / 2) && amiRomCrc(data, size) == crc && amiSetRom(&ami, data, size);
	free(data);
	if (good && logger) {
		logger(RETRO_LOG_INFO, "arqM68K: Kickstart %s\n", path);
	}
	return good;
}

// What each machine's first choice is usually called, for the message when none is there
static const char* const romNames[AMI_MODELS] = {
	[AMI_A500] = "Kickstart 1.3 (kick34005.A500)",
	[AMI_A500PLUS] = "Kickstart 2.04 (kick37175.A500)",
	[AMI_A600] = "Kickstart 2.05 (kick37350.A600)",
	[AMI_A1200] = "Kickstart 3.1 (kick40068.A1200)",
	[AMI_CDTV] = "Kickstart 1.3 (kick34005.A500)",
	[AMI_CD32] = "Kickstart 3.1 (kick40060.CD32)",
	[AMI_A4000] = "Kickstart 3.1 (kick40068.A4000)",
	[AMI_A3000] = "Kickstart 3.1 (kick40068.A3000)",
};

// --- The other computers

static struct ArqDisk* looked;
static void putLooked(struct ArqDisk* disk, unsigned side) { (void) side; looked = disk; }
static int64_t playersTime(void);

static bool look(const struct retro_game_info* game, const struct Computer* computer) {
	struct DisksGame const how = { .extensions = DISK_EXTENSIONS, .cylinders = ARQ_DISK_CYLINDERS, .heads = 2, .insert = putLooked, .kind = computer->disks };
	looked = NULL;
	return disksOpen(environ_cb, logger, game, &how) && looked;
}

// The hard disk a game is, or the one of this number, from 0, that its playlist has beside the floppies: false if there's none
static bool hardIn(const struct retro_game_info* game, unsigned which, char* path, size_t size) {
	path[0] = 0;
	if (!game || !game->path) {
		return false;
	}
	if (arqHasExtension(game->path, "hdf")) {
		if (which) {
			return false;
		}
		snprintf(path, size, "%s", game->path);
	} else if (arqHasExtension(game->path, "m3u")) {
		size_t length = 0;
		char* const list = (char*) arqReadFile(game->path, &length);
		for (char* line = list; line && *line && !path[0];) {
			size_t const n = strcspn(line, "\r\n");
			char* const next = line + n + (line[n] != 0);
			line[n] = 0;
			line += !strncmp(line, "\xEF\xBB\xBF", 3) ? 3 : 0;
			line[strcspn(line, "|")] = 0;
			if (*line != '#' && arqHasExtension(line, "hdf") && !which--) {
				int const folder = path_is_absolute(line) ? 0 : (int) (path_basename(game->path) - game->path);
				int const whole = snprintf(path, size, "%.*s%s", folder, game->path, line);
				path[0] = whole > 0 && (size_t) whole < size ? path[0] : 0;
			}
			line = next;
		}
		free(list);
	}
	return path[0];
}

// Which a game's disk is for, or was asked for with one that doesn't say, or with none: NULL for an Amiga
static const struct Computer* computerFor(const struct retro_game_info* game) {
	bool const asked = optionIs(environ_cb, "arq_m68k_model", "st"), askedSharp = optionIs(environ_cb, "arq_m68k_model", "x68000");
	if (!game || !game->path || arqHasExtension(game->path, "lha") || cdsIs(game->path)) {
		return game ? NULL : asked ? &atari : askedSharp ? &sharp : NULL;
	}
	char hard[4096];
	if (hardIn(game, 0, hard, sizeof(hard))) {
		uint8_t start[2048];
		size_t size = 0;
		if (game->data && arqHasExtension(game->path, "hdf")) {   // (one in an archive has no file to open)
			size = game->size < sizeof(start) ? game->size : sizeof(start);
			memcpy(start, game->data, size);
		} else {
			FILE* const f = fopen(hard, "rb");
			size = f ? fread(start, 1, sizeof(start), f) : 0;
			if (f) {
				fclose(f);
			}
		}
		return !sharp.itsHard(start, size) && atari.itsHard(start, size) ? &atari : &sharp;
	}
	const struct Computer* found = NULL;
	if (look(game, &atari)) {
		unsigned const machines = arqDiskPlatforms(looked);
		enum ArqDiskKind const kind = arqDiskKind(looked);
		if (kind == ARQ_DISK_SECTORS || (kind != ARQ_DISK_ADF && kind != ARQ_DISK_D88 && (machines ? machines & 1u << ARQ_DISK_ATARI_ST && (asked || !(machines & 1u << ARQ_DISK_AMIGA)) : asked))) {
			atari.look(environ_cb, looked, game->path);
			found = &atari;
		}
	}
	disksForget();
	if (!found) {
		found = look(game, &sharp) && arqDiskKind(looked) == ARQ_DISK_D88 ? &sharp : NULL;
		disksForget();
	}
	return found;
}

static void putOther(struct ArqDisk* disk, unsigned side) { (void) side; other->insert(0, disk); }
static void putMoreOther(unsigned drive, struct ArqDisk* disk) { other->insert(drive, disk); }

static bool loadOther(const struct retro_game_info* game) {
	if (!other->start(environ_cb, logger, playersTime())) {
		other = NULL;
		return false;
	}
	char hard[4096];
	bool const alone = game && game->path && arqHasExtension(game->path, "hdf");
	struct retro_game_info const beside = { .path = hard };
	unsigned hards = 0;
	for (; hards < other->hards && hardIn(game, hards, hard, sizeof(hard)); hards++) {
		if (!other->hard(environ_cb, logger, alone ? game : &beside, hards)) {
			other->stop();
			other = NULL;
			return false;
		}
	}
	size_t blankSize;
	const uint8_t* const blank = other->blank(&blankSize);
	struct DisksGame const how = { .extensions = DISK_EXTENSIONS, .cylinders = ARQ_DISK_CYLINDERS, .heads = 2, .insert = putOther, .kind = other->disks,
		.blank = blank, .blankSize = blankSize, .more = other->drives(environ_cb) - 1, .insertMore = putMoreOther, .others = "hdf" };
	if (game && !alone && !disksOpen(environ_cb, logger, game, &how) && !hards) {
		arqLoadError(environ_cb, logger, "arqM68K", "this isn't %s disk it can read", other->disk);
		other->stop();
		other = NULL;
		return false;
	}
	loaded = true;
	readOptions();
	bool no = false;
	environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &no);
	return true;
}

typedef bool (*UseRom)(const char* path, uint32_t crc);
static bool findRom(const uint32_t* first, UseRom use);

// The CRC-32 of each disk looked at, to have the first's: the disk the game starts with
static struct { const struct ArqDisk* disk; uint32_t crc; } prints[DISKS_MOST + 1];
static unsigned printCount;
static struct ArqDisk* openPrinted(const uint8_t* data, size_t size, const char* name) {
	(void) name;
	struct ArqDisk* const disk = arqDiskOpen(data, size);
	if (disk && printCount < sizeof(prints) / sizeof(*prints)) {
		prints[printCount].disk = disk;
		prints[printCount++].crc = (uint32_t) crc32(crc32(0, NULL, 0), data, (uInt) size);
	}
	return disk;
}
// What the loaded floppy or hard-disk game needs, for the options that are left at Auto
static struct Machine needs;

// (A frontend without core options gives no value)
static bool automatic(const char* key) {
	struct retro_variable v = { key, NULL };
	return !environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &v) || !v.value || !strcmp(v.value, "auto");
}

static void lookUp(const struct retro_game_info* game) {
	static const struct DisksKind printed = { openPrinted, arqDiskClose, arqDiskChanged, arqDiskChangesSize, arqDiskChangesMost, arqDiskChangesSave, arqDiskChangesLoad };
	struct DisksGame const how = { .extensions = DISK_EXTENSIONS, .cylinders = ARQ_DISK_CYLINDERS, .heads = 2, .insert = putLooked, .kind = &printed, .starts = diskStarts };
	printCount = 0;
	looked = NULL;
	if (disksOpen(environ_cb, logger, game, &how)) {
		for (unsigned i = 0; i < printCount; i++) {
			needs = prints[i].disk == looked ? machineFor(prints[i].crc) : needs;
		}
	}
	disksForget();
}

static void lookUpHard(const struct retro_game_info* game) {
	size_t size = game->size;
	uint8_t* const read = game->data ? NULL : arqReadFile(game->path, &size);
	const uint8_t* const archive = game->data ? game->data : read;
	needs = archive ? machineFor((uint32_t) crc32(crc32(0, NULL, 0), archive, (uInt) size)) : needs;
	free(read);
}

static void chooseModel(const struct retro_game_info* game) {
	bool const floppy = game && game->path && !arqHasExtension(game->path, "lha") && !cdsIs(game->path);
	needs = (struct Machine) { .model = AMI_A500 };
	if (floppy) {
		lookUp(game);
	} else if (game && game->path && arqHasExtension(game->path, "lha")) {
		lookUpHard(game);
	}
	enum AmiModel const model = (enum AmiModel) needs.model;
	if (model != AMI_A500 && !findRom(amiModels[model].roms, useRom)) {
		if (logger) {
			logger(RETRO_LOG_WARN, "arqM68K: this game needs the %s, whose %s isn't in the system folder\n", amiModels[model].name, romNames[model]);
		}
		needs = (struct Machine) { .model = AMI_A500 };
	}
	ami.model = automatic("arq_m68k_model") ? (enum AmiModel) needs.model : AMI_A500;
	for (int i = 0; i < AMI_MODELS; i++) {
		if (amiModels[i].ready && optionIs(environ_cb, "arq_m68k_model", amiModels[i].key)) {
			ami.model = (enum AmiModel) i;
		}
	}
	if (needs.crc && logger) {
		logger(RETRO_LOG_INFO, "arqM68K: a game known to need the %s%s%s\n", amiModels[needs.model].name,
			needs.unexpanded ? " without a memory expansion" : "", needs.ntsc ? " at 60 Hz" : "");
	}
}

static bool findRom(const uint32_t* first, UseRom use) {
	// The usual names first, which saves reading the whole folder
	static const char* const names[] = { "kick34005.A500", "kick33180.A500", "kick13.rom", "kick37175.A500", "kick40063.A600", "kick37350.A600",
		"kick40068.A1200", "kick39106.A1200", "kick40068.A4000", "kick39106.A4000", "kick40068.A3000", "kick40060.CD32", "kick40060.CD32.ext", "kick34005.CDTV" };
	const char* folder = NULL;
	if (!environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &folder) || !folder) {
		return false;
	}
	char path[4096];
	for (const uint32_t* crc = first; *crc; crc++) {
		for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
			snprintf(path, sizeof(path), "%s/%s", folder, names[i]);
			if (use(path, *crc)) {
				return true;
			}
		}
	}
	for (const uint32_t* crc = first; *crc; crc++) {
		DIR* const files = opendir(folder);
		bool found = false;
		for (const struct dirent* e; files && !found && (e = readdir(files));) {
			struct stat about;
			snprintf(path, sizeof(path), "%s/%s", folder, e->d_name);
			found = !stat(path, &about) && S_ISREG(about.st_mode) && (about.st_size == AMI_ROM_SIZE || about.st_size == AMI_ROM_SIZE / 2) &&
				use(path, *crc);
		}
		if (files) {
			closedir(files);
		}
		if (found) {
			return true;
		}
	}
	return false;
}

// --- Loading

static void putDisk(struct ArqDisk* disk, unsigned side) {
	(void) side;
	amiInsert(&ami, 0, disk);
}

static void putMore(unsigned drive, struct ArqDisk* disk) {
	amiInsert(&ami, (int) drive, disk);
}

// An empty disk as AmigaDOS formats it: 1760 blocks of 512 bytes, the root and the map of the free ones in the middle
static const uint8_t* blankDisk(void) {
	static uint8_t disk[BLANK_SIZE];
	uint8_t* const root = disk + 880 * 512;
	uint8_t* const map = disk + 881 * 512;
	memcpy(disk, "DOS", 4);
	memset(map, 0xFF, 512);
	#define PUT(p, v) do { uint32_t const n = v; (p)[0] = (uint8_t) (n >> 24); (p)[1] = (uint8_t) (n >> 16); (p)[2] = (uint8_t) (n >> 8); (p)[3] = (uint8_t) n; } while (0)
	memset(root, 0, 512);
	PUT(root, 2);
	PUT(root + 12, 72);
	PUT(root + 312, ~0u);
	PUT(root + 316, 881);
	memcpy(root + 432, "\4Save", 5);
	PUT(root + 508, 1);
	// A bit for each block from the third, 1 when it's free
	PUT(map, 0);
	for (unsigned n = 880; n < 882; n++) {
		unsigned const bit = n - 2;
		map[4 + bit / 32 * 4 + 3 - bit % 32 / 8] &= (uint8_t) ~(1u << (bit % 8));
	}
	for (unsigned bit = 1758; bit < 508 * 8; bit++) {
		map[4 + bit / 32 * 4 + 3 - bit % 32 / 8] &= (uint8_t) ~(1u << (bit % 8));
	}
	// Each block's longs, its checksum with them, add up to 0
	for (int b = 0; b < 2; b++) {
		uint8_t* const block = b ? map : root;
		uint32_t sum = 0;
		for (int i = 0; i < 512; i += 4) {
			sum += (uint32_t) block[i] << 24 | (uint32_t) block[i + 1] << 16 | (uint32_t) block[i + 2] << 8 | block[i + 3];
		}
		PUT(block + (b ? 0 : 20), 0 - sum);
	}
	#undef PUT
	return disk;
}

// The player's date and time, in seconds since 2000 began
static int64_t playersTime(void) {
	time_t const now = time(NULL);
	const struct tm* const t = localtime(&now);
	if (!t || t->tm_year < 100) {
		return 0;
	}
	int64_t const years = t->tm_year - 100;
	return (((365 * years + (years + 3) / 4 + t->tm_yday) * 24 + t->tm_hour) * 60 + t->tm_min) * 60 + (t->tm_sec < 60 ? t->tm_sec : 59);
}

// --- A hard-disk game, and the files it changes, which are kept in the save folder

bool keptPath(retro_environment_t environ, const char* game, const char* ending, char* path, size_t size) {
	const char* folder = NULL;
	path[0] = 0;
	if (!game || !environ(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder) || !folder) {
		return false;
	}
	size_t const whole = strlen(game);
	size_t name = 0;
	for (size_t i = 0; i < whole; i++) {
		name = game[i] == '/' || game[i] == '\\' ? i + 1 : name;
	}
	size_t end = whole;
	while (end > name && game[end] != '.') {
		end--;
	}
	end = end > name ? end : whole;
	int const length = snprintf(path, size, "%s/%.*s.%s", folder, (int) (end - name), game + name, ending);
	path[0] = length > 0 && (size_t) length < size ? path[0] : 0;
	return path[0];
}

bool keptWrite(retro_log_printf_t log, const char* path, const uint8_t* data, size_t size) {
	// (Beside the old one until it's whole)
	char fresh[4096 + 4];
	snprintf(fresh, sizeof(fresh), "%s.new", path);
	FILE* const f = fopen(fresh, "wb");
	bool good = f && fwrite(data, 1, size, f) == size;
	good = f && !fclose(f) && good;
	if (good) {
		#ifdef _WIN32
		remove(path);
		#endif
		good = !rename(fresh, path);
	}
	if (!good) {
		remove(fresh);
		if (log) {
			log(RETRO_LOG_ERROR, "arqM68K: can't write %s\n", path);
		}
	}
	return good;
}

static struct WhdGame whd;
static char hardPath[4096];
static uint8_t* hardKept;
static size_t hardKeptSize;
static uint32_t hardSeen, hardSaved;
static int hardQuiet;

static bool unexpanded(void) {
	return optionIs(environ_cb, "arq_m68k_expansion", "disabled") || (needs.unexpanded && automatic("arq_m68k_expansion"));
}

static bool ntsc(void) {
	return whd.region == WHD_NTSC || (whd.region == WHD_ANY && (optionIs(environ_cb, "arq_m68k_region", "ntsc") || (needs.ntsc && automatic("arq_m68k_region"))));
}

static uint8_t* systemFile(void* with, const char* name, size_t* size) { (void) with; return arqSystemFile(environ_cb, name, size); }

static void hardKeep(void) {
	hardSaved = ami.hardWrites;
	size_t size = 0;
	uint8_t* const now = whdSaves(&whd, &ami, &size);
	if (!now || !hardPath[0] || (size == hardKeptSize && !memcmp(now, hardKept, size))) {
		free(now);
		return;
	}
	keptWrite(logger, hardPath, now, size);
	free(hardKept);
	hardKept = now;
	hardKeptSize = size;
}

// Once a second has gone by without a write
static void hardFrame(void) {
	if (ami.hardWrites != hardSeen) {
		hardSeen = ami.hardWrites;
		hardQuiet = 0;
	} else if (ami.hardWrites != hardSaved && ++hardQuiet == 50) {
		hardKeep();
	}
}

static void hardClose(void) {
	if (ami.hard && ami.hardWrites != hardSaved) {
		hardKeep();
	}
	programsClose();
	amiHard(&ami, NULL, 0, NULL, 0);
	whdFree(&whd);
	free(hardKept);
	hardKept = NULL;
	hardKeptSize = 0;
}

static bool hardOpen(const struct retro_game_info* game) {
	if (keptPath(environ_cb, game->path, "hdsaves", hardPath, sizeof(hardPath))) {
		hardKept = arqReadFile(hardPath, &hardKeptSize);
	}
	size_t size = game->size;
	uint8_t* const read = game->data ? NULL : arqReadFile(game->path, &size);
	const uint8_t* const archive = game->data ? game->data : read;
	bool const good = archive && whdMake(&whd, archive, size, systemFile, NULL, hardKept, hardKept ? hardKeptSize : 0);
	free(read);
	if (!good) {
		arqLoadError(environ_cb, logger, "arqM68K", "%s", archive ? whd.problem : "the archive can't be read");
		free(hardKept);
		hardKept = NULL;
		hardKeptSize = 0;
		return false;
	}
	whdStart(&whd, &ami);
	programsOpen(environ_cb, &whd, retro_reset);
	hardSeen = hardSaved = ami.hardWrites;
	hardQuiet = 0;
	return true;
}

static uint32_t const BOARD_MOST = 8u << 20;   // an expansion board's

// A hard disk or a hard-disk game in an archive that came whole: its first, named archive#file as a frontend that looks inside names
// it. Floppies stay as they are, since a game may have several in there.
static const struct retro_game_info* insideArchive(const struct retro_game_info* game, struct retro_game_info* inner, void** data) {
	static char name[4096 + 512];
	if (!game || !game->path || (!arqHasExtension(game->path, "zip") && !arqHasExtension(game->path, "7z"))) {
		return game;
	}
	struct string_list* const list = file_archive_get_file_list(game->path, ARCHIVED);
	if (list && list->size && !disksIs(list->elems[0].data, DISK_EXTENSIONS)) {
		int64_t size = 0;
		snprintf(name, sizeof(name), "%s#%s", game->path, list->elems[0].data);
		if (file_archive_compressed_read(name, data, NULL, &size) && size > 0) {
			*inner = (struct retro_game_info) { .path = name, .data = *data, .size = (size_t) size };
			game = inner;
		}
	}
	if (list) {
		string_list_free(list);
	}
	return game;
}

static bool loadGame(const struct retro_game_info* game);

bool retro_load_game(const struct retro_game_info* game) {
	struct retro_game_info inner;
	void* data = NULL;
	bool const good = loadGame(insideArchive(game, &inner, &data));
	free(data);
	return good;
}

static bool loadGame(const struct retro_game_info* game) {
	enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
	if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
		return false;
	}
	optionsRefresh(environ_cb);
	other = computerFor(game);
	if (other) {
		return loadOther(game);
	}
	chooseModel(game);
	bool const cd = game && game->path && cdsIs(game->path);
	bool const hard = game && game->path && arqHasExtension(game->path, "lha");
	bool const chosen = ami.model == AMI_CDTV || ami.model == AMI_CD32;
	if (cd && !cdsOpen(environ_cb, logger, &ami, game->path)) {
		return false;
	}
	ami.model = hard && ami.model != AMI_A600 && !amiIsBig(&ami) ? AMI_A1200 : cd && !chosen ? cdsForCdtv() ? AMI_CDTV : AMI_CD32 : ami.model;
	// (Those with a CD have no floppy drive)
	ami.model = game && !cd && ami.model == AMI_CD32 ? AMI_A1200 : game && !cd && ami.model == AMI_CDTV ? AMI_A500 : ami.model;
	if (hard) {
		if (!hardOpen(game)) {
			return false;
		}
		// A game that asks for more than an A1200's expansion has, or has a file that wouldn't fit in it, gets the A4000,
		// when its Kickstart is there
		if (ami.model == AMI_A1200 && (uint64_t) whd.memory + whd.largest > BOARD_MOST - (BOARD_MOST >> 4) && findRom(amiModels[AMI_A4000].roms, useRom)) {
			ami.model = AMI_A4000;
		}
	}
	const char* const fast = optionValue(environ_cb, "arq_m68k_fast");
	ami.fastSize = !fast || !strcmp(fast, "auto") ? (hard && !needs.unexpanded ? 8u << 20 : 0) : (uint32_t) atoi(fast) << 20;
	if (amiIsBig(&ami)) {
		ami.fastSize = !fast || !strcmp(fast, "auto") ? (hard ? 16u << 20 : 4u << 20) : ami.fastSize;
	} else if (ami.fastSize > BOARD_MOST) {
		ami.fastSize = BOARD_MOST;   // (the most a board can have)
	}
	ami.drives = drives();
	ami.unexpanded = unexpanded();
	if (!findRom(amiModels[ami.model].roms, useRom)) {
		arqLoadError(environ_cb, logger, "arqM68K", "the %s's %s isn't in the system folder", amiModels[ami.model].name, romNames[ami.model]);
		hardClose();
		cdsClose();
		return false;
	}
	if (amiModels[ami.model].extended && !findRom((uint32_t[]) { amiModels[ami.model].extended, 0 }, useExtended)) {
		arqLoadError(environ_cb, logger, "arqM68K", "the %s's extended ROM (%s) isn't in the system folder", amiModels[ami.model].name,
			ami.model == AMI_CDTV ? "kick34005.CDTV" : "kick40060.CD32.ext");
		cdsClose();
		return false;
	}
	if (game && !cd && !hard) {
		struct DisksGame const how = { .extensions = DISK_EXTENSIONS, .cylinders = ARQ_DISK_CYLINDERS, .heads = 2, .insert = putDisk,
			.blank = blankDisk(), .blankSize = BLANK_SIZE,
			.more = (unsigned) ami.drives - 1, .insertMore = putMore, .starts = diskStarts };
		// (An .ipf that doesn't name its machine might be the Amiga's)
		bool const read = disksOpen(environ_cb, logger, game, &how) && ami.disks[0];
		enum ArqDiskKind const kind = read ? arqDiskKind(ami.disks[0]) : ARQ_DISK_SECTORS;
		unsigned const machines = read ? arqDiskPlatforms(ami.disks[0]) : 0;
		if ((kind != ARQ_DISK_ADF && kind != ARQ_DISK_IPF) || (machines && !(machines & 1u << ARQ_DISK_AMIGA))) {
			disksClose();
			arqLoadError(environ_cb, logger, "arqM68K", "this isn't an Amiga disk it can read");
			return false;
		}
	}
	ami.ntsc = ntsc();
	ami.startTime = playersTime();
	ami.alone = sysconf(_SC_NPROCESSORS_ONLN) < 2;
	amiPower(&ami);
	sixty = chipsSixty(&ami);
	toldNtsc = ami.ntsc;
	loaded = true;
	readOptions();
	bool yes = true;
	environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &yes);
	return true;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info* info, size_t num) {
	(void) type, (void) info, (void) num;
	return false;
}

void retro_unload_game(void) {
	hardClose();
	cdsClose();
	disksClose();
	if (other) {
		other->stop();
		other = NULL;
	}
	loaded = false;
}

void retro_reset(void) {
	if (other) {
		disksDrives(other->drives(environ_cb) - 1);
		other->reset();
		return;
	}
	ami.ntsc = ntsc();
	ami.drives = drives();
	ami.unexpanded = unexpanded();
	disksDrives((unsigned) ami.drives - 1);
	amiReset(&ami);
	tellSpeed();
}

static size_t machineStateSize(void) { return other ? other->stateSize() : amiStateSize(&ami); }
static size_t statePartsSize(void) { return machineStateSize() + OSK_STATE_SIZE + disksStateSize(); }

// An interlaced picture's lines come from two frames, so the Amiga's state has the picture too, last of all: all zero when it isn't
// interlaced. A state from before it did loads without: the lines of the other frame are then old ones for a frame.
static size_t statePictureSize(void) { return other ? 0 : sizeof(ami.picture); }
static bool interlaced(void) { return ami.m.chips.con0 & 4; }
size_t retro_serialize_size(void) { return loaded ? statePartsSize() + statePictureSize() : 0; }

bool retro_serialize(void* data, size_t size) {
	if (!loaded || size < retro_serialize_size() || !(other ? other->save(data) : amiSaveState(&ami, data))) {
		return false;
	}
	oskSave((uint8_t*) data + machineStateSize());
	if (!other && interlaced()) {
		memcpy((uint8_t*) data + statePartsSize(), ami.picture, sizeof(ami.picture));
	} else {
		memset((uint8_t*) data + statePartsSize(), 0, statePictureSize());
	}
	return disksSave((uint8_t*) data + machineStateSize() + OSK_STATE_SIZE);
}

bool retro_unserialize(const void* data, size_t size) {
	// (The disks first: the machine's part has a place on the one that's in)
	if (!loaded || size < statePartsSize() ||
		!disksLoad((const uint8_t*) data + machineStateSize() + OSK_STATE_SIZE, disksStateSize()) || !(other ? other->load(data, machineStateSize()) : amiLoadState(&ami, data, machineStateSize()))) {
		return false;
	}
	oskLoad((const uint8_t*) data + machineStateSize(), OSK_STATE_SIZE);
	if (!other && interlaced() && size >= retro_serialize_size()) {
		memcpy(ami.picture, (const uint8_t*) data + statePartsSize(), sizeof(ami.picture));
	}
	return true;
}

void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned index, bool enabled, const char* code) {
	(void) index, (void) enabled, (void) code;
}

// (The CD32's own memory for its games' saves, and the CDTV's)
static bool saves(unsigned id) { return loaded && !other && (ami.model == AMI_CD32 || ami.model == AMI_CDTV) && id == RETRO_MEMORY_SAVE_RAM; }
void* retro_get_memory_data(unsigned id) {
	size_t size;
	if (other) {
		return !loaded ? NULL : id == RETRO_MEMORY_SYSTEM_RAM ? other->ram(&size) : id == RETRO_MEMORY_SAVE_RAM && other->kept ? other->kept(&size) : NULL;
	}
	return saves(id) ? ami.model == AMI_CDTV ? ami.m.cdtv.kept : ami.m.akiko.nvram : loaded && id == RETRO_MEMORY_SYSTEM_RAM ? ami.chip : NULL;
}
size_t retro_get_memory_size(unsigned id) {
	size_t size = 0;
	if (other) {
		return retro_get_memory_data(id) && (id == RETRO_MEMORY_SYSTEM_RAM ? other->ram(&size) : other->kept(&size)) ? size : 0;
	}
	return saves(id) ? ami.model == AMI_CDTV ? CDTV_KEPT : AKIKO_NVRAM : loaded && id == RETRO_MEMORY_SYSTEM_RAM ? amiModels[ami.model].chipSize : 0;
}
