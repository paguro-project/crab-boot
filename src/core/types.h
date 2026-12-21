// SPDX-License-Identifier: GPL-2.0
#pragma once

using u8 = unsigned char;
using u16 = unsigned short;
using u32 = unsigned int;
using u64 = unsigned long long;
using s8 = signed char;
using s16 = short;
using s32 = int;
using s64 = long long;

using sizeT = unsigned long;
using ssizeT = long;
using uintptrT = unsigned long;

constexpr u64 bit(u32 n)
{
	return 1ull << n;
}

template <typename T, unsigned long N>
constexpr unsigned long arraySize(const T (&)[N])
{
	return N;
}

template <typename T, typename U>
constexpr T alignUp(T x, U a)
{
	return (x + a - 1) & ~(static_cast<T>(a) - 1);
}