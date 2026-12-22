# Loading from disk: implementation plan

Status: **design only**. Goal: keep the boot object small and let crab-boot
read the Linux kernel, device tree and initramfs from storage.

Sources (see "Sources" in `README.md`): mainline Linux (tree at
commit `d74658b9`, 2026-12-15), its device tree bindings, the NVMe
specification, the Apple File System Reference and Microsoft's FAT
specification (both public), and direct observation of the machine. Linux
files are cited as prior art for the hardware behaviour; no code is copied.

## 1. Do we need it? The size test first

A boot object installed by `kmutil` is loaded by iBoot together with
crab-boot. If iBoot loads large objects, the kernel (~30–40 MB) and an
initramfs can ride inside it and no storage driver is needed before Linux,
which has all of them.

- `CRAB_TEST_PAYLOAD_MB` (CMake) appends N MiB of a known pattern that
  crab-boot verifies at boot. Images for 16, 48 and 128 MiB are in
  `PaguroBoot/size-test/`.
- Hard ceiling: kmutil stores the object in `iSCPreboot` on the internal SSD,
  a 500 MB APFS container (≈350 MB free on this machine).

**Result (2026-12-16, MacBook Air M1, macOS 27.3):** the 48 MiB and
128 MiB images loaded completely and verified. For the 128 MiB one, iBoot
placed the image at `0x804908000`–`0x80c9ac000` and reported
`top_of_kernel_data = 0x80d014000`: it puts its own data (device tree,
boot_args) right after the image and reserves the whole range.

**Decision:** milestone M1 (boot Linux) embeds the kernel, device tree and
initramfs in the boot object. This plan becomes milestone M5 (update the
kernel without going through recoveryOS).

## 2. Which disk

| Option | Driver stack | Size of the work |
| --- | --- | --- |
| **Internal SSD** (`nvme@27bcc0000`, "ANS2") | PMGR power domains → mailbox → RTKit → SART → NVMe (Apple variant) | Medium: ≈ 1500 lines in Linux for the whole path, most of it generic NVMe |
| External SSD over USB | PMGR → I2C → USB-PD controller (`cd321x`) → ATC PHY → DWC3 → xHCI → USB mass storage (BOT/SCSI) | Large: the PHY alone is ≈ 2300 lines in Linux and needs firmware tunables; see `USB-SUPPORT.md` |

**Recommendation: internal SSD**, with a small dedicated partition for the
kernel files (section 5). The Paguro macOS can stay on the external disk:
iBoot already reads the boot object from the internal SSD.

## 3. Internal SSD: hardware path on t8103

From `arch/arm64/boot/dts/apple/t8103.dtsi` and `t8103-pmgr.dtsi`:

| Block | Node | Address | Role |
| --- | --- | --- | --- |
| NVMe registers | `nvme@27bcc0000` reg "nvme" | `0x2_7bcc_0000`, 256 KiB | Standard NVMe registers plus Apple extensions |
| ANS coprocessor | `nvme@27bcc0000` reg "ans" | `0x2_7740_0000`, 16 KiB | `CPU_CONTROL` at `+0x44`, `RUN` = bit 4 |
| Mailbox | `ans_mbox: mbox@277408000` | `0x2_7740_8000` | ASC mailbox to the ANS firmware |
| SART | `sart: iommu@27bc50000`, `apple,t8103-sart` | `0x2_7bc5_0000` | DMA allow-list for buffers the firmware asks for |
| Power | `ps_ans2` (PMGR `+0x3f0`), `ps_apcie_st` (`+0x418`) | PMGR at `0x2_3b70_0000` | Power states, reset |

Addresses must be confirmed on the machine from the ADT (`arm-io` children)
before use: the Linux device tree is a description of the same hardware, not
what iBoot hands over.

### 3.1 Bring-up sequence

From `drivers/nvme/host/apple.c` (`apple_nvme_reset_work`,
`apple_nvme_probe`) and `drivers/soc/apple/rtkit.c`:

