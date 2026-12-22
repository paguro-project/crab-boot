// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * The SPI NOR flash on spi1 that holds the NVRAM (linux
 * arch/arm64/boot/dts/apple/spi1-nvram.dtsi: "jedec,spi-nor" on spi1,
 * the "nvram" partition at 0x700000 whose size "the loader" fills from
 * the ADT's /arm-io/spi1/spinor/anvram). Standard JEDEC commands, 3-byte
 * addresses (the flash is under 16 MiB), page program only: crab-boot
 * never erases a sector, so a write can only turn 1 bits into 0
 * (storage/nvram.h plans its changes that way).
 */
struct spiNorNvram {
	u64 offset; /* of the NVRAM partition in the flash */
	u64 size;
	u32 jedecId;
	u8 status;  /* status register at open */
};

/* Powers spi1, finds the NVRAM partition and reads the flash's id. */
bool spiNorOpen(const struct adt *adt, struct spiNorNvram &out,
		const char **why);

/* Reads `len` bytes at `at` (offset in the flash). */
bool spiNorRead(u32 at, u8 *buf, u32 len);

/*
 * Programs `len` bytes at `at`, page by page (write enable, page
 * program, wait while busy), then reads them back. False when a page
 * does not read back as `buf` (a write-protected or worn flash).
 * Refused unless every byte only clears bits of what the flash holds.
 */
bool spiNorProgram(u32 at, const u8 *buf, u32 len);
