// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"
#include "xhci.h"

/*
 * USB mass storage, Bulk-Only Transport (USB Mass Storage Class
 * Bulk-Only Transport 1.0) carrying SCSI commands (SPC-4/SBC-3: INQUIRY,
 * TEST UNIT READY, REQUEST SENSE, READ CAPACITY, READ). Read-only: no
 * command that writes the medium is implemented. Polled, no heap.
 */

/* Interface triple of a BOT/SCSI drive (USB MSC overview 2 and 3). */
constexpr u8 mscClass = 0x08;
constexpr u8 mscSubclassScsi = 0x06;
constexpr u8 mscProtocolBot = 0x50;

struct usbStorageInfo {
	char vendor[9];
	char product[17];
	char revision[5];
	u32 blockSize;
	u64 blocks;
};

class UsbStorage {
  public:
	/*
	 * Takes over a configured drive: `bulkIn`/`bulkOut` are Xhci bulk
	 * handles of interface `iface` of `slot`. Asks for the LUNs, then
	 * identifies LUN 0 and waits for it to be ready (a spinning or
	 * waking drive may take a few seconds). Returns false if the drive
	 * never answers sensibly.
	 */
	bool attach(Xhci &usb, u8 slot, u8 iface, s32 bulkIn, s32 bulkOut);
	bool ready() const { return ready_; }
	/* Slot of the attached drive, 0 if none. */
	u8 slot() const { return ready_ ? slot_ : 0; }
	/* Forgets the drive (it was unplugged); its slot is released by
	 * the caller. */
	void detach()
	{
		ready_ = false;
		in_ = out_ = -1;
		error_ = "unplugged";
		info_ = {};
	}
	const struct usbStorageInfo &info() const { return info_; }
	/* Why attach failed, for the menu ("INQUIRY failed", ...). */
	const char *lastError() const { return error_; }
	/* Reads `count` blocks from `lba` into `buf` (count * blockSize
	 * bytes). Splits into commands of at most 64 KiB. */
	bool read(u64 lba, u32 count, u8 *buf);

  private:
	/* One BOT command: CBW, optional data stage, CSW. Returns the CSW
	 * status (0 passed, 1 failed), or -1 on a transport error or phase
	 * error, after a reset recovery. */
	s32 command(const u8 *cb, u8 cbLen, u8 *data, u32 len, bool in);
	bool clearHalt(s32 ep);
	void resetRecovery();
	bool scsiReady();

	Xhci *usb_ = nullptr;
	u8 slot_ = 0;
	u8 iface_ = 0;
	s32 in_ = -1;
	s32 out_ = -1;
	u32 tag_ = 0;
	bool ready_ = false;
	const char *error_ = "not attached";
	struct usbStorageInfo info_ = {};
};
