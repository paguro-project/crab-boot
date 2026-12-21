// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/* C linkage: the vendored libfdt (plain C) links against these too. */
extern "C" {

void *memset(void *dst, int c, sizeT n);
void *memcpy(void *dst, const void *src, sizeT n);
void *memmove(void *dst, const void *src, sizeT n);
int memcmp(const void *a, const void *b, sizeT n);
sizeT strlen(const char *s);
sizeT strnlen(const char *s, sizeT max);
int strcmp(const char *a, const char *b);
void *memchr(const void *s, int c, sizeT n);
char *strrchr(const char *s, int c);

} /* extern "C" */

/* True if `needle` occurs anywhere in the byte range (device-tree strings). */
bool blobContains(const u8 *hay, u32 hlen, const char *needle);