// SPDX-License-Identifier: GPL-2.0
#include "bootLog.h"

/* A boot with a few USB devices writes a few tens of KiB. */
constexpr u64 logSize = 256 * 1024;

static char gLog[logSize];
static u64 gEnd; /* bytes written so far; the ring holds the last logSize */

void bootLogWrite(const char *s, u32 n)
{
	for (u32 i = 0; i < n; i++)
		gLog[(gEnd + i) % logSize] = s[i];
	gEnd += n;
}

u64 bootLogEnd(void)
{
	return gEnd;
}

u32 bootLogRead(u64 *from, char *buf, u32 size)
{
	u64 oldest = gEnd > logSize ? gEnd - logSize : 0;
	if (*from < oldest)
		*from = oldest;
	u32 n = 0;
	while (n < size && *from < gEnd)
		buf[n++] = gLog[(*from)++ % logSize];
	return n;
}
