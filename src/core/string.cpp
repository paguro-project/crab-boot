// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal string helpers. Byte-wise on purpose: with the MMU off all
 * memory is Device memory and unaligned accesses fault.
 */

#include "string.h"

void *memset(void *dst, int c, sizeT n)
{
	u8 *d = static_cast<u8 *>(dst);

	while (n--)
		*d++ = (u8)c;
	return dst;
}

void *memcpy(void *dst, const void *src, sizeT n)
{
	u8 *d = static_cast<u8 *>(dst);
	const u8 *s = static_cast<const u8 *>(src);

	while (n--)
		*d++ = *s++;
	return dst;
}

void *memmove(void *dst, const void *src, sizeT n)
{
	u8 *d = static_cast<u8 *>(dst);
	const u8 *s = static_cast<const u8 *>(src);

	if (d < s) {
		while (n--)
			*d++ = *s++;
	} else if (d > s) {
		d += n;
		s += n;
		while (n--)
			*--d = *--s;
	}
	return dst;
}

int memcmp(const void *a, const void *b, sizeT n)
{
	const u8 *x = static_cast<const u8 *>(a), *y =
	    static_cast<const u8 *>(b);

	for (; n; n--, x++, y++)
		if (*x != *y)
			return *x - *y;
	return 0;
}

sizeT strlen(const char *s)
{
	const char *p = s;

	while (*p)
		p++;
	return p - s;
}

sizeT strnlen(const char *s, sizeT max)
{
	sizeT n = 0;

	while (n < max && s[n])
		n++;
	return n;
}

int strcmp(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return (u8)*a - (u8)*b;
}

void *memchr(const void *s, int c, sizeT n)
{
	const u8 *p = static_cast<const u8 *>(s);

	for (; n--; p++)
		if (*p == (u8)c)
			return (void *)p;
	return nullptr;
}

bool blobContains(const u8 *hay, u32 hlen, const char *needle)
{
	u32 n = 0;
	while (needle[n])
		n++;
	if (hlen < n)
		return false;
	for (u32 i = 0; i + n <= hlen; i++) {
		u32 k = 0;
		while (k < n && hay[i + k] == (u8)needle[k])
			k++;
		if (k == n)
			return true;
	}
	return false;
}

char *strrchr(const char *s, int c)
{
	const char *last = nullptr;

	do {
		if (*s == (char)c)
			last = s;
	} while (*s++);
	return (char *)last;
}
