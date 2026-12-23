// SPDX-License-Identifier: GPL-2.0
#include "usbhost.h"

#include "dart.h"
#include "mmio.h"
#include "pmgr.h"
#include "printf.h"
#include "sysreg.h"

/* DWC3 global registers, relative to the core base (mainline
 * drivers/usb/dwc3/core.h). The xHCI operational window starts at the
 * same base, offset 0. */
constexpr u32 dwcGsnpsid = 0xc120;
/* GSNPSID bits 31:16 name the IP (linux drivers/usb/dwc3/core.h:
 * DWC3_IP 0x5533 "U3", DWC31_IP 0x3331, DWC32_IP 0x3332). The j313 core
 * reads 0x33313130, a DWC_usb31 (observed, build b14). */
constexpr u32 dwcIpDwc3 = 0x5533;
constexpr u32 dwcIpDwc31 = 0x3331;
constexpr u32 dwcIpDwc32 = 0x3332;
constexpr u32 dwcGctl = 0xc110;
constexpr u32 dwcGctlCoreSoftReset = bit(11);
constexpr u32 dwcGctlPrtcapMask = 3u << 12;
constexpr u32 dwcGctlPrtcapHost = 1u << 12;
constexpr u32 dwcGusb2Phycfg = 0xc200;
constexpr u32 dwcGusb2PhycfgSusphy = bit(6);
constexpr u32 dwcGusb3Pipctl = 0xc2c0;
constexpr u32 dwcGusb3PipctlSusphy = bit(17);
constexpr u32 dwcDctl = 0xc704;
constexpr u32 dwcDctlRunStop = bit(31);
constexpr u32 dwcDctlCsftRst = bit(30);

/* Apple vendor registers in the dwc3-apple window, which sits directly
 * after the 0xcd00-byte core window (dwc3-apple.c). */
constexpr u32 dwcAppleCio = 0xcd00;
constexpr u32 appleCioLfps = 0x38;
constexpr u32 appleCioBwNgt = 0x3c;
constexpr u32 appleCioLinkTimer = 0x40;

/* USB2 PHY register map (atc.c, USB2PHY_* defines). */
constexpr u32 usb2Usbctl = 0x00;
constexpr u32 usb2UsbctlRun = 2;
constexpr u32 usb2UsbctlIsolation = 4;
constexpr u32 usb2Ctl = 0x04;
constexpr u32 usb2CtlReset = bit(0);
constexpr u32 usb2CtlPortReset = bit(1);
constexpr u32 usb2CtlApbResetN = bit(2);
constexpr u32 usb2CtlSiddq = bit(3);
constexpr u32 usb2Sig = 0x08;
constexpr u32 usb2SigVbusdetForceVal = bit(0);
constexpr u32 usb2SigVbusdetForceEn = bit(1);
constexpr u32 usb2SigVbusvldeextForceVal = bit(2);
constexpr u32 usb2SigVbusvldeextForceEn = bit(3);
constexpr u32 usb2SigHost = 7u << 12;
constexpr u32 usb2MiscTune = 0x1c;
constexpr u32 usb2MiscTuneApbClkGateOff = bit(29);
constexpr u32 usb2MiscTuneRefClkGateOff = bit(30);

/* Pipehandler always-on generation block (atc.c PIPEHANDLER_AON_GEN);
 * the dwc3 reset lines live here (atcphy_dwc3_reset_deassert). MUX_CTRL
 * and NONSELECTED_OVERRIDE values are observed on hardware. */
constexpr u32 phMuxCtrl = 0x0c;
constexpr u32 phMuxCtrlDummy = 0x22;
constexpr u32 phNonselectedOverride = 0x20;
constexpr u32 phNonselectedOverrideVal = 0x9332;
constexpr u32 phAonGen = 0x1c;
constexpr u32 phDwc3ForceClampEn = bit(4);
constexpr u32 phDwc3ResetN = bit(0);

