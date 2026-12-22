// SPDX-License-Identifier: GPL-2.0
/*
 * The external drive (drive.h): read-only, its partition table, the
 * kernels on its FAT partitions, and loading one of them.
 */
#include "drive.h"

#include "adt.h"
#include "bootArgs.h"
#include "printf.h"
#include "string.h"
#include "sysreg.h"
#include "bls.h"
#include "fat.h"
#include "gpt.h"
#include "notice.h"
#include "progress.h"
#include "usbStorage.h"
#include "xhci.h"

/* The external drive (USB mass storage), read-only, and its partition
 * table. */
static UsbStorage gDrive;
static struct gptTable gGpt;
static GptStatus gGptStatus = GptStatus::noGpt;

/* Prints up to 16 bytes as hex and ASCII. */
static void printBytes(const char *label, const u8 *p)
{
	printf("%s", label);
	for (u32 i = 0; i < 16; i++)
		printf(" %02x", p[i]);
	printf("  |");
	for (u32 i = 0; i < 16; i++)
		printf("%c", p[i] >= 0x20 && p[i] < 0x7f ? p[i] : '.');
	printf("|\n");
}

static bool driveRead(void *ctx, u64 lba, u32 count, u8 *buf)
{
	return static_cast<UsbStorage *>(ctx)->read(lba, count, buf);
}

/* (Re)reads the partition table of the attached drive. */
static void driveReadGpt(void)
{
	const struct usbStorageInfo &i = gDrive.info();
	gGptStatus = gptRead(driveRead, &gDrive, i.blockSize, i.blocks, gGpt);
}

/* Kernels on the drive's FAT partitions, and a line per partition on
 * what it held (shown when none is found). */
static struct blsEntry gKernels[bootMaxEntries - 1];
static u32 gKernelCount;
static char gPartNote[192];

static void notePart(const char *fmt, ...)
{
	sizeT n = strlen(gPartNote);
	if (n + 4 >= sizeof(gPartNote))
		return;
	if (n) {
		memcpy(gPartNote + n, "   ", 4);
		n += 3;
	}
	vaList ap;
	__builtin_va_start(ap, fmt);
	vsnprintf(gPartNote + n, sizeof(gPartNote) - n, fmt, ap);
	__builtin_va_end(ap);
}

/*
 * E4: mount each EFI System, XBOOTLDR or basic data partition as FAT
 * (read-only) and collect its Boot Loader Specification entries, or its
 * kernel images by name when it has none.
 */
static void driveScanKernels(void)
{
	gKernelCount = 0;
	gPartNote[0] = 0;
	if (!gDrive.ready() || gGptStatus != GptStatus::ok)
		return;
	const struct usbStorageInfo &i = gDrive.info();
	const u32 max = sizeof(gKernels) / sizeof(gKernels[0]);
	for (u32 k = 0; k < gGpt.count; k++) {
		const struct gptPart &p = gGpt.parts[k];
		if (p.type != GptType::efiSystem && p.type != GptType::xbootldr &&
		    p.type != GptType::basicData) {
			notePart("Part. %u: %s", p.index, gptTypeName(p.type));
			continue;
		}
		struct fatVolume v;
		FatStatus st = fatMount(v, driveRead, &gDrive, i.blockSize,
					p.firstLba, p.lastLba - p.firstLba + 1);
		if (st != FatStatus::ok) {
			notePart("Part. %u: %s, %s", p.index,
				 gptTypeName(p.type), fatStatusName(st));
			continue;
		}
		struct blsPartInfo info;
		u32 before = gKernelCount;
		if (!blsScan(v, p.index, gKernels, max, &gKernelCount, info)) {
			notePart("Part. %u: FAT%u, read error", p.index, v.bits);
			continue;
		}
		printf("e4: part %u FAT%u: %u entries, %u skipped, %u kernels\n",
		       p.index, v.bits, info.entries, info.skipped,
		       gKernelCount - before);
		if (info.entries)
			notePart("Part. %u: FAT%u, %u entr%s for other systems",
				 p.index, v.bits, info.skipped,
				 info.skipped == 1 ? "y" : "ies");
		else if (info.hasDir)
			notePart("Part. %u: FAT%u, loader/entries is empty",
				 p.index, v.bits);
		else
			notePart("Part. %u: FAT%u, no loader/entries", p.index,
				 v.bits);
	}
	blsSort(gKernels, gKernelCount);
	for (u32 k = 0; k < gKernelCount; k++)
		printf("e4: %s  part %u  %s%s\n", gKernels[k].title,
		       gKernels[k].part, gKernels[k].linux,
		       gKernels[k].missing ? " (missing)" : "");
}

/*
 * R2 first light: identify the drive and read its first and last
 * blocks. The data is only shown; nothing is written to the drive.
 */
