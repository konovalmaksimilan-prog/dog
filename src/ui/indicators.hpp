#pragma once
// The velocity and the feature indicators under the crosshair (hud tab, "velocity" and "indicators" pages), the port of
// BetterIndicators.lua (@JamesChMi, "stable core v7.11"):
//   velocity    the 2D speed, with the take-off speed in brackets (in the air and for a second after landing); coloured by the 3-colour
//               mode (speeding up / slowing down / steady, decided 32 times a second) or the 2-colour mode (low to high by the speed
//               threshold), faded in with speed (alpha = speed / threshold).
//   indicators  lower-case tags (ps, px, jb, lj, eb, mj, lej, then doliprane's bh, as, ch, qs, fl, mw) that fade in while their feature is
//               live (switched on, key held), in a row or stacked by priority; "detected": a tag turns the detected colour for a moment
//               when its feature hits (edge bug, jump bug, a long / mini / edge jump's take-off...) and throws a burst of
//               square particles.
// Verdana (bold optional) at the text size, shadow or outline. Each is a box on the screen moved like the others (hud.cpp's place_box).
#include <imgui.h>

namespace feat {
struct Hud;
}

namespace ui::indicators {

// The tags, in priority order (the first visible one is the top of the vertical layout); the settings' ind_on / ind_color follow it.
inline constexpr const char* kNames[] = {"jb", "lj", "eb", "mj", "lej", "bh", "as", "ch", "qs", "fl", "mw", "ps"};
inline constexpr int kCount = static_cast<int>(sizeof(kNames) / sizeof(kNames[0]));
// The feature each tag stands for (the menu's rows).
inline constexpr const char* kLabels[] = {"Jump bug",   "Long jump",  "Edge bug",   "Mini jump",   "Edge jump", "Bhop",
                                          "Auto strafe", "Crouch hop", "Quick stop", "Fast ladder", "Moonwalk",  "Pixel surf"};

// The boxes the two are laid out in (the velocity's wide enough for "888 (888)", the indicators' for every switched-on tag).
ImVec2 velocity_size();
ImVec2 indicators_size();
// Render thread, every frame in a match or with the menu open (every switched-on tag then shows, to be placed): the velocity and the
// indicators at the top-left of their boxes.
void draw(ImDrawList* dl, const feat::Hud& h, bool menu_open, ImVec2 velo_at, ImVec2 ind_at);

} // namespace ui::indicators
