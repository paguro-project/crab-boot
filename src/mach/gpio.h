// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * Apple GPIO / pin controller (linux drivers/pinctrl/pinctrl-apple-gpio.c):
 * one 32-bit register per pin at base + 4 * pin. DATA bit 0, MODE bits
 * 3:1 (1 = output, 7 = input with the IRQ off), PERIPH bits 6:5,
 * INPUT_ENABLE bit 9. On t8103 there are two controllers: the AP one
 * (212 pins) and the always-on "nub" one (23 pins), t8103.dtsi.
 *
 * Board wiring comes from the ADT: a device node names its pins with
 * "function-<name>" properties laid out as u32 phandle of the controller,
 * u32 FourCC, then u32 arguments. For pins args[0] is the pin number and
 * args[1] a flags word whose meaning is not documented.
 */

struct gpioPin {
	u64 reg = 0; /* the pin register; 0 while unresolved */
	u32 pin = 0;
	u32 flags = 0; /* args[1] of the function property */
	u32 fourcc = 0;
	const struct adtNodeHdr *ctrl = nullptr; /* controller node */
};

/*
 * Pin `pin` of the controller whose "AAPL,phandle" is `phandle` (also the
 * form of "interrupt-parent" + "interrupts" when the parent is a pin
 * controller). False when the node or its reg is missing.
 */
bool gpioFromCtrl(const struct adt *adt, u32 phandle, u32 pin,
		  struct gpioPin *out);

/*
 * Resolves the "function-*" property `p` to a pin register. False when
 * the property is malformed, the phandle names no node, or that node has
 * no reg.
 */
bool gpioFromProp(const struct adt *adt, const struct adtProp *p,
		  struct gpioPin *out);

/* Same, looking the property up by name on `node`. */
bool gpioFromFunction(const struct adt *adt, const struct adtNodeHdr *node,
		      const char *name, struct gpioPin *out);

/* The raw pin register. */
u32 gpioRead(const struct gpioPin &g);

/* The pin level (DATA); for an input this is the live pad value. */
bool gpioLevel(const struct gpioPin &g);

/* True when the pin is muxed to a peripheral (PERIPH != 0), e.g. a SPI
 * chip select: such a pin must not be driven as a GPIO. */
bool gpioIsPeriph(const struct gpioPin &g);

/* Output mode, peripheral function cleared, DATA = `high`. */
void gpioSetOutput(const struct gpioPin &g, bool high);

/* Input mode with the IRQ off and the input buffer enabled. */
void gpioSetInput(const struct gpioPin &g);

/* One line: label, controller name, pin, FourCC, flags, register. */
void gpioPrint(const struct adt *adt, const char *label,
	       const struct gpioPin &g);
