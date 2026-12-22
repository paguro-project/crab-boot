// SPDX-License-Identifier: GPL-2.0
/*
 * Small vsnprintf: %d %i %u %x %X %p %s %c %%, flags '-' and '0',
 * width (number or '*'), precision for %s, length modifiers h hh l ll z.
 */

#include "printf.h"

#include "bootLog.h"
#if !crabQt
#include "console.h"
#endif

struct outbuf {
	char *buf;
	sizeT size;
	sizeT len;
};

static void outChar(struct outbuf *o, char c)
{
	if (o->len + 1 < o->size)
		o->buf[o->len] = c;
	o->len++;
}

static void outPad(struct outbuf *o, char c, int n)
{
	while (n-- > 0)
		outChar(o, c);
}

static void outNumber(struct outbuf *o, u64 v, unsigned base, bool upper,
		       bool negative, int width, bool left, bool zero)
{
	const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
	char tmp[24];
	int n = 0;

	do {
		tmp[n++] = digits[v % base];
		v /= base;
	} while (v);

	int len = n + (negative ? 1 : 0);
	int pad = width > len ? width - len : 0;

	if (!left && !zero)
		outPad(o, ' ', pad);
	if (negative)
		outChar(o, '-');
	if (!left && zero)
		outPad(o, '0', pad);
	while (n)
		outChar(o, tmp[--n]);
	if (left)
		outPad(o, ' ', pad);
}

int vsnprintf(char *buf, sizeT size, const char *fmt, vaList ap)
{
	struct outbuf o = { buf, size, 0 };

	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			outChar(&o, *fmt);
			continue;
		}
		fmt++;

		bool left = false, zero = false;
		for (;; fmt++) {
			if (*fmt == '-')
				left = true;
			else if (*fmt == '0')
				zero = true;
			else
				break;
		}

		int width = 0;
		if (*fmt == '*') {
			width = __builtin_va_arg(ap, int);
			if (width < 0) {
				left = true;
				width = -width;
			}
			fmt++;
		} else {
			while (*fmt >= '0' && *fmt <= '9')
				width = width * 10 + (*fmt++ - '0');
		}

		int precision = -1;
		if (*fmt == '.') {
			fmt++;
			precision = 0;
			if (*fmt == '*') {
				precision = __builtin_va_arg(ap, int);
				fmt++;
			} else {
				while (*fmt >= '0' && *fmt <= '9')
					precision = precision * 10 + (*fmt++ - '0');
			}
		}

		int lng = 0; /* 0 = int, 1 = long, 2 = long long / sizeT */
		for (;; fmt++) {
			if (*fmt == 'l')
				lng++;
			else if (*fmt == 'z')
				lng = 2;
			else if (*fmt == 'h')
				;
			else
				break;
		}

		switch (*fmt) {
		case 'd':
		case 'i': {
			s64 v = lng ? __builtin_va_arg(ap, s64) : __builtin_va_arg(ap, int);
			bool neg = v < 0;
			outNumber(&o, neg ? -(u64)v : (u64)v, 10, false, neg,
				   width, left, zero);
			break;
		}
		case 'u':
		case 'x':
		case 'X': {
			u64 v = lng ? __builtin_va_arg(ap, u64) : __builtin_va_arg(ap, unsigned int);
			outNumber(&o, v, *fmt == 'u' ? 10 : 16, *fmt == 'X',
				   false, width, left, zero);
			break;
		}
		case 'p':
			outChar(&o, '0');
			outChar(&o, 'x');
			outNumber(&o, (uintptrT)__builtin_va_arg(ap, void *), 16, false,
				   false, width, left, true);
			break;
		case 's': {
			const char *s = __builtin_va_arg(ap, const char *);
			if (!s)
				s = "(null)";
			int len = 0;
			while (s[len] && (precision < 0 || len < precision))
				len++;
			if (!left)
				outPad(&o, ' ', width - len);
			for (int i = 0; i < len; i++)
				outChar(&o, s[i]);
			if (left)
				outPad(&o, ' ', width - len);
			break;
		}
		case 'c':
			outChar(&o, (char)__builtin_va_arg(ap, int));
			break;
		case '%':
			outChar(&o, '%');
			break;
		case '\0':
			fmt--;
			break;
		default:
			outChar(&o, '%');
			outChar(&o, *fmt);
			break;
		}
	}

	if (size)
		buf[o.len < size ? o.len : size - 1] = '\0';
	return (int)o.len;
}

int snprintf(char *buf, sizeT size, const char *fmt, ...)
{
	vaList ap;

	__builtin_va_start(ap, fmt);
	int n = vsnprintf(buf, size, fmt, ap);
	__builtin_va_end(ap);
	return n;
}

#if crabQt
extern "C" void paguro_console_write(const char *s, unsigned long n);
#endif

int printf(const char *fmt, ...)
{
	char buf[512];
	vaList ap;

	__builtin_va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof(buf), fmt, ap);
	__builtin_va_end(ap);
	u32 len = n < (int)sizeof(buf) ? (u32)n : sizeof(buf) - 1;
#if crabQt
	/* No console: the boot log, and the UART when one is set (qtRuntime). */
	paguro_console_write(buf, len);
#else
	bootLogWrite(buf, len);
	consoleWrite(buf);
#endif
	return n;
}
