#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""
Run crab-boot under QEMU (virt, EL2, MMU off) with a synthetic iBoot handoff:
a boot_args structure, a small fake ADT and a framebuffer in RAM. After a
few seconds the framebuffer is dumped through the QEMU monitor and saved as
a PNG so the console output can be inspected.

This validates relocation, the console, printf, the ADT walker and the
exception path. It says nothing about the real M1 hardware.

Usage: tests/qemu/run.py [--image build/crab-boot.bin] [--scenario ok|verbose|fault|usb|menu]
                         [--out build/qemu-ok.png]
(normally run through the CMake target: cmake --build --preset qemu-test)
"""

import argparse
import os
import struct
import subprocess
import sys
import tempfile
import time
import zlib

XHCI_BAR_PA = 0x20000000  # stub assigns the qemu-xhci BAR0 here
RAM_BASE = 0x40000000
RAM_SIZE = 1 << 30
BOOT_ARGS_PA = 0x40110000  # QEMU puts its own DTB at 0x40000000-0x40100000
ADT_PA = 0x40120000
STUB_PA = 0x40180000
IMAGE_PA = 0x40200800  # 2 KiB aligned but not page aligned, on purpose
FB_PA = 0x48000000
FB_W, FB_H = 2560, 1600
FB_STRIDE = FB_W * 4
# Panel format: depth 30 = x2r10g10b10 in 32-bit words, as on Apple
# Silicon panels; 32 (x8r8g8b8) when the window shows it through ramfb,
# which has no 10-bit format.
FB_DEPTH = 30
VIRT_BASE = 0xFFFFFE0007000000

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


# ---------------------------------------------------------------- ADT -----

def adt_prop(name, value):
    if isinstance(value, str):
        value = value.encode() + b"\0"
    nb = name.encode()
    assert len(nb) < 32
    data = nb.ljust(32, b"\0") + struct.pack("<I", len(value)) + value
    return data + b"\0" * (-len(data) % 4)


def adt_node(props, children=()):
    out = struct.pack("<II", len(props), len(children))
    out += b"".join(adt_prop(k, v) for k, v in props)
    out += b"".join(children)
    return out


def fake_adt(with_xhci=False):
    cpus = adt_node([("name", "cpus")], [
        adt_node([("name", f"cpu{i}"), ("reg", struct.pack("<I", i))])
        for i in range(2)
    ])
    chosen = adt_node([("name", "chosen"),
                       ("firmware-version", "qemu-fake-iboot")])
    if with_xhci:
        # The stub assigns the qemu-xhci BAR0 to XHCI_BAR_PA; advertise the
        # window the way the real ADT does: little-endian 32-bit cells,
        # #address-cells=2, and a `ranges` mapping the child window onto
        # the parent (here identity, so the reg stays XHCI_BAR_PA).
        arm_io = adt_node([("name", "arm-io"),
                           ("compatible", "arm-io,t8103"),
                           ("#address-cells", struct.pack("<I", 2)),
                           ("#size-cells", struct.pack("<I", 2)),
                           ("ranges",
                            struct.pack("<IIIIII",
                                        0, 0, 0, 0, 1, 0))],
                          [adt_node([("name", "xhci"),
                                     ("reg", struct.pack("<II",
                                                         XHCI_BAR_PA & 0xffffffff,
                                                         XHCI_BAR_PA >> 32))])])
    else:
        arm_io = adt_node([("name", "arm-io"),
                           ("compatible", "arm-io,t8103")])
    return adt_node([
        ("name", "device-tree"),
        ("compatible", b"J313AP\0AppleARM\0"),
        ("model", "MacBookAir10,1"),
        ("target-type", "J313"),
        ("#address-cells", struct.pack("<I", 2)),
        # Must be printed as "(hidden)" in the verbose dump.
        ("serial-number", "FAKESERIAL0123"),
        ("mlb-serial-number", "FAKEMLB456789"),
    ] + [
        # Enough lines to make the verbose console scroll.
        (f"filler-{i:02d}", struct.pack("<I", i)) for i in range(40)
    ], [chosen, cpus, arm_io])


# ---------------------------------------------------------- boot_args -----

def boot_args(adt_kva, adt_len, cmdline, image_size):
    video = struct.pack("<6Q", FB_PA, 0, FB_STRIDE, FB_W, FB_H, FB_DEPTH)
    ba = struct.pack("<HH4x", 2, 2)
    # Like iBoot: top_of_kernel_data is above the image (on the M1 it also
    # covers the ADT and boot_args, placed right after it).
    top = (IMAGE_PA + image_size + 0x10000 + 0x3FFF) & ~0x3FFF
    ba += struct.pack("<4Q", VIRT_BASE, RAM_BASE, RAM_SIZE, top)
    ba += video
    ba += struct.pack("<I4x", 0)
    ba += struct.pack("<QI", adt_kva, adt_len)
    assert len(ba) == 108
    ba += (cmdline.encode() + b"\0").ljust(608, b"\0")
    return ba


# ---------------------------------------------------------------- PNG -----

def write_png(path, raw, w, h, stride, scale_down=2):
    ow, oh = w // scale_down, h // scale_down
    rows = []
    for y in range(oh):
        line = bytearray(b"\0")
        base = y * scale_down * stride
        for x in range(ow):
            (px,) = struct.unpack_from("<I", raw, base + x * scale_down * 4)
            if FB_DEPTH == 30:
                r = (px >> 20) & 0x3FF
                g = (px >> 10) & 0x3FF
                b = px & 0x3FF
                line += bytes((r >> 2, g >> 2, b >> 2))
            else:
                line += bytes(((px >> 16) & 0xFF, (px >> 8) & 0xFF,
                               px & 0xFF))
        rows.append(bytes(line))
    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", ow, oh, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(b"".join(rows), 6))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


# ---------------------------------------------------------------- run -----

def guid_bytes(text):
    """GUID text to its on-disk form (first three fields little-endian)."""
    import uuid
    return uuid.UUID(text).bytes_le


GPT_ESP = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
GPT_LINUX = "0FC63DAF-8483-4772-8E79-3D69D8477DE4"
GPT_XBOOTLDR = "BC13C2FF-59E6-4262-A352-B275FD6F7172"


def make_fat(size, files, bits=32):
    """FAT16/32 image (Microsoft FAT spec 1.03) holding `files`
    ({"/dir/name": bytes}), written here independently of crab-boot's
    reader. 512-byte sectors and clusters; names that are not plain
    upper-case 8.3 get VFAT long-name entries."""
    bps, spc = 512, 1
    total = size // bps
    nfats = 2
    rsvd = 32 if bits == 32 else 1
    root_ent = 0 if bits == 32 else 512
    root_secs = root_ent * 32 // bps
    ent = 4 if bits == 32 else 2
    fatsz = 1
    while True:
        clusters = (total - rsvd - nfats * fatsz - root_secs) // spc
        need = -(-((clusters + 2) * ent) // bps)
        if need <= fatsz:
            break
        fatsz = need
    assert (clusters >= 65525) == (bits == 32), clusters
    data_off = (rsvd + nfats * fatsz + root_secs) * bps
    img = bytearray(size)
    fat = [0] * (clusters + 2)
    fat[0] = 0x0FFFFFF8 if bits == 32 else 0xFFF8
    fat[1] = 0x0FFFFFFF if bits == 32 else 0xFFFF
    eoc = 0x0FFFFFFF if bits == 32 else 0xFFFF
    nxt = [2]

    def alloc(data):
        n = max(1, -(-len(data) // bps))
        first = nxt[0]
        for i in range(n):
            fat[first + i] = first + i + 1 if i < n - 1 else eoc
        nxt[0] += n
        off = data_off + (first - 2) * bps
        img[off:off + len(data)] = data
        return first

    serial = [0]

    def short_and_lfn(name, attr, clus, size_):
        base, _, ext = name.partition(".")
        plain = (name.upper() == name and 0 < len(base) <= 8 and
                 len(ext) <= 3 and name.count(".") <= 1 and
                 all(c.isalnum() or c in "_-~" for c in base + ext))
        if plain:
            short = base.ljust(8).encode() + ext.ljust(3).encode()
        else:
            serial[0] += 1
            short = f"LFN~{serial[0]:04d}".encode() + b"   "
        e = bytearray(32)
        e[0:11] = short
        e[11] = attr
        e[20:22] = struct.pack("<H", clus >> 16)
        e[26:28] = struct.pack("<H", clus & 0xFFFF)
        e[28:32] = struct.pack("<I", size_)
        if plain:
            return bytes(e)
        s = 0
        for b in short:
            s = (((s & 1) << 7) + (s >> 1) + b) & 0xFF
        u = [ord(c) for c in name] + [0]
        while len(u) % 13:
            u.append(0xFFFF)
        parts = [u[i:i + 13] for i in range(0, len(u), 13)]
        out = b""
        for seq in range(len(parts), 0, -1):
            ch = parts[seq - 1]
            le = bytearray(32)
            le[0] = seq | (0x40 if seq == len(parts) else 0)
            le[11] = 0x0F
            le[13] = s
            for i, at in enumerate([1, 3, 5, 7, 9, 14, 16, 18, 20, 22,
                                    24, 28, 30]):
                le[at:at + 2] = struct.pack("<H", ch[i])
            out += bytes(le)
        return out + bytes(e)

    tree = {}
    for path, data in files.items():
        node = tree
        bits_ = [x for x in path.split("/") if x]
        for d in bits_[:-1]:
            node = node.setdefault(d, {})
        node[bits_[-1]] = data

    def write_dir(node, parent_clus, is_root):
        entries = []
        for name, val in node.items():
            if isinstance(val, dict):
                entries.append((name, 0x10, val))
            else:
                entries.append((name, 0x20, val))
        # Children first, so their clusters are known.
        raw = []
        for name, attr, val in entries:
            if attr == 0x10:
                raw.append((name, attr, None, val))
            else:
                raw.append((name, attr, alloc(val), len(val)))
        # Reserve this directory's clusters before the subdirectories.
        est = 2 + sum(1 + (len(n) + 12) // 13 for n, *_ in raw)
        own = None
        if not (is_root and bits != 32):
            own = alloc(bytes(max(est * 32, bps)))
        body = b""
        if not is_root:
            dot = bytearray(32)
            dot[0:11] = b".          "
            dot[11] = 0x10
            dot[26:28] = struct.pack("<H", own & 0xFFFF)
            dot[20:22] = struct.pack("<H", own >> 16)
            dd = bytearray(32)
            dd[0:11] = b"..         "
            dd[11] = 0x10
            pc = 0 if parent_clus is None else parent_clus
            dd[26:28] = struct.pack("<H", pc & 0xFFFF)
            dd[20:22] = struct.pack("<H", pc >> 16)
            body += bytes(dot) + bytes(dd)
        for name, attr, clus, val in raw:
            if attr == 0x10:
                clus = write_dir(val, None if is_root else own, False)
                body += short_and_lfn(name, 0x10, clus, 0)
            else:
                body += short_and_lfn(name, attr, clus, val)
        if own is None:
            off = data_off - root_secs * bps
            assert len(body) <= root_secs * bps
            img[off:off + len(body)] = body
            return 0
        off = data_off + (own - 2) * bps
        assert len(body) <= est * 32 + bps
        img[off:off + len(body)] = body
        return own

    root = write_dir(tree, None, True)
    bs = bytearray(512)
    bs[0:3] = b"\xEB\x58\x90"
    bs[3:11] = b"MSWIN4.1"
    struct.pack_into("<HBHBHHBH", bs, 11, bps, spc, rsvd, nfats, root_ent,
                     total if total < 0x10000 and bits != 32 else 0,
                     0xF8, 0 if bits == 32 else fatsz)
    struct.pack_into("<I", bs, 32, total if (total >= 0x10000 or
                                             bits == 32) else 0)
    if bits == 32:
        struct.pack_into("<IHHIHH", bs, 36, fatsz, 0, 0, root, 1, 6)
        bs[64], bs[66] = 0x80, 0x29
        bs[71:82] = b"CRABTEST   "
        bs[82:90] = b"FAT32   "
    else:
        bs[36], bs[38] = 0x80, 0x29
        bs[43:54] = b"CRABTEST   "
        bs[54:62] = b"FAT16   "
    bs[510:512] = b"\x55\xaa"
    img[0:512] = bs
    fat_bytes = b"".join(struct.pack("<I" if bits == 32 else "<H", v)
                         for v in fat)
    for i in range(nfats):
        off = (rsvd + i * fatsz) * bps
        img[off:off + len(fat_bytes)] = fat_bytes
    return img


# Boot Loader Specification test content (crab-boot lists, never loads).
BLS_ESP = {
    "/loader/loader.conf": b"timeout 3\n",
    "/loader/entries/debian-6.19.0-1-arm64.conf":
        b"title   Debian GNU/Linux 13\nversion 6.19.0-1-arm64\n"
        b"sort-key debian\nlinux   /debian/vmlinuz-6.19.0-1-arm64\n"
        b"initrd  /debian/initrd.img-6.19.0-1-arm64\n"
        b"options root=UUID=1234 rw quiet\n",
    "/loader/entries/debian-6.12.0-3-arm64.conf":
        b"title   Debian GNU/Linux 13\nversion 6.12.0-3-arm64\n"
        b"sort-key debian\nlinux   /debian/vmlinuz-6.12.0-3-arm64\n"
        # Long enough to span two 512-byte clusters.
        + b"# " + b"x" * 600 + b"\noptions root=UUID=1234 rw\n",
    "/loader/entries/fedora-x86.conf":
        b"title Fedora (x86_64)\narchitecture x64\n"
        b"linux /fedora/vmlinuz\n",
    "/loader/entries/gone.conf":
        b"title Old kernel\nlinux /old/vmlinuz-5.10\n",
    "/debian/vmlinuz-6.19.0-1-arm64": b"\x4d\x5a" + bytes(70000),
    "/debian/initrd.img-6.19.0-1-arm64": bytes(1000),
    "/debian/vmlinuz-6.12.0-3-arm64": b"\x4d\x5a" + bytes(5000),
}
BLS_XBOOTLDR = {
    "/boot/Image-6.13-asahi": b"\x4d\x5a" + bytes(3000),
    "/VMLINUZ": b"\x4d\x5a" + bytes(100),
    "/README.TXT": b"not a kernel\n",
}


def make_gpt_disk(size, parts=None):
    """Raw disk image with a protective MBR and primary and backup GPTs
    (UEFI 2.10 5.2.3, 5.3), CRCs from zlib (independent of crab-boot's).
    parts: (type GUID, first LBA, last LBA, name); last LBA -1 = up to
    the last usable block."""
    bs = 512
    blocks = size // bs
    disk = bytearray(size)
    n_entries, entry_size = 128, 128
    array_blocks = n_entries * entry_size // bs
    first_usable = 2 + array_blocks
    last_usable = blocks - 2 - array_blocks
    if parts is None:
        parts = [(GPT_ESP, 2048, 2048 + 4095, "EFI system"),
                 (GPT_LINUX, 2048 + 4096, -1, "Linux root")]
    contents = {}
    if isinstance(parts, dict):
        # One FAT32 ESP holding `parts` ({path: bytes}), the rest Linux.
        esp_first = 2048
        esp_n = max(40 << 11, -(-sum(len(d) for d in parts.values())
                                // 512) + (16 << 11))
        files = parts
        parts = [(GPT_ESP, esp_first, esp_first + esp_n - 1, "EFI system"),
                 (GPT_LINUX, esp_first + esp_n, -1, "Linux root")]
        contents[esp_first] = make_fat(esp_n * 512, files, 32)
    elif parts == "bls":
        # ESP: FAT32 with BLS entries; XBOOTLDR: FAT16, kernels by name.
        esp_first, esp_n = 2048, 40 << 11
        xb_first, xb_n = esp_first + esp_n, 8 << 11
        parts = [(GPT_ESP, esp_first, esp_first + esp_n - 1, "EFI system"),
                 (GPT_XBOOTLDR, xb_first, xb_first + xb_n - 1, "XBOOTLDR"),
                 (GPT_LINUX, xb_first + xb_n, -1, "Linux root")]
        contents[esp_first] = make_fat(esp_n * 512, BLS_ESP, 32)
        contents[xb_first] = make_fat(xb_n * 512, BLS_XBOOTLDR, 16)
    mbr = bytearray(512)
    mbr[446 + 4] = 0xEE
    mbr[446 + 8:446 + 12] = struct.pack("<I", 1)
    mbr[446 + 12:446 + 16] = struct.pack("<I", min(blocks - 1, 0xFFFFFFFF))
    mbr[510:512] = b"\x55\xaa"
    disk[0:512] = mbr
    array = bytearray(n_entries * entry_size)
    for i, (tguid, first, last, name) in enumerate(parts):
        if last < 0:
            last = last_usable
        e = guid_bytes(tguid) + guid_bytes(f"00000000-0000-4000-8000-{i + 1:012x}")
        e += struct.pack("<QQQ", first, last, 0)
        e += name.encode("utf-16-le").ljust(72, b"\0")
        array[i * entry_size:(i + 1) * entry_size] = e
    array_crc = zlib.crc32(array) & 0xFFFFFFFF

    def header(my_lba, alt_lba, entries_lba):
        h = bytearray(struct.pack(
            "<8sIIIIQQQQ16sQIII", b"EFI PART", 0x00010000, 92, 0, 0,
            my_lba, alt_lba, first_usable, last_usable,
            guid_bytes("12345678-1234-4123-8123-123456789abc"),
            entries_lba, n_entries, entry_size, array_crc))
        h[16:20] = struct.pack("<I", zlib.crc32(h) & 0xFFFFFFFF)
        return bytes(h).ljust(bs, b"\0")

    disk[bs:2 * bs] = header(1, blocks - 1, 2)
    disk[2 * bs:2 * bs + len(array)] = array
    backup_array = (blocks - 1 - array_blocks) * bs
    disk[backup_array:backup_array + len(array)] = array
    disk[(blocks - 1) * bs:] = header(blocks - 1, 1, blocks - 1 - array_blocks)
    for lba, data in contents.items():
        disk[lba * bs:lba * bs + len(data)] = data
    return disk


QEMU_MACHINE = ("virt,virtualization=on,gic-version=3,"
                "highmem-ecam=off,highmem-mmio=off")


def find_kernel():
    d = ROOT
    while d != os.path.dirname(d):
        k = os.path.join(d, "build", "kernel", "Image")
        if os.path.exists(k):
            return k
        d = os.path.dirname(d)
    return None


def boot_files(args, tmp):
    """ESP content for --boot-test: the Image, QEMU's virt device tree
    (dumped with the same machine options) and a BLS entry naming them."""
    kernel = args.kernel or find_kernel()
    if not kernel or not os.path.exists(kernel):
        sys.exit("boot-test: no kernel Image (tools/kernel/build.sh, or "
                 "--kernel)")
    dtb = os.path.join(tmp, "virt.dtb")
    subprocess.run(["qemu-system-aarch64", "-M",
                    QEMU_MACHINE + f",dumpdtb={dtb}", "-cpu", "max",
                    "-smp", "1", "-m", "1G", "-display", "none"],
                   check=True, capture_output=True)
    with open(kernel, "rb") as f:
        image = f.read()
    with open(dtb, "rb") as f:
        dtb_data = f.read()
    conf = (b"title      Paguro Linux (QEMU)\n"
            b"version    test\n"
            b"linux      /paguro/Image\n"
            b"devicetree /paguro/virt.dtb\n"
            b"options    console=ttyAMA0 earlycon=pl011,0x9000000 "
            b"panic=-1\n")
    return {"/loader/entries/paguro.conf": conf,
            "/paguro/Image": image,
            "/paguro/virt.dtb": dtb_data}


# DRM fourcc of the panel format for ramfb: x8r8g8b8 ("XR24"), see
# FB_DEPTH.
RAMFB_FOURCC = 0x34325258


def build_stub(tmp, bar_pa=None, ramfb=False):
    llvm = subprocess.run(["brew", "--prefix", "llvm"], capture_output=True,
                          text=True).stdout.strip()
    clang = os.path.join(llvm, "bin", "clang") if llvm else "clang"
    objcopy = os.path.join(llvm, "bin", "llvm-objcopy") if llvm else "llvm-objcopy"
    obj = os.path.join(tmp, "stub.o")
    elf = os.path.join(tmp, "stub.elf")
    out = os.path.join(tmp, "stub.bin")
    defines = [f"-DBOOT_ARGS_PA={BOOT_ARGS_PA:#x}", f"-DIMAGE_PA={IMAGE_PA:#x}"]
    if bar_pa is not None:
        defines.append(f"-DXHCI_BAR_PA={bar_pa:#x}")
    if ramfb:
        defines += [f"-DRAMFB_PA={FB_PA:#x}", f"-DRAMFB_FOURCC={RAMFB_FOURCC:#x}",
                    f"-DRAMFB_W={FB_W}", f"-DRAMFB_H={FB_H}",
                    f"-DRAMFB_STRIDE={FB_STRIDE}"]
    subprocess.run([clang, "--target=aarch64-none-elf", "-c", *defines,
                    os.path.join(ROOT, "tests", "qemu", "stub.S"), "-o", obj],
                   check=True)
    subprocess.run(["ld.lld", "--image-base=0", "-Ttext=0", "-e", "_stub", obj, "-o", elf], check=True)
    subprocess.run([objcopy, "-O", "binary", elf, out], check=True)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", default=os.path.join(ROOT, "build", "crab-boot.bin"))
    ap.add_argument("--scenario",
                    choices=("ok", "verbose", "fault", "usb", "menu"),
                    default="ok")
    ap.add_argument("--out")
    ap.add_argument("--log-test", action="store_true",
                    help="Qt image: L opens the boot log, Page Up scrolls "
                         "it, Esc closes it; each step must change the "
                         "panel")
    ap.add_argument("--qt", action="store_true",
                    help="Qt image (build-qtui): 16 KiB aligned load "
                         "address, menu scenario, UART log on the serial "
                         "port saved next to --out")
    ap.add_argument("--wait", type=float, default=4.0)
    ap.add_argument("--shots", default="",
                    help="comma-separated seconds from QEMU start for "
                         "framebuffer captures; default is a single capture "
                         "after --wait")
    ap.add_argument("--gui", action="store_true",
                    help="show the QEMU window instead of -display none "
                         "(for testing the usb keyboard)")
    ap.add_argument("--ramfb", action="store_true",
                    help="show the panel through QEMU's ramfb (on with "
                         "--gui); the capture also saves QEMU's own "
                         "screendump of it")
    ap.add_argument("--args", default="",
                    help="extra boot arguments, e.g. \"-v\" or "
                         "\"crab-menu-demo\"")
    ap.add_argument("--interactive", action="store_true",
                    help="keep QEMU running until Ctrl-C instead of "
                         "capturing shots and quitting")
    ap.add_argument("--scroll-test", action="store_true",
                    help="headless keyboard test: after the verbose boot "
                         "settles, capture the framebuffer, inject arrow "
                         "keys through the QEMU monitor and re-capture so "
                         "the scroll can be verified from the PNGs")
    ap.add_argument("--type-keys", default="",
                    help="scroll-test extra: comma-separated QEMU key names "
                         "(e.g. h,i,ret) typed after the scroll checks; the "
                         "frame is saved as -scroll-typed for checking the "
                         "keys: echo line")
    ap.add_argument("--boot-wait", type=float, default=40.0,
                    help="seconds to let the verbose boot run before the "
                         "scroll test injects keys (default 40)")
    ap.add_argument("--scroll-keys", type=int, default=12,
                    help="arrow-key presses per direction (default 12)")
    ap.add_argument("--key-hold-ms", type=int, default=150,
                    help="hold time per injected key in ms (default 150)")
    ap.add_argument("--key-gap", type=float, default=0.5,
                    help="seconds between key presses (default 0.5); a "
                         "scroll redraws the whole 2560x1600 panel, slow "
                         "under TCG, and QEMU's usb-kbd folds a release "
                         "and the next press of the same key into one "
                         "report if the guest has not polled in between")
    ap.add_argument("--mouse-test", action="store_true",
                    help="headless mouse test: after the verbose boot "
                         "settles, move the usb-mouse, click and turn the "
                         "wheel through the QEMU monitor, capturing the "
                         "framebuffer after each step")
    ap.add_argument("--menu-test", action="store_true",
                    help="headless boot menu test (menu scenario: USB "
                         "keyboard/mouse, demo entries): drive it with "
                         "keys, the mouse and a click through the QEMU "
                         "monitor and check that every step changes the "
                         "panel; needs a build without CRAB_VERBOSE")
    ap.add_argument("--swap-test", action="store_true",
                    help="menu hot-swap test: unplug the drive, plug a "
                         "disk without a GPT on the same hub port, press "
                         "R, then put the GPT disk back and press R again; "
                         "each R must change the panel")
    ap.add_argument("--boot-test", action="store_true",
                    help="E5: put the test kernel (--kernel) and QEMU's own "
                         "virt device tree on the drive's ESP with a BLS "
                         "entry, press Enter in the menu and wait for the "
                         "kernel's /init banner on the serial port")
    ap.add_argument("--boot-timeout", type=float, default=120,
                    help="seconds --boot-test waits for the banner")
    ap.add_argument("--kernel", default=None,
                    help="arm64 Image for --boot-test (default: "
                         "build/kernel/Image above this checkout)")
    ap.add_argument("--bls", action="store_true",
                    help="put FAT32 (ESP, Boot Loader Specification "
                         "entries) and FAT16 (XBOOTLDR, kernels by name) "
                         "partitions on the USB drive")
    ap.add_argument("--no-drive", action="store_true",
                    help="leave the usb-storage drive off the hub, to see "
                         "the menu's USB topology line")
    ap.add_argument("--gpt-damage", choices=("none", "primary", "both"),
                    default="none",
                    help="corrupt the primary GPT header (crab-boot must "
                         "fall back to the backup) or both copies")
    args = ap.parse_args()
    args.ramfb = args.ramfb or args.gui
    global FB_DEPTH
    if args.ramfb:
        FB_DEPTH = 32
    global IMAGE_PA
    if args.qt:
        # The Qt image maps its own sections with 16 KiB alignment.
        IMAGE_PA = 0x40204000
        if args.scenario == "ok":
            args.scenario = "menu"
    if args.menu_test or args.swap_test or args.boot_test or args.log_test:
        args.scenario = "menu"
    if args.mouse_test and args.scenario != "usb":
        args.scenario = "usb"
    if args.scroll_test and args.scenario != "usb":
        args.scenario = "usb"
        print("scroll-test: using the usb scenario (needs usb-kbd + "
              "verbose text)")
    out_png = args.out or os.path.join(ROOT, "build", f"qemu-{args.scenario}.png")

    image = os.path.abspath(args.image)
    if not os.path.exists(image):
        sys.exit(f"{image} not found: build first (cmake --build --preset default)")

    with tempfile.TemporaryDirectory() as tmp:
        serial_log = os.path.join(tmp, "serial.log")
        with_xhci = args.scenario in ("usb", "menu")
        stub = build_stub(tmp, XHCI_BAR_PA if with_xhci else None,
                          ramfb=args.ramfb)
        adt = fake_adt(with_xhci)
        adt_kva = ADT_PA - RAM_BASE + VIRT_BASE
        if args.scenario == "fault":
            # Point the ADT at an unmapped address to exercise the vectors.
            adt_kva = 0x7_0000_0000 - RAM_BASE + VIRT_BASE
        ba_path = os.path.join(tmp, "ba.bin")
        with open(ba_path, "wb") as f:
            # "ok" and "fault" use the boot screen, "verbose" and "usb" the
            # text dump.
            cmdline = "debug=0x0 crab-boot-qemu"
            if args.scenario in ("verbose", "usb"):
                cmdline = "debug=0x0 -v crab-boot-qemu"
            if args.scenario == "menu":
                # Boot screen, then the menu: the drive's real notice, or
                # the fake kernels for the interaction test.
                cmdline = "debug=0x0 crab-boot-qemu"
                if args.menu_test:
                    cmdline += " crab-menu-demo"
            if args.qt:
                cmdline += " crab-uart-qemu"
            if args.args:
                cmdline += " " + args.args
            f.write(boot_args(adt_kva, len(adt), cmdline, os.path.getsize(image)))
        adt_path = os.path.join(tmp, "adt.bin")
        with open(adt_path, "wb") as f:
            f.write(adt)

        cmd = [
            # highmem-ecam/mmio move the PCIe windows out of the low map in
            # recent QEMU; the stub's ECAM base and BAR address assume the
            # legacy layout.
            "qemu-system-aarch64",
            "-M", QEMU_MACHINE,
            "-cpu", "max", "-smp", "1", "-m", "1G",
            "-display", "cocoa,zoom-to-fit=on" if args.gui else "none",
            "-serial", (f"file:{serial_log}"
                       if args.boot_test or args.qt or args.interactive
                       else "null"),
            "-monitor", "stdio",
            "-device", f"loader,file={image},addr={IMAGE_PA:#x},force-raw=on",
            "-device", f"loader,file={ba_path},addr={BOOT_ARGS_PA:#x},force-raw=on",
            "-device", f"loader,file={adt_path},addr={ADT_PA:#x},force-raw=on",
            "-device", f"loader,file={stub},addr={STUB_PA:#x},cpu-num=0,force-raw=on",
        ]
        if args.ramfb:
            # The panel in the window: the stub points ramfb at it.
            cmd += ["-device", "ramfb"]
        if with_xhci:
            # qemu-xhci on the virt PCIe root; the stub assigns its BAR0.
            usb_disk = os.path.join(tmp, "usb.bin")
            if args.boot_test:
                disk = make_gpt_disk(160 << 20, boot_files(args, tmp))
            elif args.bls:
                disk = make_gpt_disk(64 << 20, "bls")
            else:
                disk = make_gpt_disk(8 << 20)
            if args.gpt_damage != "none":
                disk[512 + 40] ^= 0xFF  # primary: header CRC fails
            if args.gpt_damage == "both":
                disk[-512 + 40] ^= 0xFF
            with open(usb_disk, "wb") as f:
                f.write(disk)
            cmd += ["-drive", f"if=none,id=usbhd,file={usb_disk},format=raw",
                    "-device", "qemu-xhci",
                    # The keyboard sits behind a hub, as on the real
                    # machine (USB-A keyboard on a USB-C hub): the verbose
                    # console's arrow-key scrolling reads its boot reports.
                    "-device", "usb-hub,port=2",
                    "-device", "usb-kbd,port=2.1",
                    # A boot mouse next to it drives the console pointer.
                    "-device", "usb-mouse,port=2.2",
                    # The drive behind the same hub, as on the machine
                    # (USB-A SSD on the USB-C hub).
                    ]
            if not args.no_drive:
                cmd += ["-device",
                        "usb-storage,drive=usbhd,port=2.3,id=usbdisk"]
            # Second disk for --swap-test: 16 MiB, no partition table.
            swap_disk = os.path.join(tmp, "usb2.bin")
            with open(swap_disk, "wb") as f:
                f.write(bytes(16 << 20))
        p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True)
        if args.interactive:
            print("interactive: click the QEMU window for keyboard focus; "
                  "Ctrl-C here quits QEMU", flush=True)
            try:
                p.wait()
            except KeyboardInterrupt:
                p.terminate()
                p.wait()
            stem, _ = os.path.splitext(out_png)
            if os.path.exists(serial_log):
                with open(serial_log, "rb") as f:
                    log = f.read()
                with open(f"{stem}-serial.log", "wb") as f:
                    f.write(log)
                print(f"serial: {stem}-serial.log")
            return
        if args.mouse_test:
            stem, ext = os.path.splitext(out_png)
            print(f"mouse-test: waiting {args.boot_wait:.0f}s for the "
                  "verbose boot to settle", flush=True)
            time.sleep(args.boot_wait)
            captures = []

            def monitor(cmd, settle=1.0):
                p.stdin.write(cmd + "\n")
                p.stdin.flush()
                time.sleep(settle)

            def capture(tag):
                raw = os.path.join(tmp, f"mouse-{tag}.raw")
                monitor(f"pmemsave {FB_PA:#x} {FB_STRIDE * FB_H} \"{raw}\"",
                        0.5)
                captures.append((tag, raw))

            capture("base")
            # Relative moves, in small steps as a real mouse reports.
            for _ in range(10):
                monitor("mouse_move -40 -30", 0.3)
            time.sleep(1.0)
            capture("moved")
            monitor("mouse_button 1", 0.5)
            monitor("mouse_button 0", 1.5)
            capture("clicked")
            # Wheel up first: HMP dz > 0 is WHEEL_UP, which scrolls toward
            # the older lines the boot output left above the viewport. The
            # console sits at the bottom after boot, so a wheel-down there
            # would clamp and look like a dead wheel.
            for _ in range(4):
                monitor("mouse_move 0 0 1", 0.5)
            time.sleep(1.0)
            capture("wheel-up")
            for _ in range(4):
                monitor("mouse_move 0 0 -1", 0.5)
            time.sleep(1.0)
            capture("wheel-down")
            monitor("quit", 0)
            p.communicate(timeout=60)
            frames = {}
            for tag, raw in captures:
                if not os.path.exists(raw):
                    continue
                png = f"{stem}-mouse-{tag}{ext}"
                with open(raw, "rb") as f:
                    frames[tag] = f.read()
                write_png(png, frames[tag], FB_W, FB_H, FB_STRIDE)
                print(f"framebuffer: {png}")
            if len(frames) != 5:
                sys.exit("mouse-test: FAILED, missing captures")
            if frames["moved"] == frames["base"]:
                sys.exit("mouse-test: FAILED, the pointer did not move")
            if frames["clicked"] == frames["moved"]:
                sys.exit("mouse-test: FAILED, the click was not echoed")
            if frames["wheel-up"] == frames["clicked"]:
                sys.exit("mouse-test: FAILED, the wheel-up did not scroll")
            if frames["wheel-down"] == frames["wheel-up"]:
                sys.exit("mouse-test: FAILED, the wheel-down did not scroll")
            print("mouse-test: OK")
            return
        if args.boot_test:
            stem, ext = os.path.splitext(out_png)
            time.sleep(args.boot_wait)

            def bmon(cmd, settle=1.0):
                p.stdin.write(cmd + "\n")
                p.stdin.flush()
                time.sleep(settle)

            def bshot(tag):
                raw = os.path.join(tmp, f"boot-{tag}.raw")
                bmon(f"pmemsave {FB_PA:#x} {FB_STRIDE * FB_H} \"{raw}\"")
                for _ in range(50):
                    if (os.path.exists(raw) and
                            os.path.getsize(raw) >= FB_STRIDE * FB_H):
                        break
                    time.sleep(0.2)
                if os.path.exists(raw):
                    with open(raw, "rb") as f:
                        data = f.read()
                    write_png(f"{stem}-{tag}{ext}", data, FB_W, FB_H,
                              FB_STRIDE)
                    print(f"framebuffer: {stem}-{tag}{ext}")

            bshot("menu")
            bmon(f"sendkey ret {args.key_hold_ms}", 0.5)
            want = b"Paguro: Linux"
            deadline = time.time() + args.boot_timeout
            log = b""
            while time.time() < deadline:
                if os.path.exists(serial_log):
                    with open(serial_log, "rb") as f:
                        log = f.read()
                    if want in log or b"Kernel panic" in log:
                        break
                time.sleep(1)
            time.sleep(2)
            with open(serial_log, "rb") as f:
                log = f.read()
            bshot("after")
            bmon("info registers", 0.5)
            bmon("quit", 0)
            p.communicate(timeout=60)
            with open(f"{stem}-serial.log", "wb") as f:
                f.write(log)
            print(f"serial: {stem}-serial.log")
            for line in log.decode(errors="replace").splitlines():
                if ("Linux version" in line or "Machine model" in line
                        or "Kernel command line" in line or "Paguro" in line
                        or "model:" in line or "panic" in line.lower()):
                    print("  " + line.strip())
            if want not in log:
                sys.exit("boot-test: FAILED, no /init banner on the serial "
                         "port")
            print("boot-test: OK")
            return
        if args.swap_test:
            stem, ext = os.path.splitext(out_png)
            time.sleep(args.boot_wait)
            shots = []

            def mon(cmd, settle=1.0):
                p.stdin.write(cmd + "\n")
                p.stdin.flush()
                time.sleep(settle)

            def shot(tag):
                raw = os.path.join(tmp, f"swap-{tag}.raw")
                mon(f"pmemsave {FB_PA:#x} {FB_STRIDE * FB_H} \"{raw}\"")
                shots.append((tag, raw))

            def rkey():
                mon(f"sendkey r {args.key_hold_ms}", 8.0)

            shot("gpt")
            mon("device_del usbdisk", 2.0)
            mon(f"drive_add 0 if=none,id=usbhd2,file={swap_disk},"
                "format=raw", 0.5)
            mon("device_add usb-storage,drive=usbhd2,port=2.3,id=usbdisk2",
                2.0)
            rkey()
            shot("nogpt")
            mon("device_del usbdisk2", 2.0)
            mon(f"drive_add 0 if=none,id=usbhd3,file={usb_disk},"
                "format=raw", 0.5)
            mon("device_add usb-storage,drive=usbhd3,port=2.3,id=usbdisk3",
                2.0)
            rkey()
            shot("back")
            mon("quit", 0)
            p.communicate(timeout=60)
            frames = {}
            for tag, raw in shots:
                if os.path.exists(raw):
                    with open(raw, "rb") as f:
                        frames[tag] = f.read()
                    png = f"{stem}-{tag}{ext}"
                    write_png(png, frames[tag], FB_W, FB_H, FB_STRIDE)
                    print(f"framebuffer: {png}")
            if len(frames) != 3:
                sys.exit("swap-test: FAILED, missing captures")
            if frames["nogpt"] == frames["gpt"]:
                sys.exit("swap-test: FAILED, R did not see the new disk")
            if frames["back"] == frames["nogpt"]:
                sys.exit("swap-test: FAILED, R did not see the GPT disk "
                         "come back")
            print("swap-test: OK")
            return
        if args.log_test:
            stem, ext = os.path.splitext(out_png)
            time.sleep(args.boot_wait)
            shots = []

            def lmon(cmd, settle=1.0):
                p.stdin.write(cmd + "\n")
                p.stdin.flush()
                time.sleep(settle)

            def lshot(tag):
                raw = os.path.join(tmp, f"log-{tag}.raw")
                lmon(f"pmemsave {FB_PA:#x} {FB_STRIDE * FB_H} \"{raw}\"")
                shots.append((tag, raw))

            def lkey(k):
                lmon(f"sendkey {k} {args.key_hold_ms}", 2.0)

            lshot("menu")
            lkey("l")
            lshot("open")
            lkey("pgup")
            lshot("up")
            lkey("esc")
            lshot("closed")
            lmon("quit", 0)
            p.communicate(timeout=60)
            frames = {}
            for tag, raw in shots:
                if os.path.exists(raw):
                    with open(raw, "rb") as f:
                        frames[tag] = f.read()
                    png = f"{stem}-{tag}{ext}"
                    write_png(png, frames[tag], FB_W, FB_H, FB_STRIDE)
                    print(f"framebuffer: {png}")
            if len(frames) != 4:
                sys.exit("log-test: FAILED, missing captures")
            if frames["open"] == frames["menu"]:
                sys.exit("log-test: FAILED, L did not open the log")
            if frames["up"] == frames["open"]:
                sys.exit("log-test: FAILED, Page Up did not scroll")
            if frames["closed"] == frames["up"]:
                sys.exit("log-test: FAILED, Esc did not close the log")
            print("log-test: OK")
            return
        if args.menu_test:
            stem, ext = os.path.splitext(out_png)
            print(f"menu-test: waiting {args.boot_wait:.0f}s for the menu",
                  flush=True)
            time.sleep(args.boot_wait)
            captures = []

            def monitor(cmd, settle=1.0):
                p.stdin.write(cmd + "\n")
                p.stdin.flush()
                time.sleep(settle)

            def capture(tag):
                raw = os.path.join(tmp, f"menu-{tag}.raw")
                monitor(f"pmemsave {FB_PA:#x} {FB_STRIDE * FB_H} \"{raw}\"",
                        1.0)
                captures.append((tag, raw))

            def key(k):
                monitor(f"sendkey {k} {args.key_hold_ms}",
                        args.key_hold_ms / 1000.0 + args.key_gap + 1.0)

            # Each step must change the panel; "rescan" must bring the
            # first screen back (selection reset to the first row).
            steps = [("base", None),
                     ("right", lambda: key("right")),
                     ("enter", lambda: key("ret")),
                     ("macos", lambda: [key("right"), key("right"),
                                        key("ret")]),
                     # The pointer starts at the panel center; the first
                     # tile sits ~620 px left and ~100 px below it with
                     # the demo entries (2 px per count).
                     ("moved", lambda: [monitor("mouse_move -31 5", 0.3)
                                        for _ in range(10)]),
                     # A click chooses the tile, a second one selects it.
                     ("clicked", lambda: [monitor("mouse_button 1", 0.5),
                                          monitor("mouse_button 0", 1.5)]),
                     ("activated", lambda: [monitor("mouse_button 1", 0.5),
                                            monitor("mouse_button 0", 1.5)]),
                     ("rescan", lambda: [key("r"), time.sleep(3.0)])]
            for tag, act in steps:
                if act:
                    act()
                capture(tag)
            monitor("quit", 0)
            p.communicate(timeout=60)
            frames = {}
            for tag, raw in captures:
                if not os.path.exists(raw):
                    continue
                png = f"{stem}-{tag}{ext}"
                with open(raw, "rb") as f:
                    frames[tag] = f.read()
                write_png(png, frames[tag], FB_W, FB_H, FB_STRIDE)
                print(f"framebuffer: {png}")
            if len(frames) != len(steps):
                sys.exit("menu-test: FAILED, missing captures")
            prev = None
            for tag, _ in steps:
                if prev and frames[tag] == frames[prev]:
                    sys.exit(f"menu-test: FAILED, '{tag}' did not change "
                             "the panel")
                prev = tag
            print("menu-test: OK")
            return
        if args.scroll_test:
            stem, ext = os.path.splitext(out_png)
            print(f"scroll-test: waiting {args.boot_wait:.0f}s for the "
                  "verbose boot to settle", flush=True)
            time.sleep(args.boot_wait)
            captures = []

            def capture(tag):
                raw = os.path.join(tmp, f"scroll-{tag}.raw")
                p.stdin.write(
                    f"pmemsave {FB_PA:#x} {FB_STRIDE * FB_H} \"{raw}\"\n")
                p.stdin.flush()
                captures.append((tag, raw))

            def send_keys(key, count):
                for _ in range(count):
                    p.stdin.write(f"sendkey {key} {args.key_hold_ms}\n")
                    p.stdin.flush()
                    time.sleep(args.key_hold_ms / 1000.0 + args.key_gap)
                time.sleep(0.5)

            capture("base")
            send_keys("up", args.scroll_keys)
            capture("up")
            send_keys("down", args.scroll_keys)
            capture("down")
            if args.type_keys:
                for k in args.type_keys.split(","):
                    p.stdin.write(f"sendkey {k.strip()} {args.key_hold_ms}\n")
                    p.stdin.flush()
                    time.sleep(args.key_hold_ms / 1000.0 + args.key_gap)
                time.sleep(0.5)
                capture("typed")
            p.stdin.write("quit\n")
            p.stdin.flush()
            p.communicate(timeout=60)
            frames = {}
            for tag, raw in captures:
                if not os.path.exists(raw):
                    continue
                png = f"{stem}-scroll-{tag}{ext}"
                with open(raw, "rb") as f:
                    frames[tag] = f.read()
                write_png(png, frames[tag], FB_W, FB_H, FB_STRIDE)
                print(f"framebuffer: {png}")
            if len(frames) != 3 + (1 if args.type_keys else 0):
                sys.exit("scroll-test: FAILED, missing captures")
            # Up must move the view; down by the same count must return
            # to the bottom, i.e. the base view.
            if frames["up"] == frames["base"]:
                sys.exit("scroll-test: FAILED, <up> did not scroll")
            if frames["down"] != frames["base"]:
                sys.exit("scroll-test: FAILED, <down> did not return "
                         "to the bottom")
            print("scroll-test: OK")
            return
        shots = ([float(s) for s in args.shots.split(",") if s.strip()]
                 if args.shots else [args.wait])
        t0 = time.monotonic()
        for i, t in enumerate(shots):
            delay = t0 + t - time.monotonic()
            if delay > 0:
                time.sleep(delay)
            raw_path = os.path.join(tmp, f"fb-{i}.raw")
            p.stdin.write(
                f"pmemsave {FB_PA:#x} {FB_STRIDE * FB_H} \"{raw_path}\"\n")
            p.stdin.flush()
        if args.ramfb:
            stem, _ = os.path.splitext(out_png)
            p.stdin.write(f"screendump \"{stem}-ramfb.ppm\"\n")
            p.stdin.flush()
            print(f"ramfb: {stem}-ramfb.ppm")
        p.stdin.write("info registers\nquit\n")
        p.stdin.flush()
        out, _ = p.communicate(timeout=60)
        pc = [l for l in out.splitlines() if l.strip().startswith("PC=")]
        el = [l for l in out.splitlines() if "PSTATE=" in l]
        print("\n".join(pc + el))

        stem, ext = os.path.splitext(out_png)
        if args.qt and os.path.exists(serial_log):
            with open(serial_log, "rb") as f:
                log = f.read()
            with open(f"{stem}-serial.log", "wb") as f:
                f.write(log)
            print(f"serial: {stem}-serial.log")
            for line in log.decode(errors="replace").splitlines()[-40:]:
                print("  " + line.rstrip())
        saved = 0
        for i in range(len(shots)):
            raw_path = os.path.join(tmp, f"fb-{i}.raw")
            if not os.path.exists(raw_path):
                continue
            png = out_png if len(shots) == 1 else f"{stem}-s{i}{ext}"
            with open(raw_path, "rb") as f:
                write_png(png, f.read(), FB_W, FB_H, FB_STRIDE)
            print(f"framebuffer: {png}")
            saved += 1
        if not saved:
            sys.exit("QEMU did not produce the framebuffer dump:\n" + out)


if __name__ == "__main__":
    main()
