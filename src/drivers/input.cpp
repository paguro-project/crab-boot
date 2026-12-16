// SPDX-License-Identifier: GPL-2.0
#include "input.h"

static struct inputEvent gRing[inputRing];
static u32 gHead, gTail, gCount;

void InputQueue::reset()
{
	gHead = gTail = gCount = 0;
}

bool InputQueue::push(const struct inputEvent &e)
{
	if (gCount == inputRing)
		return false; /* full: drop, the console is the consumer */

	gRing[gHead] = e;
	gHead = (gHead + 1) % inputRing;
	gCount++;
	return true;
}

bool InputQueue::pop(struct inputEvent &e)
{
	if (!gCount)
		return false;

	e = gRing[gTail];
	gTail = (gTail + 1) % inputRing;
	gCount--;
	return true;
}

u32 InputQueue::count()
{
	return gCount;
}