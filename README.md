# crab-boot

Bootloader for the **Paguro** project on Apple Silicon Macs (initial target: MacBook Air M1, `MacBookAir10,1` / `j313`), written from scratch.

The end goal is to take over from iBoot, prepare the hardware and the device tree, and load a Linux kernel, which in turn hosts XNU.

## Status

| Milestone | Description                                                                                           | Status                                        |
| --------- | ----------------------------------------------------------------------------------------------------- | --------------------------------------------- |
| **M0**    | Text console on the iBoot framebuffer, dump of `boot_args`, CPU state and ADT root, exception vectors | **Works on the M1** (MacBook Air, macOS 27.3) |
| M1        | Full ADT dump (tree, `/chosen`, `/cpus`, memory map)                                                  | —                                             |
| M2        | Mainline Linux on 1 CPU, `simpledrm` and an initramfs                                                 | —                                             |
| M3        | SMP (spin-table) and Apple core initialization                                                        | —                                             |
| M4        | PCIe/Wi-Fi, USB-C                                                                                     | —                                             |
| M5        | Stage 2 loaded from storage                                                                           | —                                             |
| M6        | Memory carve-out and loading the hosted XNU                                                           | —                                             |

Booting Linux from the external USB drive (USB, keyboard and trackpad, boot menu, kernel loading) is tracked in [`docs/ROADMAP.md`](docs/ROADMAP.md). An experimental build draws the whole boot in **Qt Quick / QML** (Qt 6.12, software rendering, statically linked): boot stages with progress, the menu, the kernel loading and a boot log; it boots Linux on the M1. See [`docs/QT.md`](docs/QT.md).

## Sources

Any source with a compatible license may be used, with attribution: for example mainline Linux (device trees in `arch/arm64/boot/dts/apple/`, drivers, `Documentation/arch/arm64/booting.rst`), Apple's open-source code (XNU, APSL), the ARM Architecture Reference Manual, public specifications (NVMe, xHCI, USB, HID, FAT) and direct observation of the hardware.

Any hardware fact used in the code must cite its source in a comment.

## Building

Requirements (macOS):

```sh
brew install llvm lld cmake ninja
brew install qemu      # optional, for the emulated test
```

```sh
cmake --preset default                    # configure into build/ (Ninja + aarch64-none-elf toolchain)
cmake --build --preset default            # produces build/crab-boot.elf and build/crab-boot.bin
cmake --build --preset qemu-test          # runs under QEMU, saves build/qemu-*.png
```

The boot menu only shows in a build without `CRAB_VERBOSE` (or with Tab at the end of the verbose dump). Its QEMU test drives it with keys, the mouse and a click over a set of demo entries:

```sh
cmake -S . -B build-menu -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-aarch64-none-elf.cmake -DCRAB_VERBOSE=OFF
cmake --build build-menu
python3 -I tests/qemu/run.py --image build-menu/crab-boot.bin --menu-test --boot-wait 30 --out build-menu/qemu-menu.png
cmake --build --preset deploy             # copies the image + install script to /Volumes/PaguroBoot
```

To try the boot by hand in a QEMU window (keyboard and mouse after a click on the window, Ctrl-C in the terminal quits):

```sh
python3 -I tests/qemu/run.py --scenario menu --gui --interactive
```

The Qt / QML build has its own preset (`cmake --preset qt`, `cmake --build --preset qt` → `build-qtui/`, after `qt/build.sh all`), deploy target (`cmake --build build-qtui --target deploy`) and QEMU options (`--qt`); it draws everything in QML, without the built-in screens, and is built without C++ exceptions. See [`docs/QT.md`](docs/QT.md).

The toolchain file (`cmake/toolchain-aarch64-none-elf.cmake`) uses Homebrew's clang and `llvm-objcopy` and calls `ld.lld` directly instead of going through the clang driver. The `compile_commands.json` generated in `build/` is picked up by clangd.

After every build, `cmake/check-image.cmake` verifies that:

- the only dynamic relocations are `R_AARCH64_RELATIVE`, plain (`.rela.dyn`) or packed (`.relr.dyn`, used by the Qt build), the only kinds `start.S` applies;
- `_start` is at offset 0, the entry point given to `kmutil`;
- the exception vectors are 2 KiB aligned;
- the image size is a multiple of 16 KiB (iBoot panics otherwise).

## Installing on a Mac

See [`docs/INSTALL.md`](docs/INSTALL.md).

## How it works (M0)

