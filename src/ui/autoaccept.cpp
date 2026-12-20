#include "autoaccept.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../inventory/inventory.hpp"
#include "radio_button.hpp"

#include <Windows.h>

#include <atomic>
#include <cstdint>

namespace ui::autoaccept {
namespace {

constexpr const char* kSessionSig = "48 8B 05 ? ? ? ? 48 85 C0 74 ? 83 B8 A8 00 00 00 03";
constexpr const char* kSetPlayerReadySig = "40 53 48 83 EC ? 48 8B DA 48 8D 15 ? ? ? ? 48 8B CB FF 15";
constexpr uintptr_t kState = 0xA8, kCompleted = 0xA4;
constexpr int kStateFound = 1;
constexpr int kJsDelayFrames = 10;

using SetPlayerReadyFn = char(__fastcall*)(void*, const char*);

std::atomic<bool> g_hooked{false};
bool g_scanned = false, g_usable = false;
uintptr_t g_session_global = 0;
SetPlayerReadyFn g_set_ready = nullptr;
bool g_accepted = false;
int g_js_frames = 0;

void scan() {
    g_scanned = true;
    mem::Module client;
    if (!mem::get_module("client.dll", client)) {
        LOGW("auto accept: client.dll not found - off");
        return;
    }
    size_t n = 0;
    const uintptr_t s = mem::find_pattern(client, kSessionSig, &n);
    if (n == 1)
        g_session_global = mem::rel32(s + 3);
    const uintptr_t r = mem::find_pattern(client, kSetPlayerReadySig, &n);
    if (n == 1)
        g_set_ready = reinterpret_cast<SetPlayerReadyFn>(r);
    g_usable = g_session_global && g_set_ready;
    LOGI("auto accept: session %s, SetPlayerReady %s", g_session_global ? "found" : "NOT found", g_set_ready ? "found" : "NOT found");
}

bool accept_guarded() {
    __try {
        g_set_ready(nullptr, "accept");
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The game's main thread, every frame.
void main_frame(void* engine) {
    if (!cfg::get().autoaccept || hooks::unloading()) {
        g_accepted = false;
        g_js_frames = 0;
        return;
    }
    if (!g_scanned)
        scan();
    if (!g_usable)
        return;
    const uintptr_t session = mem::read_or<uintptr_t>(g_session_global);
    if (!session) {
        g_accepted = false;
        g_js_frames = 0;
        return;
    }
    const uint32_t state = mem::read_or<uint32_t>(session + kState);
    const uint8_t completed = mem::read_or<uint8_t>(session + kCompleted);
    if (state == 0) {
        g_accepted = false;
        g_js_frames = 0;
        return;
    }
    if (state == kStateFound && completed == 1 && !g_accepted) {
        g_accepted = true;
        if (accept_guarded()) {
            LOGI("auto accept: match accepted");
            g_js_frames = kJsDelayFrames; // the popup is drawn by then
        } else {
            LOGE("auto accept: SetPlayerReady faulted - off for this session");
            g_usable = false;
        }
    }
    if (g_js_frames > 0 && --g_js_frames == 0) {
        if (!ui::radio_button::run_in_main_menu(engine, "(function(){try{$.DispatchEvent('MatchAssistedAccept');}catch(e){}})();"))
            LOGW("auto accept: the accept popup could not be told (the match is accepted anyway)");
    }
}

} // namespace

void tick() {
    if (cfg::get().autoaccept && !g_hooked.load() && !hooks::unloading())
        g_hooked = inv::on_main_thread(&main_frame); // tried again each frame until the hook is in
}

} // namespace ui::autoaccept
