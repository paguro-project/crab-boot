// SPDX-License-Identifier: GPL-2.0
/*
 * SPI NOR on spi1 (spiNor.h). Commands, include/linux/mtd/spi-nor.h:
 * RDID 0x9f, READ 0x03, RDSR 0x05 (bit 0 busy, bit 1 write enable
 * latch, bits 4:2 block protect), WREN 0x06, PP 0x02 (one 256-byte
 * page at most per command). Mode 0. spi1 runs from clk_200m
 * (t8103.dtsi) and spi1-nvram.dtsi caps the flash at 25 MHz: divider 15
 * gives 12.5 MHz.
 */
#include "spiNor.h"

#include "mmio.h"
#include "pmgr.h"
#include "printf.h"
#include "spiHid.h"
#include "string.h"
#include "sysreg.h"

namespace {

constexpr u8 cmdRdid = 0x9f;
constexpr u8 cmdRead = 0x03;
constexpr u8 cmdRdsr = 0x05;
constexpr u8 cmdWren = 0x06;
constexpr u8 cmdPp = 0x02;
constexpr u8 srBusy = 1u << 0;
constexpr u8 srWel = 1u << 1;
constexpr u8 srBlockProtect = 0x7u << 2;

constexpr u32 pageSize = 256;
constexpr u32 readChunk = 4096;
constexpr u32 clkdiv = 15;
constexpr u32 programTimeoutMs = 50;

/* linux spi1-nvram.dtsi: partition@700000; the loader bounds its size
 * at 1 MiB. */
/* t8103.dtsi: spi1_pins, APPLE_PINMUX(42..45, 1) on pinctrl_ap
 * (pinctrl@23c100000); pinctrl-apple-gpio.c: one register per pin at
 * base + 4 * pin, PERIPH bits 6:5, INPUT_ENABLE bit 9. */
constexpr u64 pinctrlAp = 0x23c100000ull;
constexpr u32 spi1FirstPin = 42, spi1Pins = 4;
constexpr u32 pinPeriphMask = 3u << 5;
constexpr u32 pinPeriphSpi = 1u << 5;
constexpr u32 pinInputEnable = 1u << 9;

constexpr u64 nvramOffset = 0x700000;
constexpr u64 nvramMaxSize = 0x100000;

struct spimc gSpi;
bool gOpen;
bool gProtected;

bool xferCmd(const u8 *cmd, u32 cmdLen, u8 *rx, u32 rxLen)
{
	if (!rxLen)
		return spimcXfer(&gSpi, cmd, nullptr, cmdLen, 0);
	return spimcXfer(&gSpi, cmd, nullptr, cmdLen, 0, true) &&
	       spimcXfer(&gSpi, nullptr, rx, rxLen, 0);
}

bool readStatus(u8 *sr)
{
	const u8 cmd = cmdRdsr;
	return xferCmd(&cmd, 1, sr, 1);
}

bool waitIdle(u32 timeoutMs)
{
	u64 start = timerMs();
	for (;;) {
		u8 sr;
		if (!readStatus(&sr))
			return false;
		if (!(sr & srBusy))
			return true;
		if (timerMs() - start >= timeoutMs)
			return false;
	}
}

const struct adtNodeHdr *named(const struct adt *adt,
			       const struct adtNodeHdr *n, const char *name)
{
	if (!n)
		return nullptr;
	const struct adtProp *p = adtGetProp(adt, n, "name");
	if (!p || strnlen((const char *)p->value, p->length) != strlen(name) ||
	    memcmp(p->value, name, strlen(name)))
		return nullptr;
	return n;
}

} // namespace