1. **Power.** Both domains active. A PMGR power-state register has the
   target state in bits 3:0 and the actual state in bits 7:4; active is `0xf`
   (`drivers/pmdomain/apple/pmgr-pwrstate.c`). iBoot read our boot object
   through this SSD, so the domains are probably already on: read before
   writing.
2. **Is ANS already running?** iBoot just used it. Linux checks
   `CPU_CONTROL.RUN`: if it is set it *wakes* RTKit instead of booting it,
   and to reset it must first shut RTKit down cleanly. Reading this bit (and
   `BOOT_STATUS`, below) is the first probe on hardware.
3. **Mailbox (ASC variant).** Messages are a 64-bit word plus a 32-bit word
   whose low 8 bits are the endpoint. A2I (to the coprocessor): control at
   `+0x110` (`FULL` = bit 16), data at `+0x800`/`+0x808`. I2A (from the
   coprocessor): control at `+0x114` (`EMPTY` = bit 17), data at
   `+0x830`/`+0x838` (`drivers/soc/apple/mailbox.c`). Polled, no interrupts.
4. **RTKit handshake** on the management endpoint 0, message type in bits
   59:52 (`rtkit.c`):
   - the firmware sends `HELLO` (1) with min/max protocol versions; reply
     `HELLO_REPLY` (2) with the chosen version (Linux supports 11–12);
   - `EPMAP` (8) messages list the endpoints as bitmaps; each is answered,
     and the system endpoints (crashlog 1, syslog 2, debug 3, ioreport 4,
     oslog 8) are started with `STARTEP` (5): "without starting these RTKit
     refuses to boot";
   - the firmware may request shared buffers (`BUFFER_REQUEST`, type 1:
     size in 4 KiB pages at bits 51:44, IOVA at bits 43:0). We provide a
     static buffer and allow it in the SART;
   - wait for the IOP power state acknowledgement, then set the AP power
     state to on (`SET_AP_PWR_STATE`, 0xb).
5. **SART** (`drivers/soc/apple/sart.c`): a 16-entry table of allowed
   physical ranges (config register with flags and size in 4 KiB pages, plus
   an address register). The t8103 variant is "SART2" there.
6. **ANS ready:** poll `BOOT_STATUS` (`+0x1300` in the NVMe window) for
   `0xde71ce55`.
7. **NVMe, Apple flavour** (t8103: linear submission queues and "NVMMU"):
   - enable linear SQs (`+0x24908` bit 0) and set the maximum pending
     commands (`+0x1210`, depth 64 in both halves);
   - `NUM_TCBS` (`+0x28100`) = depth − 1; TCB arrays for the admin and I/O
     queues at `+0x28108`/`+0x28110`;
   - admin queues through the standard `AQA`/`ASQ`/`ACQ`, enable with
     `CC.EN`, wait for `CSTS.RDY`;
   - submission doorbells are Apple's linear ones (`+0x2490c` admin,
     `+0x24910` I/O): they take the *slot index*, not a tail pointer;
   - each command also gets a TCB (`struct apple_nvmmu_tcb`: opcode, DMA
     direction, command id, length, PRP1/PRP2) in the same slot;
   - completion doorbells at `+0x1004` (admin) / `+0x100c` (I/O);
   - after each completion the TCB is invalidated (`TCB_INVAL` `+0x28118`,
     status at `+0x28120`).
   Then standard NVMe: Identify, create one I/O CQ/SQ pair, `READ` commands.
8. **DMA addresses.** ANS has no DART. The SART is an address *filter*, not
   a translator, and "not all DMA transactions of a single device are subject
   to SART filtering" (`iommu/apple,sart.yaml`): Linux only adds the RTKit
   buffers to it, and PRPs/TCBs carry plain physical addresses. SART2 (M1)
   covers 36 bits of physical address space, enough for all of RAM at
   `0x8_0000_0000`. With the MMU off, static buffers have PA = VA.

### 3.2 Things to verify on hardware first (phase S0)

