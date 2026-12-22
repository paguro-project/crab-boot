# Paguro kernel image

`build.sh` builds, in a Debian arm64 container (Docker, e.g. colima):

- **Linux** at the commit in `versions`, mainline, plus:
  - `paguro/`: Paguro's own files, copied over the tree (drivers under
    `drivers/paguro/`, device trees under `arch/arm64/boot/dts/apple/`).
    The build adds one hook line each to `drivers/Kconfig`,
    `drivers/Makefile` and the Apple dts `Makefile`; nothing else in
    mainline is patched.
  - `paguro.config`: options merged over `defconfig`. The build stops if
    one of them does not end up in `.config`.
- **BusyBox** from the release tarball in `versions` (sha256 checked),
  configured by `busybox.config` (static, banner "(Paguro)"), as the
  initramfs built into `Image`, with `init`. `init` mounts the pseudo
  filesystems, prints the banner and hands PID 1 over to BusyBox init,
  which keeps a shell on the console and carries out `reboot`,
  `poweroff`, `halt` and Ctrl-Alt-Del.

## Reboot and power-off

Linux restarts and powers off the Mac through the SMC
(`POWER_RESET_MACSMC`), with the watchdog (`APPLE_WATCHDOG`) as the
fallback restart. For power-off to stay off, the SMC driver sets the
shutdown flag in the PMU (nvmem on SPMI); it also writes the PMU boot
stage and clears the boot error and panic counts, as macOS does. These
are PMU registers, not the NVRAM flash, which stays disabled.

Artifacts go to `build/kernel/`, and the EFI partition content goes to
`build/kernel/esp/`. Install it with
`sudo sh tools/kernel/install-esp.sh <EFI partition>`.

## Updating

- Kernel: change `LINUX_COMMIT` (and `LINUX_URL` for another tree) in
  `versions`, then run `build.sh`. To try a commit once, without editing:
  `LINUX_COMMIT=<sha> tools/kernel/build.sh`.
- BusyBox: change `BUSYBOX_VERSION` and `BUSYBOX_SHA256` (published next
  to the tarball on busybox.net).

## Paguro drivers

| Driver | Option | DT compatible | Device |
|---|---|---|---|
| `drivers/paguro/paguro-spi-hid.c` | `PAGURO_SPI_HID` | `paguro,apple-spi-hid` | j313 internal keyboard and trackpad on spi3 |

`t8103-j313-paguro.dts` is the mainline j313 tree plus the nodes these
drivers bind to. It also disables `spi1`, the NVRAM flash, so Linux
cannot write NVRAM.

Module parameters, set on the kernel command line:

- `paguro_spi_hid.mode=0..3` fixes the SPI mode instead of searching.
- `paguro_spi_hid.fnmode=` selects the Fn-key behaviour.
- `paguro_spi_hid.iso_layout=1` is for ISO keyboards.

## Diagnosing a boot that stops early

Each line in `debug-entries` adds a menu entry that boots the same
kernel with extra options. For example, `initcall_blacklist=` skips one
driver, which is how the PCIe DART hang was found. The file has no
entries by default.
