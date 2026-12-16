# SPDX-License-Identifier: GPL-2.0
#
# crab-boot - configure with the bare-metal toolchain file:
#   cmake --preset default && cmake --build --preset default
# (or: cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-aarch64-none-elf.cmake)

cmake_minimum_required(VERSION 3.25)

if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE ${CMAKE_CURRENT_SOURCE_DIR}/cmake/toolchain-aarch64-none-elf.cmake)
endif()

project(crab-boot LANGUAGES C ASM)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Values passed to `kmutil configure-boot --raw`. The image is
# position-independent, so they only need to be consistent: the entry point
# is the first byte of the image.
set(CRAB_LOWEST_VA 0x0 CACHE STRING "kmutil --lowest-virtual-address")
set(CRAB_ENTRY_POINT 0x0 CACHE STRING "kmutil --entry-point")

# Deployment (see docs/INSTALL.md): the image goes to an unencrypted APFS
# volume on the project disk, readable from recoveryOS, and is installed on
# the secondary macOS volume with kmutil.
set(CRAB_DEPLOY_DIR /Volumes/PaguroBoot CACHE PATH
    "Volume that receives crab-boot.bin and install-crab-boot.sh")
set(CRAB_BOOT_VOLUME /Volumes/Paguro CACHE PATH
    "macOS install whose boot object is replaced (kmutil -v)")

find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(COMMAND ${GIT_EXECUTABLE} describe --always --dirty
                  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                  OUTPUT_VARIABLE CRAB_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE
                  ERROR_QUIET)
endif()
if(NOT CRAB_VERSION)
    set(CRAB_VERSION 0.0.0)
endif()

option(CRAB_VERBOSE "Always show the text dump instead of the boot screen" OFF)

# Boot screen background (0xRRGGBB): the logo is blended over it at build time.
set(CRAB_UI_BG 0x0b1220 CACHE STRING "Boot screen background color")
set(CRAB_LOGO ${CMAKE_CURRENT_SOURCE_DIR}/assets/paguro-logo.png CACHE FILEPATH
    "Boot screen logo (8-bit RGB/RGBA PNG)")

set(CRAB_LINKER_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/src/linker.ld)

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# The logo is converted to RGB888 by a standard-library-only script.
set(CRAB_LOGO_C ${CMAKE_BINARY_DIR}/generated/logo.c)
add_custom_command(
  OUTPUT ${CRAB_LOGO_C}
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/tools/png2c.py
          --bg ${CRAB_UI_BG} --name logo ${CRAB_LOGO} ${CRAB_LOGO_C}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/png2c.py ${CRAB_LOGO}
  COMMENT "Converting the boot logo"
  VERBATIM
)

# Fonts are rasterized at build time by a small CoreText tool (macOS), into
# anti-aliased glyph atlases. Sizes are in pixels for the 2560x1600 panel.
# Fira Sans and Fira Code are under the SIL Open Font License (assets/fonts).
find_program(SWIFTC swiftc REQUIRED)
set(CRAB_FONTGEN ${CMAKE_BINARY_DIR}/tools/fontgen)
add_custom_command(
  OUTPUT ${CRAB_FONTGEN}
  COMMAND ${SWIFTC} -O ${CMAKE_CURRENT_SOURCE_DIR}/tools/fontgen.swift -o ${CRAB_FONTGEN}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/fontgen.swift
  COMMENT "Building the font atlas generator"
  VERBATIM
)

set(CRAB_FONT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts)
set(CRAB_FACES
  # name       font file             px  characters ("" = printable ASCII)
  "face_title|FiraSans-Medium.ttf|72|abcdefghijklmnopqrstuvwxyz-"
  "face_text|FiraSans-Regular.ttf|30|"
  "face_mono|FiraCode-Regular.ttf|26|"
)
set(CRAB_FACE_SOURCES)
foreach(spec IN LISTS CRAB_FACES)
  string(REPLACE "|" ";" spec "${spec}")
  list(GET spec 0 face_name)
  list(GET spec 1 face_file)
  list(GET spec 2 face_size)
  list(GET spec 3 face_chars)
  set(face_args --font ${CRAB_FONT_DIR}/${face_file} --size ${face_size} --name ${face_name})
  if(face_chars)
    list(APPEND face_args --chars ${face_chars})
  endif()
  set(face_c ${CMAKE_BINARY_DIR}/generated/${face_name}.c)
  add_custom_command(
    OUTPUT ${face_c}
    COMMAND ${CRAB_FONTGEN} ${face_args} ${face_c}
    DEPENDS ${CRAB_FONTGEN} ${CRAB_FONT_DIR}/${face_file}
    COMMENT "Rasterizing ${face_file} at ${face_size} px"
    VERBATIM
  )
  list(APPEND CRAB_FACE_SOURCES ${face_c})
