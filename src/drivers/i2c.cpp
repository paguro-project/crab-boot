// SPDX-License-Identifier: GPL-2.0
#include "i2c.h"

#include "mmio.h"
#include "pmgr.h"
#include "printf.h"
#include "sysreg.h"

/* Register map: linux drivers/i2c/busses/i2c-pasemi-core.c. */
constexpr u32 regMtxFifo = 0x00;
constexpr u32 regMrxFifo = 0x04;
constexpr u32 regSmsta = 0x14;
constexpr u32 regCtl = 0x1c;
constexpr u32 regRev = 0x28;

constexpr u32 mtxRead = bit(10);
constexpr u32 mtxStop = bit(9);
constexpr u32 mtxStart = bit(8);
constexpr u32 mrxEmpty = bit(8);
constexpr u32 smstaXip = bit(28); /* transfer in progress */
constexpr u32 smstaXen = bit(27); /* transfer ended */
constexpr u32 ctlEn = bit(11);
constexpr u32 ctlMrr = bit(10); /* clear RX FIFO */
constexpr u32 ctlMtr = bit(9);  /* clear TX FIFO */
constexpr u32 ctlUjm = bit(8);
constexpr u32 ctlClkMask = 0xff;

/* i2c-pasemi-platform.c: div = ceil(clk / (16 * freq)), 4..255; 24 MHz
 * reference, 100 kHz default bus speed. */
constexpr u32 i2cClkDiv100k = (24000000 + 16 * 100000 - 1) / (16 * 100000);
constexpr u32 i2cTimeoutMs = 100; /* PASEMI_TRANSFER_TIMEOUT_MS */

static bool waitXen(struct i2cBus *bus)
{
	u64 end = timerMs() + i2cTimeoutMs;
	while (!(read32(bus->base + regSmsta) & smstaXen))
		if (timerMs() > end)
			return false;
	return true;
}

static void clearBus(struct i2cBus *bus)
{
	u64 end = timerMs() + i2cTimeoutMs;
	while ((read32(bus->base + regSmsta) & smstaXip) && timerMs() < end)
		;
	write32(bus->base + regCtl,
		read32(bus->base + regCtl) | ctlMrr | ctlMtr);
	write32(bus->base + regSmsta, ~0u); /* write-1-to-clear */
}

bool i2cInit(struct i2cBus *bus, const struct adt *adt, const char *name)
{
	const struct adtNodeHdr *node = adtFindByName(adt, name);
	if (!node)
		return false;
	u64 base = adtRegPa(adt, node, adtParent(adt, node), 0);
	if (!base)
		return false;
	bus->base = base;

	struct pmgrAdt pmgr;
	if (!pmgrAdtInit(&pmgr, adt) || !pmgrAdtPowerEnable(&pmgr, adt, name))
		printf("i2c: %s: pmgr power-on failed (continuing)\n", name);

	u32 ctl = read32(base + regCtl);
	u32 rev = read32(base + regRev);
	printf("i2c: %s at 0x%llx, ctl 0x%08x rev %u\n", name, base, ctl, rev);
	if (!(ctl & ctlClkMask)) {
		/* pasemi_reset: FIFOs cleared, divider, EN from rev 6 on. */
		ctl = ctlMtr | ctlMrr | ctlUjm | i2cClkDiv100k |
		      (rev >= 6 ? ctlEn : 0);
		write32(base + regCtl, ctl);
		printf("i2c: %s: programmed ctl 0x%08x\n", name, ctl);
	}
	return true;
}

/* Pops `len` bytes from the RX FIFO; returns how many arrived. */
static u32 rxBytes(struct i2cBus *bus, u8 *buf, u32 len)
{
	for (u32 i = 0; i < len; i++) {
		u64 end = timerMs() + i2cTimeoutMs;
		u32 v;
		while ((v = read32(bus->base + regMrxFifo)) & mrxEmpty)
			if (timerMs() > end)
				return i;
		buf[i] = (u8)v;
	}
	return len;
}

int i2cBlockRead(struct i2cBus *bus, u8 addr, u8 reg, u8 *buf, u32 len)
{
	clearBus(bus);
	/* START + address (write), register; then repeated START +
	 * address (read) and a read of count + data, ending in STOP. */
	write32(bus->base + regMtxFifo, mtxStart | ((u32)addr << 1));
	write32(bus->base + regMtxFifo, reg);
	write32(bus->base + regMtxFifo, mtxStart | ((u32)addr << 1) | 1);
	write32(bus->base + regMtxFifo, mtxRead | mtxStop | ((len + 1) & 0xff));

	u8 count = 0;
	if (rxBytes(bus, &count, 1) != 1) {
		waitXen(bus);
		return -1;
	}
	u32 n = count < len ? count : len;
	u32 got = rxBytes(bus, buf, n);
	/* Drain what the length byte promised beyond `len`. */
	u8 junk;
	for (u32 i = n; i < len; i++)
		rxBytes(bus, &junk, 1);
	if (!waitXen(bus))
		return -1;
	return (int)got;
}

int i2cBlockWrite(struct i2cBus *bus, u8 addr, u8 reg, const u8 *buf,
		  u32 len)
{
	clearBus(bus);
	write32(bus->base + regMtxFifo, mtxStart | ((u32)addr << 1));
	write32(bus->base + regMtxFifo, reg);
	write32(bus->base + regMtxFifo, len | (len ? 0 : mtxStop));
	for (u32 i = 0; i < len; i++)
		write32(bus->base + regMtxFifo,
			buf[i] | (i + 1 == len ? mtxStop : 0));
	if (!waitXen(bus))
		return -1;
	return (int)len;
}
