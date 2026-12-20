#include "radio_button.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../inventory/inventory.hpp"

#include <Windows.h>

#include <atomic>

namespace ui::radio_button {

namespace {

constexpr const char* kMainMenuSig = "48 83 EC 28 48 8B 05 ? ? ? ? 48 8D 15 ? ? ? ? 48 8B 48 08 48 8B 01 FF 90 78 01 00 00 48 85 C0";
constexpr uintptr_t kRootPanel = 0x8;            // the main menu object's panel (CUIPanel*)
constexpr uintptr_t kFindChildSlot = 0x178 / 8;  // CUIPanel::FindChildTraverse(const char* id) -> CUIPanel*
constexpr uintptr_t kRunScriptSlot = 77;         // CUIEngine::RunScript (its own name string, panorama.dll 1.41.9.0)

std::atomic<bool> g_want{false};
std::atomic<bool> g_clicked{false};
std::atomic<bool> g_hooked{false};
std::atomic<bool> g_disabled{false};
std::atomic<bool> g_present{false};
std::atomic<bool> g_shutting{false}; // the DLL is unloading: the button goes, whatever the setting says

bool in_module(uintptr_t a, const char* name) {
    mem::Module m;
    return mem::get_module(name, m) && m.contains(a);
}

uintptr_t main_menu_panel() {
    static uintptr_t slot = 0;
    static bool scanned = false;
    if (!scanned) {
        scanned = true;
        mem::Module client;
        size_t n = 0;
        if (mem::get_module("client.dll", client)) {
            const uintptr_t at = mem::find_pattern(client, kMainMenuSig, &n);
            if (n == 1)
                slot = mem::rel32(at + 7);
        }
        LOGI("radio button: main menu panel global %s", slot ? "found" : "NOT found (no button in CS2's menu)");
        if (!slot)
            g_disabled = true;
    }
    if (!slot)
        return 0;
    const uintptr_t menu = mem::read_or<uintptr_t>(slot);
    const uintptr_t panel = menu ? mem::read_or<uintptr_t>(menu + kRootPanel) : 0;
    if (!panel || !mem::is_readable(panel))
        return 0;
    const uintptr_t vtable = mem::read_or<uintptr_t>(panel);
    return (in_module(vtable, "panorama.dll") || in_module(vtable, "client.dll")) ? panel : 0;
}

using FindChildFn = uintptr_t(__fastcall*)(uintptr_t panel, const char* id);
using RunScriptFn = void(__fastcall*)(void* engine, uintptr_t panel, const char* script, const char* origin, uint64_t line);

bool find_child_guarded(FindChildFn fn, uintptr_t panel, const char* id, uintptr_t& out) {
    __try {
        out = fn(panel, id);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The child panel with that id anywhere under `panel`, or 0. A fault switches the button off for the session.
uintptr_t find_child(uintptr_t panel, const char* id) {
    const uintptr_t vtable = mem::read_or<uintptr_t>(panel);
    const uintptr_t fn = vtable ? mem::read_or<uintptr_t>(vtable + kFindChildSlot * sizeof(void*)) : 0;
    if (!in_module(fn, "panorama.dll") && !in_module(fn, "client.dll")) {
        LOGW("radio button: the panel's child lookup is not where expected - off");
        g_disabled = true;
        return 0;
    }
    uintptr_t out = 0;
    if (!find_child_guarded(reinterpret_cast<FindChildFn>(fn), panel, id, out)) {
        LOGE("radio button: the panel's child lookup faulted - off for this session");
        g_disabled = true;
        return 0;
    }
    return out;
}

bool run_script_guarded(RunScriptFn fn, void* engine, uintptr_t panel, const char* script) {
    __try {
        fn(engine, panel, script, "", 1ull);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool run_script(void* engine, uintptr_t panel, const char* script) {
    const uintptr_t vtable = mem::read_or<uintptr_t>(reinterpret_cast<uintptr_t>(engine));
    const uintptr_t fn = vtable ? mem::read_or<uintptr_t>(vtable + kRunScriptSlot * sizeof(void*)) : 0;
    if (!in_module(fn, "panorama.dll")) {
        LOGW("radio button: the UI engine's RunScript slot is not in panorama.dll - off");
        g_disabled = true;
        return false;
    }
    if (!run_script_guarded(reinterpret_cast<RunScriptFn>(fn), engine, panel, script)) {
        LOGE("radio button: RunScript faulted - off for this session");
        g_disabled = true;
        return false;
    }
    return true;
}

} // namespace

bool run_in_main_menu(void* engine, const char* script) {
    if (!engine || g_disabled.load())
        return false;
    const uintptr_t root = main_menu_panel();
    return root && run_script(engine, root, script);
}

namespace {

// The game's main thread, every frame (looks ten times a second).
void main_frame(void* engine) {
    if (g_disabled.load() || !engine)
        return;
    static unsigned long long next_look = 0, next_insert = 0;
    static bool said_in = false;
    const unsigned long long now = GetTickCount64();
    if (now < next_look)
        return;
    next_look = now + 100;
    const uintptr_t root = main_menu_panel();
    if (!root)
        return;
    const bool want = g_want.load() && !hooks::unloading();
    const uintptr_t button = find_child(root, "DolipraneRadioButton");
    if (g_disabled.load())
        return;
    if (want && !button && now >= next_insert) {
        next_insert = now + 2000; // the menu may not be built yet: tried again
        run_script(engine, root, kInsertScript);
        if (!said_in && find_child(root, "DolipraneRadioButton")) {
            said_in = true;
            LOGI("radio button: in CS2's main menu, next to quit");
        }
    } else if (!want && button) {
        run_script(engine, root, kRemoveScript);
    }
    if (button && find_child(root, "DolipraneRadioClicked")) {
        run_script(engine, root, kClearClickScript);
        if (want)
            g_clicked = true;
    }
    g_present = button != 0;
}

} // namespace

void tick() {
    const bool want = cfg::get().radio_button && !hooks::unloading() && !g_shutting.load();
    g_want = want;
    if ((want || g_present.load()) && !g_hooked.load() && !g_disabled.load())
        g_hooked = inv::on_main_thread(&main_frame); // tried again each frame until the hook is in
}

bool take_click() { return g_clicked.exchange(false); }

void shutdown() {
    g_shutting = true;
    g_want = false;
    if (!g_hooked.load())
        return;
    for (int i = 0; i < 30 && g_present.load() && !g_disabled.load(); ++i) // the main thread takes it out within a few frames
        Sleep(10);
}

} // namespace ui::radio_button