endforeach()

# Size test for the boot object: appends N MiB of a known pattern that is
# verified at boot (0 = off). See tools/mkpayload.py.
set(CRAB_TEST_PAYLOAD_MB 0 CACHE STRING "Test payload size in MiB (0 = none)")
set(CRAB_TEST_SOURCES)
if(CRAB_TEST_PAYLOAD_MB GREATER 0)
  set(CRAB_TEST_PAYLOAD_BIN ${CMAKE_BINARY_DIR}/generated/payload-${CRAB_TEST_PAYLOAD_MB}m.bin)
  add_custom_command(
    OUTPUT ${CRAB_TEST_PAYLOAD_BIN}
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/tools/mkpayload.py
            --mb ${CRAB_TEST_PAYLOAD_MB} ${CRAB_TEST_PAYLOAD_BIN}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/mkpayload.py
    COMMENT "Generating a ${CRAB_TEST_PAYLOAD_MB} MiB test payload"
    VERBATIM
  )
  list(APPEND CRAB_TEST_SOURCES src/payload_test.S)
  set_source_files_properties(src/payload_test.S PROPERTIES
    COMPILE_DEFINITIONS "CRAB_TEST_PAYLOAD_FILE=\"${CRAB_TEST_PAYLOAD_BIN}\""
    OBJECT_DEPENDS ${CRAB_TEST_PAYLOAD_BIN})
endif()

# Stage 1 Linux embedded in the boot object (stage1/build.sh output):
# Image, t8103-j313.dtb and initramfs.cpio.gz. Empty = no Linux.
set(CRAB_STAGE1_DIR "" CACHE PATH "Directory with the stage 1 Linux payload")
set(CRAB_LINUX_CMDLINE
    "console=tty0 loglevel=7 maxcpus=1 pd_ignore_unused clk_ignore_unused fbcon=font:TER16x32 rdinit=/init"
    CACHE STRING "Kernel command line for stage 1")
set(CRAB_LINUX_SOURCES)
if(CRAB_STAGE1_DIR)
  if(CRAB_TEST_PAYLOAD_MB GREATER 0)
    message(FATAL_ERROR "CRAB_STAGE1_DIR and CRAB_TEST_PAYLOAD_MB both use the payload section")
  endif()
  foreach(f Image t8103-j313.dtb initramfs.cpio.gz)
    if(NOT EXISTS ${CRAB_STAGE1_DIR}/${f})
      message(FATAL_ERROR "${CRAB_STAGE1_DIR}/${f} not found: run stage1/build.sh first")
    endif()
  endforeach()
  list(APPEND CRAB_LINUX_SOURCES src/linux_payload.S)
  set_source_files_properties(src/linux_payload.S PROPERTIES
    COMPILE_DEFINITIONS "CRAB_LINUX_IMAGE=\"${CRAB_STAGE1_DIR}/Image\";CRAB_LINUX_DTB=\"${CRAB_STAGE1_DIR}/t8103-j313.dtb\";CRAB_LINUX_INITRD=\"${CRAB_STAGE1_DIR}/initramfs.cpio.gz\""
    OBJECT_DEPENDS "${CRAB_STAGE1_DIR}/Image;${CRAB_STAGE1_DIR}/t8103-j313.dtb;${CRAB_STAGE1_DIR}/initramfs.cpio.gz")
endif()

# libfdt (dtc v1.8.1), see src/libfdt/README.
set(CRAB_LIBFDT_SOURCES
  src/libfdt/fdt.c
  src/libfdt/fdt_ro.c
  src/libfdt/fdt_rw.c
  src/libfdt/fdt_strerror.c
  src/libfdt/fdt_wip.c
)
set_source_files_properties(${CRAB_LIBFDT_SOURCES} PROPERTIES
  COMPILE_OPTIONS "-Wno-sign-compare;-Wno-unused-parameter;-Wno-missing-field-initializers")

add_executable(crab-boot
  src/start.S
  src/adt.c
  src/console.c
  src/dt.c
  src/fb.c
  src/linux.c
  src/main.c
  src/printf.c
  src/string.c
  src/text.c
  src/ui.c
  src/wdt.c
  ${CRAB_LOGO_C}
  ${CRAB_FACE_SOURCES}
  ${CRAB_TEST_SOURCES}
  ${CRAB_LINUX_SOURCES}
  ${CRAB_LIBFDT_SOURCES}
)

