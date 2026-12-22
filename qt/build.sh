#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
#
# Builds the Qt port for crab-boot (docs/QT.md):
#
#   qt/build.sh fetch      download and unpack sources, apply qt/overlay and
#                          qt/patches
#   qt/build.sh sysroot    picolibc, compiler-rt builtins, libc++/libc++abi/
#                          libunwind for aarch64-none-elf
#   qt/build.sh posix      rebuild only the POSIX-lite layer (qt/posix; also
#                          part of the sysroot step)
#   qt/build.sh qt         qtbase, then qtdeclarative (shaders are compiled
#                          by the host Qt's qsb)
#                          (also separately: qtbase, qtmodules)
#   qt/build.sh all        everything above, in order
#
# Output goes to $CRAB_QT_WORK (default: <repo>/build-qt):
#   dl/  downloads   src/  unpacked sources   build/  build trees
#   sysroot/  C/C++ runtime   qt/  installed Qt for the target

set -euo pipefail

qtDir=$(cd "$(dirname "$0")" && pwd)
repoDir=$(dirname "$qtDir")
# shellcheck source=versions.env
. "$qtDir/versions.env"

work=${CRAB_QT_WORK:-$repoDir/build-qt}
dl=$work/dl
src=$work/src
bld=$work/build
sysroot=$work/sysroot
qtPrefix=$work/qt
hostQt=${QT_HOST_PATH:-$QT_HOST_PATH_DEFAULT}
jobs=${JOBS:-$(sysctl -n hw.ncpu 2>/dev/null || nproc)}

llvmBin=${LLVM_BIN:-/opt/homebrew/opt/llvm/bin}
lldBin=${LLD_BIN:-/opt/homebrew/opt/lld/bin}
[ -x "$lldBin/ld.lld" ] || lldBin=$llvmBin
triple=aarch64-none-elf

# Code generation shared by every target library. The image is a static
# PIE (only R_AARCH64_RELATIVE relocations) entered with the MMU off and
# running with it on afterwards (docs/QT.md): small code model, local-exec
# TLS, sections split for --gc-sections. No C++ exceptions and no unwind
# tables anywhere (docs/QT.md, "Size").
targetFlags="--target=$triple -mcpu=apple-m1 -fPIE -mbranch-protection=none \
-ffunction-sections -fdata-sections -ftls-model=local-exec \
-fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables \
-D__paguro__=1 -D_GNU_SOURCE=1 -D_POSIX_TIMERS=1 -D_POSIX_MONOTONIC_CLOCK=200112L"