Read-only probes, printed in verbose mode:
- ADT nodes `ans`, `sart`, `ans-mbox` (or equivalent names): `reg`,
  `compatible`;
- PMGR state of `ps_ans2` and `ps_apcie_st`;
- `CPU_CONTROL`, `BOOT_STATUS`, NVMe `CAP`, `CC`, `CSTS`, `AQA`, `ASQ`, `ACQ`.

If iBoot leaves the controller enabled with live queues, the cheapest path
may be a controlled reset (disable `CC.EN`, RTKit shutdown, `RUN` cleared,
cold boot as above). Linux shows the order that works.

## 4. Encryption

ANS has an inline AES engine (TCB fields `aes_iv`, `_aes_unk`). Linux
leaves them zero and reads partitions in the clear, which is how it uses
non-APFS partitions on the internal SSD. APFS volumes created by macOS are
encrypted with keys held by the Secure Enclave: crab-boot cannot read them.
The kernel must live on a **separate, non-APFS partition**.

## 5. On-disk format

- **Partition:** a small GPT partition on the internal SSD (e.g. 512 MB),
  created from macOS by shrinking the main APFS container
  (`diskutil apfs resizeContainer`). GPT is read from LBA 1.
- **Filesystem:** FAT32. The spec is public and small; a read-only FAT32
  reader (BPB, FAT chain, 8.3 + long names for one directory level) is a few
  hundred lines. macOS can write FAT32 natively, so `deploy` can copy the
  kernel there.
- **Files:** `crab/Image`, `crab/t8103-j313.dtb`, `crab/initramfs.img`,
  `crab/cmdline.txt`. Missing files fall back to the boot screen with a red
  status.

## 6. Constraints carried over from M0

EL2, MMU off (Device memory: `-mstrict-align`, no SIMD), no heap, 64 KiB
stack, watchdogs off, polling only. A 40 MB kernel read through 4 KiB PRP
pages is ≈ 10 000 commands; with PRP lists of up to 512 entries per command
it is ≈ 20. Destination buffers for the kernel go where M1 places the kernel
(section "memory map" of the M1 plan), not in the image.

## 7. Phases

| Phase | Work | Validation |
| --- | --- | --- |
| S0 | Read-only probes of §3.2 in verbose mode | Photo of the panel |
| S1 | Mailbox + RTKit handshake (or wake), SART, `BOOT_STATUS` | Status line "ANS ready, RTKit vN" |
| S2 | NVMe admin queue, Identify Controller / Namespace | Model, serial hidden, capacity on screen |
| S3 | I/O queue, read LBA 0–33, parse GPT | Partition list on screen |
| S4 | FAT32 reader, load files to their destinations | Sizes and checksums on screen |
| S5 | Hand-off to Linux (M1 plan) | Linux boot log |

S1–S3 are implemented read-only for the macOS entries (`drivers/ans`,
`drivers/rtkit`, `drivers/sart`, ROADMAP E6): the ANS is woken or booted
through RTKit, one SART entry allows a 1 MiB pool above the image (queues,
a bounce block, the firmware's buffers), namespace 1 is read a block at a
time, and `ansClose` deletes the I/O queues, shuts the controller down,
puts the coprocessor to sleep and stops its CPU, so Linux's driver can
soft-reset it. The boot log shows what iBoot left (CPU running or not,
`BOOT_STATUS`, `CC`, `CSTS`), which answers questions 1 and 2 below.

QEMU cannot model ANS. The FAT32 and GPT code can be tested under QEMU with
a synthetic disk image in RAM (`tests/qemu`).

## 8. Open questions

1. Does iBoot leave ANS running, and in which state (§3.2)?
2. Are the RTKit buffers the firmware requests already allowed in the SART
   by iBoot?
3. Does the ANS firmware accept commands on a namespace while macOS's APFS
   volumes are untouched (it should; Linux does this)?
4. Partition creation on the internal SSD: confirm free space and that the
   macOS updater leaves a foreign GPT partition alone.
