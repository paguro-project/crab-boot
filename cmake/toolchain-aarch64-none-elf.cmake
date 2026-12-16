# SPDX-License-Identifier: GPL-2.0
#
# Bare-metal AArch64 toolchain: LLVM clang + ld.lld + llvm-objcopy.
# macOS: brew install llvm lld

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CRAB_TARGET_TRIPLE aarch64-none-elf)

# Prefer Homebrew LLVM: Apple's clang lacks some tools (llvm-objcopy, ...).
set(_llvm_hints /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin)
set(_lld_hints /opt/homebrew/opt/lld/bin /opt/homebrew/bin /usr/local/bin)

find_program(CMAKE_C_COMPILER clang HINTS ${_llvm_hints} REQUIRED)
find_program(CMAKE_CXX_COMPILER clang HINTS ${_llvm_hints} REQUIRED)
set(CMAKE_ASM_COMPILER ${CMAKE_C_COMPILER})
find_program(CMAKE_LINKER ld.lld HINTS ${_lld_hints} ${_llvm_hints} REQUIRED)
find_program(CMAKE_OBJCOPY llvm-objcopy HINTS ${_llvm_hints} REQUIRED)
find_program(CRAB_READELF llvm-readelf HINTS ${_llvm_hints} REQUIRED)

set(CMAKE_C_COMPILER_TARGET ${CRAB_TARGET_TRIPLE})
set(CMAKE_CXX_COMPILER_TARGET ${CRAB_TARGET_TRIPLE})
set(CMAKE_ASM_COMPILER_TARGET ${CRAB_TARGET_TRIPLE})

# No C runtime to link against: test compiles as static libraries.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# Link with ld.lld directly (not through the clang driver), so the exact
# PIE/linker-script flags are under our control.
set(CMAKE_C_LINK_EXECUTABLE
    "<CMAKE_LINKER> <LINK_FLAGS> <OBJECTS> -o <TARGET> <LINK_LIBRARIES>")
set(CMAKE_ASM_LINK_EXECUTABLE ${CMAKE_C_LINK_EXECUTABLE})
set(CMAKE_CXX_LINK_EXECUTABLE ${CMAKE_C_LINK_EXECUTABLE})

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
