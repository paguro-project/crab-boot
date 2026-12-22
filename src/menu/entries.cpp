// SPDX-License-Identifier: GPL-2.0
/*
 * Boot entry discovery: the kernels found on the external drive (read by
 * the caller: GPT, FAT, Boot Loader Specification entries), then the
 * macOS entry, plus a notice on what the scan saw. The demo set stands
 * in for real kernels under QEMU.
 */

#include "entries.h"
#include "printf.h"
#include "string.h"

static void add(struct bootScan &out, EntryKind kind, const char *title,
		const char *detail, u32 ref = 0)
{
	if (out.count >= bootMaxEntries)
		return;
	struct bootEntry &e = out.entries[out.count++];
	e.kind = kind;
	e.ref = ref;
	snprintf(e.title, sizeof(e.title), "%s", title);
	snprintf(e.detail, sizeof(e.detail), "%s", detail);
}

/* "8 MiB", "500 GB": binary below 1 GiB, decimal above like drive
 * labels. */
static void sizeText(char *buf, u32 len, u64 bytes)
{
	if (bytes >= 1000000000ull)
		snprintf(buf, len, "%llu GB", bytes / 1000000000ull);
	else
		snprintf(buf, len, "%llu MiB", bytes >> 20);
}

static void driveNotice(struct bootScan &out, const struct driveView *d,
			const char *reason, const char *detail)
{
	if (!d) {
		out.warn = true;
		snprintf(out.notice, sizeof(out.notice),
			 "External Drive not found. %s", reason ? reason : "");
		if (detail && detail[0])
			snprintf(out.hint, sizeof(out.hint), "%s", detail);
		else
			snprintf(out.hint, sizeof(out.hint),
				 "Connect it and restart: hot plug is not "
				 "supported yet.");
		return;
	}
	char size[24];
	sizeText(size, sizeof(size), d->bytes);
	if (d->gpt != GptStatus::ok) {
		out.warn = true;
		snprintf(out.notice, sizeof(out.notice),
			 "External Drive %s %s, %s: %s", d->vendor,
			 d->product, size, gptStatusName(d->gpt));
		snprintf(out.hint, sizeof(out.hint),
			 "Only drives with a GUID partition table are read.");
		return;
	}
	u32 n = d->kernelCount;
	for (u32 i = 0; i < n; i++) {
		const struct blsEntry &k = d->kernels[i];
		char detail[96];
		const char *base = strrchr(k.linux, '/');
		base = base ? base + 1 : k.linux;
		if (k.missing)
			snprintf(detail, sizeof(detail),
				 "Part. %u: kernel missing", k.part);
		else if (k.version[0] && !k.fallback)
			snprintf(detail, sizeof(detail), "Part. %u, %s", k.part,
				 k.version);
		else if (k.fallback)
			/* The title is the file name: show its folder. */
			snprintf(detail, sizeof(detail), "Part. %u, %.*s",
				 k.part,
				 (int)(base - k.linux > 1 ? base - k.linux - 1 : 1),
				 k.linux);
		else
			snprintf(detail, sizeof(detail), "Part. %u, %s", k.part,
				 base);
		add(out, EntryKind::kernel, k.title, detail, i);
	}
	const char *table = d->table->backup ? " (backup table)" : "";
	if (!n) {
		out.warn = true;
		snprintf(out.notice, sizeof(out.notice),
			 "External Drive %s %s, %s%s: no Linux kernel found",
			 d->vendor, d->product, size, table);
		snprintf(out.hint, sizeof(out.hint), "%s",
			 d->partNote && d->partNote[0]
				 ? d->partNote
				 : "No partition holds a FAT file system.");
		return;
	}
	snprintf(out.notice, sizeof(out.notice),
		 "External Drive %s %s, %s%s: %u kernel%s", d->vendor,
		 d->product, size, table, n, n == 1 ? "" : "s");
	snprintf(out.hint, sizeof(out.hint),
		 "Choose one and press Enter or Continue to start it.");
}

void bootScanRun(struct bootScan &out, bool demo,
		 const struct driveView *drive, const char *noDriveReason,
		 const char *noDriveDetail, const struct macosView *mac)
{
	memset(&out, 0, sizeof(out));

	if (demo) {
		out.diskFound = true;
		add(out, EntryKind::kernel, "Debian GNU/Linux (demo)",
		    "External Drive, part. 1");
		add(out, EntryKind::kernel, "Fedora Linux (demo)",
		    "External Drive, part. 1");
		add(out, EntryKind::kernel, "Image-6.19 (demo)",
		    "External Drive, part. 2");
	} else {
		driveNotice(out, drive, noDriveReason, noDriveDetail);
	}

	/* The macOS entries come last; at least one is always present. */
	u32 nMac = mac ? mac->count : 0;
	if (nMac > 4)
		nMac = 4;
	if (!nMac) {
		if (out.count == bootMaxEntries)
			out.count--;
		add(out, EntryKind::macos, "macOS", "Apple Startup Options",
		    macosPicker);
		return;
	}
	if (out.count + nMac > bootMaxEntries)
		out.count = bootMaxEntries - nMac;
	for (u32 i = 0; i < nMac; i++)
		add(out, EntryKind::macos, mac->names[i] ? mac->names[i] : "macOS",
		    "Internal SSD", i);
}