/*
 * The ADT does not list regs in the mainline DT reg-names order (core,
 * lpdptx, axi2af, usb2phy, pipehandler): on j313 atc-phy0 reg[0] sits at
 * the DT usb2phy address 0x382a90000 (observed, build b9 probe summary).
 * The pipehandler (DT 0x382a84000) is expected at usb-drd0 reg[3]; both
 * nodes' reg lists are printed so a boot confirms the choice.
 */
constexpr u32 phyRegUsb2 = 0;
constexpr u32 drdRegPipehandler = 3;

/* Microsecond delay from the generic counter (the PHY sequences use
 * 10 us gaps; CNTPCT is the only clock available with MMU off). */
static void usDelay(u32 us)
{
	u64 frq = readSysreg(Sysreg::cntfrqEl0);
	u64 until = readSysreg(Sysreg::cntpctEl0) + frq * us / 1000000;

	while (readSysreg(Sysreg::cntpctEl0) < until)
		;
}

const char *usbHostName(UsbHost r)
{
	switch (r) {
	case UsbHost::ok: return "ok";
	case UsbHost::noNode: return "no usb-drd node in the ADT";
	case UsbHost::noPhy: return "atc-phy0 or its usb2/pipehandler regs missing";
	case UsbHost::noPmgr: return "pmgr domains for the atc0 USB complex refused";
	case UsbHost::noDart: return "dart-usb bypass rejected";
	case UsbHost::coreFail: return "dwc3 core did not reset into host mode";
	}
	return "?";
}

/* Power-up order: atc-phy, dart-usb, usb-drd (each node's clock-gates,
 * parents first). */
static bool powerDomainsAdt(const struct adt *adt)
{
	struct pmgrAdt p;

	if (!pmgrAdtInit(&p, adt)) {
		printf("usb: pmgr ADT tables missing\n");
		return false;
	}
	printf("usb: pmgr ADT: %u devices, %s\n", p.deviceCount,
	       p.useGroups ? "ps-groups" : "ps-regs");

	static constexpr const char *nodes[] = { "atc-phy0", "dart-usb0",
						 "usb-drd0" };
	bool ok = true;
	for (const char *name : nodes) {
		const bool r = pmgrAdtPowerEnable(&p, adt, name);
		printf("usb: pmgr %s: %s\n", name, r ? "powered" : "FAILED");
		ok &= r;
	}
	return ok;
}

/*
 * Only the ADT tables are used. A DT-offset fallback is unsafe here:
 * atc0_usb_aon (0x88) and atc0_usb (0x98) belong to pmgr_mini
 * (0x23d280000, t8103-pmgr.dtsi), not to the main pmgr block, so the
 * same offsets in the main block are unrelated domains.
 */
static bool powerDomains(const struct adt *adt)
{
	return powerDomainsAdt(adt);
}

/* Every reg entry of `node`, to check the ADT order against the DT. */
static void printRegs(const struct adt *adt, const char *label,
		      const struct adtNodeHdr *node)
{
	const struct adtProp *reg = adtGetProp(adt, node, "reg");
	u32 n = reg ? reg->length / 16 : 0; /* 2 address + 2 size cells */
	printf("usb: %s regs:", label);
	for (u32 i = 0; i < n && i < 8; i++)
		printf(" [%u] 0x%llx", i,
		       adtRegPa(adt, node, adtParent(adt, node), i));
	printf("\n");
}

/* atcphy_usb2_power_on: VBUS detect forced high, out of SIDDQ, resets
 * released, clocks ungated, PHY running. Host mode is set before this
 * while the PHY is still idle (dwc3-apple.c ordering comment). */
