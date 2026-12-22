# SPDX-License-Identifier: GPL-2.0
#
# POSIX-lite: the system calls Qt expects from a Unix, on top of picolibc,
# for crab-boot (docs/QT.md). Installed into the sysroot as
# libpaguro-posix.a; crab-boot provides the hooks it calls (paguro_*).

cmake_minimum_required(VERSION 3.25)
# Built before the rest of the runtime exists: test by compiling only.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
project(paguro-posix LANGUAGES C)

add_library(paguro-posix STATIC
  console.c
  files.c
  time.c
  stubs.c
)
# Its own archive: libc++abi asks for it by name (-lpthread).
add_library(pthread STATIC pthread.c)

foreach(lib paguro-posix pthread)
  target_include_directories(${lib} PRIVATE include)
  target_compile_options(${lib} PRIVATE -O2 -Wall -Wextra -Werror -Wno-unused-parameter)
endforeach()
install(TARGETS paguro-posix pthread ARCHIVE DESTINATION lib)
install(DIRECTORY include/ DESTINATION include)
