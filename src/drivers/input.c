// SPDX-License-Identifier: GPL-2.0
#include "input.h"

static struct input_event g_ring[INPUT_RING];
static u32 g_head, g_tail, g_count;

void input_reset(void)
{
	g_head = g_tail = g_count = 0;
}

bool input_push(const struct input_event *e)
{
	if (g_count == INPUT_RING)
		return false; /* full: drop, the console is the consumer */

	g_ring[g_head] = *e;
	g_head = (g_head + 1) % INPUT_RING;
	g_count++;
	return true;
}

bool input_pop(struct input_event *e)
{
	if (!g_count)
		return false;

	*e = g_ring[g_tail];
	g_tail = (g_tail + 1) % INPUT_RING;
	g_count--;
	return true;
}

u32 input_count(void)
{
	return g_count;
}