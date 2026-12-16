#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Builds and runs dt_test in the stage 1 container (gcc, libc, dtc) against
# build/stage1/t8103-j313.dtb, and prints the patched nodes.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
docker run --rm -v "$ROOT":/crab:ro -v "$ROOT/build":/out crab-stage1 sh -euc '
    mkdir -p /tmp/env && cp /crab/tests/host/libfdt_env_host.h /tmp/env/libfdt_env.h
    gcc -O1 -Wall -I/tmp/env -I/crab/src -I/crab/src/libfdt \
        /crab/tests/host/dt_test.c /crab/src/dt.c \
        /crab/src/libfdt/fdt.c /crab/src/libfdt/fdt_ro.c \
        /crab/src/libfdt/fdt_rw.c /crab/src/libfdt/fdt_strerror.c \
        /crab/src/libfdt/fdt_wip.c -o /tmp/dt_test
    /tmp/dt_test /out/stage1/t8103-j313.dtb /out/dt-test.dtb
    dtc -q -I dtb -O dts /out/dt-test.dtb > /out/dt-test.dts
    echo "== /memreserve/"; grep memreserve /out/dt-test.dts
    echo "== memory";      grep -A3 "memory@800000000 {" /out/dt-test.dts
    echo "== chosen";      sed -n "/chosen {/,/^\t};/p" /out/dt-test.dts | grep -v "^\s*$" | head -30
'
