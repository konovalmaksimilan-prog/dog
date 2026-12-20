// CS2: inventory changer + subtick bhop.
//
// Loads into cs2.exe, resolves the signatures this cut still uses, hooks CCSGOInput's command stage and the swap chain.
#include "config.hpp"
#include "core/hooks.hpp"
#include "core/log.hpp"
#include "core/memory.hpp"
#include "core/watchdog.hpp"
#include "features/cmd_hook.hpp"
#include "input.hpp"
#include "inventory/inventory.hpp"
#include "sdk/cvars.hpp"
#include "sdk/game.hpp"
#include "sdk/schema.hpp"
#include "ui/overlay.hpp"

#include <Windows.h>

namespace {

HMODULE g_self = nullptr;

bool startup() {
    mem::Module client;
    if (!mem::wait_module("client.dll", client, 120000)) {
        LOGE("client.dll never loaded - is this cs2.exe?");
        return false;
    }
    mem::Module tmp;
    mem::wait_module("engine2.dll", tmp, 30000);
    mem::wait_module("inputsystem.dll", tmp, 30000);
    mem::wait_module("tier0.dll", tmp, 30000);
    Sleep(1500);

    cfg::init_configs();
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

    if (!overlay::init())
        LOGW("overlay unavailable (bhop still runs; edit the config for the bind)");
    return true;
}

DWORD WINAPI worker(LPVOID) {
    logger::init();
    LOGI("---- CS2 bhop + inventory loading (pid %lu) ----", GetCurrentProcessId());

    bool running = false;
    __try {
        running = startup();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOGE("exception during startup");
        running = false;
    }

    if (running) {
        LOGI("running. Menu key: %s", input::key_name(cfg::get().menu_key));
        int panic_key = cfg::get().unload_key;
        bool panic_armed = false;
        while (!overlay::unload_requested()) {
            watchdog::check(GetTickCount64());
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
    // The inventory changer takes its items out while the overlay frame is still running.
    inv::shutdown();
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
