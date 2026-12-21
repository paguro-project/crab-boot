#!/bin/sh
# Runs inside the container: /recipe is tools/kernel, /out the artifacts,
# /build a volume kept between runs. Versions come from /recipe/versions
# (environment variables of the same name override them).
set -eu
JOBS=$(nproc)
. /recipe/versions
LINUX_URL=${LINUX_URL_OVERRIDE:-$LINUX_URL}
LINUX_COMMIT=${LINUX_COMMIT_OVERRIDE:-$LINUX_COMMIT}

# ---- BusyBox: release tarball, checked, own config, static ----------
BB=busybox-$BUSYBOX_VERSION
BBDIR=/build/$BB
BBSTAMP=$BBDIR/.paguro-$(cat /recipe/busybox.config /recipe/busybox-paguro.h | sha256sum | cut -c1-16)
if [ ! -x "$BBDIR/busybox" ] || [ ! -e "$BBSTAMP" ]; then
    mkdir -p /build/dl
    TAR=/build/dl/$BB.tar.bz2
    if [ ! -e "$TAR" ]; then
        curl -fsSL -o "$TAR.part" "https://busybox.net/downloads/$BB.tar.bz2"
        mv "$TAR.part" "$TAR"
    fi
    echo "$BUSYBOX_SHA256  $TAR" | sha256sum -c -
    rm -rf "$BBDIR"
    tar -xjf "$TAR" -C /build
    cd "$BBDIR"
    make -s defconfig >/dev/null
    # Each fragment line replaces the option it names.
    grep -E '^(CONFIG_|# CONFIG_)' /recipe/busybox.config | while read -r l; do
        opt=$(echo "$l" | sed -E 's/^# (CONFIG_[A-Z0-9_]+) is not set/\1/; s/=.*//')
        sed -i -E "/^(# )?$opt[ =]/d" .config
        echo "$l" >> .config
    done
    yes "" | make -s oldconfig >/dev/null
    make -s -j"$JOBS" 2>&1 | grep -v "warning\|note:\|^ *[0-9]* |\|^ *|\|In function" || true
    [ -x busybox ] || { echo "busybox build failed" >&2; exit 1; }
    touch "$BBSTAMP"
fi
"$BBDIR/busybox" | head -n 1

# ---- Linux: the pinned commit, shallow --------------------------------
if [ "$(git -C /build/linux rev-parse HEAD 2>/dev/null)" != "$LINUX_COMMIT" ]; then
    rm -rf /build/linux
    git init -q /build/linux
    git -C /build/linux fetch -q --depth 1 "$LINUX_URL" "$LINUX_COMMIT"
    git -C /build/linux checkout -q FETCH_HEAD
fi
cd /build/linux
# Back to the pristine commit, then the Paguro overlay on top: its own
# files plus one hook line per Kconfig/Makefile.
git checkout -q -- .
git clean -qfd
rsync -a /recipe/paguro/ ./
sed -i 's|^endmenu$|source "drivers/paguro/Kconfig"\n\nendmenu|' drivers/Kconfig
echo 'obj-y				+= paguro/' >> drivers/Makefile
echo 'dtb-$(CONFIG_ARCH_APPLE) += t8103-j313-paguro.dtb' >> \
    arch/arm64/boot/dts/apple/Makefile

# ---- initramfs: Paguro's BusyBox and /init ----------------------------
rm -rf /build/initramfs
mkdir -p /build/initramfs/bin /build/initramfs/dev /build/initramfs/proc \
         /build/initramfs/sys /build/initramfs/tmp
cp "$BBDIR/busybox" /build/initramfs/bin/busybox
cp /recipe/init /build/initramfs/init
chmod 755 /build/initramfs/init

# ---- kernel: defconfig + paguro.config --------------------------------
make -s defconfig
scripts/kconfig/merge_config.sh -m .config /recipe/paguro.config >/dev/null
make -s olddefconfig
# Every option the fragment sets must have survived (a typo, or a
# dependency it lacks, shows here instead of as a missing driver).
grep -E '^CONFIG_' /recipe/paguro.config | while read -r l; do
    grep -qxF "$l" .config || { echo "paguro.config: $l not applied" >&2; exit 1; }
done

make -j"$JOBS" Image
make -j"$JOBS" apple/t8103-j313-paguro.dtb

mkdir -p /out
cp arch/arm64/boot/Image /out/Image
cp arch/arm64/boot/dts/apple/t8103-j313-paguro.dtb /out/t8103-j313-paguro.dtb
rm -f /out/t8103-j313.dtb
cp .config /out/config
cp System.map /out/System.map
make -s kernelrelease > /out/release
git -C /build/linux log -1 --format='%H %s' > /out/source
"$BBDIR/busybox" | head -n 1 > /out/busybox
ls -l /out
