# SPDX-License-Identifier: GPL-2.0
#
# crab-boot - configure with the bare-metal toolchain file:
#   cmake --preset default && cmake --build --preset default
# (or: cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-aarch64-none-elf.cmake)

cmake_minimum_required(VERSION 3.25)

# Boot menu in QML on a statically linked Qt (docs/QT.md). Needs the Qt
# built by qt/build.sh and its toolchain file (cmake --preset qt).
option(CRAB_QT "Boot menu in Qt Quick / QML (experimental, docs/QT.md)" OFF)

if(NOT CMAKE_TOOLCHAIN_FILE)
  if(CRAB_QT)
    set(CMAKE_TOOLCHAIN_FILE ${CMAKE_CURRENT_SOURCE_DIR}/qt/toolchain-paguro.cmake)
  else()
    set(CMAKE_TOOLCHAIN_FILE ${CMAKE_CURRENT_SOURCE_DIR}/cmake/toolchain-aarch64-none-elf.cmake)
  endif()
endif()
# The Qt toolchain then leaves crab-boot's own flags alone.
set(CRAB_QT_BARE ${CRAB_QT})

project(crab-boot LANGUAGES C ASM CXX)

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
# Choosing a macOS entry writes the NVRAM's one-shot alt-boot-volume
# (src/core/macos.h). OFF: a dry run, the planned write is only logged.
option(CRAB_NVRAM_WRITE "Write alt-boot-volume when macOS is chosen" ON)

# Boot screen background (0xRRGGBB): the logo is blended over it at build time.
# set(CRAB_UI_BG 0x0b1220 CACHE STRING "Boot screen background color")
set(CRAB_UI_BG 0x000000 CACHE STRING "Boot screen background color")
# Qt UI scale, device pixels per QML pixel: a factor from 1 to 4 (1.5 by
# default), or "auto" (2 on the 2560x1600 panel, else 1).
# "crab-scale=<n>" in the boot arguments overrides it at run time.
set(CRAB_UI_SCALE 1.5 CACHE STRING "Qt UI scale: 1 to 4 (e.g. 1.5), or auto")
if(NOT CRAB_UI_SCALE STREQUAL "auto" AND
   NOT CRAB_UI_SCALE MATCHES "^[0-9]+(\\.[0-9]+)?$")
  message(FATAL_ERROR "CRAB_UI_SCALE: \"${CRAB_UI_SCALE}\" is neither auto nor a number")
endif()
set(CRAB_LOGO ${CMAKE_CURRENT_SOURCE_DIR}/assets/paguro-logo.png CACHE FILEPATH
    "Boot screen logo (8-bit RGB/RGBA PNG)")

if(CRAB_QT)
  set(CRAB_LINKER_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/src/core/linker-qt.ld)
  if(NOT CRAB_READELF)
    find_program(CRAB_READELF llvm-readelf HINTS /opt/homebrew/opt/llvm/bin REQUIRED)
  endif()
  set(CRAB_QT_SOURCES src/qt/qtFrontend.cpp src/qt/runtime/qtRuntime.cpp
      src/qt/runtime/trampoline.S)
else()
  set(CRAB_LINKER_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/src/core/linker.ld)
  set(CRAB_QT_SOURCES)
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# The logo is converted to RGB888 by a standard-library-only script.
set(CRAB_LOGO_SRC ${CMAKE_BINARY_DIR}/generated/logo.cpp)
add_custom_command(
  OUTPUT ${CRAB_LOGO_SRC}
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/tools/png2c.py
          --bg ${CRAB_UI_BG} --name logo --section .assets
          ${CRAB_LOGO} ${CRAB_LOGO_SRC}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/png2c.py ${CRAB_LOGO}
  COMMENT "Converting the boot logo"
  VERBATIM
)

