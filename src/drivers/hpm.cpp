// SPDX-License-Identifier: GPL-2.0
#include "hpm.h"

#include "i2c.h"
#include "printf.h"
#include "string.h"
#include "sysreg.h"

/* Registers and commands: linux drivers/usb/typec/tipd/core.c. */
constexpr u8 regMode = 0x03;
constexpr u8 regCmd1 = 0x08;
constexpr u8 regData1 = 0x09;
constexpr u8 regStatus = 0x1a;
constexpr u8 regSysPowerState = 0x20;
constexpr u8 regPowerStatus = 0x3f;
constexpr u8 powerStateS0 = 0x00;
constexpr u32 cmdTimeoutMs = 1000;
constexpr u32 maxHpms = 4;

static u32 le32(const u8 *p)
{
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) |
	       ((u32)p[3] << 24);
}

/* "!CMD" read back as a little-endian u32 (tipd INVALID_CMD). */
static bool cmdRejected(u32 v)
{
	return v == (('!') | ('C' << 8) | ('M' << 16) | ('D' << 24));
}

/* tps6598x_exec_cmd: optional data into DATA1, the 4CC into CMD1, then
 * poll CMD1 until it reads 0. */
static bool hpmCommand(struct i2cBus *bus, u8 addr, const char *cmd,
		       const u8 *data, u32 len)
{
	if (len && i2cBlockWrite(bus, addr, regData1, data, len) < 0)
		return false;
	if (i2cBlockWrite(bus, addr, regCmd1, (const u8 *)cmd, 4) < 0)
		return false;
	u64 end = timerMs() + cmdTimeoutMs;
	for (;;) {
		u8 v[4] = {};
		if (i2cBlockRead(bus, addr, regCmd1, v, 4) != 4)
			return false;
		u32 st = le32(v);
		if (!st)
			return true;
		if (cmdRejected(st)) {
			printf("hpm: 0x%02x: %.4s rejected\n", addr, cmd);
			return false;
		}
		if (timerMs() > end) {
			printf("hpm: 0x%02x: %.4s timed out\n", addr, cmd);
			return false;
		}
	}
}

static int readPowerState(struct i2cBus *bus, u8 addr)
{
	u8 st = 0xff;
	return i2cBlockRead(bus, addr, regSysPowerState, &st, 1) == 1 ? st
								       : -1;
}

static void printStatus(struct i2cBus *bus, u8 addr)
{
	u8 s[4] = {}, p[2] = {};
	if (i2cBlockRead(bus, addr, regStatus, s, 4) != 4) {
		printf("hpm: 0x%02x: status read failed\n", addr);
		return;
	}
	i2cBlockRead(bus, addr, regPowerStatus, p, 2);
	u32 st = le32(s);
	printf("hpm: 0x%02x: status 0x%08x (plug %u conn %u port %s data %s "
	       "pp5v %u) power-status 0x%04x\n",
	       addr, st, st & 1, (st >> 1) & 7,
	       (st & bit(5)) ? "source" : "sink",
	       (st & bit(6)) ? "host" : "device", (st >> 8) & 3,
	       p[0] | (p[1] << 8));
}

/* One controller: report it and bring it to S0. */
static bool hpmOne(struct i2cBus *bus, const char *name, u8 addr)
{
	u8 mode[4] = {};
	if (i2cBlockRead(bus, addr, regMode, mode, 4) != 4) {
		printf("hpm: %s @0x%02x: no answer\n", name, addr);
		return false;
	}
	int ps = readPowerState(bus, addr);
	printf("hpm: %s @0x%02x: mode \"%.4s\", power state S%d\n", name, addr,
	       (const char *)mode, ps);

	if (ps != powerStateS0) {
		const u8 s0 = powerStateS0;
		if (!hpmCommand(bus, addr, "SSPS", &s0, 1))
			return false;
		ps = readPowerState(bus, addr);
		printf("hpm: %s: after SSPS, power state S%d\n", name, ps);
	}
	printStatus(bus, addr);
	return ps == powerStateS0;
}

struct hpmScan {
	const struct adt *adt;
	const struct adtNodeHdr *found[maxHpms];
	u32 n;
};

static bool hpmChild(const struct adtNodeHdr *node, void *ctx)
{
	auto *sc = static_cast<struct hpmScan *>(ctx);
	const struct adtProp *c = adtGetProp(sc->adt, node, "compatible");
	if (c && blobContains(c->value, c->length, "usbc,cd3217") &&
	    sc->n < maxHpms)
		sc->found[sc->n++] = node;
	return true;
}

u32 hpmPowerUp(const struct adt *adt)
{
	const struct adtNodeHdr *mgr = adtFindByCompat(adt, "usbc,manager");
	const struct adtNodeHdr *busNode = mgr ? adtParent(adt, mgr) : nullptr;
	const struct adtProp *busName =
		busNode ? adtGetProp(adt, busNode, "name") : nullptr;
	if (!busName) {
		printf("hpm: no usbc,manager node\n");
		return 0;
	}

	static struct i2cBus bus;
	if (!i2cInit(&bus, adt, (const char *)busName->value)) {
		printf("hpm: %s: no i2c controller\n",
		       (const char *)busName->value);
		return 0;
	}

	struct hpmScan sc = { adt, {}, 0 };
	adtForEachChild(adt, mgr, hpmChild, &sc);
	u32 up = 0;
	for (u32 i = 0; i < sc.n; i++) {
		const struct adtProp *name = adtGetProp(adt, sc.found[i], "name");
		const struct adtProp *a =
			adtGetProp(adt, sc.found[i], "hpm-iic-addr");
		if (!a || !a->length)
			continue;
		if (hpmOne(&bus, name ? (const char *)name->value : "?",
			   a->value[0]))
			up++;
	}
	return up;
}
