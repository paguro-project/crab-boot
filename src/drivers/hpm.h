// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"

/*
 * USB-C port controllers ("hpm", CD3217 on j313) on the i2c bus whose
 * first child is a "usbc,manager" node. Each hpm child is
 * "usbc,cd3217" with its 7-bit address in "hpm-iic-addr" (ADT); on j313
 * hpm0 at 0x38 drives the typec0 connector that atc0 / usb-drd0 serve
 * (t8103-jxxx.dtsi).
 *
 * Protocol (linux drivers/usb/typec/tipd/core.c, tps6598x.h): registers
 * are SMBus blocks. MODE 0x03 ("APP " = application firmware), CMD1 0x08
 * (4CC command; reads 0 when done, "!CMD" when rejected), DATA1 0x09,
 * STATUS 0x1a (plug present bit 0, conn state 3:1, port role bit 5,
 * data role bit 6, PP 5V switch 9:8), SYSTEM_POWER_STATE 0x20 (0 = S0),
 * POWER_STATUS 0x3f. In a sleep state the controller does not run the
 * port, so no VBUS reaches a bus-powered hub; "SSPS" with state 0 wakes it
 * (cd321x_switch_power_state).
 */

/*
 * Finds every hpm, prints its mode/power/status, and switches any that
 * is not in S0 to S0. Returns the number of controllers in S0 afterwards.
 */
u32 hpmPowerUp(const struct adt *adt);
