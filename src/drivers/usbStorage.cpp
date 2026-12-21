// SPDX-License-Identifier: GPL-2.0
/*
 * USB mass storage over Bulk-Only Transport, see usbStorage.h.
 *
 * Wrappers (BOT 5.1, 5.2): a 31-byte Command Block Wrapper on the bulk
 * OUT endpoint, the data stage, then a 13-byte Command Status Wrapper on
 * bulk IN. A stalled data stage is cleared and the CSW still read; a bad
 * CSW or a phase error takes the reset recovery of BOT 5.3.4 (class
 * reset, then CLEAR_FEATURE(ENDPOINT_HALT) on both endpoints), as linux
 * drivers/usb/storage/transport.c usb_stor_Bulk_transport does.
 *
 * Every multi-byte SCSI field is big-endian; the BOT wrappers are
 * little-endian.
 */

#include "usbStorage.h"
#include "printf.h"
#include "sysreg.h"

constexpr u32 cbwSignature = 0x43425355; /* "USBC" */
constexpr u32 cswSignature = 0x53425355; /* "USBS" */
constexpr u32 cbwLen = 31;
constexpr u32 cswLen = 13;
constexpr u8 cbwFlagIn = 0x80;

/* Class requests (BOT 3.1, 3.2). */
constexpr u8 reqMassStorageReset = 0xff;
constexpr u8 reqGetMaxLun = 0xfe;

/* SCSI operation codes (SPC-4, SBC-3). */
constexpr u8 scsiTestUnitReady = 0x00;
constexpr u8 scsiRequestSense = 0x03;
constexpr u8 scsiInquiry = 0x12;
constexpr u8 scsiReadCapacity10 = 0x25;
constexpr u8 scsiRead10 = 0x28;
constexpr u8 scsiRead16 = 0x88;
constexpr u8 scsiServiceIn16 = 0x9e;
constexpr u8 saReadCapacity16 = 0x10;

/* Per stage: generous, a drive waking from sleep answers slowly. */
constexpr u32 stageMs = 5000;
constexpr u32 readyTries = 50; /* x 100 ms */

/* DMA targets (PA == VA with the MMU off, no cache to maintain). */
alignas(64) static u8 cbw[64];
alignas(64) static u8 csw[512];
alignas(64) static u8 small[64]; /* INQUIRY, sense, capacity */

static void put32le(u8 *p, u32 v)
{
	for (u32 i = 0; i < 4; i++)
		p[i] = (u8)(v >> (8 * i));
}

static u32 get32le(const u8 *p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24);
}

static void put32be(u8 *p, u32 v)
{
	for (u32 i = 0; i < 4; i++)
		p[i] = (u8)(v >> (24 - 8 * i));
}