static void usb2PhyHost(u64 base)
{
	write32(base + usb2Sig, usb2SigHost);
	usDelay(10);

	write32(base + usb2Sig, usb2SigVbusdetForceVal |
				 usb2SigVbusdetForceEn |
				 usb2SigVbusvldeextForceVal |
				 usb2SigVbusvldeextForceEn);
	usDelay(10);

	u32 ctl = read32(base + usb2Ctl);
	ctl &= ~usb2CtlSiddq;
	write32(base + usb2Ctl, ctl);
	usDelay(10);

	/* Reset pulse: set both reset bits and clear them, not just clear
	 * (observed on hardware). */
	ctl = read32(base + usb2Ctl);
	ctl |= usb2CtlReset | usb2CtlPortReset;
	write32(base + usb2Ctl, ctl);
	usDelay(10);

	ctl = read32(base + usb2Ctl);
	ctl &= ~usb2CtlReset;
	write32(base + usb2Ctl, ctl);
	usDelay(10);

	ctl = read32(base + usb2Ctl);
	ctl &= ~usb2CtlPortReset;
	write32(base + usb2Ctl, ctl);
	usDelay(10);

	ctl = read32(base + usb2Ctl);
	ctl |= usb2CtlApbResetN;
	write32(base + usb2Ctl, ctl);
	usDelay(10);

	u32 tune = read32(base + usb2MiscTune);
	tune &= ~usb2MiscTuneApbClkGateOff;
	write32(base + usb2MiscTune, tune);
	write32(base + usb2MiscTune, read32(base + usb2MiscTune) &
					 ~usb2MiscTuneRefClkGateOff);

	write32(base + usb2Usbctl, usb2UsbctlRun);
}

/* dwc3_core_init's reset part plus the Apple glue steps: DCTL soft
 * reset, GCTL core soft reset, the CIO vendor registers, PRTCAP host and
 * SUSPHY on both PHY configs. */
static bool dwc3CoreHost(u64 base)
{
	u32 id = read32(base + dwcGsnpsid);

	printf("usb: dwc3 gsnpsid 0x%08x\n", id);
	u32 ip = id >> 16;
	if (ip != dwcIpDwc3 && ip != dwcIpDwc31 && ip != dwcIpDwc32) {
		printf("usb: dwc3 unknown IP 0x%04x\n", ip);
		return false;
	}

	u32 ctl = read32(base + dwcDctl);
	ctl |= dwcDctlCsftRst;
	ctl &= ~dwcDctlRunStop;
	write32(base + dwcDctl, ctl);
	for (u32 i = 0; i < 10; i++) {
		usDelay(20000);
		if (!(read32(base + dwcDctl) & dwcDctlCsftRst))
			break;
	}
	if (read32(base + dwcDctl) & dwcDctlCsftRst) {
		printf("usb: dwc3 DCTL soft reset stuck\n");
		return false;
	}

	write32(base + dwcGctl,
		read32(base + dwcGctl) | dwcGctlCoreSoftReset);
	usDelay(100000);
	write32(base + dwcGctl,
		read32(base + dwcGctl) & ~dwcGctlCoreSoftReset);

	/* Apple CIO timers (dwc3-apple.c setup_cio). */
	write32(base + dwcAppleCio + appleCioLfps, 0xf800f80);
	write32(base + dwcAppleCio + appleCioBwNgt, 0xfc00fc0);
	u32 timer = read32(base + dwcAppleCio + appleCioLinkTimer);
	timer &= ~0xffffffu;
	timer |= 0x14a010;
	write32(base + dwcAppleCio + appleCioLinkTimer, timer);

	u32 gctl = read32(base + dwcGctl);
	gctl &= ~dwcGctlPrtcapMask;
	gctl |= dwcGctlPrtcapHost;
	write32(base + dwcGctl, gctl);

	write32(base + dwcGusb2Phycfg,
		read32(base + dwcGusb2Phycfg) | dwcGusb2PhycfgSusphy);
	write32(base + dwcGusb3Pipctl,
		read32(base + dwcGusb3Pipctl) | dwcGusb3PipctlSusphy);
	return true;
}

