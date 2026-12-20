#pragma once
// The spectator list (hud tab, "Spectator list"): the players watching the pawn you see through (dead players whose observer target it
// is; you yourself are left out), in the menu's window look at the right edge of the screen, vertically centred. Read from the entity
// system every frame on the render thread.
struct ImDrawList;

namespace ui::spectators {

void draw(ImDrawList* dl);

} // namespace ui::spectators
