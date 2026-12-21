#!/bin/sh
# Builds the Paguro kernel image in a Debian arm64 container (Docker,
# e.g. colima): Linux at the commit in tools/kernel/versions plus the
# Paguro drivers (paguro/) and options (paguro.config), with Paguro's own
# BusyBox initramfs built in, and the j313 Paguro device tree.
# Artifacts in build/kernel/, EFI partition content in build/kernel/esp.
#   tools/kernel/build.sh
# Update the kernel or BusyBox: edit tools/kernel/versions. One-off
# overrides: LINUX_COMMIT=... LINUX_URL=... tools/kernel/build.sh
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
# paguro-project: the first parent folder holding ref/ (or the worktree's
# own parent when there is none).
ROOT="$HERE"
while [ "$ROOT" != / ] && [ ! -d "$ROOT/ref" ]; do
    ROOT=$(dirname "$ROOT")
done
[ "$ROOT" != / ] || ROOT=$(cd "$HERE/../.." && pwd)
OUT="${KERNEL_OUT:-$ROOT/build/kernel}"

docker build -t paguro-kernel-build "$HERE"
docker volume create paguro-kernel-tree >/dev/null
mkdir -p "$OUT"
docker run --rm \
    -e LINUX_COMMIT_OVERRIDE="${LINUX_COMMIT:-}" \
    -e LINUX_URL_OVERRIDE="${LINUX_URL:-}" \
    -v "$HERE":/recipe:ro \
    -v "$OUT":/out \
    -v paguro-kernel-tree:/build \
    paguro-kernel-build sh /recipe/build-in-container.sh

# Stage the EFI partition content for install-esp.sh: a Boot Loader
# Specification entry naming the kernel and the Paguro device tree.
# crab-boot adds maxcpus=1 pd_ignore_unused clk_ignore_unused itself.
ESP="$OUT/esp"
DTB=t8103-j313-paguro.dtb
rm -rf "$ESP"
mkdir -p "$ESP/loader/entries" "$ESP/paguro"
cp -X "$OUT/Image" "$OUT/$DTB" "$ESP/paguro/"
printf 'timeout 5\n' > "$ESP/loader/loader.conf"
cat > "$ESP/loader/entries/paguro.conf" <<CONF
# Paguro kernel, built by crab-boot tools/kernel/build.sh
# (linux $(cut -c1-12 "$OUT/source"), $(cat "$OUT/busybox" | cut -d' ' -f1-3)).
title      Paguro Linux
version    $(cat "$OUT/release")
sort-key   paguro
linux      /paguro/Image
devicetree /paguro/$DTB
options    console=tty0 loglevel=4 fbcon=font:TER16x32
CONF
# Debug entries (debug-entries): the same kernel with extra options.
grep -v '^#' "$HERE/debug-entries" 2>/dev/null | while IFS='|' read -r f t o; do
    [ -n "$f" ] || continue
    sed -e "s|^title .*|title      $t|" -e "s|^sort-key .*|sort-key   paguro-$f|" \
        -e "s|^options .*|& $o|" \
        "$ESP/loader/entries/paguro.conf" > "$ESP/loader/entries/$f.conf"
done
ls "$ESP/loader/entries"
echo "staged $ESP (install: sudo sh tools/kernel/install-esp.sh <EFI partition>)"
