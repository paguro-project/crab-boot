#!/bin/sh
# Runs inside the container: /recipe is this folder, /out the
# artifacts. LINUX_URL/LINUX_COMMIT name the tree: ref/linux is a sparse,
# blob-less checkout (reference folders only), so the same commit is
# fetched shallow into the container's own case-sensitive file system.
set -eu
JOBS=$(nproc)

if [ "$(git -C /build/linux rev-parse HEAD 2>/dev/null)" != "$LINUX_COMMIT" ]; then
    rm -rf /build/linux
    git init -q /build/linux
    git -C /build/linux fetch -q --depth 1 "$LINUX_URL" "$LINUX_COMMIT"
    git -C /build/linux checkout -q FETCH_HEAD
fi
cd /build/linux

# Minimal initramfs: busybox and an /init that reports and stays up.
rm -rf /build/initramfs
mkdir -p /build/initramfs/bin /build/initramfs/dev /build/initramfs/proc \
         /build/initramfs/sys /build/initramfs/tmp
cp /bin/busybox /build/initramfs/bin/busybox
cp /recipe/init /build/initramfs/init
chmod 755 /build/initramfs/init

make defconfig
# Console on the framebuffer the bootloader leaves (simple-framebuffer
# node) and on the Apple UART; no debug info; initramfs built in so the
# first boot only needs Image + dtb.
scripts/config \
    --set-str LOCALVERSION "-paguro" \
    -d LOCALVERSION_AUTO \
    -e ARCH_APPLE \
    -e DRM -e DRM_SIMPLEDRM -e DRM_FBDEV_EMULATION \
    -e FRAMEBUFFER_CONSOLE -e FRAMEBUFFER_CONSOLE_DETECT_PRIMARY \
    -e FONTS -e FONT_8x16 \
    --keep-case -e FONT_TER16x32 \
    -e SERIAL_SAMSUNG -e SERIAL_SAMSUNG_CONSOLE \
    -e BLK_DEV_INITRD \
    --set-str INITRAMFS_SOURCE "/build/initramfs" \
    -d DEBUG_INFO -d DEBUG_INFO_DWARF_TOOLCHAIN_DEFAULT \
    -d DEBUG_INFO_DWARF4 -d DEBUG_INFO_DWARF5 -e DEBUG_INFO_NONE \
    -d DEBUG_INFO_BTF
make olddefconfig

make -j"$JOBS" Image
make -j"$JOBS" apple/t8103-j313.dtb

mkdir -p /out
cp arch/arm64/boot/Image /out/Image
cp arch/arm64/boot/dts/apple/t8103-j313.dtb /out/t8103-j313.dtb
cp .config /out/config
cp System.map /out/System.map
make -s kernelrelease > /out/release
git -C /build/linux log -1 --format='%H %s' > /out/source
ls -l /out
