// psp-nou shim for PPSSPP's Core/HLE/HLE.h (HOST-04).
// PPSSPP's hleLogError(type, result, fmt, ...) logs and returns `result`. The converters use it to
// pass unknown values through unchanged. psp-nou checks values before it converts them (XLAT-02),
// so here it only forwards the message to the bridge log.
#pragma once
#include <cstdarg>
namespace Log { enum Type { sceNet }; }
void pnou_ppsspp_log(const char *fmt, va_list ap);
template <typename T>
inline T hleLogError(Log::Type, T result, const char *fmt = "", ...) {
	va_list ap;
	va_start(ap, fmt);
	pnou_ppsspp_log(fmt, ap);
	va_end(ap);
	return result;
}
