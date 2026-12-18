// SPDX-License-Identifier: GPL-2.0
#include "gpio.h"

#include "mmio.h"
#include "printf.h"

/* Pin register fields: linux drivers/pinctrl/pinctrl-apple-gpio.c. */
constexpr u32 gpioData = bit(0);
constexpr u32 gpioModeShift = 1;
constexpr u32 gpioModeMask = 0x7u << gpioModeShift;
constexpr u32 gpioModeOut = 1;
constexpr u32 gpioModeInIrqOff = 7;
constexpr u32 gpioPeriphMask = 0x3u << 5;
constexpr u32 gpioInputEnable = bit(9);

/* Largest pin count of a t8103 controller (pinctrl_ap, apple,npins). */
constexpr u32 gpioMaxPins = 212;

static u32 le32(const u8 *p)
{
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) |
	       ((u32)p[3] << 24);
}

bool gpioFromCtrl(const struct adt *adt, u32 phandle, u32 pin,
		  struct gpioPin *out)
{
	const struct adtNodeHdr *ctrl = adtFindByPhandle(adt, phandle);
	if (!ctrl)
		return false;
	u64 base = adtRegPa(adt, ctrl, adtParent(adt, ctrl), 0);
	if (!base || pin >= gpioMaxPins)
		return false;

	out->ctrl = ctrl;
	out->pin = pin;
	out->reg = base + 4ull * pin;
	return true;
}

bool gpioFromProp(const struct adt *adt, const struct adtProp *p,
		  struct gpioPin *out)
{
	/* phandle, FourCC, at least the pin argument. */
	if (!p || p->length < 12)
		return false;
	if (!gpioFromCtrl(adt, le32(p->value), le32(p->value + 8), out))
		return false;
	out->fourcc = le32(p->value + 4);
	out->flags = p->length >= 16 ? le32(p->value + 12) : 0;
	return true;
}

bool gpioFromFunction(const struct adt *adt, const struct adtNodeHdr *node,
		      const char *name, struct gpioPin *out)
{
	return gpioFromProp(adt, adtGetProp(adt, node, name), out);
}

u32 gpioRead(const struct gpioPin &g)
{
	return g.reg ? read32(g.reg) : 0;
}

bool gpioLevel(const struct gpioPin &g)
{
	return gpioRead(g) & gpioData;
}

bool gpioIsPeriph(const struct gpioPin &g)
{
	return gpioRead(g) & gpioPeriphMask;
}

void gpioSetOutput(const struct gpioPin &g, bool high)
{
	if (!g.reg)
		return;
	u32 v = read32(g.reg) & ~(gpioPeriphMask | gpioModeMask | gpioData);

	write32(g.reg, v | (gpioModeOut << gpioModeShift) |
			       (high ? gpioData : 0));
}

void gpioSetInput(const struct gpioPin &g)
{
	if (!g.reg)
		return;
	u32 v = read32(g.reg) &
		~(gpioPeriphMask | gpioModeMask | gpioData | gpioInputEnable);

	write32(g.reg, v | (gpioModeInIrqOff << gpioModeShift) |
			       gpioInputEnable);
}

void gpioPrint(const struct adt *adt, const char *label,
	       const struct gpioPin &g)
{
	if (!g.reg) {
		printf("  %-10s unresolved\n", label);
		return;
	}
	const struct adtProp *name = g.ctrl ? adtGetProp(adt, g.ctrl, "name")
					    : nullptr;
	/* The FourCC reads big-endian: "GPIO" is 0x4750494f. */
	char cc[5];
	for (u32 i = 0; i < 4; i++) {
		u8 c = (u8)(g.fourcc >> (24 - 8 * i));
		cc[i] = (c >= 0x20 && c < 0x7f) ? (char)c : '.';
	}
	cc[4] = '\0';
	printf("  %-10s %.*s pin %u (0x%x) '%s' flags 0x%x reg 0x%llx = "
	       "0x%08x\n",
	       label, name ? (int)name->length : 1,
	       name ? (const char *)name->value : "?", g.pin, g.pin, cc,
	       g.flags, g.reg, gpioRead(g));
}
