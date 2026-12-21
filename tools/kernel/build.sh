#!/bin/sh
# Builds the Paguro test kernel (ref/linux's commit) in a Debian arm64
# container (Docker, e.g. colima): Image with a built-in busybox
# initramfs, and the j313 device tree. Artifacts in build/kernel/.
#   tools/kernel/build.sh
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
# paguro-project: the first parent folder holding ref/linux.
ROOT="$HERE"
while [ "$ROOT" != / ] && [ ! -d "$ROOT/ref/linux" ]; do
    ROOT=$(dirname "$ROOT")
done
SRC="${LINUX_SRC:-$ROOT/ref/linux}"
[ -d "$SRC" ] || { echo "ref/linux not found: set LINUX_SRC" >&2; exit 1; }
# The commit ref/linux is at (override with LINUX_COMMIT).
COMMIT="${LINUX_COMMIT:-$(git -C "$SRC" rev-parse HEAD)}"
URL="${LINUX_URL:-$(git -C "$SRC" remote get-url origin)}"
OUT="${KERNEL_OUT:-$ROOT/build/kernel}"

docker build -t paguro-kernel-build "$HERE"
docker volume create paguro-kernel-tree >/dev/null
mkdir -p "$OUT"
docker run --rm \
    -e LINUX_COMMIT="$COMMIT" -e LINUX_URL="$URL" \
    -v "$HERE":/recipe:ro \
    -v "$OUT":/out \
    -v paguro-kernel-tree:/build \
    paguro-kernel-build sh /recipe/build-in-container.sh