# Boot menu icons (256x256 RGBA PNG), kept with their alpha and run-length
# encoded: the menu draws them over the background and over the selection.
# The defaults are drawn by tools/icongen.swift.
set(CRAB_ICON_LINUX ${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/linux.png CACHE FILEPATH
    "Boot menu icon for Linux kernels (8-bit RGBA PNG)")
set(CRAB_ICON_MACOS ${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/macos.png CACHE FILEPATH
    "Boot menu icon for macOS (8-bit RGBA PNG)")
set(CRAB_ICON_SOURCES)
foreach(icon IN ITEMS "iconLinux|${CRAB_ICON_LINUX}" "iconMacos|${CRAB_ICON_MACOS}")
  string(REPLACE "|" ";" icon "${icon}")
  list(GET icon 0 icon_name)
  list(GET icon 1 icon_png)
  set(icon_c ${CMAKE_BINARY_DIR}/generated/${icon_name}.cpp)
  add_custom_command(
    OUTPUT ${icon_c}
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/tools/png2c.py
            --rle --name ${icon_name} --section .assets ${icon_png} ${icon_c}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/png2c.py ${icon_png}
    COMMENT "Converting the ${icon_name} menu icon"
    VERBATIM
  )
  list(APPEND CRAB_ICON_SOURCES ${icon_c})
endforeach()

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
# Console face size. The M1 panel is 2560x1600 at ~227 dpi: 20 px gives
# ~176 x 59 cells next to the logo, 18 px ~192 x 66. The console holds at
# most 224 columns (src/console/console.cpp), i.e. 10 px cells (~16 px).
set(CRAB_CONSOLE_FONT_PX 20 CACHE STRING "Console font size in pixels (Fira Code)")
set(CRAB_FACES
  # name       font file             px  characters ("" = printable ASCII)
  "faceTitle|FiraSans-Medium.ttf|72|abcdefghijklmnopqrstuvwxyz-"
  "faceText|FiraSans-Regular.ttf|30|"
  "faceMono|FiraCode-Regular.ttf|${CRAB_CONSOLE_FONT_PX}|"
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
  set(face_c ${CMAKE_BINARY_DIR}/generated/${face_name}.cpp)
  add_custom_command(
    OUTPUT ${face_c}
    COMMAND ${CRAB_FONTGEN} ${face_args} ${face_c}
    DEPENDS ${CRAB_FONTGEN} ${CRAB_FONT_DIR}/${face_file}
    COMMENT "Rasterizing ${face_file} at ${face_size} px"
    VERBATIM
  )
  list(APPEND CRAB_FACE_SOURCES ${face_c})
endforeach()

# The built-in screens: console, boot screen, menu, verbose dump, and the
# logo, icons and glyph atlases they draw. A Qt build draws everything in
# QML (docs/QT.md) and leaves them out.
if(CRAB_QT)
  set(CRAB_UI_SOURCES)
else()
  set(CRAB_UI_SOURCES
    src/console/console.cpp
    src/console/text.cpp
    src/ui/ui.cpp
    src/ui/pointer.cpp
    src/menu/menu.cpp
    src/core/verbose.cpp
    ${CRAB_LOGO_SRC}
    ${CRAB_ICON_SOURCES}
    ${CRAB_FACE_SOURCES}
  )
endif()

# Size test for the boot object: appends N MiB of a known pattern that is
# verified at boot (0 = off). See tools/mkpayload.py.
set(CRAB_TEST_PAYLOAD_MB 0 CACHE STRING "Test payload size in MiB (0 = none)")
set(CRAB_TEST_SOURCES)
if(CRAB_TEST_PAYLOAD_MB GREATER 0 AND CRAB_QT)
  message(FATAL_ERROR "CRAB_TEST_PAYLOAD_MB needs the built-in screens (CRAB_QT=OFF)")
endif()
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
  list(APPEND CRAB_TEST_SOURCES src/core/payload_test.S)
  set_source_files_properties(src/core/payload_test.S PROPERTIES
    COMPILE_DEFINITIONS "CRAB_TEST_PAYLOAD_FILE=\"${CRAB_TEST_PAYLOAD_BIN}\""
    OBJECT_DEPENDS ${CRAB_TEST_PAYLOAD_BIN})
endif()

# libfdt (dtc v1.8.1), see src/libfdt/README.
set(CRAB_LIBFDT_SOURCES
  # libfdt (dtc v1.8.1)
  src/dt/libfdt/fdt.c
  src/dt/libfdt/fdt_ro.c
  src/dt/libfdt/fdt_rw.c
  src/dt/libfdt/fdt_strerror.c
  src/dt/libfdt/fdt_wip.c
)
set_source_files_properties(${CRAB_LIBFDT_SOURCES} PROPERTIES
  COMPILE_OPTIONS "-Wno-sign-compare;-Wno-unused-parameter;-Wno-missing-field-initializers")

# The generated logo/face TUs are data-only: their symbols are referenced
# from other translation units, which -Wunused-const-variable cannot see.
set_source_files_properties(${CRAB_LOGO_SRC} ${CRAB_FACE_SOURCES} ${CRAB_ICON_SOURCES} PROPERTIES
  COMPILE_OPTIONS "-Wno-unused-const-variable")

add_executable(crab-boot
  # core: entry, relocation, boot flow, utilities
  src/core/start.S
  src/core/main.cpp
  src/core/bootLog.cpp
  src/core/diag.cpp
  src/core/crc32.cpp
  src/core/drive.cpp
  src/core/macos.cpp
  src/core/inputs.cpp
  src/core/notice.cpp
  src/core/progress.cpp
  src/core/usbBus.cpp
  src/core/printf.cpp
  src/core/string.cpp
  # mach: Apple Silicon machine layer
  src/mach/adt.cpp
  src/mach/fb.cpp
  src/mach/gpio.cpp
  src/mach/power.cpp
  src/mach/wdt.cpp
  # storage: partition tables and file systems (read-only)
  src/storage/apfs.cpp
  src/storage/gpt.cpp
  src/storage/nvram.cpp
  src/storage/fat.cpp
  src/storage/bls.cpp
  # menu: boot entry discovery
  src/menu/entries.cpp
  # dt: device tree fix-ups
  src/dt/dt.cpp
  src/dt/atc.cpp
  src/boot/linux.cpp
  ${CRAB_LIBFDT_SOURCES}
  # drivers: internal input stack (SPI HID over SIO)
  src/drivers/ans.cpp
  src/drivers/dart.cpp
  src/drivers/rtkit.cpp
  src/drivers/sart.cpp
  src/drivers/smc.cpp
  src/drivers/spiNor.cpp
  src/drivers/spmi.cpp
  src/drivers/sio.cpp
  src/drivers/pmgr.cpp
  src/drivers/spiHid.cpp
  src/drivers/hid.cpp
  src/drivers/input.cpp
  src/drivers/keymap.cpp
  src/drivers/trackpad.cpp
  # drivers: xHCI host (USB ports)
  src/drivers/xhci.cpp
  src/drivers/usbhost.cpp
  src/drivers/usbStorage.cpp
  src/drivers/i2c.cpp
  src/drivers/hpm.cpp
  # built-in screens (not in a Qt build)
  ${CRAB_UI_SOURCES}
  # optional: size-test payload
  ${CRAB_TEST_SOURCES}
  # optional: the Qt boot menu, crab-boot's side (src/qt)
  ${CRAB_QT_SOURCES}
)

set_target_properties(crab-boot PROPERTIES
  SUFFIX .elf
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED ON
  C_STANDARD 11
  C_EXTENSIONS ON
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
  LINK_DEPENDS ${CRAB_LINKER_SCRIPT}
)

target_include_directories(crab-boot PRIVATE
  src/core
  src/mach
  src/console
  src/ui
  src/menu
  src/storage
  src/boot
  src/dt
  src/dt/libfdt
  src/drivers
  src/qt
  src/qt/runtime
)
target_compile_definitions(crab-boot PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:crabVersion="${CRAB_VERSION}">
  $<$<COMPILE_LANGUAGE:CXX>:crabVerbose=$<BOOL:${CRAB_VERBOSE}>>
  $<$<COMPILE_LANGUAGE:CXX>:crabTestPayloadMb=${CRAB_TEST_PAYLOAD_MB}>
  $<$<COMPILE_LANGUAGE:CXX>:crabQt=$<BOOL:${CRAB_QT}>>
  $<$<COMPILE_LANGUAGE:CXX>:CRAB_NVRAM_WRITE=$<BOOL:${CRAB_NVRAM_WRITE}>>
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

target_compile_options(crab-boot PRIVATE $<$<OR:$<COMPILE_LANGUAGE:C>,$<COMPILE_LANGUAGE:CXX>>:
  -O2 -g
  -Wall -Wextra -Werror -Wno-unused-parameter
  -ffreestanding -fno-builtin -nostdinc -nostdlib
  -fno-stack-protector -fno-plt
  $<IF:$<BOOL:${CRAB_QT}>,-mcmodel=small,-mcmodel=tiny>
  -fno-unwind-tables -fno-asynchronous-unwind-tables
  -ffunction-sections -fdata-sections
>)

# C++ only: freestanding without exceptions/RTTI. The vendored libfdt
# stays plain C and links against the C-linkage runtime in src/core.
target_compile_options(crab-boot PRIVATE $<$<COMPILE_LANGUAGE:CXX>:
  -fno-exceptions -fno-rtti
>)

# Passed straight to ld.lld (see CMAKE_C_LINK_EXECUTABLE in the toolchain).
# "SHELL:" keeps CMake from de-duplicating the repeated "-z".
if(CRAB_QT)
  # Through the clang driver (CMake's default rule with the Qt toolchain).
  # Code generation of everything Qt-side: small code model, which needs
  # a 4 KiB aligned load address (iBoot loads at 16 KiB, docs/QT.md).
  add_subdirectory(src/qt)
  target_link_libraries(crab-boot PRIVATE crab-ui)
  target_link_options(crab-boot PRIVATE
    -nostdlib "LINKER:-pie,--no-dynamic-linker,-z,text,-z,norelro"
    "LINKER:--pack-dyn-relocs=relr,--build-id=none,--gc-sections"
    "LINKER:-T,${CRAB_LINKER_SCRIPT}"
  )
else()
  target_link_options(crab-boot PRIVATE
  -nostdlib -pie --no-dynamic-linker "SHELL:-z text" "SHELL:-z norelro"
  --pack-dyn-relocs=none --build-id=none --gc-sections
  -T ${CRAB_LINKER_SCRIPT}
)
endif()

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
foreach(scenario ok verbose fault usb)
  set(_qemu_extra "")
  if(scenario STREQUAL "verbose" OR scenario STREQUAL "usb")
    # The dump flows continuously (no page pauses); capture mid-dump and
    # the settled final screen.
    set(_qemu_extra --shots 6,20)
  endif()
  list(APPEND _qemu_cmds
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/qemu/run.py
            --image ${CRAB_BIN} --scenario ${scenario}
            --out ${CMAKE_BINARY_DIR}/qemu-${scenario}.png
            ${_qemu_extra})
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
