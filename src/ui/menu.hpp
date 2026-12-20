#pragma once

namespace ui {

// The menu's tabs, in the order of the strip along its bottom.
enum Tab : int { kTabMovement, kTabAim, kTabVisuals, kTabHud, kTabMisc, kTabInventory, kTabLua, kTabSettings, kTabCount };
extern const char* const kTabNames[kTabCount];

// Loads the menu fonts. Must run after ImGui::CreateContext() and BEFORE the renderer backend builds the font atlas.
void init_fonts();
void apply_style();
void draw_hud();
// Discord rich presence: the settings and the game's state handed to the helper thread (about once a second; render thread).
void discord_tick();
// The media player answers the mouse at this point (client pixels) this frame: the window procedure keeps such clicks from the game
// while the game's own cursor is out.
bool media_player_at(int x, int y);
// Returns true when the user pressed "Unload".
bool draw_menu(bool& open);

// The misc tab's radio page, on the next frame the menu is drawn (a click on the radio button in CS2's menu).
void show_radio_page();
// Preview/testing (and Lua's menu.set_tab): selects a tab (Tab) on the next frame.
void preview_select_tab(int index);
// The hud tab's page (0 screen, 1 velocity, 2 indicators; 3 the radio, on the misc tab) the next time it is drawn (the screenshot tool).
void preview_select_hud_page(int page);

} // namespace ui
