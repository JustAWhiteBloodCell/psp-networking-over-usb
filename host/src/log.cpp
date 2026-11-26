#include "log.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>

static LogLevel g_level = LogLevel::Info;
static std::mutex g_logMutex;

void log_set_level(LogLevel level) { g_level = level; }
LogLevel log_level() { return g_level; }

bool log_parse_level(const char *name, LogLevel *out) {
	static const char *names[] = { "error", "warn", "info", "debug", "trace" };
	for (int i = 0; i < 5; i++) {
		if (strcmp(name, names[i]) == 0) {
			*out = (LogLevel)i;
			return true;
		}
	}
	return false;
}

void log_vmsg(LogLevel level, const char *fmt, va_list ap) {
	if (level > g_level) {
		return;
	}
	static const char tags[] = "EWIDT";
	using namespace std::chrono;
	const double t = duration<double>(steady_clock::now().time_since_epoch()).count();
	std::lock_guard<std::mutex> guard(g_logMutex);
	fprintf(stderr, "%12.6f %c ", t, tags[(int)level]);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	fflush(stderr);
}

void log_msg(LogLevel level, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	log_vmsg(level, fmt, ap);
	va_end(ap);
}

// Called by the PPSSPP shim (third_party/ppsspp_shim/Core/HLE/HLE.h).
void pnou_ppsspp_log(const char *fmt, va_list ap) {
	if (log_level() >= LogLevel::Debug) {
		log_vmsg(LogLevel::Debug, fmt, ap);
	}
}
