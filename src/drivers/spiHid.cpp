// SPDX-License-Identifier: GPL-2.0
#include "spiHid.h"

#include "adt.h"
#include "mmio.h"
#include "sysreg.h"

/* SPI controller map: linux drivers/spi/spi-apple.c (CTRL/CFG/STAT). */
constexpr u32 spimcCtrl = 0x00;
constexpr u32 spimcCtrlRxFifoReset = bit(3);
constexpr u32 spimcCtrlTxFifoReset = bit(2);
constexpr u32 spimcCtrlRun = bit(0);

constexpr u32 spimcCfg = 0x04;
[[maybe_unused]] constexpr u32 spimcCfgWordShift = 15;	/* 0 = 8-bit words */
constexpr u32 spimcCfgLsbFirst = bit(13);
[[maybe_unused]] constexpr u32 spimcCfgModeShift = 5;	/* 0 = polled */
constexpr u32 spimcCfgCpol = bit(2);
constexpr u32 spimcCfgCpha = bit(1);

constexpr u32 spimcTxdata = 0x10;
constexpr u32 spimcRxdata = 0x20;
constexpr u32 spimcClkdiv = 0x30;	/* freq = CLK / (DIVIDER + 1) */
constexpr u32 spimcClkdivMask = 0x3ff;
constexpr u32 spimcFifostat = 0x10C;
[[maybe_unused]] constexpr u32 spimcFifostatRxEmpty = bit(20);
constexpr u32 spimcFifostatTxFull = bit(4);
inline constexpr u32 spimcFifostatLevelRx(u32 v)
{
	return (v >> 24) & 0xff;
}

constexpr u32 spimcShiftcfg = 0x150;
constexpr u32 spimcShiftcfgClk = bit(0);
constexpr u32 spimcShiftcfgCs = bit(1);
constexpr u32 spimcShiftcfgTx = bit(10);
constexpr u32 spimcShiftcfgRx = bit(11);

/*
 * SPI mode and clock macOS uses: not recorded by the tracer (open
 * question 6 of INPUT-DRIVERS.md). Default to mode 1 (CPOL=1, CPHA=1)
 * and a slow clock; adjust from the ADT or by tracing if no packet
 * ever passes the CRC.
 */
constexpr u32 spihidCpol = spimcCfgCpol;
constexpr u32 spihidCpha = spimcCfgCpha;
constexpr u32 spihidClkdiv = 0x3f;

bool spimcInit(struct spimc *spi, const struct adt *adt)
{
	const struct adtNodeHdr *node =
		adtFindByCompat(adt, "spi-1,spimc");

	if (!node)
		return false;

	u64 base = adtRegPa(adt, node, adtParent(adt, node), 0);
	if (!base)
		return false;

	spi->base = base;
	return true;
}

static u64 spimcNowMs(void)
{
	static u64 freq;

	if (!freq)
		freq = readSysreg(Sysreg::cntfrqEl0);
	return readSysreg(Sysreg::cntpctEl0) / freq;
}

bool spimcXfer(struct spimc *spi, const u8 *tx, u8 *rx, u32 len)
{
	u64 start = spimcNowMs();

	write32(spi->base + spimcCtrl,
		spimcCtrlRxFifoReset | spimcCtrlTxFifoReset);
	/* MODE bits stay 0: polled, no interrupt controller involved. */
	write32(spi->base + spimcCfg,
		spimcCfgLsbFirst | spihidCpol | spihidCpha);
	write32(spi->base + spimcClkdiv, spihidClkdiv & spimcClkdivMask);
	write32(spi->base + spimcShiftcfg,
		spimcShiftcfgClk | spimcShiftcfgCs | spimcShiftcfgTx |
			spimcShiftcfgRx);
	write32(spi->base + spimcCtrl, spimcCtrlRun);

	for (u32 i = 0; i < len; i++) {
		while (read32(spi->base + spimcFifostat) &
		       spimcFifostatTxFull) {
			if (spimcNowMs() - start > 100)
				return false;
		}
		write32(spi->base + spimcTxdata, tx ? tx[i] : 0);
	}

	while (spimcFifostatLevelRx(read32(spi->base + spimcFifostat)) <
	       len) {
		if (spimcNowMs() - start > 100)
			return false;
	}

	for (u32 i = 0; i < len; i++)
		if (rx)
			rx[i] = (u8)(read32(spi->base + spimcRxdata) & 0xff);

	write32(spi->base + spimcCtrl, 0);
	return true;
}

/* CRC-16/USB (poly 0x8005 reflected, init 0x0000), as traced. */
u16 spiHidCrc16(const u8 *p, u32 len)
{
	u16 crc = 0;

	for (u32 i = 0; i < len; i++) {
		crc ^= p[i];
		for (int b = 0; b < 8; b++)
			crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
	}
	return crc;
}

bool SpiHidReasm::copy(const u8 *data, u32 n, u16 offset)
{
	if (offset + n > spihidReportMax)
		return false;
	for (u32 i = 0; i < n; i++)
		buf[offset + i] = data[i];
	filled = offset + n;
	return true;
}

bool SpiHidReasm::push(const struct spiHidPkt &pkt, spiHidReportCb cb,
		       void *ctx)
{
	u32 n = pkt.length;

	if (n > spihidDataMax)
		return false;

	if (!active || dev != pkt.dev || pkt.offset == 0) {
		dev = pkt.dev;
		active = 1;
		filled = 0;
		/* First fragment carries the whole report size. */
		expected = pkt.offset + n + pkt.remain;
	}

	if (!copy(pkt.data, n, pkt.offset)) {
		active = 0;
		return false;
	}

	if (filled < expected)
		return true;

	active = 0;
	return cb(dev, buf, filled, ctx);
}