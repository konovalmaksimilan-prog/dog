#pragma once

namespace ui {

enum Tab : int { kTabMovement, kTabInventory, kTabSettings, kTabCount };
extern const char* const kTabNames[kTabCount];

void init_fonts();
void apply_style();
// Returns true when the user pressed "Unload".
bool draw_menu(bool& open);

} // namespace ui
