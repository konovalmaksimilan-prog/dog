#include "chat.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../features/movement.hpp"
#include "../inventory/inventory.hpp"
#include "skin.hpp"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>

namespace ui::chat {
namespace {

constexpr const char* kFindHudElementSig = "E8 ? ? ? ? 48 8B C8 B8";
constexpr const char* kSendMessageSig = "E8 ? ? ? ? 33 D2 48 8D 4D ? FF 15 ? ? ? ? 4C 39 65";
constexpr uintptr_t kChatFromVoiceStatus = 0x20;
constexpr size_t kMaxQueued = 8;

using FindHudElementFn = void* (*)(const char* name);
using SendMessageFn = void* (*)(void* chat, const char* text, unsigned int target, uint64_t* flags);

std::atomic<FindHudElementFn> g_find{nullptr};
std::atomic<SendMessageFn> g_send{nullptr};
std::atomic<bool> g_resolved{false};
std::atomic<bool> g_hooked{false};
std::atomic<bool> g_broken{false};

std::mutex g_lock;
std::deque<std::string> g_queue;

bool g_seen = false;
unsigned g_last_edgebug = 0, g_last_pixelsurf = 0;

// The call target of the one E8 that `pattern` starts with (0 unless it matches exactly once).
uintptr_t call_target(const mem::Module& m, const char* pattern, const char* what) {
    size_t n = 0;
    const uintptr_t at = mem::find_pattern(m, pattern, &n);
    if (!at || n != 1) {
        LOGW("chat: %s %s", what, n ? "matched more than once" : "was not found");
        return 0;
    }
    return mem::rel32(at + 1);
}

void resolve() {
    if (g_resolved.exchange(true))
        return;
    mem::Module client;
    if (!mem::get_module("client.dll", client)) {
        g_broken = true;
        return;
    }
    g_find = reinterpret_cast<FindHudElementFn>(call_target(client, kFindHudElementSig, "FindHudElement"));
    g_send = reinterpret_cast<SendMessageFn>(call_target(client, kSendMessageSig, "the chat's print"));
    if (!g_find.load() || !g_send.load()) {
        g_broken = true;
        LOGW("chat: the chat lines are unavailable");
        return;
    }
    LOGI("chat: ready");
}

// No C++ objects in here: it is guarded as a whole.
bool send_native(FindHudElementFn find, SendMessageFn send, const char* text) {
    __try {
        const uintptr_t element = reinterpret_cast<uintptr_t>(find("CCSGO_HudVoiceStatus"));
        if (!element || element == kChatFromVoiceStatus)
            return true; // no chat right now (the main menu): the line is dropped
        uint64_t flags = 1;
        send(reinterpret_cast<void*>(element - kChatFromVoiceStatus), text, 0xFFFFFFFFu, &flags);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The game's main thread, once a frame.
void main_frame(void*) {
    if (g_broken.load() || hooks::unloading())
        return;
    std::deque<std::string> lines;
    {
        std::lock_guard<std::mutex> l(g_lock);
        lines.swap(g_queue);
    }
    if (lines.empty())
        return;
    const FindHudElementFn find = g_find.load();
    const SendMessageFn send = g_send.load();
    if (!find || !send)
        return;
    for (const std::string& line : lines) {
        if (!send_native(find, send, line.c_str())) {
            g_broken = true;
            LOGE("chat: the chat's print faulted - the chat lines are off");
            return;
        }
    }
}

// Panorama markup: `text` in the colour.
std::string colored(unsigned r, unsigned g, unsigned b, const char* text) {
    char head[32];
    snprintf(head, sizeof(head), "<font color=\"#%02X%02X%02X\">", r & 0xFF, g & 0xFF, b & 0xFF);
    return std::string(head) + text + "</font>";
}

void post(const char* what, const char* detail) {
    std::string line = prefixed(std::string(what) + " (" + detail + ")");
    std::lock_guard<std::mutex> l(g_lock);
    if (g_queue.size() < kMaxQueued)
        g_queue.push_back(std::move(line));
}

} // namespace

std::string prefixed(const std::string& text) {
    return colored(170, 174, 190, "doliprane") + colored(140, 140, 146, " >> ") + colored(228, 228, 228, text.c_str());
}

void print(const std::string& text) {
    std::lock_guard<std::mutex> l(g_lock);
    if (g_queue.size() < kMaxQueued)
        g_queue.push_back(text);
}

void tick() {
    const auto& S = cfg::get();
    const feat::Hud h = feat::hud_snapshot();
    if (!g_seen) { // the counts so far are not news
        g_seen = true;
        g_last_edgebug = h.edgebug_count;
        g_last_pixelsurf = h.pixelsurf_count;
    }
    const bool edgebug = h.edgebug_count != g_last_edgebug;
    g_last_edgebug = h.edgebug_count;
    const bool pixelsurf = h.pixelsurf_count != g_last_pixelsurf;
    g_last_pixelsurf = h.pixelsurf_count;

    bool queued = false;
    {
        std::lock_guard<std::mutex> l(g_lock);
        queued = !g_queue.empty();
    }
    const bool want = (S.chat_edgebug || S.chat_pixelsurf || queued) && !hooks::unloading();
    if (!want || g_broken.load())
        return;
    resolve();
    if (g_broken.load())
        return;
    if (!g_hooked.load())
        g_hooked = inv::on_main_thread(&main_frame); // tried again each frame until the hook is in
    char detail[32];
    if (edgebug && S.chat_edgebug) {
        snprintf(detail, sizeof(detail), "%d u/s", static_cast<int>(std::lround(h.edgebug_speed)));
        post("edge bug", detail);
    }
    if (pixelsurf && S.chat_pixelsurf) {
        snprintf(detail, sizeof(detail), "%d u/s", static_cast<int>(std::lround(h.pixelsurf_speed)));
        post("pixel surf", detail);
    }
}

} // namespace ui::chat