UsbHost usbHostBringUp(const struct adt *adt, u64 *dwc3Base)
{
	const struct adtNodeHdr *dwc = adtFindByName(adt, "usb-drd0");
	const struct adtNodeHdr *phy = adtFindByName(adt, "atc-phy0");

	if (!dwc)
		return UsbHost::noNode;
	u64 core = adtRegPa(adt, dwc, adtParent(adt, dwc), 0);
	if (!core)
		return UsbHost::noNode;

	if (!phy)
		return UsbHost::noPhy;
	printRegs(adt, "atc-phy0", phy);
	printRegs(adt, "usb-drd0", dwc);
	u64 usb2 = adtRegPa(adt, phy, adtParent(adt, phy), phyRegUsb2);
	u64 pipe = adtRegPa(adt, dwc, adtParent(adt, dwc), drdRegPipehandler);
	printf("usb: dwc3 core 0x%llx, usb2phy 0x%llx, pipehandler 0x%llx\n",
	       core, usb2, pipe);
	if (!usb2 || !pipe)
		return UsbHost::noPhy;

	if (!powerDomains(adt))
		return UsbHost::noPmgr;

	u32 darts = 0;
	DartResult dr = dartBypassByName(adt, "dart-usb0", &darts);
	if (dr != DartResult::ok) {
		printf("usb: dart-usb0: %s (after %u instance(s))\n",
		       dartResultName(dr), darts);
		return UsbHost::noDart;
	}
	printf("usb: dart-usb0: %u instance(s) in bypass\n", darts);

	usb2PhyHost(usb2);

	/* Pipehandler mux and non-selected override (observed on hardware),
	 * then release the DWC3 from the clamp/reset (atc.c deassert). */
	write32(pipe + phMuxCtrl, phMuxCtrlDummy);
	write32(pipe + phNonselectedOverride, phNonselectedOverrideVal);
	u32 aon = read32(pipe + phAonGen);
	aon &= ~phDwc3ForceClampEn;
	aon |= phDwc3ResetN;
	write32(pipe + phAonGen, aon);

	if (!dwc3CoreHost(core))
		return UsbHost::coreFail;

	*dwc3Base = core;
	return UsbHost::ok;
}
/* atcphy_usb2_power_off: PHY stopped and isolated, low power (SIDDQ),
 * every reset asserted, clocks gated. */
static void usb2PhyOff(u64 base)
{
	write32(base + usb2Usbctl, usb2UsbctlIsolation);
	usDelay(10);
	write32(base + usb2Ctl, read32(base + usb2Ctl) | usb2CtlSiddq);
	usDelay(10);
	write32(base + usb2Ctl, read32(base + usb2Ctl) | usb2CtlPortReset);
	usDelay(10);
	write32(base + usb2Ctl, read32(base + usb2Ctl) | usb2CtlReset);
	usDelay(10);
	write32(base + usb2Ctl, read32(base + usb2Ctl) & ~usb2CtlApbResetN);
	usDelay(10);
	write32(base + usb2MiscTune,
		read32(base + usb2MiscTune) | usb2MiscTuneApbClkGateOff);
	write32(base + usb2MiscTune,
		read32(base + usb2MiscTune) | usb2MiscTuneRefClkGateOff);
}

void usbHostShutdown(const struct adt *adt)
{
	const struct adtNodeHdr *dwc = adtFindByName(adt, "usb-drd0");
	const struct adtNodeHdr *phy = adtFindByName(adt, "atc-phy0");
	if (!dwc || !phy)
		return;
	u64 usb2 = adtRegPa(adt, phy, adtParent(adt, phy), phyRegUsb2);
	u64 pipe = adtRegPa(adt, dwc, adtParent(adt, dwc), drdRegPipehandler);
	if (!usb2 || !pipe)
		return;

	/* _atcphy_dwc3_reset_assert: reset first, then the clamp. The
	 * PIPE interface never left the dummy backend (USB2 only). */
	u32 aon = read32(pipe + phAonGen);
	aon &= ~phDwc3ResetN;
	write32(pipe + phAonGen, aon);
	aon |= phDwc3ForceClampEn;
	write32(pipe + phAonGen, aon);

	usb2PhyOff(usb2);
	printf("usb: dwc3 in reset, usb2 phy off\n");
}
