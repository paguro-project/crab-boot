// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Where a long hardware sequence is (the macOS scan: ANS, NVRAM). An
 * exception in a Qt build cannot print on the panel, so crabException
 * draws this number and the exception class as rows of squares (white
 * = 1, grey = 0, most significant bit on the left) that a photo of the
 * panel can read.
 */
extern volatile u32 gCrumb;

inline void crumb(u32 id)
{
	gCrumb = id;
}
