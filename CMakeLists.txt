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

set(CRAB_LINKER_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/src/linker.ld)

add_executable(crab-boot
  src/start.S
  src/adt.c
  src/console.c
  src/font_8x16.c
  src/main.c
  src/printf.c
  src/string.c
  src/wdt.c
)

set_target_properties(crab-boot PROPERTIES
  SUFFIX .elf
  C_STANDARD 11
  C_EXTENSIONS ON
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
  LINK_DEPENDS ${CRAB_LINKER_SCRIPT}
)

target_include_directories(crab-boot PRIVATE src)
target_compile_definitions(crab-boot PRIVATE
  $<$<COMPILE_LANGUAGE:C>:CRAB_VERSION="${CRAB_VERSION}">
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
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    foreach(scenario ok fault)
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
endif()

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
