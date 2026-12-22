// SPDX-License-Identifier: GPL-2.0
#include "crc32.h"

u32 crc32Ieee(const u8 *p, u32 len)
{
	u32 c = 0xffffffff;
	for (u32 i = 0; i < len; i++) {
		c ^= p[i];
		for (u32 k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
	}
	return ~c;
}
