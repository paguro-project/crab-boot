# Installing crab-boot on a MacBook Air M1

> **Warning:** these steps repartition a disk and change the security policy of one macOS installation. The primary macOS is not modified, but **back up first (Time Machine)**. M0 has been tested on a MacBook Air M1 (j313) with macOS 27.3, booting from an external SATA SSD over USB.

## Overview

Apple Silicon Macs only boot custom code through a **secondary macOS installation** set to **Permissive Security**, whose kernel is replaced by a "custom boot object" installed with `kmutil configure-boot`. That installation's iBoot then loads our binary instead of the macOS kernel.

```
Internal SSD
└── MacHD (primary macOS)          ← untouched, Full Security

External SSD (dedicated to the project)
├── EFI                            ← created by GPT
└── APFS container
    ├── Paguro (secondary macOS)   ← Permissive Security, boot object = crab-boot
    └── PaguroBoot                 ← crab-boot.bin + install-crab-boot.sh (unencrypted)
```

The whole disk is a single APFS container. When Linux partitions are needed (later milestones), the container is shrunk with `diskutil apfs resizeContainer` and the freed space is partitioned.

> **External disks work.** iBoot loads a custom boot object for an install on an external disk: the boot object and the LocalPolicy are kept on the internal SSD (`iSCPreboot`), keyed by the install's volume group UUID. The only external-disk quirk is the admin user list (step 4). External NVMe enclosures that stall on long reads are not usable for the macOS install; a SATA SSD in a USB enclosure worked.

## 0. Requirements

| Item | Notes |
|---|---|
| Project disk | External SSD erased as a single APFS container with a volume named **Paguro**. A full macOS 27 install needs roughly 30–40 GB |
| macOS | **Same version and build as the primary install** (`sw_vers`). An installer older than the running system greys out every target disk |
| Backup | Before step 1 |
| Administrator account | Needed to authorize the policy change |

Once crab-boot has its own installer (future milestone), the partition can be a "stub" of a few GB. For now we use a full install made by Apple's installer.

## 1. Prepare the disk

Done from Terminal on the primary macOS. **Double-check the disk identifier**: it changes when disks are reconnected.

```sh
diskutil list external physical
diskutil info disk4 | grep -E 'Media Name|Location'   # must be the external project SSD
diskutil eraseDisk APFS Paguro GPT disk4
```

This leaves an EFI partition and one APFS container with a volume named **Paguro**. If the disk was a Time Machine destination, remove it first (`tmutil destinationinfo`, `sudo tmutil removedestination <ID>`), or the erase may fail with the disk busy.

## 2. Install macOS on the Paguro volume

```sh
sw_vers -productVersion                       # e.g. 27.3
softwareupdate --list-full-installers
softwareupdate --fetch-full-installer --full-installer-version "$(sw_vers -productVersion)"
```

Open the downloaded installer in `/Applications`, pick the **Paguro** volume and finish the install and the Setup Assistant (create an administrator user; an Apple ID is not needed).

### Troubleshooting the install

- **"Continue" stays disabled and every disk is greyed out:** the installer is older than the running macOS (e.g. a 27.2.1 installer on a 27.3 system). Delete the old `Install macOS ….app` and fetch the installer matching `sw_vers`.
- **"Failed to download required installer asset (SFR)… An additional N GB of space is needed":** the installer found a newer system recoveryOS (SFR) online and tries to stage it in the internal `Apple_APFS_Recovery` partition (fixed ~5.4 GB), which is too small. It is not about free space on the target or on the main volume (check `/var/log/install.log`). Update the primary macOS through Software Update first (which replaces the SFR in place), then use the installer for that same version.
- The full installer (~17 GB) is downloaded to `/Applications` on the internal disk. macOS purges caches and other purgeable data to make room, so the "available" figure shown by Finder or the installer already counts that space: deleting an old installer may free less than its size. If `softwareupdate --fetch-full-installer` fails for lack of space, clear large caches first (e.g. `ccache -C`, `brew cleanup -s`).

## 3. Build and deploy the binary

On the primary macOS, with the project SSD connected:

```sh
cd crab-boot
cmake --preset default
cmake --build --preset default
cmake --build --preset qemu-test   # optional: check it under QEMU
cmake --build --preset deploy      # copy to the PaguroBoot volume
```

`deploy` writes two files to **PaguroBoot**, an unencrypted APFS volume in the same container as the macOS install:

- `crab-boot.bin`: the raw image;
- `install-crab-boot.sh`: runs `kmutil configure-boot` with the right arguments (version, build time and SHA-256 are in its header).

A separate volume is used because, once macOS is installed, the **Paguro** volume becomes a sealed, read-only system volume, and its data volume may be locked by FileVault in recoveryOS. APFS volumes share the container's space, so no repartitioning is needed. Create it once:

```sh
diskutil apfs addVolume <container, e.g. disk5> APFS PaguroBoot
```

The paths are CMake cache variables: `CRAB_DEPLOY_DIR` (default `/Volumes/PaguroBoot`) and `CRAB_BOOT_VOLUME` (default `/Volumes/Paguro`).

## 4. Copy the admin list for recoveryOS (once)

On Apple Silicon, holding the power button always opens the recoveryOS of the **internal** SSD, whatever the default startup disk is. That recoveryOS can configure the external install, but `kmutil` looks for the list of administrators in the internal `iSCPreboot` volume, where the boot files and the LocalPolicy of external installs are kept. The user records of the Paguro install only exist on the external disk's Preboot volume, so `kmutil` fails with:

```
Could not open admin user list .../iSCPreboot/<UUID>/var/db/AdminUserRecoveryInfo.plist
```

