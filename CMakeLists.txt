cmake_minimum_required(VERSION 3.13)
project(arqM68K C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_options(-Wall -Wextra -Wno-unused-parameter)

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm" AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
	include(CheckCSourceCompiles)
	check_c_source_compiles("#if !defined(__ARM_ARCH) || __ARM_ARCH < 7 || __ARM_ARCH_PROFILE == 'M'
#error not ARMv7-A or later
#endif
int main(void) { return 0; }" ARQ_M68K_THUMB2)
	# Thumb-2's smaller machine code improves i-cache locality and cuts the binary's size
	if(ARQ_M68K_THUMB2)
		add_compile_options(-mthumb)
		add_link_options(-mthumb)
	endif()
endif()

# Arqulators, from the arqulators submodule (git submodule update --init): the 68000, disk images, libretro.h and
# the libretro core's options, RetroArch's archive reading, and the app.
if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/arqulators/CMakeLists.txt)
	message(FATAL_ERROR "arqM68K builds with the arqulators submodule: git submodule update --init")
endif()
add_subdirectory(arqulators)

find_package(Threads REQUIRED)
add_library(arq_m68k STATIC src/ami/ami.c src/ami/chips.c src/ami/keyboard.c src/ami/ide.c src/ami/scsi.c src/ami/akiko.c src/ami/cdtv.c src/ami/cd.c src/ami/hard.c src/ami/whdload.c src/ami/cpu.c src/ami/cpu20.c src/ami/cpu30.c
	src/st/st.c src/st/video.c src/st/keyboard.c src/st/start.c src/st/blitter.c src/st/msa.c src/st/hard.c src/st/cpu.c src/hard.c src/cdfor.c
	src/x68k/x68k.c src/x68k/video.c src/x68k/dma.c src/x68k/disk.c src/x68k/sasi.c src/x68k/cpu.c
	src/cdi/label.c src/cdi/files.c src/cdi/module.c src/cdi/machine.c src/cdi/picture.c src/cdi/rtos.c src/cdi/sound.c src/cdi/mpegvideo.c src/cdi/mpegsound.c)
target_include_directories(arq_m68k PUBLIC src)
target_link_libraries(arq_m68k PUBLIC arqulators-m68k arqulators-m68020 arqulators-cia arqulators-mc68901 arqulators-ay8910 arqulators-opm arqulators-msm6242 arqulators-rp5c01 arqulators-floppy arqulators-disc arqulators-lha arqulators-common Threads::Threads)
target_compile_options(arq_m68k PRIVATE -O3 -falign-functions=64)
include(CheckIPOSupported)
check_ipo_supported(RESULT ipo)
if(ipo)
	set_property(TARGET arq_m68k PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

# The headless runner
add_executable(amirun tests/amirun.c)
target_link_libraries(amirun arq_m68k ZLIB::ZLIB)

add_executable(strun tests/strun.c)
target_link_libraries(strun arq_m68k ZLIB::ZLIB)

add_executable(x68run tests/x68run.c)
target_link_libraries(x68run arq_m68k ZLIB::ZLIB)

# The same with the CD-i, and what says what a CD-i disc is
add_executable(cdirun tests/cdirun.c)
target_link_libraries(cdirun arq_m68k ZLIB::ZLIB)

add_executable(cdiinfo tests/cdiinfo.c)
target_link_libraries(cdiinfo arq_m68k ZLIB::ZLIB)

add_executable(cdimpeg tests/cdimpeg.c)
target_link_libraries(cdimpeg arq_m68k ZLIB::ZLIB)

# The machine's own parts on programs made in the test
enable_testing()
add_executable(amitest tests/amitest.c)
target_link_libraries(amitest arq_m68k)
add_test(NAME ami COMMAND amitest)

# The machine a CD is for, on images made in the test
add_executable(cdfortest tests/cdfortest.c)
target_link_libraries(cdfortest arq_m68k ZLIB::ZLIB)
add_test(NAME cdfor COMMAND cdfortest)

# The libretro core, with Arqulators' libretro pieces (core options, files) and RetroArch's archive reading
# for games in a .zip or .7z
add_library(arq_m68k_libretro SHARED libretro/libretro.c libretro/atari.c libretro/sharp.c libretro/philips.c libretro/harddisk.c libretro/cds.c libretro/machines.c libretro/programs.c)
if(ANDROID)
	set_target_properties(arq_m68k_libretro PROPERTIES OUTPUT_NAME arq_m68k_libretro_android)
endif()
target_link_libraries(arq_m68k_libretro arq_m68k arqulators-disks arqulators-libretro arqulators-archive ZLIB::ZLIB m)
set_target_properties(arq_m68k_libretro PROPERTIES PREFIX "")
target_link_options(arq_m68k_libretro PRIVATE -Wl,--version-script=${ARQULATORS_LINK_SCRIPT} -Wl,--no-undefined)

# arq_m68k, the standalone app: Arqulators' (arqulators/app) with the core linked in, named by app.cmake
option(ARQ_M68K_APP "Build arq_m68k, the standalone SDL2 app" OFF)
if(ARQ_M68K_APP)
	arqulators_app(arq_m68k-app DESCRIPTOR ${CMAKE_CURRENT_SOURCE_DIR}/app.cmake
		SOURCES libretro/libretro.c libretro/atari.c libretro/sharp.c libretro/philips.c libretro/harddisk.c libretro/cds.c libretro/machines.c libretro/programs.c app/hooks.c INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/libretro
		LIBS arq_m68k arqulators-disks arqulators-libretro)
endif()

# Drives the libretro core like a frontend and checks save states replay exactly
add_executable(coretest tests/coretest.c)
target_include_directories(coretest PRIVATE arqulators/libretro)
target_link_libraries(coretest ZLIB::ZLIB dl)
