# Linux build environment for the Paguro test kernel (native arm64).
FROM debian:trixie
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential bc bison flex libssl-dev libelf-dev cpio git \
        python3 kmod busybox-static ca-certificates rsync \
    && rm -rf /var/lib/apt/lists/*
