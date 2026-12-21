// SPDX-License-Identifier: GPL-2.0
/*
 * Boot entry discovery. Up to stage E3 the external drive is identified
 * and its partition table read, but no file system yet (FAT32 comes in
 * E4), so the scan reports what it saw, plus the macOS entry. The demo
 * set stands in for real kernels.
 */

#include "entries.h"
#include "printf.h"
#include "string.h"

static void add(struct bootScan &out, EntryKind kind, const char *title,
		const char *detail)
{
	if (out.count >= bootMaxEntries)
		return;
	struct bootEntry &e = out.entries[out.count++];
	e.kind = kind;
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
	snprintf(out.notice, sizeof(out.notice),
		 "External Drive %s %s, %s: %u partition%s%s", d->vendor,
		 d->product, size, d->table->count,
		 d->table->count == 1 ? "" : "s",
		 d->table->backup ? " (backup table)" : "");
	snprintf(out.hint, sizeof(out.hint),
		 "Reading the files on them is not supported yet.");
}

void bootScanRun(struct bootScan &out, bool demo,
		 const struct driveView *drive, const char *noDriveReason,
		 const char *noDriveDetail)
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

	add(out, EntryKind::macos, "macOS",
	    "Apple Startup Options");
}
