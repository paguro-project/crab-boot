// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Progress from long stages (USB waits, the drive, loading a kernel),
 * reported from deep inside them. The front end on screen decides
 * whether and how to show it (progressSetSink); without a sink the
 * reports are dropped.
 *
 * done/total: how far, when the stage can tell (a file being read);
 * both 0 when it cannot.
 */
using progressFn = void (*)(u32 done, u32 total, const char *detail);

void progressSetSink(progressFn fn);
[[gnu::format(printf, 3, 4)]] void progressReport(u32 done, u32 total,
						  const char *fmt, ...);
