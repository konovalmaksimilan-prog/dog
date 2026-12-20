#pragma once

namespace overlay {

// Hooks IDXGISwapChain::Present/ResizeBuffers (addresses taken from a throw-away swap chain) and the game window's
// WndProc. Safe to call once, after the game's renderer exists.
bool init();

// Unload is two-phase so nothing is torn down while the game thread may still be inside our code:
//   begin_shutdown()  restores the window procedure and closes the menu (call BEFORE hooks::shutdown())
//   shutdown()        releases ImGui / D3D objects                       (call AFTER  hooks::shutdown())
void begin_shutdown();
void shutdown();

bool menu_open();
void set_menu_open(bool open);

// True once the user pressed "Unload" in the menu.
bool unload_requested();

} // namespace overlay
