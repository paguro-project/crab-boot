// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"
#include "types.h"

/*
 * DWC3 + ATC PHY bring-up for the internal USB host (roadmap U1,
 * docs-untracked/USB-SUPPORT.md). On real hardware the xHCI core lives
 * behind a DWC3 controller that must be powered, its USB2 PHY configured
 * for host and the core switched to host mode before any register access;
 * touching it cold aborts the bus.
 *
 * Sequences follow mainline drivers/usb/dwc3/dwc3-apple.c and
 * drivers/phy/apple/atc.c (USB2 subset; the USB3 pipehandler BIST dance
 * is skipped because a boot keyboard is USB 2).
 */

/* One step of the bring-up outcome. */
enum class UsbHost {
	ok,
	noNode,   /* no usb-drd node in the ADT */
	noPhy,    /* atc-phy0 missing or its usb2phy/pipehandler regs absent */
	noPmgr,   /* pmgr node missing or a domain refused to power on */
	noDart,   /* dart-usb bypass rejected */
	coreFail, /* dwc3 core did not come out of reset / wrong ID */
};

const char *usbHostName(UsbHost r);

/*
 * Powers the atc0 USB domains, bypasses dart-usb0, configures the USB2
 * PHY for host and resets the DWC3 core into host mode. On success
 * `dwc3Base` receives the core base, which is also the xHCI register
 * window (Xhci::init runs on it).
 */
UsbHost usbHostBringUp(const struct adt *adt, u64 *dwc3Base);

/*
 * The way back (dwc3-apple.c, cable disconnected): the DWC3 core into
 * reset and clamped, the USB2 PHY powered off. The USB-C controller
 * resets the eUSB2 repeater on every (dis)connect, so a device plugged
 * in later is only seen after this and a new usbHostBringUp. The xHCI
 * must be halted first.
 */
void usbHostShutdown(const struct adt *adt);
