// Inventory changer - the detours.
//
//   panorama's per-frame function (vtable)  -> game_tick: the game's main thread, where items may be made and removed
//   Source2Client::FrameStageNotify (vtable) -> the skin changer: equipped items on your weapons, knife, gloves, agent
//   LoadoutAPI.EquipItemInSlot (inline)      -> CS2's own loadout screen and ours stay in step
//   InventoryAPI.DeleteItem (inline)         -> CS2's "Delete" works on our items (Valve does not know them)
//
// Same hook points and order as Lootline's hooks.cpp, on this project's hook helpers (hooks::Scope makes unload wait for threads
// that are still inside a detour). Vtable slots are swapped, not the functions' code, so other tools that hook the same
// functions keep working.
#include "inventory_internal.hpp"

#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/watchdog.hpp"
#include "../visuals/weapon_models.hpp"
#include "../visuals/model_changer.hpp"

#include <Windows.h>

#include <atomic>
#include <cstdlib>

#include "ll/patterns.h"
#include "ll/chadware2/config/config.h"
#include "ll/chadware2/features/skinchanger/skinchanger.h"
#include "ll/chadware2/features/unboxer/game_inventory.h"
#include "ll/chadware2/globals/globals.h"
#include "ll/chadware2/hooks/vmt_hook.h"
#include "ll/chadware2/interfaces/interfaces.h"
#include "ll/chadware2/utils/memory/patternscan/patternscan.h"

