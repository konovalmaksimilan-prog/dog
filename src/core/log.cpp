#include "log.hpp"

#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <share.h>

namespace logger {
namespace {
constexpr int kLine = 640; // long enough for the movement features' summary lines

std::mutex g_lock;
FILE* g_file = nullptr;
} // namespace

void init(const char* path) {
    std::lock_guard<std::mutex> l(g_lock);
    if (g_file)
        return;
    // others may read it while the game runs (a frozen game's log can be looked at without closing it)
    if (path) {
        g_file = _fsopen(path, "w", _SH_DENYWR);
        return;
    }
    CreateDirectoryA("C:\\doliprane_cs2", nullptr);
    g_file = _fsopen("C:\\doliprane_cs2\\log.txt", "w", _SH_DENYWR);
}

void shutdown() {
    std::lock_guard<std::mutex> l(g_lock);
    if (g_file) {
        fclose(g_file);
        g_file = nullptr;
    }
}

void write_v(const char* level, const char* fmt, va_list args) {
    char msg[kLine - 32];
    _vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, args);

    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[kLine];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "%02d:%02d:%02d.%03d [%s] %s", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, level, msg);

    std::lock_guard<std::mutex> l(g_lock);
    if (g_file) {
        fputs(line, g_file);
        fputc('\n', g_file);
        fflush(g_file);
    }
}

void write(const char* level, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    write_v(level, fmt, args);
    va_end(args);
}
} // namespace logger
