#pragma once
// Custom player model (visuals tab, chams page): the port of celerity's model changer. The models are the .vmdl_c files under the
// game's csgo\characters\models folder (pieces of models left out by name, as celerity does); the one picked is set on your pawn
// (precached, the collision box kept, through the inventory's SetModel) and held there every frame (the game puts its own back on a
// spawn or a model refresh); the inventory's agent changer leaves the model alone meanwhile. The first-person arms get the model's own
// arms ("<name>_arms" beside it or in an "arms" folder) when it has some, else they stay the game's. Switched off, the model and the
// arms the game had are put back, then the inventory's agent if one is picked.
//
//   SetModel          client.dll "40 53 48 83 EC ? 48 8B D9 4C 8B C2 48 8B 0D ? ? ? ? 48 8D 54 24"            (unique on 1.41.9.1)
//   C_CSPlayerPawn::m_hHudModelArms the arms
#include <string>
#include <vector>

namespace models {

struct Model {
    std::string name; // the file's name ("tm_phoenix")
    std::string path; // "characters/models/.../tm_phoenix.vmdl"
    std::string arms; // its first-person arms ("" = none of its own)
};

// The models found (the folder is read the first time it is asked for, and again by rescan()).
const std::vector<Model>& list();
void rescan();

// The game thread, after the frame stage where the network update ends (inventory_hooks.cpp): sets the model while it is wanted.
void frame();

} // namespace models
