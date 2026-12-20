#pragma once
// Hit logs (hud tab), celerity's: each of your hits as "hit <name> for <damage> in <hitgroup> (<health> remaining)", in a panel at the
// top left of the screen for 5 seconds (newest on top, at most 8), and / or as a line in the game's chat (only on this PC).
#include <string>

struct ImDrawList;

namespace ui::hitlog {

// Any thread (hitfx.cpp's game event listener): one hit.
void add(const std::string& victim, int damage, const char* hitgroup, int health_left);
// Render thread, every frame.
void draw(ImDrawList* dl);

} // namespace ui::hitlog
