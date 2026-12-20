#pragma once
// The menu's buddy (settings tab): a little pixel creature living on the menu's title bar. It walks about and keeps itself busy: typing
// at its PC (code scrolling on the screen), a coffee, a book, music on its headphones, a handheld game, a nap; it blinks, looks at the
// mouse, hops when the mouse is over it, says something when clicked (wakes up from a nap) or when a feature is switched on. Drawn into
// the menu window's draw list, so it scales with the menu.
#include <imgui.h>

namespace ui::buddy {

extern const char* const kSpeciesNames[];
extern const int kSpeciesCount;

// Inside the menu window (between begin_window and end_window): `win_min` / `win_max` its rectangle in the menu's layout.
void draw(ImDrawList* dl, ImVec2 win_min, ImVec2 win_max);

// Tests / preview: the clock it animates with (seconds) instead of ImGui's, and what it says right now ("" = nothing).
void set_time_for_tests(double t);
// Tests / preview: start doing this now and keep at it (0 idle, 1 walk, 2 computer, 3 coffee, 4 read, 5 music, 6 game, 7 nap).
void set_activity_for_tests(int activity);
const char* saying();

} // namespace ui::buddy
