// vesta_bridge.hpp: doliprane's legitbot (features/legitbot.cpp) behind the aim lock.
// The legitbot runs on the command thread, no worker threads.
#include "vesta_bridge.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../features/aim.hpp"

namespace vesta_port {
namespace {

bool g_running = false;

} // namespace

bool start() {
    if (g_running) return true;
    g_running = true;
    LOGI("vesta_port: doliprane legitbot running (aim lock controlled)");
    return true;
}

void stop() {
    if (!g_running) return;
    g_running = false;
    feat::reset_aim();
    LOGI("vesta_port: stopped");
}

bool running() { return g_running; }

void render(ImDrawList* dl) {
    if (!g_running || !feat::aim_allowed()) return;
    (void)dl;
}

void settings_changed() {
    // Config autosave handles persistence
}

} // namespace vesta_port