Fix it once, booted into the **Paguro** macOS (before installing crab-boot, while it still boots macOS):

```sh
G=<Paguro-volume-group-UUID>      # diskutil apfs listVolumeGroups
sudo mkdir -p /System/Volumes/iSCPreboot/$G/var/db
sudo cp -p /System/Volumes/Preboot/$G/var/db/AdminUserRecoveryInfo.plist \
           /System/Volumes/iSCPreboot/$G/var/db/
```

If `kmutil` then asks for `AllUsersInfo.plist` or `CryptoUserInfo.plist`, copy them the same way. The administrator to use in step 6 is the user created during the Paguro install.

## 5. Enter recoveryOS and lower the security of Paguro

1. Shut down the Mac.
2. Press and hold the power button until **"Loading startup options"** appears.
3. Choose **Options** → **Continue**, select an administrator and enter the password.
4. Menu **Utilities → Startup Security Utility**: select **Paguro** and choose **Reduced Security**. `kmutil configure-boot` requires it, and lowers it further to Permissive Security when it installs the boot object.
5. Menu **Utilities → Terminal**.

## 6. Install crab-boot

```sh
sh /Volumes/PaguroBoot/install-crab-boot.sh
```

Answer `y` to the Permissive Security prompt and log in with the Paguro administrator. If the macOS install is mounted somewhere else in recoveryOS, pass its path: `sh /Volumes/PaguroBoot/install-crab-boot.sh /Volumes/<install>`. The script runs:

```sh
kmutil configure-boot \
    -c /Volumes/PaguroBoot/crab-boot.bin \
    --raw --entry-point 0x0 --lowest-virtual-address 0x0 \
    -v /Volumes/Paguro
```

The `0x0`/`0x0` values follow from the image format: it is position-independent and the entry point is its first byte.

kmutil wraps the image unchanged in an IM4P of type `fuos` and stores it, with the LocalPolicy, under `/System/Volumes/iSCPreboot/<UUID>/` on the internal SSD (`boot/<hash>/System/Library/Caches/com.apple.kernelcaches/kernelcache.custom.*`).

**`Boot policy error: Error setting 3rd party kexts tag: code pairing (17)`:** nothing was installed. In Startup Security Utility select Paguro, lower its security again (Reduced Security) and rerun the script.

## 7. Boot it

1. Shut down the Mac.
2. Press and hold the power button until the startup options appear.
3. Choose **Paguro**.

**Expected result (M0):** a dark screen with the Paguro logo, `crab-boot` and its version, a yellow progress bar filled to the end and the status line `Ready. Nothing to boot yet (M0)`. If the device tree is unusable, the bar and the status line turn red.

**Verbose mode:** with `-v` in the boot arguments, the boot screen is replaced by a text dump (like macOS verbose boot):

- `crab-boot <version> - M0 (verbose)`;
- the CPU state (EL, MIDR, SCTLR, HCR, CNTFRQ) and the load address;
- the state of the watchdogs as left by iBoot (they are then disabled);
- the `boot_args` fields (memory, framebuffer, ADT, cmdline);
- the properties and children of the ADT root (serial numbers are hidden);
- `M0 done. Hold the power button to shut down.`

To get it, either set the boot arguments (`nvram boot-args="-v"`; not yet confirmed that iBoot passes them to a custom boot object), or build with `cmake --preset default -DCRAB_VERBOSE=ON`.

An exception switches to a red screen with ESR/ELR/FAR and the registers.

Before the console is up, the code draws white squares along the top of the screen as checkpoints:

| Squares | Reached |
|---|---|
| 1 | entered `_start` |
| 2 | relocated |
| 3 | stack and exception vectors set |
| 4 | in C |
| 5 | watchdogs disabled |
| a long row | the framebuffer format is not supported |

Other outcomes:

| What you see | Likely meaning |
|---|---|
| Apple logo, then a reboot, repeated until recoveryOS | iBoot panicked while loading the object (see below), or a watchdog reset the machine |
| Red screen, `*** EXCEPTION ...` | The code ran and failed at a known point: the photo shows ESR/ELR/FAR and the offset for `llvm-addr2line` |

### Reading iBoot panics

When iBoot panics, macOS saves a report on the next boot of the primary system in `/System/Volumes/Preboot/DiagnosticReports/panic-base+socd-*.panic` (`"panicString" : "SOCD report detected: (iBoot panic)"`). The `SOCDContainer` field is base64; decoding it shows the iBoot build, a backtrace and a trace of FourCC codes such as `3000f(66756f73)`, which is `fuos`: the custom boot object was being processed.

```sh
python3 -c 'import json,base64,sys; d=json.loads(open(sys.argv[1]).read().split("\n",1)[1]); print(base64.b64decode(d["SOCDContainers"][0]["SOCDContainer"]).decode("latin1"))' <file> | strings
```

A known cause: an image whose size is not a multiple of the 16 KiB page size makes iBoot panic before running a single instruction. The linker script pads the image and the build checks it.

## 8. Back to macOS

Shut down with the power button (hold ~10 s), power on holding the button and choose **MacHD**. The default startup disk stays the primary macOS.

## Updating the binary

Repeat step 3 (`cmake --build --preset deploy`), then steps 5 and 6. Step 4 is needed only once. Every update goes through 1TR until milestone M5 (stage 2 loaded from storage).

## Undo

- **Remove crab-boot:** in Startup Security Utility set Paguro back to **Full Security**.
- **Remove everything:** erase the external SSD in Disk Utility, and delete `/System/Volumes/iSCPreboot/<UUID>/var/db` on the internal SSD.
