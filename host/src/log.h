// Logging for psp-nou-host (part C7).
#pragma once

#include <cstdarg>

enum class LogLevel { Error = 0, Warn = 1, Info = 2, Debug = 3, Trace = 4 };

void log_set_level(LogLevel level);
LogLevel log_level();
bool log_parse_level(const char *name, LogLevel *out);
void log_msg(LogLevel level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void log_vmsg(LogLevel level, const char *fmt, va_list ap);

#define LOGE(...) log_msg(LogLevel::Error, __VA_ARGS__)
#define LOGW(...) log_msg(LogLevel::Warn, __VA_ARGS__)
#define LOGI(...) log_msg(LogLevel::Info, __VA_ARGS__)
#define LOGD(...) do { if (log_level() >= LogLevel::Debug) log_msg(LogLevel::Debug, __VA_ARGS__); } while (0)
#define LOGT(...) do { if (log_level() >= LogLevel::Trace) log_msg(LogLevel::Trace, __VA_ARGS__); } while (0)