1. iBoot jumps to offset 0 of the image at EL2, with the MMU off and `x0` = physical address of `boot_args` (XNU's format).
2. `start.S` applies its own relocations: the image is a PIE linked at 0, and the load address is not known in advance. It then clears the BSS, sets up the stack and installs the vectors.
3. `main.c` reads the framebuffer from `boot_args.Video` and shows the boot screen (logo, progress bar, status line). With `-v` in the boot arguments it brings up the text console instead and prints the state it received. Text is anti-aliased: fonts are rasterized at build time into glyph atlases (`tools/fontgen.swift`) and blended at runtime.
4. Exceptions print ESR/ELR/FAR/SPSR, the registers and the ELR offset inside the image. Use `llvm-addr2line -e build/crab-boot.elf <offset>`.

With the MMU off, all memory is Device memory: the code is built with `-mstrict-align` and `-mgeneral-regs-only`. The Qt build turns the MMU on (identity map) while Qt runs and off again before starting the kernel; see "Memory and the MMU" in [`docs/QT.md`](docs/QT.md). The console keeps a scrollback that the arrow keys (USB or internal keyboard) and a two-finger drag on the internal trackpad move through; to keep uncached framebuffer writes cheap it composes each cell in RAM, writes it with 64-bit stores, and redraws scrolling output in batches (at most every 30 ms). The console font size is `CRAB_CONSOLE_FONT_PX` (default 20 px: 176 x 59 cells on the 2560x1600 panel).

## Layout

```
CMakeLists.txt    build (targets crab-boot, qemu-test, deploy)
cmake/            bare-metal toolchain, image checks, deploy script
src/core/         entry, self-relocation, exception vectors, boot flow
                  (main.cpp: boot stages, front ends, kernel start),
                  boot_args, printf/string, linker scripts; boot modules:
                  usbBus (xHCI bring-up, hubs), drive (external drive,
                  kernel loading), inputs (keyboard, trackpad, mouse),
                  verbose/diag (-v console), progress, bootLog (256 KiB
                  log ring)
src/mach/         Apple Silicon machine layer: ADT reader, framebuffer,
                  T8103 watchdogs, GPIO/pin controller
src/console/      full-screen text console and anti-aliased text
src/ui/           boot screen: logo, progress bar, status line; pointer
                  overlay shared with the console
src/menu/         boot menu: entry discovery (bootScanRun) and the menu
                  screen, a startup-picker grid of icons (keys, trackpad/
                  mouse pointer, Continue button)
src/dt/           device tree fix-ups for Linux + vendored libfdt
                  (dtc v1.8.1, BSD-2-Clause)
src/storage/      partition tables (GPT), read-only
src/drivers/      input stack: SIO mailbox, DART, SPI HID transport,
                  HID report decoding, trackpad, input events; xHCI host
                  (control, interrupt, bulk), USB mass storage (BOT/SCSI,
                  read-only)
src/qt/           Qt build: runtime (MMU, heap, TLS), QPA plugin "paguro",
                  QML front end (ui/*.qml) and its bridge to crab-boot
qt/               Qt port: versions, patches, sysroot and Qt build script
tests/host/       host test of the DT fix-ups against the real t8103-j313 DTB
                  (run.sh), of the NVRAM v3 planner (nvram_test.cpp) and of
                  the GPT/APFS volume-group scan (apfs_test.cpp, on a disk
                  image made with hdiutil/diskutil)
tests/qemu/       emulated test with a synthetic iBoot handoff
tools/png2c.py    PNG to C array for the logo, and RLE with alpha for the
                  menu icons (Python standard library only)
tools/icongen.swift  draws assets/icons/*.png (CoreGraphics, run by hand)
tools/fontgen.swift  font to glyph atlas (CoreText, macOS)
assets/           boot logo, menu icons (icons/) and fonts (Fira Sans,
                  Fira Code: SIL OFL 1.1)
```

## License

GPL-2.0. See [`LICENSE`](LICENSE).

The fonts in `assets/fonts/` (Fira Sans, Fira Code) are under the SIL Open Font License 1.1; their license texts are next to them. The logo in `assets/` belongs to the Paguro project. The menu icons in `assets/icons/` are original drawings made by `tools/icongen.swift` (GPL-2.0); Apple's logo and macOS artwork are Apple's trademarks and are not included. Other icons can be used through `CRAB_ICON_LINUX` and `CRAB_ICON_MACOS` (256x256 RGBA PNG).
