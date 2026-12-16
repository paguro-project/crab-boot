#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Build the stage 1 Linux kernel, device tree and initramfs in a container
# (colima/docker on the Mac). The kernel sources live in a docker volume:
# the Linux tree has file names that differ only in case, which APFS
# does not distinguish.
#
# Usage: stage1/build.sh [output dir]   (default: build/stage1)
set -eu

KVER="${KVER:-v7.3.9}"
HERE=$(cd "$(dirname "$0")" && pwd)
OUT="${1:-$HERE/../build/stage1}"
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)

if ! docker info >/dev/null 2>&1; then
    echo "error: docker is not running (start it with: colima start)" >&2
    exit 1
fi

docker build -q -t crab-stage1 "$HERE" >/dev/null
docker volume create crab-stage1-src >/dev/null
docker run --rm \
    -e KVER="$KVER" \
    -v crab-stage1-src:/src \
    -v "$HERE":/stage1:ro \
    -v "$OUT":/out \
    crab-stage1 sh /stage1/build-in-container.sh
