// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Everything printf writes (and, in a Qt build, Qt's own messages), kept
 * in a ring in RAM whether or not a console shows it, so a front end can
 * show the boot log later (the QML "Log" button). The oldest text is
 * dropped when the ring is full.
 */
void bootLogWrite(const char *s, u32 n);
/* Bytes written so far: positions in the log only grow. */
u64 bootLogEnd(void);
/*
 * Copies up to `size` bytes from position *from, moved forward to the
 * oldest byte still kept if it was dropped, and advances *from. Returns
 * the number of bytes copied.
 */
u32 bootLogRead(u64 *from, char *buf, u32 size);
