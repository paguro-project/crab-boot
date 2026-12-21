# Build environment for the Paguro kernel image (native arm64): compilers
# and tools only. Linux and BusyBox are built from source (versions).
FROM debian:trixie
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential bc bison flex libssl-dev libelf-dev cpio git \
        python3 kmod ca-certificates rsync curl bzip2 \
    && rm -rf /var/lib/apt/lists/*
