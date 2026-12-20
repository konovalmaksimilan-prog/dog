#include "watchdog.hpp"

#include "log.hpp"

#include <Windows.h>

#include <atomic>
#include <cstdio>

namespace watchdog {
namespace {

const char* const kNames[kThreads] = {"render", "main"};

struct Spot {
    std::atomic<unsigned long long> since{0}; // when the current frame of ours began (0 = not in our code)
    std::atomic<const char*> stage{nullptr};
    unsigned long long reported = 0; // the frame (its `since`) already reported as stuck; the loader's loop only
    const char* reported_stage = nullptr;
};
Spot g_spots[kThreads];
char g_last[192] = "";

} // namespace

void begin(Thread t, const char* s) {
    g_spots[t].stage.store(s, std::memory_order_relaxed);
    g_spots[t].since.store(GetTickCount64(), std::memory_order_release);
}

void stage(Thread t, const char* s) { g_spots[t].stage.store(s, std::memory_order_release); }

void end(Thread t) { g_spots[t].since.store(0, std::memory_order_release); }

void check(unsigned long long now_ms) {
    for (int i = 0; i < kThreads; ++i) {
        Spot& sp = g_spots[i];
        const unsigned long long since = sp.since.load(std::memory_order_acquire);
        if (sp.reported && since != sp.reported) { // the stuck frame ended (or a new one began): it came back
            std::snprintf(g_last, sizeof(g_last), "watchdog: the %s thread came back after %.1f s at \"%s\"", kNames[i],
                          static_cast<double>(now_ms - sp.reported) / 1000.0, sp.reported_stage ? sp.reported_stage : "?");
            LOGW("%s", g_last);
            sp.reported = 0;
        }
        if (since && !sp.reported && now_ms > since && now_ms - since > kStuckMs) {
            sp.reported = since;
            sp.reported_stage = sp.stage.load(std::memory_order_acquire);
            std::snprintf(g_last, sizeof(g_last), "watchdog: the %s thread has been in doliprane's code for %.1f s, at \"%s\"", kNames[i],
                          static_cast<double>(now_ms - since) / 1000.0, sp.reported_stage ? sp.reported_stage : "?");
            LOGW("%s", g_last);
        }
    }
}

const char* last_report_for_tests() { return g_last; }

} // namespace watchdog
