// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "bootArgs.h"
#include "types.h"

/*
 * Power off and restart, the way Linux does it on Apple Silicon
 * (mainline drivers/power/reset/macsmc-reboot.c): the SMC is warned
 * (MBSE = "offw" / "rest"), the PMU's scratch cells record a clean
 * shutdown (boot_stage = 0) and whether to stay off (shutdown_flag),
 * then MBSE = "off1" powers off or "phra" restarts. Without the
 * shutdown flag "off1" only reboots.
 *
 * The PMU cells written are boot_stage and shutdown_flag only, at the
 * addresses of t8103.dtsi (pmic@f nvmem-layout, on spmi@23d0d9300),
 * as Linux writes them. Nothing else in the PMU is touched.
 *
 * Both return only when the machine did not go down: why, for the user.
 */
const char *powerOff(const struct bootArgs *ba);

/* Falls back to the watchdog (wdtRestart) when the SMC cannot be
 * reached, after the PMU cells are set. */
const char *powerRestart(const struct bootArgs *ba);
