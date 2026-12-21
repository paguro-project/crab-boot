#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Builds and runs dt_test in a Debian container (gcc, libc, dtc) against a
# t8103-j313.dtb, and prints the patched nodes.
#
# Usage: tests/host/run.sh [path/to/t8103-j313.dtb]
# The DTB comes from a mainline Linux build (the t8103-j313 device tree in
# arch/arm64/boot/dts/apple); the default path is build/t8103-j313.dtb.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
DTB=${1:-$ROOT/build/t8103-j313.dtb}
if [ ! -f "$DTB" ]; then
    echo "DTB not found: $DTB (pass the path as the first argument)" >&2
    exit 1
fi
docker run --rm -v "$ROOT":/crab:ro -v "$DTB":/in/t8103-j313.dtb:ro \
    debian:trixie sh -euc '
    apt-get update -qq >/dev/null
    apt-get install -y -qq --no-install-recommends \
        gcc g++ libc-dev device-tree-compiler >/dev/null
    mkdir -p /tmp/env && cp /crab/tests/host/libfdt_env_host.h /tmp/env/libfdt_env.h
    # C++23 for crab-boot's own code, plain C for the vendored libfdt.
    g++ -O1 -Wall -std=c++23 -I/tmp/env -I/crab/src/dt -I/crab/src/dt/libfdt \
        -c /crab/tests/host/dt_test.cpp /crab/src/dt/dt.cpp
    gcc -O1 -Wall -I/tmp/env -I/crab/src/dt/libfdt \
        -c /crab/src/dt/libfdt/fdt.c /crab/src/dt/libfdt/fdt_ro.c \
        /crab/src/dt/libfdt/fdt_rw.c /crab/src/dt/libfdt/fdt_strerror.c \
        /crab/src/dt/libfdt/fdt_wip.c
    g++ -o /tmp/dt_test dt_test.o dt.o fdt.o fdt_ro.o fdt_rw.o \
        fdt_strerror.o fdt_wip.o
    /tmp/dt_test /in/t8103-j313.dtb /tmp/dt-test.dtb
    dtc -q -I dtb -O dts /tmp/dt-test.dtb > /tmp/dt-test.dts
    echo "== /memreserve/"; grep memreserve /tmp/dt-test.dts
    echo "== memory";      grep -A3 "memory@800000000 {" /tmp/dt-test.dts
    echo "== chosen";      sed -n "/chosen {/,/^\t};/p" /tmp/dt-test.dts | grep -v "^\s*$" | head -30
'