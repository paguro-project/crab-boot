// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/* Full-screen text console. fbInit() must have succeeded first. */
bool consoleInit(void);
/* Colors as 0xRRGGBB; takes effect for text written afterwards. */
void consoleSetColors(u32 fgRgb, u32 bgRgb);
void consoleClear(void);
void consolePutc(char c);
void consoleWrite(const char *s);
bool consoleReady(void);

