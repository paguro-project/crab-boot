// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * The USB bus: the xHCI controller (DWC3 in host mode on the machine, a
 * plain xHCI under QEMU), every device on it through hubs, and why no
 * drive is usable when none is. Devices are handed to their users as
 * they are found: HID boot keyboard and mouse to inputs.h, the mass
 * storage drive to drive.h. Prints to the verbose console.
 */

struct bootArgs;
class Xhci;

void usbBusBringUp(const struct bootArgs *ba);
/* R in the menu: looks at the root ports and every port of the known
 * hubs again (no hot-plug events); on the machine, with nothing left on
 * its own port, restarts the whole controller so the next device is
 * seen. True if anything changed. */
bool usbBusRescan(void);
/* Stops the controller: nothing may DMA once a kernel owns the RAM. */
void usbBusShutdown(void);

/* The controller, null before the bring-up or after it failed. */
Xhci *usbBusController(void);
/* One line on why no drive is usable, and the short device tree
 * ("<path> <class> <vid>:<pid> <speed>  ..."). */
const char *usbBusReason(void);
const char *usbBusTree(void);
