/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CRAB_STRING_H
#define CRAB_STRING_H

#include "types.h"

void *memset(void *dst, int c, size_t n);
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
size_t strnlen(const char *s, size_t max);
int strcmp(const char *a, const char *b);
void *memchr(const void *s, int c, size_t n);
char *strrchr(const char *s, int c);

/* True if `needle` occurs anywhere in the byte range (device-tree strings). */
bool blob_contains(const u8 *hay, u32 hlen, const char *needle);

#endif
