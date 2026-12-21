// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "adt.h"

/*
 * Internal input path bring-up: DART bypass for dart-sio, SIO mailbox
 * handshake and the SPI RX ring (docs-untracked/INPUT-DRIVERS.md
 * §3.2, §4.1). Reports arrive reassembled and CRC-checked.
 */

using hidReportCb = bool (*)(u8 dev, const u8 *data, u32 len, void *ctx);

/*
 * Puts dart-sio in bypass, starts the SIO coprocessor if iBoot left it
 * stopped, sets up the shared rings and runs the handshake. False when
 * any step fails; `why` (optional) then names the failed step.
 */
bool hidStart(const struct adt *adt, const char **why = nullptr);

/* True once hidStart has completed the handshake. */
bool hidUp();

/*
 * Polls the mailbox for CompleteIO messages and drains the RX ring for
 * up to timeoutMs; fires cb per whole report. Returns the number of
 * CRC-valid packets seen. timeoutMs = 0 does a single non-blocking pass.
 */
u32 hidPump(u32 timeoutMs, hidReportCb cb, void *ctx, u32 maxPackets);

/* Prints the ring descriptors and the head of each ring buffer. */
void hidDumpRings();

/* Default report handler: decodes boot reports into the input ring. */
bool hidReportDefault(u8 dev, const u8 *data, u32 len, void *ctx);

