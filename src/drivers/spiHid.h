// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * SPI HID link layer: the 256-byte packet format and its CRC-16/USB,
 * plus the spimc controller in polled mode.
 *
 * Packet layout: docs-untracked/INPUT-DRIVERS.md §3.3, from
 * hardware observation:53-62; CRC-16/USB over the
 * first 254 bytes, initial value 0 (hardware observation).
 * spimc register map: hardware observation (polled mode is
 * CFG.MODE = 0, no interrupt controller involved).
 */

constexpr u32 spihidPktLen = 256;
constexpr u32 spihidDataMax = 246;
constexpr u32 spihidReportMax = 1024; /* the traced 849-byte report needs >256 */

struct [[gnu::packed]] spiHidPkt {
	u8 flags;
	u8 dev; /* distinguishes keyboard vs trackpad */
	u16 offset;
	u16 remain;
	u16 length; /* payload bytes in data[] */
	u8 data[spihidDataMax];
	u16 crc16; /* over bytes[0..254) */
};

using spiHidReportCb = bool (*)(u8 dev, const u8 *data, u32 len, void *ctx);

/* Reassembles fragments into whole reports before HID decoding. */
class SpiHidReasm {
  public:
	/* Feeds one packet; fires cb on each whole report. */
	bool push(const struct spiHidPkt &pkt, spiHidReportCb cb, void *ctx);

  private:
	bool copy(const u8 *data, u32 n, u16 offset);
	u8 dev = 0;
	u8 active = 0;
	u16 filled = 0;
	u16 expected = 0;
	u8 buf[spihidReportMax] = {};
};

/* The spimc controller node (compatible "spi-1,spimc"). */
struct spimc {
	u64 base;
};

/* Fills `spi` from the ADT; false when the node is absent. */
bool spimcInit(struct spimc *spi, const struct adt *adt);

/* One full-duplex transfer of `len` bytes (tx may be nullptr for dummy). */
bool spimcXfer(struct spimc *spi, const u8 *tx, u8 *rx, u32 len);

u16 spiHidCrc16(const u8 *p, u32 len);