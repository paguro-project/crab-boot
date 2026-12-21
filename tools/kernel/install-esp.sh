#!/bin/sh
# Copies the staged test kernel (build/kernel/esp: loader/entries and
# /paguro) onto an external drive's EFI System Partition, from macOS.
# crab-boot itself only reads that partition; this is the one writer.
#   sudo sh tools/kernel/install-esp.sh <partition: diskNsM or its UUID>
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT="$HERE"
while [ "$ROOT" != / ] && [ ! -d "$ROOT/build/kernel/esp" ]; do
    ROOT=$(dirname "$ROOT")
done
STAGE="${ESP_STAGE:-$ROOT/build/kernel/esp}"
PART="${1:?usage: sudo sh install-esp.sh <diskNsM or partition UUID>}"

[ -d "$STAGE/loader/entries" ] || { echo "no staged files in $STAGE" >&2; exit 1; }
[ "$(id -u)" = 0 ] || { echo "run with sudo (mounting an EFI partition needs root)" >&2; exit 1; }

# Refuse anything but an EFI System Partition (FAT) on an external disk.
INFO=$(diskutil info "$PART")
echo "$INFO" | grep -Eq "Partition Type: +EFI$" || { echo "$PART is not an EFI partition" >&2; exit 1; }
echo "$INFO" | grep -Eq "Device Location: +External" || { echo "$PART is not on an external disk" >&2; exit 1; }
echo "$INFO" | grep -Eq "File System Personality: +MS-DOS FAT" || { echo "$PART is not FAT" >&2; exit 1; }

diskutil mount "$PART" >/dev/null
MP=$(diskutil info "$PART" | sed -n 's/^ *Mount Point: *//p')
[ -n "$MP" ] || { echo "mount failed" >&2; exit 1; }
echo "EFI partition mounted on $MP"

# -X: no extended attributes, so no AppleDouble ._ files on the FAT.
# Entries the stage no longer has (old debug ones) go first.
rm -f "$MP"/loader/entries/debug-*.conf
cp -RX "$STAGE/." "$MP/"
sync
for f in paguro/Image paguro/t8103-j313-paguro.dtb loader/entries/paguro.conf; do
    a=$(shasum -a 256 "$STAGE/$f" | cut -d' ' -f1)
    b=$(shasum -a 256 "$MP/$f" | cut -d' ' -f1)
    [ "$a" = "$b" ] && echo "ok  $f" || { echo "MISMATCH $f" >&2; exit 1; }
done
find "$MP" -name '._*' -delete 2>/dev/null || true
diskutil unmount "$PART" >/dev/null
echo "done: unmounted $PART"
