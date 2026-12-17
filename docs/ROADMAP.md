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
| R4  | Boot menu: list the kernels found on the scanned partitions; arrows/Enter plus a mouse cursor; handoff with `src/dt.c` + arm64 protocol (the removed `linux.c` is revived from history `38491c8`) | select an entry on the M1 and boot Linux from the SSD                                                                                   |
| R5  | Internal NVMe (PCIe + Apple ANS) and booting from the internal disk (M5); optional UAS and hubs                                                                                                   | —                                                                                                                                       |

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
