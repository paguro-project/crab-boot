// SPDX-License-Identifier: GPL-2.0
#include "spiHid.h"

#include "adt.h"
#include "gpio.h"
#include "mmio.h"
#include "pmgr.h"
#include "printf.h"
#include "string.h"
#include "sysreg.h"

/* SPI controller map: linux drivers/spi/spi-apple.c. */
constexpr u32 spimcCtrl = 0x00;
constexpr u32 spimcCtrlRxFifoReset = bit(3);
constexpr u32 spimcCtrlTxFifoReset = bit(2);
constexpr u32 spimcCtrlRun = bit(0);

constexpr u32 spimcCfg = 0x04;
[[maybe_unused]] constexpr u32 spimcCfgWordShift = 15;	/* 0 = 8-bit words */
[[maybe_unused]] constexpr u32 spimcCfgModeShift = 5;	/* 0 = polled */
constexpr u32 spimcCfgCpol = bit(2);
constexpr u32 spimcCfgCpha = bit(1);

constexpr u32 spimcStatus = 0x08;
constexpr u32 spimcPin = 0x0c;
constexpr u32 spimcPinCs = bit(1); /* 1 = CS high (inactive) */

constexpr u32 spimcTxdata = 0x10;
constexpr u32 spimcRxdata = 0x20;
constexpr u32 spimcClkdiv = 0x30; /* freq = CLK / (DIVIDER + 1) */
constexpr u32 spimcClkdivMask = 0x7ff;
constexpr u32 spimcRxcnt = 0x34;
constexpr u32 spimcTxcnt = 0x4c;

constexpr u32 spimcIeXfer = 0x130;
constexpr u32 spimcIfXfer = 0x134;
constexpr u32 spimcXferRxcomplete = bit(0);
constexpr u32 spimcXferTxcomplete = bit(1);
constexpr u32 spimcIeFifo = 0x138;
constexpr u32 spimcIfFifo = 0x13c;
constexpr u32 spimcFifoRxthresh = bit(4);
constexpr u32 spimcFifoTxthresh = bit(5);

constexpr u32 spimcFifostat = 0x10c;
inline constexpr u32 spimcFifostatLevelTx(u32 v)
{
	return (v >> 8) & 0xff;
}
inline constexpr u32 spimcFifostatLevelRx(u32 v)
{
	return (v >> 24) & 0xff;
}

constexpr u32 spimcShiftcfg = 0x150;
constexpr u32 spimcShiftcfgClk = bit(0);
constexpr u32 spimcShiftcfgCs = bit(1);
constexpr u32 spimcShiftcfgTx = bit(10);
constexpr u32 spimcShiftcfgRx = bit(11);
constexpr u32 spimcShiftcfgBitsShift = 16;
constexpr u32 spimcShiftcfgBitsMask = 0x3f;
constexpr u32 spimcShiftcfgOverrideCs = bit(24);

constexpr u32 spimcPincfg = 0x154;
constexpr u32 spimcPincfgKeepCs = bit(1);
constexpr u32 spimcPincfgCsIdleVal = bit(9);

constexpr u32 spimcDelayPre = 0x160;
constexpr u32 spimcDelayPost = 0x168;

/* The FIFO holds 16 words; a transfer must finish within 200 ms. */
constexpr u32 spimcFifoDepth = 16;
constexpr u32 spimcTimeoutMs = 200;

/*
 * SPI clock: spi3 runs from a 120 MHz clock (t8103.dtsi); 0x3f gives
 * about 1.9 MHz. The mode the firmware uses is not recorded (open
 * question 6 of INPUT-DRIVERS.md), so spiHidStart sweeps CPOL/CPHA.
 */
constexpr u32 spihidClkdiv = 0x3f;

bool spimcInit(struct spimc *spi, const struct adt *adt)
{
	/* The controller is the parent of the HID transport node, not the
	 * first spimc in the tree (on j313 that one hosts the Touch ID
	 * sensor, "mesa"). */
	const struct adtNodeHdr *hid = adtFindByCompat(adt, "hid-transport");
	if (!hid)
		return false;
	const struct adtNodeHdr *node = adtParent(adt, hid);
	if (!node)
		return false;
	const struct adtProp *compat = adtGetProp(adt, node, "compatible");
	if (!compat || !blobContains(compat->value, compat->length, "spimc"))
		return false;

	u64 base = adtRegPa(adt, node, adtParent(adt, node), 0);
	if (!base)
		return false;

	spimcInitBase(spi, base, spihidClkdiv);
	return true;
}

