# SPDX-License-Identifier: GPL-2.0
#
# Toolchain for the Qt port (docs/QT.md): clang + lld for aarch64-none-elf
# against the sysroot built by `qt/build.sh sysroot` (picolibc, libc++,
# qt/posix). Used by the Qt build and by anything built against that Qt.
#
#   -DCMAKE_TOOLCHAIN_FILE=qt/toolchain-paguro.cmake -DCRAB_QT_SYSROOT=<dir>

set(CMAKE_SYSTEM_NAME Paguro)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_LIST_DIR}/cmake)

if(NOT CRAB_QT_SYSROOT)
    get_filename_component(CRAB_QT_SYSROOT ${CMAKE_CURRENT_LIST_DIR}/../build-qt/sysroot ABSOLUTE)
endif()
set(CRAB_QT_SYSROOT ${CRAB_QT_SYSROOT} CACHE PATH "Sysroot from qt/build.sh sysroot")
# try_compile projects see the cache, not this file's locals.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES CRAB_QT_SYSROOT)

set(_llvm_hints /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin)
set(_lld_hints /opt/homebrew/opt/lld/bin /opt/homebrew/bin /usr/local/bin)
find_program(CMAKE_C_COMPILER clang HINTS ${_llvm_hints} REQUIRED NO_DEFAULT_PATH)
find_program(CMAKE_CXX_COMPILER clang++ HINTS ${_llvm_hints} REQUIRED NO_DEFAULT_PATH)
set(CMAKE_ASM_COMPILER ${CMAKE_C_COMPILER})
find_program(CMAKE_AR llvm-ar HINTS ${_llvm_hints} REQUIRED)
find_program(CMAKE_RANLIB llvm-ranlib HINTS ${_llvm_hints} REQUIRED)
find_program(CMAKE_OBJCOPY llvm-objcopy HINTS ${_llvm_hints} REQUIRED)
find_program(CRAB_LD_LLD ld.lld HINTS ${_lld_hints} ${_llvm_hints} REQUIRED)

set(_triple aarch64-none-elf)
set(CMAKE_C_COMPILER_TARGET ${_triple})
set(CMAKE_CXX_COMPILER_TARGET ${_triple})
set(CMAKE_ASM_COMPILER_TARGET ${_triple})
set(CMAKE_SYSROOT ${CRAB_QT_SYSROOT})

# Code generation, safe for everything in the image (keep in sync with
# targetFlags in qt/build.sh).
# No C++ exceptions and no unwind tables (Qt Core's own exception use is
# turned off by qt/patches/qtbase/0003-*).
set(_codegen "-mcpu=apple-m1 -fPIE -mbranch-protection=none -ffunction-sections -fdata-sections -ftls-model=local-exec -fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables")

# The environment of ordinary C++ on picolibc and libc++: POSIX
# visibility, single-threaded HarfBuzz and PCRE2 (they would otherwise
# reach for pthreads: HarfBuzz locks, the PCRE2 JIT allocator), the
# declarations picolibc lacks (qt/posix/include/paguro/posix-extra.h), and
# libc++'s headers (the driver would pick Homebrew's macOS ones first).
set(CRAB_QT_ENV_FLAGS "-D__paguro__=1 -D_GNU_SOURCE=1 -D_POSIX_TIMERS=1 -D_POSIX_MONOTONIC_CLOCK=200112L")
string(APPEND CRAB_QT_ENV_FLAGS " -DHB_NO_MT -DPCRE2_DISABLE_JIT")
string(APPEND CRAB_QT_ENV_FLAGS " -include ${CMAKE_CURRENT_LIST_DIR}/posix/include/paguro/posix-extra.h")
set(CRAB_QT_ENV_CXX_FLAGS "-nostdinc++ -isystem ${CRAB_QT_SYSROOT}/include/c++/v1")

set(_crt "-lpaguro-posix -lpthread -lc -lm ${CRAB_QT_SYSROOT}/lib/libclang_rt.builtins.a")
set(CMAKE_C_STANDARD_LIBRARIES "-Wl,--start-group ${_crt} -Wl,--end-group")
set(CMAKE_CXX_STANDARD_LIBRARIES "-Wl,--start-group -lc++ -lc++abi ${_crt} -Wl,--end-group")

if(CRAB_QT_BARE)
    # crab-boot itself (CRAB_QT=ON): its own sources are freestanding and
    # set their own flags; the Qt-side libraries add CRAB_QT_ENV_FLAGS
    # (and CRAB_QT_ENV_CXX_FLAGS through the C++ flags below, harmless
    # with -nostdinc). The image is linked by crab-boot's CMakeLists.
    set(CMAKE_C_FLAGS_INIT "${_codegen}")
    set(CMAKE_CXX_FLAGS_INIT "${_codegen} ${CRAB_QT_ENV_CXX_FLAGS}")
    set(CMAKE_ASM_FLAGS_INIT "${_codegen}")
    set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld --ld-path=${CRAB_LD_LLD} -nostdlib")
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
else()
    set(CMAKE_C_FLAGS_INIT "${_codegen} ${CRAB_QT_ENV_FLAGS}")
    set(CMAKE_CXX_FLAGS_INIT "${_codegen} ${CRAB_QT_ENV_FLAGS} ${CRAB_QT_ENV_CXX_FLAGS}")
    set(CMAKE_ASM_FLAGS_INIT "${_codegen} ${CRAB_QT_ENV_FLAGS}")

    # Executables (Qt's configure tests) link statically with the runtime
    # spelled out, not left to the driver. libpaguro-posix supplies the
    # POSIX-lite calls, so a check for a call it lacks fails to link, as
    # it should. The symbols crab-boot's linker script provides (the heap)
    # are stand-ins here: these are linked, never run.
    set(_ldsyms "")
    foreach(sym __heap_start __heap_end)
        string(APPEND _ldsyms " -Wl,--defsym=${sym}=0")
    endforeach()
    set(CMAKE_EXE_LINKER_FLAGS_INIT
        "-fuse-ld=lld --ld-path=${CRAB_LD_LLD} -static-pie -nostdlib -Wl,--entry=main -Wl,--no-dynamic-linker${_ldsyms}")
endif()

# The installed Qt (qt/build.sh qt) is a second root, so CMAKE_PREFIX_PATH
# entries inside it are used as they are.
if(NOT CRAB_QT_PREFIX)
    get_filename_component(CRAB_QT_PREFIX ${CRAB_QT_SYSROOT}/../qt ABSOLUTE)
endif()
set(CRAB_QT_PREFIX ${CRAB_QT_PREFIX} CACHE PATH "Qt installed for the target")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES CRAB_QT_PREFIX)
set(CMAKE_FIND_ROOT_PATH ${CRAB_QT_SYSROOT} ${CRAB_QT_PREFIX})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
