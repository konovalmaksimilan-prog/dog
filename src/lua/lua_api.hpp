#pragma once
// Lua scripts (the "lua" tab), with the API of the gamesense-style Lua of github.com/Broshan1337/gamesense (client, renderer, gui, cmd,
// buttons, entity, config, cvar, imgui, database, http, globals) plus doliprane's own tables (movement, menu, file) and the game's events.
// Scripts are the .lua files in C:\doliprane_cs2\lua; each loaded script has its own Lua 5.4 state, sandboxed (no os.execute / io / native
// modules; files only inside the lua folder), with a time limit per call so a stuck script cannot freeze the game. docs/LUA.md describes it.
// Everything runs under one lock: the render thread (paint, menu, game events, timers, http results) and the game thread (createmove).

namespace feat {
struct Ctx;
}

namespace luaapi {

// Before init(): another scripts folder (the screenshot tool; never C:\doliprane_cs2 there).
void set_folder(const char* folder);
// Start-up: makes the folder, lists the scripts, loads the ones marked "load on start".
void init();
// Render thread, every frame after the HUD: game events, timers, http results, the "paint" callbacks, the notifications.
void on_paint();
// Render thread, after the menu was drawn, while it is open: the "menu" callbacks (imgui windows).
void on_menu();
// The menu's lua tab.
void draw_page();
// Selects a script in the tab's list by name (the screenshot tool).
void select_script(const char* name);
// Unload: every script's "unload" callbacks, then the states are closed.
void shutdown();

} // namespace luaapi
