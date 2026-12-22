# SPDX-License-Identifier: GPL-2.0
#
# Sanity checks on the linked image (cmake -P, run after every build):
#  - only R_AARCH64_RELATIVE dynamic relocations, plain or packed (.relr.dyn);
#    start.S handles no others
#  - _start is at offset 0 (the kmutil entry point)
#  - the exception vectors are 2 KiB aligned
#  - the raw image size is a multiple of the 16 KiB page size
#
# Inputs: -DREADELF=<llvm-readelf> -DELF=<crab-boot.elf> -DBIN=<crab-boot.bin>

execute_process(COMMAND ${READELF} -r ${ELF} OUTPUT_VARIABLE relocs
                COMMAND_ERROR_IS_FATAL ANY)
string(REGEX MATCHALL "R_AARCH64_[A-Z0-9_]+" types "${relocs}")
set(nrel 0)
foreach(t IN LISTS types)
  if(NOT t STREQUAL "R_AARCH64_RELATIVE")
    message(FATAL_ERROR "check: unexpected relocation ${t}")
  endif()
  math(EXPR nrel "${nrel} + 1")
endforeach()
# Packed relative relocations (.relr.dyn, decoded by start.S) are relative
# by definition; count them as well.
if(relocs MATCHES "'\\.relr\\.dyn' at offset 0x[0-9a-f]+ contains ([0-9]+) entries")
  math(EXPR nrel "${nrel} + ${CMAKE_MATCH_1}")
endif()

execute_process(COMMAND ${READELF} -s ${ELF} OUTPUT_VARIABLE syms
                COMMAND_ERROR_IS_FATAL ANY)

function(symbol_value name out)
  string(REGEX MATCH "[0-9]+: ([0-9a-f]+) +[0-9]+ [A-Z]+ +[A-Z]+ +[A-Z]+ +[0-9A-Z]+ ${name}\n"
         m "${syms}")
  if(NOT m)
    message(FATAL_ERROR "check: symbol ${name} not found")
  endif()
  math(EXPR v "0x${CMAKE_MATCH_1}")
  set(${out} ${v} PARENT_SCOPE)
endfunction()

symbol_value(_start start)
if(NOT start EQUAL 0)
  message(FATAL_ERROR "check: _start is at ${start}, expected 0")
endif()

symbol_value(exceptionVectors vec)
math(EXPR rem "${vec} % 2048")
if(NOT rem EQUAL 0)
  message(FATAL_ERROR "check: exception vectors at ${vec} are not 2 KiB aligned")
endif()

file(SIZE ${BIN} binsize)
math(EXPR rem "${binsize} % 16384")
if(NOT rem EQUAL 0)
  message(FATAL_ERROR "check: image is ${binsize} bytes, not a multiple of 16 KiB")
endif()

message(STATUS "check: ok, ${binsize} bytes (${nrel} relative relocation entries)")
