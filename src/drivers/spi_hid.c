// SPDX-License-Identifier: GPL-2.0
#include "spi_hid.h"

#include "adt.h"
#include "mmio.h"
#include "sysreg.h"

/* hardware observation: SPIRegs and R_CTRL/R_CFG/R_FIFOSTAT. */
#define SPIMC_CTRL 0x00
#define SPIMC_CTRL_RX_FIFO_RESET BIT(3)
#define SPIMC_CTRL_TX_FIFO_RESET BIT(2)
#define SPIMC_CTRL_RUN BIT(0)

#define SPIMC_CFG 0x04
#define SPIMC_CFG_WORD_SHIFT 15 /* 0 = 8-bit words */
#define SPIMC_CFG_LSB_FIRST BIT(13)
#define SPIMC_CFG_MODE_SHIFT 5  /* 0 = polled */
#define SPIMC_CFG_CPOL BIT(2)
#define SPIMC_CFG_CPHA BIT(1)

#define SPIMC_TXDATA 0x10
#define SPIMC_RXDATA 0x20
#define SPIMC_CLKDIV 0x30 /* freq = CLK / (DIVIDER + 1) */
#define SPIMC_CLKDIV_MASK 0x3ff
#define SPIMC_FIFOSTAT 0x10C
#define SPIMC_FIFOSTAT_RX_EMPTY BIT(20)
#define SPIMC_FIFOSTAT_TX_FULL BIT(4)
#define SPIMC_FIFOSTAT_LEVEL_RX(v) (((v) >> 24) & 0xff)

#define SPIMC_SHIFTCFG 0x150
#define SPIMC_SHIFTCFG_CLK BIT(0)
#define SPIMC_SHIFTCFG_CS BIT(1)
#define SPIMC_SHIFTCFG_TX BIT(10)
#define SPIMC_SHIFTCFG_RX BIT(11)

/*
 * SPI mode and clock macOS uses: not recorded by the tracer (open
 * question 6 of INPUT-DRIVERS.md). Default to mode 1 (CPOL=1, CPHA=1)
 * and a slow clock; adjust from the ADT or by tracing if no packet
 * ever passes the CRC.
 */
#define SPIHID_CPOL SPIMC_CFG_CPOL
#define SPIHID_CPHA SPIMC_CFG_CPHA
#define SPIHID_CLKDIV 0x3f

bool spimc_init(struct spimc *spi, const struct adt *adt)
{
	const struct adt_node_hdr *node =
		adt_find_by_compat(adt, "spi-1,spimc");

	if (!node)
		return false;

	u64 base = adt_reg_cell(adt, node, 0);
	if (!base)
		return false;

	spi->base = base;
	return true;
}

static u64 spimc_now_ms(void)
{
	static u64 freq;

	if (!freq)
		freq = read_sysreg(CNTFRQ_EL0);
	return read_sysreg(CNTPCT_EL0) / freq;
}

bool spimc_xfer(struct spimc *spi, const u8 *tx, u8 *rx, u32 len)
{
	u64 start = spimc_now_ms();

	write32(spi->base + SPIMC_CTRL,
		SPIMC_CTRL_RX_FIFO_RESET | SPIMC_CTRL_TX_FIFO_RESET);
	/* MODE bits stay 0: polled, no interrupt controller involved. */
	write32(spi->base + SPIMC_CFG,
		SPIMC_CFG_LSB_FIRST | SPIHID_CPOL | SPIHID_CPHA);
	write32(spi->base + SPIMC_CLKDIV, SPIHID_CLKDIV & SPIMC_CLKDIV_MASK);
	write32(spi->base + SPIMC_SHIFTCFG,
		SPIMC_SHIFTCFG_CLK | SPIMC_SHIFTCFG_CS | SPIMC_SHIFTCFG_TX |
			SPIMC_SHIFTCFG_RX);
	write32(spi->base + SPIMC_CTRL, SPIMC_CTRL_RUN);

	for (u32 i = 0; i < len; i++) {
		while (read32(spi->base + SPIMC_FIFOSTAT) &
		       SPIMC_FIFOSTAT_TX_FULL) {
			if (spimc_now_ms() - start > 100)
				return false;
		}
		write32(spi->base + SPIMC_TXDATA, tx ? tx[i] : 0);
	}

	while (SPIMC_FIFOSTAT_LEVEL_RX(read32(spi->base + SPIMC_FIFOSTAT)) <
	       len) {
		if (spimc_now_ms() - start > 100)
			return false;
	}

	for (u32 i = 0; i < len; i++)
		if (rx)
			rx[i] = (u8)(read32(spi->base + SPIMC_RXDATA) & 0xff);

	write32(spi->base + SPIMC_CTRL, 0);
	return true;
}

/* CRC-16/USB (poly 0x8005 reflected, init 0x0000), as traced. */
u16 spi_hid_crc16(const u8 *p, u32 len)
{
	u16 crc = 0;

	for (u32 i = 0; i < len; i++) {
		crc ^= p[i];
		for (int b = 0; b < 8; b++)
			crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
	}
	return crc;
}

static bool reasm_copy(struct spi_hid_reasm *r, const u8 *data, u32 n,
		       u16 offset)
{
	if (offset + n > SPIHID_REPORT_MAX)
		return false;
	for (u32 i = 0; i < n; i++)
		r->buf[offset + i] = data[i];
	r->filled = offset + n;
	return true;
}

bool spi_hid_reasm_push(struct spi_hid_reasm *r, const struct spi_hid_pkt *pkt,
			spi_hid_report_cb cb, void *ctx)
{
	u32 n = pkt->length;

	if (n > SPIHID_DATA_MAX)
		return false;

	if (!r->active || r->dev != pkt->dev || pkt->offset == 0) {
		r->dev = pkt->dev;
		r->active = 1;
		r->filled = 0;
		/* First fragment carries the whole report size. */
		r->expected = pkt->offset + n + pkt->remain;
	}

	if (!reasm_copy(r, pkt->data, n, pkt->offset)) {
		r->active = 0;
		return false;
	}

	if (r->filled < r->expected)
		return true;

	r->active = 0;
	return cb(r->dev, r->buf, r->filled, ctx);
}