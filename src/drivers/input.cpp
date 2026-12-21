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
/*
 * One-finger pointer speed: trackpad units per pixel, halved for fast
 * strokes (a simple two-step acceleration) so slow moves stay precise
 * and a flick still crosses the panel. The first touch on hardware read
 * 1705,2596, so the pad spans several thousand units each way.
 */
constexpr s32 trackpadUnitsPerPx = 4;
constexpr s32 trackpadFastUnits = 60; /* per frame */

bool inputPointerDelta(const struct inputEvent &e, s32 *dx, s32 *dy)
{
	static s32 remX, remY;

	if (e.type == InputType::pointer) {
		*dx = e.dx;
		*dy = e.dy;
		return e.dx || e.dy;
	}
	if (e.type != InputType::motion && e.type != InputType::finger)
		return false;
	if (e.type != InputType::motion || e.code != 1) {
		remX = remY = 0;
		return false;
	}
	s32 mag = (e.dx < 0 ? -e.dx : e.dx) + (e.dy < 0 ? -e.dy : e.dy);
	s32 gain = mag > trackpadFastUnits ? 2 : 1;
	remX += e.dx * gain;
	remY += e.dy * gain;
	*dx = remX / trackpadUnitsPerPx;
	*dy = remY / trackpadUnitsPerPx;
	remX -= *dx * trackpadUnitsPerPx;
	remY -= *dy * trackpadUnitsPerPx;
	return *dx || *dy;
}
