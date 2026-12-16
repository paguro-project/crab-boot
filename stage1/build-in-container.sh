#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Runs inside the stage 1 container (see build.sh). Expects:
#   /src    docker volume: kernel sources and build tree (case-sensitive)
#   /stage1 this directory (read-only)
#   /out    output directory on the host
set -eu

KVER="${KVER:?}"
SRC=/src/linux-$KVER
OBJ=/src/build-$KVER
OUT=/out

if [ ! -d "$SRC/.git" ]; then
    echo ">> cloning Linux $KVER"
    git clone --quiet --depth 1 --branch "$KVER" \
        https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git "$SRC"
fi

echo ">> configuring (allnoconfig + stage1/kernel.config)"
mkdir -p "$OBJ"
make -C "$SRC" O="$OBJ" -s allnoconfig
"$SRC/scripts/kconfig/merge_config.sh" -m -O "$OBJ" "$OBJ/.config" \
    /stage1/kernel.config >/dev/null
make -C "$SRC" O="$OBJ" -s olddefconfig

# Every option of the fragment must survive olddefconfig.
missing=0
while IFS= read -r line; do
    case "$line" in CONFIG_*=*) ;; *) continue ;; esac
    if ! grep -qx "$line" "$OBJ/.config"; then
        echo "   not set: $line"
        missing=1
    fi
done < /stage1/kernel.config
[ "$missing" = 0 ] || echo "!! some options were dropped (dependencies), see above"

echo ">> building Image and t8103-j313.dtb with $(nproc) jobs"
make -C "$SRC" O="$OBJ" -s -j"$(nproc)" Image apple/t8103-j313.dtb

echo ">> building initramfs"
ROOT=$(mktemp -d)
mkdir -p "$ROOT/bin" "$ROOT/dev" "$ROOT/proc" "$ROOT/sys" "$ROOT/tmp"
cp /bin/busybox "$ROOT/bin/busybox"
for app in $("$ROOT/bin/busybox" --list); do
    [ "$app" = busybox ] || ln -s busybox "$ROOT/bin/$app"
done
cp /stage1/initramfs/init "$ROOT/init"
chmod +x "$ROOT/init"
(cd "$ROOT" && find . | cpio -o -H newc --quiet | gzip -9) > "$OUT/initramfs.cpio.gz"
rm -rf "$ROOT"

cp "$OBJ/arch/arm64/boot/Image" "$OUT/Image"
cp "$OBJ/arch/arm64/boot/dts/apple/t8103-j313.dtb" "$OUT/t8103-j313.dtb"
cp "$OBJ/.config" "$OUT/kernel.config"
echo "$KVER" > "$OUT/version"
ls -l "$OUT"
