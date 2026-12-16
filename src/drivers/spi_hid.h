/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_SPI_HID_H
#define CRAB_SPI_HID_H

#include "adt.h"
#include "types.h"

/*
 * SPI HID link layer: the 256-byte packet format and its CRC-16/USB,
 * plus the spimc controller in polled mode.
 *
 * Packet layout: docs-untracked/INPUT-DRIVERS.md §3.3, from
 * hardware observation:53-62; CRC-16/USB over the
 * first 254 bytes, initial value 0 (trace_keyboard.py:173).
 * spimc register map: hardware observation (polled mode is
 * CFG.MODE = 0, no interrupt controller involved).
 */

#define SPIHID_PKT_LEN 256
#define SPIHID_DATA_MAX 246
#define SPIHID_REPORT_MAX 1024 /* the traced 849-byte report needs >256 */

struct spi_hid_pkt {
	u8 flags;
	u8 dev; /* distinguishes keyboard vs trackpad */
	u16 offset;
	u16 remain;
	u16 length; /* payload bytes in data[] */
	u8 data[SPIHID_DATA_MAX];
	u16 crc16; /* over bytes[0..254) */
} __packed;

/* Reassembles fragments into whole reports before HID decoding. */
struct spi_hid_reasm {
	u8 dev;
	u8 active;
	u16 filled;
	u16 expected;
	u8 buf[SPIHID_REPORT_MAX];
};

typedef bool (*spi_hid_report_cb)(u8 dev, const u8 *data, u32 len, void *ctx);

/* The spimc controller node (compatible "spi-1,spimc"). */
struct spimc {
	u64 base;
};

/* Fills `spi` from the ADT; false when the node is absent. */
bool spimc_init(struct spimc *spi, const struct adt *adt);

/* One full-duplex transfer of `len` bytes (tx may be NULL for dummy). */
bool spimc_xfer(struct spimc *spi, const u8 *tx, u8 *rx, u32 len);

u16 spi_hid_crc16(const u8 *p, u32 len);

/* Feeds one packet to the reassembler; fires cb on each whole report. */
bool spi_hid_reasm_push(struct spi_hid_reasm *r, const struct spi_hid_pkt *pkt,
			spi_hid_report_cb cb, void *ctx);

#endif