namespace inv::detail {
namespace {

constexpr int kFrameNetUpdateEnd = 7;
constexpr int kFrameRenderEnd = 6;
constexpr uint64_t kIdBase = 0x0000700000000000ull;
constexpr int kMaxFaults = 3; // exceptions inside our game-thread work before the module switches itself off

using RunFrameFn = void(__fastcall*)(void*);
using FrameStageNotifyFn = void(__fastcall*)(void*, int);
using LoadoutEquipFn = bool(__fastcall*)(void*, const char*, const char*, const char*);
using DeleteItemFn = void(__fastcall*)(void*, const char*);

RunFrameFn g_run_frame_original = nullptr;
FrameStageNotifyFn g_fsn_original = nullptr;
LoadoutEquipFn g_loadout_original = nullptr;
DeleteItemFn g_delete_original = nullptr;

std::atomic<bool> g_ui_hooked{false};
std::atomic<bool> g_installed{false};
std::atomic<int> g_faults{0};

// Other modules' work on the main thread (the radio's button in CS2's menu), after the inventory's.
using MainThreadFn = void (*)(void*);
std::atomic<MainThreadFn> g_callbacks[8] = {};

bool callback_guarded(MainThreadFn fn, void* engine) {
    __try {
        fn(engine);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The UI engine (panorama's CUIEngine) is found like Lootline does: client.dll's "crate unlock" notification code loads its global.
void** g_engine_slot = nullptr;
void* g_run_frame_function = nullptr;
bool g_ui_scanned = false;

void** vtable_of(void* object) { return object ? *reinterpret_cast<void***>(object) : nullptr; }

// FrameStageNotify's address, even when something else already inline-hooked it (then its first bytes are a jump, so the rest
// of the signature is used).
void* find_frame_stage_notify() {
    if (std::uint8_t* found = M::FindPattern("client.dll", Patterns::FrameStageNotify))
        return found;
    std::uint8_t* tail = M::FindPattern("client.dll", "48 89 5C 24 ? 48 89 6C 24 ? 57 48 83 EC ? 48 8B F9 33 ED 48 8B 89");
    if (tail && (tail[0] == 0xE9 || (tail[0] == 0xFF && tail[1] == 0x25)))
        return tail;
    return nullptr;
}

// ---- guarded calls: an exception in our game-thread work must not take the game down ---------------------------------------
void note_fault(const char* where) {
    const int n = g_faults.fetch_add(1) + 1;
    LOGE("inv: exception in %s (#%d)", where, n);
    if (n >= kMaxFaults) {
        LOGE("inv: too many exceptions - the inventory changer switches itself off");
        stop();
    }
}

bool tick_guarded() {
    __try {
        game_tick();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool skin_pre_guarded(int stage) {
    __try {
        Config::SyncGameSkins();
        if (stage == kFrameNetUpdateEnd) {
            const bool in_game = I::EngineClient && I::EngineClient->connected() && I::EngineClient->in_game();
            g_ctx->local_pawn = in_game ? I::GetLocalPawn() : nullptr;
            SkinChanger::UpdateLiveInfo(g_ctx->local_pawn);
            if (g_ctx->local_pawn)
                SkinChanger::Run();
        }
        if (stage == kFrameRenderEnd)
            SkinChanger::RunAgentChanger(); // agents; it also brings gloves back after a model refresh
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool skin_post_guarded(int stage) {
    __try {
        if (stage == kFrameNetUpdateEnd) {
            SkinChanger::ProcessPendingKeychains();
            const bool in_game = I::EngineClient && I::EngineClient->connected() && I::EngineClient->in_game();
            g_ctx->local_pawn = in_game ? I::GetLocalPawn() : nullptr;
            if (in_game)
                models::frame(); // the custom player model (visuals tab)
            if (in_game)
                weapon_models::frame(); // the custom weapon models (visuals tab)
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---- detours -----------------------------------------------------------------------------------------------------------------
// panorama's frame, on the game's main thread - where the Game Coordinator's answers are handled.
void __fastcall hk_run_frame(void* engine) {
    hooks::Scope scope;
    watchdog::begin(watchdog::kMain, "inventory changer (main thread)");
    if (!hooks::unloading() && !tick_guarded())
        note_fault("the game tick");
    watchdog::stage(watchdog::kMain, "main-thread callbacks (radio button)");
    for (auto& slot : g_callbacks) {
        const MainThreadFn fn = slot.load(std::memory_order_acquire);
        if (fn && !hooks::unloading() && !callback_guarded(fn, engine)) {
            LOGE("main thread: a callback faulted - it is dropped");
            slot.store(nullptr, std::memory_order_release);
        }
    }
    watchdog::end(watchdog::kMain); // the game's own frame is not ours
    if (g_run_frame_original)
        g_run_frame_original(engine);
}

void __fastcall hk_frame_stage_notify(void* instance, int stage) {
    hooks::Scope scope;
    if (!g_fsn_original)
        return;
    if (!hooks::unloading() && !skin_pre_guarded(stage))
        note_fault("the skin changer");
    g_fsn_original(instance, stage);
    if (!hooks::unloading() && !skin_post_guarded(stage))
        note_fault("the skin changer (after the frame)");
}

// The loadout screen equipping something (main thread). CS2 equips it locally either way; our items are then also equipped for
// the skin changer, and one of ours pushed out of its slot comes off.
bool __fastcall hk_loadout_equip(void* api, const char* team, const char* item_id, const char* slot) {
    hooks::Scope scope;
    const bool equipped = g_loadout_original ? g_loadout_original(api, team, item_id, slot) : false;
    if (hooks::unloading() || !enabled())
        return equipped;

    if (equipped) {
        on_loadout_equip(team, item_id, slot);
    } else if (item_id && _strtoui64(item_id, nullptr, 10) >= kIdBase) {
        // CS2 said no - a competitive match locks the loadout. An item of ours only has to look right in the match, so it is
        // equipped anyway and the skin changer puts it on. True: the screen does not show the "Loadout Locked" popup.
        if (force_loadout_equip(team, item_id, slot))
            return true;
        LOGW("inv: loadout: CS2 refused %s in %s (%s) - use Equip in the inventory page", item_id, slot ? slot : "?", team ? team : "?");
    }
    return equipped;
}

// CS2's "Delete" (main thread). Valve does not know our items, so it would do nothing: they are removed here.
void __fastcall hk_delete_item(void* api, const char* item_id) {
    hooks::Scope scope;
    if (!hooks::unloading() && enabled() && on_delete_item(item_id))
        return;
    if (g_delete_original)
        g_delete_original(api, item_id);
}

// ---- resolving the UI engine ----------------------------------------------------------------------------------------------------
void* read_engine() {
    if (!g_engine_slot)
        return nullptr;
    __try {
        return *g_engine_slot;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void** read_vtable(void* engine) {
    if (!engine)
        return nullptr;
    __try {
        return vtable_of(engine);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void scan_ui_engine() {
    g_ui_scanned = true; // one scan: a broken signature stays broken until the game updates
    if (std::uint8_t* p = M::FindPattern("client.dll", Patterns::CrateUnlockNotify)) {
        // 4C 8B 35 rel32: mov r14, [rip+rel32] - the global that holds the UI engine
        g_engine_slot = reinterpret_cast<void**>(p + 0x07 + *reinterpret_cast<const std::int32_t*>(p + 0x03));
    }
    g_run_frame_function = M::FindPattern("panorama.dll", Patterns::UiEngineRunFrame);
    LOGI("inv: UI engine global %s, per-frame function %s", g_engine_slot ? "found" : "NOT found", g_run_frame_function ? "found" : "NOT found");
}

} // namespace

bool ui_hook_installed() { return g_ui_hooked.load(std::memory_order_acquire); }

bool add_main_thread_callback(void (*fn)(void* ui_engine)) {
    bool present = false;
    for (auto& slot : g_callbacks)
        present |= slot.load() == fn;
    for (auto& slot : g_callbacks) {
        MainThreadFn empty = nullptr;
        if (present || slot.compare_exchange_strong(empty, fn))
            break;
    }
    return try_install_ui_hook();
}

bool try_install_ui_hook() {
    if (g_ui_hooked.load())
        return true;
    if (hooks::unloading())
        return false;
    if (!g_ui_scanned)
        scan_ui_engine();
    if (!g_engine_slot || !g_run_frame_function)
        return false;

    void** vtable = read_vtable(read_engine());
    if (!vtable)
        return false; // the engine does not exist yet (the game is still starting): tried again

    const int slot = VmtSlotHook::FindSlot(vtable, g_run_frame_function, 64);
    if (slot < 0) {
        LOGW("inv: the UI engine's per-frame function is not in its vtable");
        return false;
    }
    if (!hooks::hook_vtable_slot(vtable + slot, reinterpret_cast<void*>(&hk_run_frame), reinterpret_cast<void**>(&g_run_frame_original)))
        return false;
    g_ui_hooked = true;
    LOGI("inv: main-thread hook installed (vtable slot %d)", slot);
    set_hooks_state(true, g_fsn_original != nullptr, g_loadout_original != nullptr);
    return true;
}

bool install_hooks() {
    if (g_installed.load())
        return true;

    bool skin_ok = false;
    if (void** vtable = vtable_of(I::Source2Client)) {
        const int slot = VmtSlotHook::FindSlot(vtable, find_frame_stage_notify(), 256);
        if (slot >= 0)
            skin_ok = hooks::hook_vtable_slot(vtable + slot, reinterpret_cast<void*>(&hk_frame_stage_notify),
                                               reinterpret_cast<void**>(&g_fsn_original));
        LOGI("inv: skin changer hook %s (vtable slot %d)", skin_ok ? "installed" : "NOT installed", slot);
    }

    bool loadout_ok = false;
    if (void* target = GameInv::LoadoutEquipFunction())
        loadout_ok = hooks::create_inline(target, reinterpret_cast<void*>(&hk_loadout_equip), reinterpret_cast<void**>(&g_loadout_original));
    LOGI("inv: loadout hook %s", loadout_ok ? "installed (equipping in CS2 works)" : "NOT installed (equip from the inventory page)");

    if (void* target = GameInv::InventoryApiFunction("DeleteItem")) {
        const bool ok = hooks::create_inline(target, reinterpret_cast<void*>(&hk_delete_item), reinterpret_cast<void**>(&g_delete_original));
        LOGI("inv: delete hook %s", ok ? "installed (CS2's Delete removes our items)" : "NOT installed");
    } else {
        LOGI("inv: delete hook NOT installed (remove items from the inventory page)");
    }

    set_hooks_state(g_ui_hooked.load(), skin_ok, loadout_ok); // the main-thread hook may be in already (another feature asked first)
    try_install_ui_hook(); // the engine usually exists already; if not the render thread retries
    g_installed = skin_ok;
    return skin_ok;
}

} // namespace inv::detail
