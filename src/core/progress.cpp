// SPDX-License-Identifier: GPL-2.0
#include "progress.h"

#include "printf.h"

static progressFn gSink;

void progressSetSink(progressFn fn)
{
	gSink = fn;
}

void progressReport(u32 done, u32 total, const char *fmt, ...)
{
	if (!gSink)
		return;
	char line[128];
	vaList ap;
	__builtin_va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	__builtin_va_end(ap);
	gSink(done, total, line);
}
