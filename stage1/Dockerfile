# SPDX-License-Identifier: GPL-2.0
# Build environment for the stage 1 Linux kernel and initramfs.
# Native arm64 (colima on Apple Silicon): no cross-compiler needed.
FROM debian:trixie

RUN apt-get update && apt-get install -y --no-install-recommends \
        bc bison build-essential busybox-static ca-certificates cpio \
        device-tree-compiler flex git kmod libelf-dev libssl-dev \
        python3 rsync xz-utils \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
