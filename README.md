# crab-boot

Bootloader for the **Paguro** project on Apple Silicon Macs (initial target: MacBook Air M1, `MacBookAir10,1` / `j313`), written from scratch.

The end goal is to take over from iBoot, prepare the hardware and the device tree, and load a Linux kernel, which in turn hosts XNU.

## Status

| Milestone | Description                                                                                           | Status                                   |
| --------- | ----------------------------------------------------------------------------------------------------- | ---------------------------------------- |
| **M0**    | Text console on the iBoot framebuffer, dump of `boot_args`, CPU state and ADT root, exception vectors | **Works on the M1** (MacBook Air, macOS 27.3) |
| M1        | Full ADT dump (tree, `/chosen`, `/cpus`, memory map)                                                  | —                                        |
| M2        | Mainline Linux on 1 CPU, `simpledrm` and an initramfs                                                 | —                                        |
| M3        | SMP (spin-table) and Apple core initialization                                                        | —                                        |
| M4        | PCIe/Wi-Fi, USB-C                                                                                     | —                                        |
| M5        | Stage 2 loaded from storage                                                                           | —                                        |
| M6        | Memory carve-out and loading the hosted XNU                                                           | —                                        |

## Clean-room rule

Sources:

- mainline Linux: device trees in `arch/arm64/boot/dts/apple/`, drivers, `Documentation/arch/arm64/booting.rst`;
- Apple's open-source code (XNU, APSL): `pexpert/pexpert/arm64/boot.h`, `pexpert/pexpert/device_tree.h`, `pexpert/gen/device_tree.c`, `osfmk/arm64/start.s`;
- the ARM Architecture Reference Manual;
- direct observation of the hardware.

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
cmake --build --preset deploy             # copies the image + install script to /Volumes/PaguroBoot
```

The toolchain file (`cmake/toolchain-aarch64-none-elf.cmake`) uses Homebrew's clang and `llvm-objcopy` and calls `ld.lld` directly instead of going through the clang driver. The `compile_commands.json` generated in `build/` is picked up by clangd.

After every build, `cmake/check-image.cmake` verifies that:

- the only dynamic relocations are `R_AARCH64_RELATIVE`, the only kind `start.S` applies;
- `_start` is at offset 0, the entry point given to `kmutil`;
- the exception vectors are 2 KiB aligned.

## Installing on a Mac

See [`docs/INSTALL.md`](docs/INSTALL.md).

## How it works (M0)

1. iBoot jumps to offset 0 of the image at EL2, with the MMU off and `x0` = physical address of `boot_args` (XNU's format).
2. `start.S` applies its own relocations: the image is a PIE linked at 0, and the load address is not known in advance. It then clears the BSS, sets up the stack and installs the vectors.
3. `main.c` reads the framebuffer from `boot_args.Video`, brings up the text console (Linux's 8x16 font, scaled 2x on screens ≥ 1920 px wide) and prints the state it received.
4. Exceptions print ESR/ELR/FAR/SPSR, the registers and the ELR offset inside the image. Use `llvm-addr2line -e build/crab-boot.elf <offset>`.

With the MMU off, all memory is Device memory: the code is built with `-mstrict-align` and `-mgeneral-regs-only`, and the console does not scroll (it wraps to the top).

## Layout

```
CMakeLists.txt    build (targets crab-boot, qemu-test, deploy)
cmake/            bare-metal toolchain, image checks, deploy script
src/start.S       entry point, self-relocation, exception vectors
src/linker.ld     layout (PIE at 0, BSS and stack inside, padded to 16 KiB)
src/main.c        M0: dump of boot_args/CPU/ADT, exception handler
src/boot_args.h   struct boot_args (XNU)
src/adt.[ch]      Apple Device Tree reader
src/console.[ch]  framebuffer text console
src/wdt.[ch]      T8103 watchdogs (disabled at entry)
src/printf.[ch]   minimal vsnprintf
src/font_8x16.c   VGA 8x16 font (from Linux, GPL-2.0)
tests/qemu/       emulated test with a synthetic iBoot handoff
```

## License

GPL-2.0. See [`LICENSE`](LICENSE).
