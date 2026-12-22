# Roadmap: boot Linux from the external USB SSD

Status: **in progress** on branch `worktree/boot-from-ssd` (worktree
`worktree/crab-boot-ssd`), which removes the embedded stage 1 Linux
(commit `e386b5d`) and replaces it with a real boot flow.

Goal: crab-boot takes over from iBoot, brings up USB and input, scans the
partitions of the **external USB SSD** — the device the bootloader itself
was started from — finds the installed Linux kernel, offers it in a menu
navigable by **keyboard and mouse cursor**, and hands over to the kernel
following the arm64 boot protocol.

Companion plans (untracked, in `docs-untracked/`, grounded in the `../boot/`
reference with file:line citations):

- `INPUT-DRIVERS.md` — internal keyboard/trackpad: SPI HID over the SIO
  mailbox (phases P0–P5).
- `USB-SUPPORT.md` — external path: DWC3 as an xHCI host controller
  (phases U0–U5).
- `STORAGE.md` — storage layout and boot-object installation.

## Milestones

| ID  | Work                                                                                                                                                                                              | Validation                                                                                                                              |
| --- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------- |
| R0  | Full ADT tree dump + probe summary for the input/storage nodes (`main.c`)                                                                                                                         | boot the M1 with `-v`: the probe summary answers the open questions of `INPUT-DRIVERS.md` §6 and `USB-SUPPORT.md` §4 on the last screen |
| R1  | Minimal xHCI host (U1–U2): core soft reset, host mode, HCE, port power/VBUS, port state polling, enumeration, descriptor dump                                                                     | QEMU: `qemu-xhci` + virtual keyboard; hardware: "port up at speed X" with any device plugged                                            |
| R2  | USB storage: MSC bulk-only transport (UAS later), GPT parse, FAT32 read; locate the kernel and initrd on the SSD                                                                                  | QEMU: virtual disk; hardware: file list from the external SSD on the console                                                            |
| R3  | Input: shared `hid.c` report decoder; USB HID keyboard/mouse (U3); internal SPI HID (P1–P3); `input.c` event ring                                                                                 | type on the built-in and on a USB keyboard; touchpad moves a cursor                                                                     |
| R4  | Boot menu: list the kernels found on the scanned partitions and the macOS entry; arrows/Enter plus a mouse cursor. Disks are only read; choosing macOS writes one NVRAM variable (E6). Stages below | the menu on the M1 lists the kernels of the external SSD                                                                                 |
| R5  | Internal NVMe (PCIe + Apple ANS) and booting from the internal disk (M5); optional UAS and hubs                                                                                                   | —                                                                                                                                       |

## R4 stages

| Stage | Work | Status |
| --- | --- | --- |
| E0 | `bootEntry` model; menu screen as a startup-picker grid (Linux/macOS icons, name and origin under each, rounded selection, Continue button; arrows, Enter, click to choose and click again to select, R to scan again); macOS entry with the Startup Options hint; notice when the drive is not read; demo entries with `crab-menu-demo` | done, j313 |
| E1 | xHCI bulk IN/OUT endpoints (chained TRBs split at 64 KiB boundaries, TD Size, bytes moved from the event, stall/timeout recovery) | done, j313 |
| E2 | USB mass storage, Bulk-Only Transport + SCSI (INQUIRY, TEST UNIT READY + REQUEST SENSE, READ CAPACITY 10/16, READ 10/16); reset recovery; read-only | done, j313 (drive behind the USB-C hub) |
| E3 | GPT: protective MBR, header and entry-array CRC32, backup header when the primary is damaged | done, j313 |
| E3b | Hub robustness: reset recovery and retries, long connect wait (USB 3 drive falling back to USB 2), R re-checks hub ports (unplug, swap); USB topology in the menu when no drive is found | done, j313 (`--swap-test`, `--no-drive`) |
| E4 | FAT12/16/32 read-only with long names; Boot Loader Specification type #1 entries (`/loader/entries/NAME.conf` on ESP/XBOOTLDR/basic data partitions: title, version, sort-key, linux, initrd, devicetree, options, architecture), kernel file checked; `Image*`/`vmlinuz*` in `/` and `/boot` when a partition has no entries; systemd-boot order; per-partition notice when nothing is found | done, j313 (kernel found through its BLS entry on the external drive) |
| E5 | Start the selected kernel: Image (header checked), device tree and optional initrd read from its FAT partition straight to their place above topOfKernelData (USB reads in 4 MiB runs, progress in the menu); memory, reservation, /chosen bootargs/initrd and simple-framebuffer set in the device tree; `maxcpus=1 pd_ignore_unused clk_ignore_unused` added when missing; xHCI halted and reset; arm64 booting.rst entry | done, j313 (7.4.0-rc7 from the external drive) and in QEMU (`--boot-test`: mainline 7.4 to its busybox /init) |

| E6 | macOS entries and power off: the internal SSD read through the ANS (RTKit, SART, NVMe admin and I/O queues, read-only, the coprocessor put back to sleep), its GPT and APFS containers listed by volume group (`storage/apfs`); choosing one writes the NVRAM's one-shot `alt-boot-volume` (`storage/nvram` plans an append in the active v3 bank, simulated and checked before `drivers/spiNor` programs it, read back after) and restarts through the SMC (`mach/power`); power-off button in the QML menu (SMC `MBSE` + PMU `boot_stage`/`shutdown_flag`, like Linux macsmc-reboot). `CRAB_NVRAM_WRITE=OFF` makes the write a logged dry run | done, j313 (b42: MacHD started once through `alt-boot-volume`, iBoot cleared it, `boot-volume` kept; power off through the SMC) |

crab-boot cannot start macOS itself: the unmodified system only boots
through Apple's chain. It asks iBoot for it the way asahi-bless `--next`
does: `alt-boot-volume` is honoured on the next boot only, then
`boot-volume` (this system) applies again. A write is made only when the
active bank parses completely and `boot-volume` names a partition and a
volume group the scan found (which proves the GUID text format); NOR
flash is only programmed (bits cleared), never erased. When no internal
macOS can be listed, the entry points to Apple's startup picker as
before. Resetting the NVRAM from macOS Recovery undoes everything.

## Ordering rationale

- **R0 first**: both driver plans assume a hardware topology (SPI HID path,
  `usb-drdN`/`atc-phyN`/`dart-usbN`, ANS, port-controller bus) that was
  verified on 2021 models but not on `j313`. The probe summary is the
  cheapest way to confirm or re-derive everything else.
- **R1/R2 before R3-USB and R4**: booting from the SSD needs the xHCI host
  and MSC; both are testable under QEMU, so the riskiest external path is
  proven before the menu exists.
- **R3 splits**: the USB HID half shares `hid.c` with R1/R2 validation; the
  SPI HID half (internal keyboard/trackpad) is hardware-only and follows
  `INPUT-DRIVERS.md` P1–P3.
- **R4 integrates**; **R5** extends to the internal NVMe once the external
  path works (the internal ANS controller shares the NVMe register layer).

## QEMU coverage

R1 and R2 are fully testable in emulation (`qemu-xhci`, virtual disks).
The SPI HID half of R3 has no QEMU model — hardware is the only test, with
a compile-time fake transport (`CRAB_INPUT_FAKE`, see `INPUT-DRIVERS.md` §5)
keeping the HID/input layers testable.