void spimcInitBase(struct spimc *spi, u64 base, u32 clkdiv)
{
	spi->base = base;
	spi->csDelayUs = 0;
	spi->csLow = false;
	spi->clkdiv = clkdiv;

	/* Idle state as the mainline driver leaves it, but in polled mode. */
	write32(base + spimcPin, spimcPinCs); /* CS high */
	write32(base + spimcShiftcfg,
		read32(base + spimcShiftcfg) & ~spimcShiftcfgOverrideCs);
	write32(base + spimcPincfg,
		read32(base + spimcPincfg) | spimcPincfgKeepCs |
			spimcPincfgCsIdleVal);
	write32(base + spimcCtrl, spimcCtrlRxFifoReset | spimcCtrlTxFifoReset);
	write32(base + spimcCfg, 0); /* 8-bit words, polled, no interrupts */
	write32(base + spimcIeFifo, 0);
	write32(base + spimcIeXfer, 0);
	write32(base + spimcDelayPre, 0);
	write32(base + spimcDelayPost, 0);
}

/* Pushes as many TX bytes as the FIFO takes (8-bit words).
 * The loop condition cannot be `while (words--)`: the post-decrement
 * leaves words at 0xFFFFFFFF on exit and corrupts p/left. */
static void spimcTxPush(struct spimc *spi, const u8 *&p, u32 &left)
{
	u32 inUse = spimcFifostatLevelTx(read32(spi->base + spimcFifostat));
	u32 room = spimcFifoDepth - inUse;
	u32 words = left < room ? left : room;

	while (words--) {
		write32(spi->base + spimcTxdata, *p++);
		left--;
	}
}

/* Pulls as many RX bytes as the FIFO holds (8-bit words). */
static void spimcRxPull(struct spimc *spi, u8 *&p, u32 &left)
{
	u32 have = spimcFifostatLevelRx(read32(spi->base + spimcFifostat));
	u32 words = have < left ? have : left;

	while (words--) {
		*p++ = (u8)read32(spi->base + spimcRxdata);
		left--;
	}
}

/* Busy-waits `us` microseconds on the generic timer. */
static void delayUs(u32 us)
{
	if (!us)
		return;
	u64 freq = readSysreg(Sysreg::cntfrqEl0);
	u64 until = readSysreg(Sysreg::cntpctEl0) + freq * us / 1000000 + 1;
	while (readSysreg(Sysreg::cntpctEl0) < until)
		;
}

