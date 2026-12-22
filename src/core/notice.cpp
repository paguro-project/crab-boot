// SPDX-License-Identifier: GPL-2.0
#include "notice.h"

#include "printf.h"

static void (*gSink)(bool warn, const char *l1, const char *l2);

void menuSetNoticeSink(void (*sink)(bool warn, const char *l1, const char *l2))
{
	gSink = sink;
}

void menuNotice(bool warn, const char *l1, const char *l2)
{
	printf("notice: %s%s%s\n", l1, l2 && l2[0] ? " / " : "", l2 ? l2 : "");
	if (gSink)
		gSink(warn, l1, l2);
}
