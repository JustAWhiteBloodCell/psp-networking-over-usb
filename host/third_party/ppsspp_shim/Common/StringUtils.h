// psp-nou shim for PPSSPP's Common/StringUtils.h (HOST-04).
#pragma once
#include <cstdarg>
#include <cstdio>
#include <string>
inline std::string StringFromFormat(const char *fmt, ...) {
	char buf[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	return buf;
}