log() { printf '\033[1m== %s\033[0m\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

checkSha() { # file expected
	[ -n "$2" ] || { log "no hash recorded for $(basename "$1"):"; shasum -a 256 "$1"; return; }
	echo "$2  $1" | shasum -a 256 -c --quiet - || die "hash mismatch: $1"
}

# ---------------------------------------------------------------- fetch

fetchOne() { # url file sha
	[ -f "$dl/$2" ] || { log "downloading $2"; curl -fL --retry 3 -o "$dl/$2.part" "$1"; mv "$dl/$2.part" "$dl/$2"; }
	checkSha "$dl/$2" "$3"
}

applyQtChanges() { # module dir
	local mod=$1 dir=$2 p
	if [ -d "$qtDir/overlay/$mod" ]; then
		(cd "$qtDir/overlay/$mod" && find . -type f) | while read -r f; do
			mkdir -p "$dir/$(dirname "$f")"
			cp "$qtDir/overlay/$mod/$f" "$dir/$f"
		done
	fi
	for p in "$qtDir/patches/$mod"/*.patch; do
		[ -f "$p" ] || continue
		log "patch $mod: $(basename "$p")"
		patch -d "$dir" -p1 --forward --batch -s < "$p" ||
			die "$(basename "$p") does not apply to $mod $QT_VERSION: refresh it"
	done
}

doFetch() {
	mkdir -p "$dl" "$src"
	local m sha
	for m in $QT_MODULES; do
		sha=$(eval echo "\${SHA256_$m:-}")
		fetchOne "$QT_URL_BASE/$m-everywhere-src-$QT_VERSION.tar.xz" \
			"$m-everywhere-src-$QT_VERSION.tar.xz" "$sha"
		if [ ! -d "$src/$m-$QT_VERSION" ]; then
			log "unpacking $m"
			rm -rf "$src/.$m.tmp" && mkdir -p "$src/.$m.tmp"
			tar -xf "$dl/$m-everywhere-src-$QT_VERSION.tar.xz" -C "$src/.$m.tmp"
			mv "$src/.$m.tmp/$m-everywhere-src-$QT_VERSION" "$src/$m-$QT_VERSION"
			rm -rf "$src/.$m.tmp"
			applyQtChanges "$m" "$src/$m-$QT_VERSION"
		fi
	done

	fetchOne "$PICOLIBC_URL" "picolibc-$PICOLIBC_VERSION.tar.gz" "$SHA256_picolibc"
	[ -d "$src/picolibc-$PICOLIBC_VERSION" ] ||
		tar -xzf "$dl/picolibc-$PICOLIBC_VERSION.tar.gz" -C "$src"

	if [ ! -d "$src/llvm-project-$LLVM_VERSION" ]; then
		log "llvm-project $LLVM_VERSION (runtimes only)"
		git clone -q --depth 1 --branch "llvmorg-$LLVM_VERSION" \
			--filter=blob:none --sparse "$LLVM_GIT" "$src/llvm-project-$LLVM_VERSION"
		git -C "$src/llvm-project-$LLVM_VERSION" sparse-checkout set --no-cone \
			/runtimes /libcxx /libcxxabi /libunwind /compiler-rt /cmake \
			/llvm/cmake /llvm/utils/llvm-lit /libc /third-party
	fi
}

# -------------------------------------------------------------- sysroot

doSysroot() {
	local cc=$llvmBin/clang
	[ -x "$cc" ] || die "no clang in $llvmBin"
	"$cc" --version | grep -q "version $LLVM_VERSION" ||
		log "warning: $cc is not LLVM $LLVM_VERSION; libc++ may not match"
	mkdir -p "$bld" "$sysroot"

	# meson, for picolibc, and fonttools, for the font subsets in the
	# image (src/qt/CMakeLists.txt), in a private virtualenv.
	local venv=$work/venv
	[ -x "$venv/bin/python3" ] || python3 -m venv "$venv"
	[ -x "$venv/bin/meson" ] || "$venv/bin/pip" -q install "meson==1.9.0"
	[ -x "$venv/bin/pyftsubset" ] || "$venv/bin/pip" -q install "fonttools==4.60.1"

	log "picolibc $PICOLIBC_VERSION"
	local pb=$bld/picolibc
	mkdir -p "$pb"
	# shellcheck disable=SC2086
	cat > "$pb/cross.txt" <<-EOF
	[binaries]
	c = ['$cc', $(printf "'%s', " $targetFlags) '-nostdlib']
	ar = '$llvmBin/llvm-ar'
	strip = '$llvmBin/llvm-strip'
	[built-in options]
	c_link_args = ['-fuse-ld=lld', '--ld-path=$lldBin/ld.lld']
	[host_machine]
	system = 'none'
	cpu_family = 'aarch64'
	cpu = 'aarch64'
	endian = 'little'
	[properties]
	skip_sanity_check = true
	EOF
	[ -f "$pb/build/build.ninja" ] ||
		"$venv/bin/meson" setup "$pb/build" "$src/picolibc-$PICOLIBC_VERSION" \
			--cross-file "$pb/cross.txt" --prefix "$sysroot" \
			-Dincludedir=include -Dlibdir=lib -Dspecsdir=none \
			-Dmultilib=false -Dpicocrt=false -Dsemihost=false \
			-Dtests=false -Dsingle-thread=true -Dthread-local-storage=true \
			-Dtls-model=local-exec -Dio-long-long=true -Dio-pos-args=true \
			-Dformat-default=double -Dfortify-source=none \
			-Dposix-console=false -Dstdio-exit-flush=false \
			-Dbuildtype=release
	"$venv/bin/meson" install -C "$pb/build" --quiet

	# pthread.h and friends, needed by libc++ below.
	doPosix

	local llvmSrc=$src/llvm-project-$LLVM_VERSION
	local common=(
		-G Ninja -DCMAKE_BUILD_TYPE=Release
		-DCMAKE_SYSTEM_NAME=Generic -DCMAKE_SYSTEM_PROCESSOR=aarch64
		-DCMAKE_C_COMPILER="$cc" -DCMAKE_CXX_COMPILER="$llvmBin/clang++"
		-DCMAKE_ASM_COMPILER="$cc"
		-DCMAKE_AR="$llvmBin/llvm-ar" -DCMAKE_RANLIB="$llvmBin/llvm-ranlib"
		-DCMAKE_C_COMPILER_TARGET=$triple -DCMAKE_CXX_COMPILER_TARGET=$triple
		-DCMAKE_ASM_COMPILER_TARGET=$triple
		-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY
		-DCMAKE_C_FLAGS="$targetFlags --sysroot=$sysroot"
		-DCMAKE_CXX_FLAGS="$targetFlags --sysroot=$sysroot"
		-DCMAKE_ASM_FLAGS="$targetFlags --sysroot=$sysroot"
		-DCMAKE_INSTALL_PREFIX="$sysroot"
	)

	log "compiler-rt builtins"
	cmake -S "$llvmSrc/compiler-rt/lib/builtins" -B "$bld/builtins" "${common[@]}" \
		-DCOMPILER_RT_BAREMETAL_BUILD=ON -DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON \
		-DCOMPILER_RT_BUILTINS_ENABLE_PIC=ON \
		-DLLVM_ENABLE_PER_TARGET_RUNTIME_DIR=ON -DCOMPILER_RT_OS_DIR="" >/dev/null
	ninja -C "$bld/builtins" install >/dev/null
	# Flat layout: lib/libclang_rt.builtins.a next to libc.a.
	find "$sysroot/lib" -name 'libclang_rt.builtins*.a' ! -path "$sysroot/lib/libclang_rt.builtins.a" \
		-exec mv {} "$sysroot/lib/libclang_rt.builtins.a" \;

	# Without exceptions: no unwinder (libunwind) at all.
	log "libc++, libc++abi"
	cmake -S "$llvmSrc/runtimes" -B "$bld/runtimes" "${common[@]}" \
		-DLLVM_ENABLE_RUNTIMES="libcxx;libcxxabi" \
		-DRUNTIMES_USE_LIBC=picolibc \
		-DLIBCXX_ENABLE_SHARED=OFF -DLIBCXXABI_ENABLE_SHARED=OFF \
		-DLIBCXX_SHARED_OUTPUT_NAME=c++-shared -DLIBCXXABI_SHARED_OUTPUT_NAME=c++abi-shared \
		-DLIBCXX_ENABLE_THREADS=ON -DLIBCXXABI_ENABLE_THREADS=ON \
		-DLIBCXX_HAS_PTHREAD_API=ON -DLIBCXXABI_HAS_PTHREAD_API=ON \
		-DLIBCXX_ENABLE_MONOTONIC_CLOCK=ON -DLIBCXX_ENABLE_RANDOM_DEVICE=OFF \
		-DLIBCXX_ENABLE_FILESYSTEM=OFF -DLIBCXX_ENABLE_WIDE_CHARACTERS=ON \
		-DLIBCXX_ENABLE_LOCALIZATION=ON -DLIBCXX_ENABLE_UNICODE=ON \
		-DLIBCXX_ENABLE_EXCEPTIONS=OFF -DLIBCXXABI_ENABLE_EXCEPTIONS=OFF -DLIBCXX_ENABLE_RTTI=ON \
		-DLIBCXX_USE_COMPILER_RT=ON -DLIBCXXABI_USE_COMPILER_RT=ON \
		-DLIBCXXABI_BAREMETAL=ON -DLIBCXXABI_USE_LLVM_UNWINDER=OFF \
		-DLIBCXXABI_NON_DEMANGLING_TERMINATE=ON \
		-DLIBCXX_INCLUDE_BENCHMARKS=OFF -DLIBCXX_INCLUDE_TESTS=OFF \
		-DLIBCXXABI_INCLUDE_TESTS=OFF \
		-DLIBCXX_ENABLE_STATIC_ABI_LIBRARY=OFF \
		-DLIBCXX_INSTALL_MODULES=OFF >/dev/null
	ninja -C "$bld/runtimes" install >/dev/null
	log "sysroot ready: $sysroot"
}

# ---------------------------------------------------------------- posix

doPosix() {
	log "POSIX-lite"
	cmake -S "$qtDir/posix" -B "$bld/posix" -G Ninja \
		-DCMAKE_TOOLCHAIN_FILE="$qtDir/toolchain-paguro.cmake" \
		-DCRAB_QT_SYSROOT="$sysroot" -DCMAKE_INSTALL_PREFIX="$sysroot" >/dev/null
	ninja -C "$bld/posix" install >/dev/null
}

# ------------------------------------------------------------------- qt

qtToolchain() {
	echo -DCMAKE_TOOLCHAIN_FILE="$qtDir/toolchain-paguro.cmake" \
		-DCRAB_QT_SYSROOT="$sysroot" -DCRAB_QT_PREFIX="$qtPrefix" \
		-DQT_HOST_PATH="$hostQt" -DCMAKE_INSTALL_PREFIX="$qtPrefix" \
		-DQT_QMAKE_TARGET_MKSPEC=paguro-clang
}

# FRESH=1 starts the module's build tree from scratch (needed after a
# change to the toolchain file or to qt/features.cmake).
buildQtModule() { # module [extra cmake args]
	local m=$1; shift
	[ -x "$hostQt/bin/qmake" ] || die "no host Qt at $hostQt (set QT_HOST_PATH)"
	log "$m $QT_VERSION"
	[ "${FRESH:-0}" = 1 ] && rm -rf "$bld/$m"
	if [ ! -f "$bld/$m/build.ninja" ]; then
		# shellcheck disable=SC2046
		cmake -S "$src/$m-$QT_VERSION" -B "$bld/$m" -G Ninja $(qtToolchain) \
			-C "$qtDir/features.cmake" "$@" > "$bld/$m.configure.log" 2>&1 ||
			{ tail -40 "$bld/$m.configure.log"; die "configure $m failed ($bld/$m.configure.log)"; }
	fi
	ninja -C "$bld/$m" -j "$jobs"
	ninja -C "$bld/$m" install >/dev/null
}

doQtBase() {
	mkdir -p "$bld"
	buildQtModule qtbase
}

doQtModules() {
	buildQtModule qtdeclarative -DCMAKE_PREFIX_PATH="$qtPrefix"
	log "Qt ready: $qtPrefix"
}

[ $# -gt 0 ] || set -- all
for step in "$@"; do
	case $step in
	fetch) doFetch ;;
	sysroot) doSysroot ;;
	posix) doPosix ;;
	qtbase) doQtBase ;;
	qtmodules) doQtModules ;;
	qt) doQtBase; doQtModules ;;
	all) doFetch; doSysroot; doQtBase; doQtModules ;;
	*) die "unknown step $step (fetch, sysroot, posix, qtbase, qtmodules, qt, all)" ;;
	esac
done
