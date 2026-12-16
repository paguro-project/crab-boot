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
 * Programs the DART, starts the SIO coprocessor, sets up the shared
 * rings and runs the handshake. False when any step is unavailable
 * (node missing, mailbox stuck, no ack) — the caller reports why.
 */
bool hidStart(const struct adt *adt);

/*
 * Polls the mailbox for CompleteIO messages and drains the RX ring for
 * up to timeoutMs; fires cb per whole report. Returns the number of
 * CRC-valid packets seen.
 */
u32 hidPump(u32 timeoutMs, hidReportCb cb, void *ctx, u32 maxPackets);

/* Default report handler: decodes boot reports into the input ring. */
bool hidReportDefault(u8 dev, const u8 *data, u32 len, void *ctx);