const char *driveAttach(Xhci &usb, u8 slot, u8 iface, s32 in, s32 out)
{
	if (!gDrive.attach(usb, slot, iface, in, out)) {
		printf("usb: slot %u: mass storage not usable\n", slot);
		return gDrive.lastError() ? gDrive.lastError() : "unusable";
	}
	const struct usbStorageInfo &i = gDrive.info();
	u64 mib = i.blocks * i.blockSize >> 20;
	printf("usb: slot %u: drive \"%s %s\" rev %s, %llu blocks of %u "
	       "bytes (%llu MiB)\n",
	       slot, i.vendor, i.product, i.revision, i.blocks, i.blockSize,
	       mib);
	progressReport(0, 0, "Drive: %s %s, %llu MiB", i.vendor, i.product,
		       mib);
	alignas(64) static u8 block[4096];
	if (gDrive.read(0, 1, block))
		printBytes("usb: lba 0:   ", block);
	if (gDrive.read(1, 1, block))
		printBytes("usb: lba 1:   ", block);
	if (gDrive.read(i.blocks - 1, 1, block))
		printBytes("usb: last lba:", block);

	driveReadGpt();
	driveScanKernels();
	printf("gpt: %s%s\n", gptStatusName(gGptStatus),
	       gGpt.backup ? " (primary damaged, using the backup)" : "");
	for (u32 k = 0; k < gGpt.count; k++) {
		const struct gptPart &p = gGpt.parts[k];
		u64 mib = (p.lastLba - p.firstLba + 1) * i.blockSize >> 20;
		printf("gpt: %2u  %-20s %10llu..%-10llu %7llu MiB  \"%s\"\n",
		       p.index, gptTypeName(p.type), p.firstLba, p.lastLba,
		       mib, p.name);
	}
	return nullptr;
}

bool driveReady(void)
{
	return gDrive.ready();
}

bool driveRelease(u8 slot)
{
	if (gDrive.slot() != slot)
		return false;
	gDrive.detach();
	gKernelCount = 0;
	gGptStatus = GptStatus::noGpt;
	gGpt = {};
	return true;
}

bool driveView(struct driveView &out)
{
	if (!gDrive.ready())
		return false;
	driveReadGpt(); /* R: the table may have changed */
	driveScanKernels();
	const struct usbStorageInfo &i = gDrive.info();
	out = { i.vendor, i.product, i.blocks * i.blockSize, gGptStatus, &gGpt,
		gKernels, gKernelCount, gPartNote };
	return true;
}

bool driveBlocks(gptReadFn *read, void **ctx, u32 *blockSize,
		 const struct gptTable **table)
{
	if (!gDrive.ready() || gGptStatus != GptStatus::ok)
		return false;
	*read = driveRead;
	*ctx = &gDrive;
	*blockSize = gDrive.info().blockSize;
	*table = &gGpt;
	return true;
}

u32 driveKernelCount(void)
{
	return gKernelCount;
}

const char *driveKernelTitle(u32 ref)
{
	return ref < gKernelCount ? gKernels[ref].title : "";
}

bool driveLoadKernel(const struct bootArgs *ba, u32 ref, u64 loadStart,
		     u64 loadEnd, struct linuxLayout &l, linuxStatusFn status)
{
	const char *title = driveKernelTitle(ref);
	char l1[96];
	snprintf(l1, sizeof(l1), "Could not start %s:", title);
	if (ref >= gKernelCount || gKernels[ref].missing) {
		menuNotice(true, l1, "its kernel file is not on the drive.");
		return false;
	}
	const struct blsEntry &e = gKernels[ref];
	if (!gDrive.ready()) {
		menuNotice(true, l1, "the drive is gone (press R).");
		return false;
	}
	const struct gptPart *part = nullptr;
	for (u32 k = 0; k < gGpt.count && !part; k++)
		if (gGpt.parts[k].index == e.part)
			part = &gGpt.parts[k];
	struct fatVolume v;
	const struct usbStorageInfo &i = gDrive.info();
	if (!part || fatMount(v, driveRead, &gDrive, i.blockSize,
			      part->firstLba,
			      part->lastLba - part->firstLba + 1) !=
			     FatStatus::ok) {
		menuNotice(true, l1, "its partition cannot be read (press R).");
		return false;
	}

	const char *err = nullptr;
	if (!linuxLoad(ba, loadStart, loadEnd, v, e, l, status, &err)) {
		menuNotice(true, l1, err);
		return false;
	}
	printf("e5: kernel 0x%llx (%llu KiB) dtb 0x%llx initrd 0x%llx "
	       "(%llu KiB), reserved 0x%llx+0x%llx\n",
	       l.kernel, l.kernelSize >> 10, l.dtb, l.initrd,
	       l.initrdSize >> 10, l.rsvBase, l.rsvSize);
	return true;
}
