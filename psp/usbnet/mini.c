/*
 * The few libc functions that usbnet.prx needs. usbnet links with no libc (-nostdlib): newlib and
 * the PSPSDK glue add about 130 KiB of user memory that a game cannot then use.
 */
#include <stdarg.h>
#include <stddef.h>

#include "mini.h"

#ifndef PNOU_SIM  /* The host simulation (tests/sim) has the host libc. */
void *memcpy(void *dst, const void *src, size_t n) {
	unsigned char *d = dst;
	const unsigned char *s = src;
	while (n--) *d++ = *s++;
	return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
	unsigned char *d = dst;
	const unsigned char *s = src;
	if (d < s) {
		while (n--) *d++ = *s++;
	} else if (d > s) {
		d += n;
		s += n;
		while (n--) *--d = *--s;
	}
	return dst;
}

void *memset(void *dst, int c, size_t n) {
	unsigned char *d = dst;
	while (n--) *d++ = (unsigned char)c;
	return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
	const unsigned char *x = a, *y = b;
	for (; n; n--, x++, y++) {
		if (*x != *y) return *x - *y;
	}
	return 0;
}

size_t strlen(const char *s) {
	const char *p = s;
	while (*p) p++;
	return (size_t)(p - s);
}

size_t strnlen(const char *s, size_t max) {
	size_t n = 0;
	while (n < max && s[n]) n++;
	return n;
}

char *strncpy(char *dst, const char *src, size_t n) {
	size_t i = 0;
	for (; i < n && src[i]; i++) dst[i] = src[i];
	for (; i < n; i++) dst[i] = 0;
	return dst;
}

char *strcpy(char *dst, const char *src) {
	char *d = dst;
	while ((*d++ = *src++) != 0) {
	}
	return dst;
}

#endif

/* A printf subset: %s %c %d %i %u %x %X %p %%, with "l", a width, and "0" padding. */
int mini_vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
	size_t pos = 0;
#define PUT(ch) do { if (pos + 1 < size) buf[pos] = (ch); pos++; } while (0)
	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			PUT(*fmt);
			continue;
		}
		fmt++;
		char pad = ' ';
		int width = 0;
		if (*fmt == '0') {
			pad = '0';
			fmt++;
		}
		while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
		while (*fmt == 'l') fmt++;
		char tmp[12];
		int n = 0;
		const char *str = NULL;
		switch (*fmt) {
		case 's':
			str = va_arg(ap, const char *);
			if (!str) str = "(null)";
			break;
		case 'c':
			tmp[n++] = (char)va_arg(ap, int);
			break;
		case 'd':
		case 'i': {
			int v = va_arg(ap, int);
			unsigned u = v < 0 ? 0u - (unsigned)v : (unsigned)v;
			do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u);
			if (v < 0) tmp[n++] = '-';
			break;
		}
		case 'u': {
			unsigned u = va_arg(ap, unsigned);
			do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u);
			break;
		}
		case 'p':
		case 'x':
		case 'X': {
			static const char lo[] = "0123456789abcdef", up[] = "0123456789ABCDEF";
			const char *digits = *fmt == 'X' ? up : lo;
			unsigned u = *fmt == 'p' ? (unsigned)(size_t)va_arg(ap, void *) : va_arg(ap, unsigned);
			do { tmp[n++] = digits[u & 15]; u >>= 4; } while (u);
			break;
		}
		case '%':
			tmp[n++] = '%';
			break;
		case 0:
			fmt--;
			break;
		default:
			tmp[n++] = *fmt;
			break;
		}
		if (str) {
			int len = (int)strlen(str);
			for (int i = len; i < width; i++) PUT(' ');
			while (*str) PUT(*str++);
		} else {
			for (int i = n; i < width; i++) PUT(pad);
			while (n) PUT(tmp[--n]);
		}
	}
	if (size) buf[pos < size ? pos : size - 1] = 0;
	return (int)pos;
#undef PUT
}

int mini_snprintf(char *buf, size_t size, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	const int n = mini_vsnprintf(buf, size, fmt, ap);
	va_end(ap);
	return n;
}
