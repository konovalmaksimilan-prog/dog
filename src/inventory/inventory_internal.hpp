#pragma once
// Between inventory.cpp (the item list, equip bookkeeping, game tick) and inventory_hooks.cpp (the detours). Not for the rest
// of the project - that includes inventory.hpp only.
#include "inventory.hpp"

namespace inv::detail {

// ---- inventory.cpp -------------------------------------------------------------------------------------------------------------
// The game's main thread, once per frame (panorama's RunFrame): puts saved items in, creates / removes the queued ones, hands
// CS2's loadout what the menu asked for.
void game_tick();
// LoadoutAPI.EquipItemInSlot ran and CS2 accepted it: mirror it for our items.
void on_loadout_equip(const char* team, const char* item_id, const char* slot);
// CS2 refused it (competitive locks the loadout). True = one of ours, equipped anyway.
bool force_loadout_equip(const char* team, const char* item_id, const char* slot);
// CS2's "Delete" on one of our items. True = ours, removed.
bool on_delete_item(const char* item_id);
bool enabled();
void note(const char* line); // status().last + the log
void set_hooks_state(bool main_thread_hook, bool skin_hook, bool loadout_hook);

// ---- inventory_hooks.cpp ---------------------------------------------------------------------------------------------------------
// All hooks except the main-thread one (the engine does not exist yet when the DLL loads). False = the skin changer cannot run.
bool install_hooks();
// Retried (about every 2 s, render thread) until it returns true.
bool try_install_ui_hook();
bool add_main_thread_callback(void (*fn)(void* ui_engine));
bool ui_hook_installed();

} // namespace inv::detail
