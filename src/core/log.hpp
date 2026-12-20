#pragma once
#include <cstdarg>
#include <string>
#include <vector>

// Tiny thread-safe file logger. Everything goes to C:\doliprane_cs2\log.txt.
namespace logger {
// `path` null = the real log (C:/doliprane_cs2/log.txt). The offline tests pass a scratch file so they never truncate a session log.
void init(const char* path = nullptr);
void shutdown();
void write(const char* level, const char* fmt, ...);
void write_v(const char* level, const char* fmt, va_list args);
} // namespace logger

#define LOGI(...) ::logger::write("INFO", __VA_ARGS__)
#define LOGW(...) ::logger::write("WARN", __VA_ARGS__)
#define LOGE(...) ::logger::write("ERR ", __VA_ARGS__)