static u32 get32be(const u8 *p)
{
	return ((u32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static void delayMs(u32 ms)
{
	u64 end = timerMs() + ms;
	while (timerMs() < end)
		;
}

/* INQUIRY strings are space-padded ASCII (SPC-4 6.6.2). */
static void copyField(char *dst, const u8 *src, u32 len)
{
	u32 n = len;
	while (n && (src[n - 1] == ' ' || !src[n - 1]))
		n--;
	for (u32 i = 0; i < n; i++)
		dst[i] = src[i] >= 0x20 && src[i] < 0x7f ? (char)src[i] : '?';
	dst[n] = '\0';
}

bool UsbStorage::clearHalt(s32 ep)
{
	usb_->resetBulk(ep);
	const u8 req[8] = { 0x02, 1 /* CLEAR_FEATURE */, 0 /* ENDPOINT_HALT */,
			    0, usb_->bulkAddr(ep), 0, 0, 0 };
	return usb_->controlTransfer(slot_, req, nullptr, 0, false);
}

void UsbStorage::resetRecovery()
{
	printf("msc: slot %u: reset recovery\n", slot_);
	const u8 req[8] = { 0x21, reqMassStorageReset, 0, 0, iface_, 0, 0,
			    0 };
	usb_->controlTransfer(slot_, req, nullptr, 0, false);
	clearHalt(in_);
	clearHalt(out_);
}

s32 UsbStorage::command(const u8 *cb, u8 cbLen, u8 *data, u32 len, bool in)
{
	u32 got = 0;

	for (u32 i = 0; i < cbwLen; i++)
		cbw[i] = 0;
	put32le(cbw, cbwSignature);
	put32le(cbw + 4, ++tag_);
	put32le(cbw + 8, len);
	cbw[12] = in ? cbwFlagIn : 0;
	cbw[13] = 0; /* LUN 0 */
	cbw[14] = cbLen;
	for (u32 i = 0; i < cbLen; i++)
		cbw[15 + i] = cb[i];

	u32 cc = usb_->bulkTransfer(out_, cbw, cbwLen, stageMs, &got);
	if (cc != ccSuccess || got != cbwLen) {
		printf("msc: CBW %02x failed, cc %u\n", cb[0], cc);
		resetRecovery();
		return -1;
	}

	/* Data stage, in pieces the xHCI side takes at once. */
	u32 done = 0;
	while (done < len) {
		u32 chunk = len - done;
		if (chunk > Xhci::maxBulkBytes)
			chunk = Xhci::maxBulkBytes;
		cc = usb_->bulkTransfer(in ? in_ : out_, data + done, chunk,
					stageMs, &got);
		done += got;
		if (cc == ccStall) {
			/* The device ends the data stage early: clear it
			 * and go on to the CSW (BOT 6.7.2, 6.7.3). */
			clearHalt(in ? in_ : out_);
			break;
		}
		if (cc != ccSuccess && cc != ccShortPacket) {
			printf("msc: data %02x failed, cc %u\n", cb[0], cc);
			resetRecovery();
			return -1;
		}
		if (cc == ccShortPacket || got < chunk)
			break; /* the device had less: the CSW says why */
	}

	/* CSW; a stall here is cleared and the CSW asked once more. */
	for (u32 t = 0; t < 2; t++) {
		cc = usb_->bulkTransfer(in_, csw, cswLen, stageMs, &got);
		if (cc != ccStall)
			break;
		clearHalt(in_);
	}
	if ((cc != ccSuccess && cc != ccShortPacket) || got != cswLen ||
	    get32le(csw) != cswSignature || get32le(csw + 4) != tag_) {
		printf("msc: CSW %02x bad, cc %u, %u bytes\n", cb[0], cc, got);
		resetRecovery();
		return -1;
	}
	u8 status = csw[12];
	if (status > 1) { /* phase error */
		printf("msc: CSW %02x phase error\n", cb[0]);
		resetRecovery();
		return -1;
	}
	return status;
}

/* TEST UNIT READY until it passes; REQUEST SENSE after each failure
 * clears the pending condition (unit attention after reset, "becoming
 * ready" while the medium spins up). */
bool UsbStorage::scsiReady()
{
	for (u32 t = 0; t < readyTries; t++) {
		const u8 tur[6] = { scsiTestUnitReady, 0, 0, 0, 0, 0 };
		if (command(tur, 6, nullptr, 0, false) == 0)
			return true;
		const u8 rs[6] = { scsiRequestSense, 0, 0, 0, 18, 0 };
		if (command(rs, 6, small, 18, true) == 0 && t < 3)
			printf("msc: not ready, sense key %x asc %02x ascq "
			       "%02x\n",
			       small[2] & 0xf, small[12], small[13]);
		delayMs(100);
	}
	return false;
}

bool UsbStorage::attach(Xhci &usb, u8 slot, u8 iface, s32 bulkIn,
			s32 bulkOut)
{
	usb_ = &usb;
	slot_ = slot;
	iface_ = iface;
	in_ = bulkIn;
	out_ = bulkOut;
	ready_ = false;
	info_ = {};

	/* GET MAX LUN (BOT 3.2); devices with one LUN may stall it. Only
	 * LUN 0 is used. */
	const u8 maxLun[8] = { 0xa1, reqGetMaxLun, 0, 0, iface, 0, 1, 0 };
	small[0] = 0;
	if (usb.controlTransfer(slot, maxLun, small, 1, true))
		printf("msc: slot %u: %u LUN(s)\n", slot, small[0] + 1u);

	const u8 inquiry[6] = { scsiInquiry, 0, 0, 0, 36, 0 };
	if (command(inquiry, 6, small, 36, true) != 0) {
		printf("msc: slot %u: INQUIRY failed\n", slot);
		error_ = "INQUIRY failed";
		return false;
	}
	/* Peripheral device type 0 = direct access block device. */
	if ((small[0] & 0x1f) != 0) {
		printf("msc: slot %u: device type %u, not a disk\n", slot,
		       small[0] & 0x1f);
		error_ = "not a disk";
		return false;
	}
	copyField(info_.vendor, small + 8, 8);
	copyField(info_.product, small + 16, 16);
	copyField(info_.revision, small + 32, 4);

	if (!scsiReady()) {
		printf("msc: slot %u: never ready\n", slot);
		error_ = "the drive never became ready";
		return false;
	}

	const u8 cap10[10] = { scsiReadCapacity10, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	if (command(cap10, 10, small, 8, true) != 0) {
		printf("msc: slot %u: READ CAPACITY failed\n", slot);
		error_ = "READ CAPACITY failed";
		return false;
	}
	u32 last = get32be(small);
	info_.blockSize = get32be(small + 4);
	info_.blocks = (u64)last + 1;
	if (last == 0xffffffff) {
		/* Over 2 TiB of 512-byte blocks: READ CAPACITY(16). */
		u8 cap16[16] = { scsiServiceIn16, saReadCapacity16 };
		cap16[13] = 32;
		if (command(cap16, 16, small, 32, true) != 0) {
			printf("msc: slot %u: READ CAPACITY(16) failed\n", slot);
			error_ = "READ CAPACITY(16) failed";
			return false;
		}
		info_.blocks = (((u64)get32be(small) << 32) | get32be(small + 4)) + 1;
		info_.blockSize = get32be(small + 8);
	}
	if (info_.blockSize < 512 || info_.blockSize > 4096 ||
	    (info_.blockSize & (info_.blockSize - 1))) {
		printf("msc: slot %u: block size %u unsupported\n", slot,
		       info_.blockSize);
		error_ = "unsupported block size";
		return false;
	}
	ready_ = true;
	error_ = nullptr;
	return true;
}

bool UsbStorage::read(u64 lba, u32 count, u8 *buf)
{
	if (!ready_ || lba + count > info_.blocks)
		return false;
	u32 perCmd = Xhci::maxBulkBytes / info_.blockSize;
	while (count) {
		u32 n = count < perCmd ? count : perCmd;
		u8 cb[16] = {};
		u8 len;
		if (lba + n <= 0xffffffffull) {
			cb[0] = scsiRead10;
			put32be(cb + 2, (u32)lba);
			cb[7] = (u8)(n >> 8);
			cb[8] = (u8)n;
			len = 10;
		} else {
			cb[0] = scsiRead16;
			put32be(cb + 2, (u32)(lba >> 32));
			put32be(cb + 6, (u32)lba);
			put32be(cb + 10, n);
			len = 16;
		}
		s32 st = command(cb, len, buf, n * info_.blockSize, true);
		if (st != 0) {
			printf("msc: READ lba %llu x %u failed (%d)\n", lba, n,
			       st);
			return false;
		}
		lba += n;
		count -= n;
		buf += n * info_.blockSize;
	}
	return true;
}
