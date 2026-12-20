#pragma once
#include <Windows.h>

// Keyboard/mouse state for binds, read with GetAsyncKeyState but only while the game window has focus.
namespace input {

// Finds the game window (class SDL_app), caches the handle.
HWND game_window();
void set_game_window(HWND w);

// The overlay tells the input layer when the menu is open so binds go quiet while the player is clicking around.
void set_menu_open(bool open);
bool menu_open();
// The game's own cursor is out (its main menu, the Escape menu: not in relative mouse mode) while our menu is closed, and the game has
// focus: the media player's buttons answer the mouse then too. Set by the overlay every frame.
void set_game_cursor(bool free);
bool game_cursor();

// Call once per game tick (from the command hook). Takes a keyboard snapshot for binds.
void update(bool menu_open);

bool down(int vk);
bool pressed(int vk); // went down since the previous update()

const char* key_name(int vk);

// Key capture for the menu: begin() ignores keys that are already held; poll() returns 0 (nothing yet),
// -1 (Escape = cancel) or the virtual-key code of the first newly pressed key.
void capture_begin();
int capture_poll();

} // namespace input
