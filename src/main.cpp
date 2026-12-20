// CS2 movement assistant - entry point.
//
// Loads into cs2.exe, resolves everything from the installed game build (signatures + schema), hooks the command stage
// of CCSGOInput and the swap chain, and unloads cleanly from the menu.
#include "config.hpp"
#include "core/hooks.hpp"
#include "core/log.hpp"
#include "core/memory.hpp"
#include "core/watchdog.hpp"
#include "features/cmd_hook.hpp"
#include "input.hpp"
#include "inventory/inventory.hpp"
#include "preview/preview.hpp"
#include "sdk/cvars.hpp"
#include "sdk/game.hpp"
#include "sdk/schema.hpp"
#include "visuals/visuals.hpp"
#include "ui/overlay.hpp"
#include "lua/lua_api.hpp"
#include "ui/namechanger.hpp"
#include "sdk/game_events.hpp"
#include "features/hitfx.hpp"
#include "ui/radio_button.hpp"
#include "vesta/vesta_bridge.hpp"
#include "ui/clantag.hpp"

#include <Windows.h>

namespace {

HMODULE g_self = nullptr;

bool startup() {
    mem::Module client;
    if (!mem::wait_module("client.dll", client, 120000)) {
        LOGE("client.dll never loaded - is this cs2.exe?");
        return false;
    }
    // The renderer and input system come up around the same time; give them a moment.
    mem::Module tmp;
    mem::wait_module("engine2.dll", tmp, 30000);
    mem::wait_module("inputsystem.dll", tmp, 30000);
    mem::wait_module("tier0.dll", tmp, 30000);
    Sleep(1500);

    cfg::init_configs(); // the named configs: which one is in use (the old config.txt becomes "default" the first time)
    cfg::load();

    if (!game::init()) {
        LOGE("signature resolution failed - the game build changed. Run tools/verify_sigs.py to see which one.");
        return false;
    }
    schema::validate();
    cvars::init();

    if (!hooks::init())
        return false;
    if (!cmdhook::install())
        return false;
    game_events::init(); // the game's events for the Lua scripts (optional: logged when it fails)
    hitfx::init();       // kill effects and hit sounds listen to them

    if (!overlay::init())
        LOGW("overlay unavailable (movement still works; use config.txt for settings)");
    luaapi::init(); // the scripts marked "load on start"
    if (!preview::init())
        LOGW("agent preview unavailable (the ESP still works; the visuals tab says why)");
    vesta_port::start(); // the aim tab: vesta's aimbot / triggerbot (logged when it cannot start; the rest runs without it)
    return true;
}

DWORD WINAPI worker(LPVOID) {
    logger::init();
    LOGI("---- CS2 movement loading (pid %lu) ----", GetCurrentProcessId());

    bool running = false;
    __try {
        running = startup();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOGE("exception during startup");
        running = false;
    }

    if (running) {
        LOGI("running. Menu key: %s", input::key_name(cfg::get().menu_key));
        // the panic key: a press of it (not the one that bound it: armed once it has been up)
        int panic_key = cfg::get().unload_key;
        bool panic_armed = false;
        while (!overlay::unload_requested()) {
            watchdog::check(GetTickCount64()); // a game thread stuck in our code shows in the log
            const int key = cfg::get().unload_key;
            if (key != panic_key) {
                panic_key = key;
                panic_armed = false;
            }
            const bool down = key && (GetAsyncKeyState(key) & 0x8000) != 0;
            if (!down)
                panic_armed = key != 0;
            else if (panic_armed && GetForegroundWindow() == input::game_window())
                break;
            Sleep(50);
        }
    }

    LOGI("unloading");
    vesta_port::stop(); // its workers first: they read the game and press buttons
    // First: the visuals preview takes its panel out of the game (on the main thread, still hooked), then the
    // inventory changer takes its items out and tells the skin changer to stand down. Both need the overlay's
    // frame still running, so they go before either is torn down.
    preview::shutdown();
    inv::shutdown();
    ui::radio_button::shutdown(); // takes its button out of CS2's main menu (on the main thread, still hooked)
    ui::namechanger::shutdown();  // your own name back (clan tag, kept name; on the main thread, still hooked), then the setinfo byte
    luaapi::shutdown();           // the scripts' unload callbacks, while the hooks are still in
    visuals::shutdown(); // the weather effect leaves the game on the game thread's next tick, so the command hook must still be in
    overlay::begin_shutdown();
    hooks::shutdown();
    overlay::shutdown();
    if (running)
        cfg::save();
    logger::shutdown();
    FreeLibraryAndExitThread(g_self, 0);
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = module;
        DisableThreadLibraryCalls(module);
        HANDLE t = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
        if (t)
            CloseHandle(t);
    }
    return TRUE;
}
