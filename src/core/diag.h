// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/* Dumps for the verbose console: what iBoot handed over. */

struct bootArgs;

void dumpBootArgs(const struct bootArgs *ba);
void dumpCpuState(u64 loadBase);
/* The whole ADT, then whether the nodes the drivers need are there. */
void dumpAdt(const struct bootArgs *ba);

#if crabTestPayloadMb > 0
/*
 * Size test (crabTestPayloadMb): the image ends with N MiB of a known
 * pattern (tools/mkpayload.py); checks it is all there.
 */
struct payloadResult {
	u64 start, end;     /* physical range of the payload */
	u64 badOffset;     /* first mismatch, valid if !ok */
	u32 got, want;
	bool ok;
};

/* showProgress: on the boot screen (ui.h). */
void payloadTest(struct payloadResult *r, bool showProgress);
#endif