set_target_properties(crab-boot PROPERTIES
  SUFFIX .elf
  C_STANDARD 11
  C_EXTENSIONS ON
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
  LINK_DEPENDS ${CRAB_LINKER_SCRIPT}
)

target_include_directories(crab-boot PRIVATE src src/libfdt)
target_compile_definitions(crab-boot PRIVATE
  $<$<COMPILE_LANGUAGE:C>:CRAB_VERSION="${CRAB_VERSION}">
  $<$<COMPILE_LANGUAGE:C>:CRAB_VERBOSE=$<BOOL:${CRAB_VERBOSE}>>
  $<$<COMPILE_LANGUAGE:C>:CRAB_TEST_PAYLOAD_MB=${CRAB_TEST_PAYLOAD_MB}>
  $<$<COMPILE_LANGUAGE:C>:CRAB_LINUX=$<BOOL:${CRAB_STAGE1_DIR}>>
  $<$<COMPILE_LANGUAGE:C>:CRAB_LINUX_CMDLINE="${CRAB_LINUX_CMDLINE}">
  $<$<COMPILE_LANGUAGE:ASM>:__ASSEMBLY__>
)

# Common to C and assembly. With the MMU off every access is Device memory:
# no unaligned accesses (-mstrict-align) and no FP/SIMD (-mgeneral-regs-only).
target_compile_options(crab-boot PRIVATE
  -mcpu=apple-m1
  -mgeneral-regs-only
  -mstrict-align
  -mbranch-protection=none
  -fPIE
)

target_compile_options(crab-boot PRIVATE $<$<COMPILE_LANGUAGE:C>:
  -O2 -g
  -Wall -Wextra -Werror -Wno-unused-parameter
  -ffreestanding -fno-builtin -nostdinc -nostdlib
  -fno-stack-protector -fno-common -fno-plt
  -mcmodel=tiny
  -fno-unwind-tables -fno-asynchronous-unwind-tables
  -ffunction-sections -fdata-sections
>)

# Passed straight to ld.lld (see CMAKE_C_LINK_EXECUTABLE in the toolchain).
# "SHELL:" keeps CMake from de-duplicating the repeated "-z".
target_link_options(crab-boot PRIVATE
  -nostdlib -pie --no-dynamic-linker "SHELL:-z text" "SHELL:-z norelro"
  --pack-dyn-relocs=none --build-id=none --gc-sections
  -T ${CRAB_LINKER_SCRIPT}
)

# Raw image for kmutil. .bss and the stack live in .data (see linker.ld);
# lld emits that section as NOBITS, so force its contents into the file.
set(CRAB_ELF ${CMAKE_BINARY_DIR}/crab-boot.elf)
set(CRAB_BIN ${CMAKE_BINARY_DIR}/crab-boot.bin)
add_custom_command(TARGET crab-boot POST_BUILD
  COMMAND ${CMAKE_OBJCOPY} -O binary
          --set-section-flags .data=alloc,load,contents
          ${CRAB_ELF} ${CRAB_BIN}
  COMMAND ${CMAKE_COMMAND} -DREADELF=${CRAB_READELF} -DELF=${CRAB_ELF} -DBIN=${CRAB_BIN}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check-image.cmake
  BYPRODUCTS ${CRAB_BIN}
  COMMENT "Generating crab-boot.bin and checking the image"
  VERBATIM
)

# Emulated smoke test (QEMU virt, EL2, synthetic boot_args/ADT/framebuffer).
# Screenshots land in <build>/qemu-*.png.
foreach(scenario ok verbose fault)
  list(APPEND _qemu_cmds
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/qemu/run.py
            --image ${CRAB_BIN} --scenario ${scenario}
            --out ${CMAKE_BINARY_DIR}/qemu-${scenario}.png)
endforeach()
add_custom_target(qemu-test ${_qemu_cmds}
  DEPENDS crab-boot
  COMMENT "Running crab-boot under QEMU"
  VERBATIM
)

add_custom_target(deploy
  COMMAND ${CMAKE_COMMAND}
          -DBIN=${CRAB_BIN}
          -DDEPLOY_DIR=${CRAB_DEPLOY_DIR}
          -DBOOT_VOLUME=${CRAB_BOOT_VOLUME}
          -DENTRY_POINT=${CRAB_ENTRY_POINT}
          -DLOWEST_VA=${CRAB_LOWEST_VA}
          -DVERSION=${CRAB_VERSION}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/deploy.cmake
  DEPENDS crab-boot
  COMMENT "Deploying crab-boot.bin to ${CRAB_DEPLOY_DIR}"
  VERBATIM
)
