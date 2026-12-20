#pragma once
// Bomb and radar (world tab, "bomb & radar" page).
//   bomb timer    the planted bomb's panel, in the menu's window look: site, seconds left with the accent bar, the defuse (green when
//                 it ends before the blast, red when it will not)
//   radar reveal  every enemy pawn's m_entitySpottedState.m_bSpotted set each frame, so the game's own radar shows them
//   radar         a radar of our own (a HUD box): you in the middle facing up, enemies / teammates as dots with their facing, the bomb
// Read on the render thread every frame from the entity system (SEH-guarded reads, no engine calls); the bomb entities are looked
// for 4 times a second, by their designer names (planted_c4, weapon_c4).
#include <imgui.h>

struct ImDrawList;

namespace ui::intel {

// Once a frame before drawing: reads the players, the bomb and the view matrix; writes the radar reveal.
void update();
// You are in a match (the entity system has your controller), alive or not.
bool in_match();

// A planted bomb is ticking.
bool bomb_planted();
ImVec2 bomb_panel_size();
// With no bomb planted (menu open, to place the panel) it shows sample values.
void draw_bomb_panel(ImDrawList* dl, ImVec2 pos);

ImVec2 radar_size();
void draw_radar(ImDrawList* dl, ImVec2 pos);

} // namespace ui::intel