bool spiNorOpen(const struct adt *adt, struct spiNorNvram &out,
		const char **why)
{
	const char *dummy;
	if (!why)
		why = &dummy;

	/* /arm-io/spi1/spinor/anvram, as the loader looks it up. */
	const struct adtNodeHdr *part = adtFindByName(adt, "anvram");
	const struct adtNodeHdr *flash =
		part ? named(adt, adtParent(adt, part), "spinor") : nullptr;
	const struct adtNodeHdr *bus =
		flash ? named(adt, adtParent(adt, flash), "spi1") : nullptr;
	if (!bus) {
		*why = "no /arm-io/spi1/spinor/anvram in the device tree";
		return false;
	}
	u64 off = 0, size = 0;
	if (!adtRegRaw(adt, part, flash, 0, &off, &size)) {
		*why = "anvram has no reg";
		return false;
	}
	printf("nor: anvram at 0x%llx, 0x%llx bytes\n", off, size);
	if (off != nvramOffset || !size || size > nvramMaxSize ||
	    (size & 0xffff)) {
		*why = "unexpected NVRAM partition in the device tree";
		return false;
	}
	u64 base = adtRegPa(adt, bus, adtParent(adt, bus), 0);
	if (!base) {
		*why = "spi1 has no reg";
		return false;
	}

	struct pmgrAdt pm;
	if (!pmgrAdtInit(&pm, adt) || !pmgrAdtPowerEnable(&pm, adt, "spi1"))
		printf("nor: spi1 power domains not confirmed\n");

	/* apple_gpio_pinmux_set for the spi1 group, as Linux applies
	 * spi1_pins before the controller is used. */
	for (u32 i = 0; i < spi1Pins; i++) {
		u64 r = pinctrlAp + 4 * (spi1FirstPin + i);
		u32 v = read32(r);
		u32 want = (v & ~pinPeriphMask) | pinPeriphSpi | pinInputEnable;
		if (v != want)
			write32(r, want);
		printf("nor: pin %u 0x%08x -> 0x%08x\n", spi1FirstPin + i, v,
		       read32(r));
	}

	spimcInitBase(&gSpi, base, clkdiv);
	u8 cmd[4] = { cmdRdid, 0, 0, 0 };
	u8 id[4];
	if (!spimcXfer(&gSpi, cmd, id, 4, 0)) {
		*why = "spi1 does not answer";
		return false;
	}
	u32 jedec = (u32)id[1] << 16 | (u32)id[2] << 8 | id[3];
	u8 sr = 0xff;
	if (!readStatus(&sr) || !jedec || jedec == 0xffffff) {
		printf("nor: id %06x, status 0x%02x\n", jedec, sr);
		*why = "no flash answers on spi1";
		return false;
	}
	printf("nor: spi1 at 0x%llx, flash id %06x, status 0x%02x\n", base,
	       jedec, sr);
	out.offset = off;
	out.size = size;
	out.jedecId = jedec;
	out.status = sr;
	gProtected = (sr & srBlockProtect) != 0;
	gOpen = true;
	return true;
}

bool spiNorRead(u32 at, u8 *buf, u32 len)
{
	if (!gOpen)
		return false;
	while (len) {
		u32 n = len < readChunk ? len : readChunk;
		u8 cmd[4] = { cmdRead, (u8)(at >> 16), (u8)(at >> 8), (u8)at };
		if (!xferCmd(cmd, 4, buf, n))
			return false;
		at += n;
		buf += n;
		len -= n;
	}
	return true;
}

bool spiNorProgram(u32 at, const u8 *buf, u32 len)
{
	if (!gOpen)
		return false;
	if (gProtected) {
		printf("nor: block protection is on: not writing\n");
		return false;
	}
	static u8 page[pageSize];
	static u8 tx[4 + pageSize];

	while (len) {
		u32 room = pageSize - (at % pageSize);
		u32 n = len < room ? len : room;

		/* Only 1 -> 0 transitions: a NOR program cannot set bits. */
		if (!spiNorRead(at, page, n))
			return false;
		for (u32 i = 0; i < n; i++)
			if ((page[i] & buf[i]) != buf[i]) {
				printf("nor: 0x%06x holds 0x%02x, cannot become "
				       "0x%02x without an erase\n", at + i,
				       page[i], buf[i]);
				return false;
			}
		if (!memcmp(page, buf, n)) {
			at += n;
			buf += n;
			len -= n;
			continue; /* already there */
		}

		const u8 wren = cmdWren;
		u8 sr = 0;
		if (!xferCmd(&wren, 1, nullptr, 0) || !readStatus(&sr) ||
		    !(sr & srWel)) {
			printf("nor: write enable not latched (0x%02x)\n", sr);
			return false;
		}
		tx[0] = cmdPp;
		tx[1] = (u8)(at >> 16);
		tx[2] = (u8)(at >> 8);
		tx[3] = (u8)at;
		memcpy(tx + 4, buf, n);
		if (!xferCmd(tx, 4 + n, nullptr, 0) ||
		    !waitIdle(programTimeoutMs)) {
			printf("nor: page program at 0x%06x did not finish\n",
			       at);
			return false;
		}
		if (!spiNorRead(at, page, n) || memcmp(page, buf, n)) {
			printf("nor: 0x%06x does not read back as written\n",
			       at);
			return false;
		}
		at += n;
		buf += n;
		len -= n;
	}
	return true;
}