bool spimcXfer(struct spimc *spi, const u8 *tx, u8 *rx, u32 len,
	       u32 modeBits, bool keepCs)
{
	u64 start = timerMs();
	const u8 *txPtr = tx;
	u32 txLeft = tx ? len : 0;
	u32 rxLeft = rx ? len : 0;
	u32 xferFlags = (tx ? spimcXferTxcomplete : 0) |
		(rx ? spimcXferRxcomplete : 0);

	/* Reset the FIFOs, clear stale flags, program the counters. */
	write32(spi->base + spimcCtrl,
		spimcCtrlRxFifoReset | spimcCtrlTxFifoReset);
	write32(spi->base + spimcIfXfer, ~0u);
	write32(spi->base + spimcIfFifo, ~0u);
	write32(spi->base + spimcTxcnt, txLeft);
	write32(spi->base + spimcRxcnt, rxLeft);

	/*
	 * CS low, then wait before the first clock: the device needs time
	 * to load its first byte. linux drivers/input/keyboard/applespi.c
	 * puts a "cs-to-clk" delay transfer (spi_cs_delay) before every
	 * read; without it the j313 keyboard shifts the packet by one byte
	 * (observed, build b10). spi-apple.c leaves the controller's own
	 * DELAY_PRE off, so the delay is a CPU wait here. A transfer that
	 * continues a keepCs one is already past that point.
	 */
	if (!spi->csLow) {
		write32(spi->base + spimcPin,
			read32(spi->base + spimcPin) & ~spimcPinCs);
		delayUs(spi->csDelayUs);
	}
	spi->csLow = false;
	write32(spi->base + spimcCfg, modeBits);
	write32(spi->base + spimcClkdiv, spi->clkdiv & spimcClkdivMask);
	write32(spi->base + spimcShiftcfg,
		(read32(spi->base + spimcShiftcfg) &
		 ~(spimcShiftcfgBitsMask << spimcShiftcfgBitsShift)) |
		 (8u << spimcShiftcfgBitsShift) | spimcShiftcfgClk |
		 spimcShiftcfgCs | spimcShiftcfgTx | spimcShiftcfgRx);

	/* Prime the FIFO, start, then prime again: words pop off at once. */
	spimcTxPush(spi, txPtr, txLeft);
	write32(spi->base + spimcCtrl, spimcCtrlRun);
	spimcTxPush(spi, txPtr, txLeft);

	while (xferFlags) {
		u32 fifoFlags = 0;
		if (txLeft)
			fifoFlags |= spimcFifoTxthresh;
		if (rxLeft)
			fifoFlags |= spimcFifoRxthresh;

		for (;;) {
			u32 fifo = read32(spi->base + spimcIfFifo);
			u32 xfer = read32(spi->base + spimcIfXfer);
			if ((fifo & fifoFlags) || (xfer & xferFlags))
				break;
			if (timerMs() - start > spimcTimeoutMs) {
				write32(spi->base + spimcCtrl, 0);
				write32(spi->base + spimcPin,
					read32(spi->base + spimcPin) |
						spimcPinCs);
				return false;
			}
		}
		xferFlags &= ~read32(spi->base + spimcIfXfer);
		spimcTxPush(spi, txPtr, txLeft);
		spimcRxPull(spi, rx, rxLeft);
	}

	/* The transfer can finish before the last word reaches the FIFO. */
	u32 retries = 100;
	while (rxLeft && retries--)
		spimcRxPull(spi, rx, rxLeft);

	write32(spi->base + spimcCtrl, 0);
	bool done = !txLeft && !rxLeft;
	if (keepCs && done) {
		spi->csLow = true;
		return true;
	}
	write32(spi->base + spimcPin,
		read32(spi->base + spimcPin) | spimcPinCs);
	return done;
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

/* ---- Direct transport: spimc + the enable/IRQ pins of the ADT ---- */

struct spiHidLink {
	struct spimc spi = {};
	struct gpioPin enable;
	struct gpioPin irq;
	u32 modeBits = 0;
	bool irqActive = false; /* level seen with the first valid packet */
	bool irqKnown = false;  /* irq resolved and its active level seen */
	bool up = false;
	u32 pktOffset = 0; /* leading junk bytes seen on the first packet */
	u64 lastRead = 0;
	SpiHidReasm reasm;
};
static spiHidLink gLink;
/*
 * Reads clock out two spare bytes so a packet still misaligned by up to
 * two leading junk bytes is found by its CRC (spiHidFindPkt).
 */
constexpr u32 spihidSlack = 2;
constexpr u32 spihidReadLen = spihidPktLen + spihidSlack;
alignas(8) static u8 gPkt[spihidReadLen];

/* 100 us: SPI_RW_CHG_DELAY_US of applespi.c, "from experimentation"; the
 * ACPI-provided spi_cs_delay it normally uses has no ADT counterpart
 * known yet. */
constexpr u32 spihidCsDelayUs = 100;
/* SPI_RW_CHG_DELAY_US of applespi.c: pause around every write. */
constexpr u32 spihidRwChgUs = 100;

constexpr u32 spihidOffMs = 20;     /* enable low before powering on */
constexpr u32 spihidWindowMs = 1000; /* per-mode listening window */
constexpr u32 spihidIdleReadMs = 10;

static void spiHidDelayMs(u32 ms)
{
	u64 until = timerMs() + ms;
	while (timerMs() < until)
		;
}

static bool nameHas(const struct adtProp *p, const char *needle)
{
	return blobContains((const u8 *)p->name,
			    (u32)strnlen(p->name, adtPropNameLen), needle);
}

static bool nameEndsWith(const struct adtProp *p, const char *suffix)
{
	u32 n = (u32)strnlen(p->name, adtPropNameLen);
	u32 k = (u32)strlen(suffix);
	return n >= k && !memcmp(p->name + n - k, suffix, k);
}

/* Compact dump of the non-function properties of a node, three per line
 * (name=first bytes), to find timing hints such as a CS delay. */
struct propLine {
	u32 col;
};

static bool propLineCb(const struct adtProp *p, void *ctx)
{
	auto *pl = static_cast<struct propLine *>(ctx);
	u32 nl = (u32)strnlen(p->name, adtPropNameLen);
	if (!memcmp(p->name, "function-", 9) || !strcmp(p->name, "name") ||
	    blobContains((const u8 *)p->name, nl, "serial"))
		return true;
	printf("  %.20s=", p->name);
	u32 n = p->length < 6 ? p->length : 6;
	for (u32 i = 0; i < n; i++)
		printf("%02x", p->value[i]);
	if (p->length > n)
		printf("+%u", p->length - n);
	if (++pl->col == 3) {
		printf("\n");
		pl->col = 0;
	}
	return true;
}

struct pinScan {
	const struct adt *adt;
	struct spiHidLink *link;
	u32 seen;
};

/*
 * Prints every "function-*" property of the node and picks the enable
 * and IRQ pins by name. Observed on j313 (build b9): the hid-transport
 * node carries "function-spi_en" (AP gpio 195) and "function-enable_cs"
 * (AP gpio 49, the spi3 chip select, muxed to the controller); the IRQ
 * is the node's interrupt-parent/interrupts, nub gpio 13. Anything named
 * like a chip select is never the enable, and a pin muxed to a
 * peripheral is never driven.
 */
static bool pinScanCb(const struct adtProp *p, void *ctx)
{
	auto *s = static_cast<struct pinScan *>(ctx);
	static const char prefix[] = "function-";

	if (memcmp(p->name, prefix, sizeof(prefix) - 1))
		return true;
	s->seen++;

	struct gpioPin g;
	char label[adtPropNameLen + 1];
	u32 n = (u32)strnlen(p->name, adtPropNameLen) - (sizeof(prefix) - 1);
	memcpy(label, p->name + sizeof(prefix) - 1, n);
	label[n] = '\0';

	if (!gpioFromProp(s->adt, p, &g)) {
		printf("  %-10s not a pin (%u bytes)\n", label, p->length);
		return true;
	}
	gpioPrint(s->adt, label, g);

	if (!s->link->irq.reg && (nameHas(p, "irq") || nameHas(p, "int")))
		s->link->irq = g;
	else if (nameEndsWith(p, "-spi_en"))
		s->link->enable = g; /* the observed name wins outright */
	else if (!s->link->enable.reg && !nameHas(p, "cs") &&
		 !gpioIsPeriph(g) &&
		 (nameEndsWith(p, "_en") || nameHas(p, "pwr") ||
		  nameHas(p, "power")))
		s->link->enable = g;
	return true;
}

/* The IRQ as "interrupt-parent" + "interrupts" when the parent is a pin
 * controller rather than the AIC. */
static void irqFromInterrupts(const struct adt *adt,
			      const struct adtNodeHdr *node,
			      struct gpioPin *out)
{
	u32 parent = adtGetU32(adt, node, "interrupt-parent", 0);
	const struct adtProp *irqs = adtGetProp(adt, node, "interrupts");
	if (!parent || !irqs || irqs->length < 4)
		return;
	const struct adtNodeHdr *ctrl = adtFindByPhandle(adt, parent);
	const struct adtProp *name =
		ctrl ? adtGetProp(adt, ctrl, "name") : nullptr;
	if (!name || !blobContains(name->value, name->length, "gpio"))
		return;
	gpioFromCtrl(adt, parent, adtGetU32(adt, node, "interrupts", 0), out);
}

/* True for a packet worth decoding: payload present, CRC matches. */
static bool spiHidPktValid(const u8 *buf)
{
	u16 crc = (u16)(buf[spihidPktLen - 2] | (buf[spihidPktLen - 1] << 8));
	u16 len = (u16)(buf[6] | (buf[7] << 8));
	return len && len <= spihidDataMax &&
	       spiHidCrc16(buf, spihidPktLen - 2) == crc;
}

/* Offset (0..spihidSlack) of the CRC-valid packet in gPkt, or -1. */
static int spiHidFindPkt()
{
	for (u32 off = 0; off <= spihidSlack; off++)
		if (spiHidPktValid(gPkt + off))
			return (int)off;
	return -1;
}

/* Raw bytes, so a misaligned packet can still be read off the photo:
 * header is flags, dev, offset, remain, length (applespi.c spi_packet). */
static void spiHidPrintPkt(const char *tag, const u8 *buf, bool irqLevel)
{
	printf("input:   %s irq %u:", tag, irqLevel ? 1u : 0u);
	for (u32 i = 0; i < 24; i++)
		printf("%s%02x", i == 8 ? " |" : " ", buf[i]);
	printf("\n");
}

/*
 * One listening window in `modeBits` after a power cycle. With the IRQ
 * pin known, a packet is read only while the line differs from its idle
 * level (sampled with the device off; observed high on j313, so the
 * device pulls it low when it has data). Without it, a read every 10 ms.
 * Returns the number of CRC-valid packets.
 */
static u32 spiHidListen(struct spiHidLink *l, u32 modeBits, u32 mode,
			bool idle)
{
	u32 reads = 0, zero = 0, valid = 0, bad = 0, shown = 0;
	u32 asserts = 0;
	u64 start = timerMs(), firstAssert = 0, lastRead = 0;
	bool havePin = l->irq.reg != 0;

	while (timerMs() - start < spihidWindowMs) {
		bool lvl = gpioLevel(l->irq);
		bool due = havePin ? lvl != idle
				   : timerMs() - lastRead >= spihidIdleReadMs;
		if (!due)
			continue;
		if (havePin && !asserts++)
			firstAssert = timerMs() - start;
		lastRead = timerMs();

		memset(gPkt, 0, sizeof(gPkt));
		if (!spimcXfer(&l->spi, nullptr, gPkt, spihidReadLen,
			       modeBits)) {
			printf("input:   mode %u: transfer timed out\n", mode);
			return valid;
		}
		reads++;

		bool nonzero = false;
		for (u32 i = 0; i < spihidPktLen && !nonzero; i++)
			nonzero = gPkt[i] != 0;
		int at = nonzero ? spiHidFindPkt() : -1;
		if (!nonzero) {
			zero++;
		} else if (at >= 0) {
			valid++;
			if (!l->up)
				l->pktOffset = (u32)at;
			if (shown++ < 6) {
				printf("input:   valid at byte %d\n", at);
				spiHidPrintPkt("pkt", gPkt + at, lvl);
			}
		} else {
			bad++;
			if (shown++ < 6)
				spiHidPrintPkt("bad-crc", gPkt, lvl);
		}
		if (reads >= 64)
			break; /* enough to judge the mode */
	}
	printf("input:   mode %u (cpol %u cpha %u): %u reads, %u zero, "
	       "%u valid, %u bad crc; irq idle %u, ",
	       mode, (mode & 1) ? 1u : 0u, (mode & 2) ? 1u : 0u, reads, zero,
	       valid, bad, idle ? 1u : 0u);
	if (!havePin)
		printf("no irq pin\n");
	else if (asserts)
		printf("first assert after %llu ms\n", firstAssert);
	else
		printf("never asserted\n");
	return valid;
}

bool spiHidStart(const struct adt *adt, const char **why)
{
	const char *dummy;
	if (!why)
		why = &dummy;
	struct spiHidLink *l = &gLink;

	const struct adtNodeHdr *hid = adtFindByCompat(adt, "hid-transport");
	const struct adtNodeHdr *spiNode = hid ? adtParent(adt, hid) : nullptr;
	const struct adtProp *spiName =
		spiNode ? adtGetProp(adt, spiNode, "name") : nullptr;
	if (!hid || !spiName) {
		*why = "no hid-transport node";
		return false;
	}

	/* The controller's domain chain (spi3 hangs off sio and spi_p in
	 * t8103-pmgr.dtsi), parents first. */
	struct pmgrAdt pmgr;
	if (!pmgrAdtInit(&pmgr, adt) ||
	    !pmgrAdtPowerEnable(&pmgr, adt, (const char *)spiName->value))
		printf("input: pmgr: could not power %.*s (continuing)\n",
		       (int)spiName->length, (const char *)spiName->value);

	if (!spimcInit(&l->spi, adt)) {
		*why = "no spimc controller";
		return false;
	}
	l->spi.csDelayUs = spihidCsDelayUs;
	printf("input: spi host %.*s at 0x%llx\n", (int)spiName->length,
	       (const char *)spiName->value, l->spi.base);
	printf("input:   ctrl 0x%08x cfg 0x%08x status 0x%08x "
	       "fifostat 0x%08x\n",
	       read32(l->spi.base + spimcCtrl), read32(l->spi.base + spimcCfg),
	       read32(l->spi.base + spimcStatus),
	       read32(l->spi.base + spimcFifostat));

	printf("input: hid-transport properties:\n");
	struct propLine pl = {};
	adtForEachProp(adt, hid, propLineCb, &pl);
	if (pl.col)
		printf("\n");
	printf("input: hid-transport pins:\n");
	struct pinScan scan = { adt, l, 0 };
	adtForEachProp(adt, hid, pinScanCb, &scan);
	printf("input: spi host pins:\n");
	struct pinScan hostScan = { adt, l, 0 };
	adtForEachProp(adt, spiNode, pinScanCb, &hostScan);
	if (!l->irq.reg)
		irqFromInterrupts(adt, hid, &l->irq);
	gpioPrint(adt, "-> enable", l->enable);
	gpioPrint(adt, "-> irq", l->irq);

	if (!l->enable.reg) {
		*why = "no enable pin in the ADT";
		return false;
	}
	if (gpioIsPeriph(l->enable)) {
		*why = "enable pin is muxed to a peripheral; not driving it";
		return false;
	}
	gpioSetInput(l->irq);

	for (u32 mode = 0; mode < 4; mode++) {
		u32 modeBits = (mode & 1 ? spimcCfgCpol : 0) |
			       (mode & 2 ? spimcCfgCpha : 0);
		/* Idle level with the device held off. */
		gpioSetOutput(l->enable, false);
		spiHidDelayMs(spihidOffMs);
		bool idle = gpioLevel(l->irq);
		l->irqActive = !idle;
		l->irqKnown = l->irq.reg != 0;
		gpioSetOutput(l->enable, true);
		if (spiHidListen(l, modeBits, mode, idle)) {
			l->modeBits = modeBits;
			l->up = true;
			printf("input: spi hid up in mode %u, irq %s\n", mode,
			       !l->irqKnown   ? "unknown (timed reads)"
			       : l->irqActive ? "active high"
					      : "active low");
			return true;
		}
	}
	*why = "no CRC-valid packet in any SPI mode";
	return false;
}

bool spiHidUp()
{
	return gLink.up;
}

u32 spiHidPoll(u32 timeoutMs, spiHidReportCb cb, void *ctx, u32 maxPackets)
{
	struct spiHidLink *l = &gLink;
	if (!l->up)
		return 0;

	u32 valid = 0, reads = 0;
	u64 end = timerMs() + timeoutMs;
	do {
		bool due = l->irqKnown
			? gpioLevel(l->irq) == l->irqActive
			: timerMs() - l->lastRead >= spihidIdleReadMs;
		if (!due)
			continue;
		l->lastRead = timerMs();
		if (!spimcXfer(&l->spi, nullptr, gPkt, spihidReadLen,
			       l->modeBits))
			break;
		reads++;
		int at = spiHidFindPkt();
		if (at < 0)
			continue;
		valid++;
		struct spiHidPkt pkt;
		memcpy(&pkt, gPkt + at, sizeof(pkt));
		l->reasm.push(pkt, cb, ctx);
	} while (reads < maxPackets && timerMs() < end);
	return valid;
}

bool spiHidWrite(const struct spiHidPkt &pkt, u8 status[spihidStatusLen + 2])
{
	struct spiHidLink *l = &gLink;
	constexpr u32 readLen = spihidStatusLen + spihidSlack;

	memset(status, 0, readLen);
	if (!l->up)
		return false;

	/* The transmit buffer must not alias gPkt: it is the read target. */
	alignas(8) static u8 tx[spihidPktLen];
	memcpy(tx, &pkt, spihidPktLen);

	delayUs(spihidRwChgUs);
	if (!spimcXfer(&l->spi, tx, nullptr, spihidPktLen, l->modeBits,
		       true))
		return false;
	delayUs(spihidRwChgUs);
	bool ok = spimcXfer(&l->spi, nullptr, status, readLen, l->modeBits);
	/* applespi_async_write_complete waits once more before the next
	 * transfer. */
	delayUs(spihidRwChgUs);
	if (!ok)
		return false;

	for (u32 off = 0; off <= spihidSlack; off++)
		if (!memcmp(status + off, spihidStatusOk, spihidStatusLen))
			return true;
	return false;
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