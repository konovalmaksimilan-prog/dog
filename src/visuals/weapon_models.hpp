#pragma once
// Custom weapon models (inventory tab, "models" page: the weapons on the left, their models by name on the right): the port of the
// user's "weapon models.lua". The models are the .vmdl_c files under the game's csgo\weapons and csgo\phase2\weapons folders (32 KB or more; holster / _phys / animgraph / hitbox / _shadow pieces left out),
// each labelled with the weapon its skeleton (else its path) names (the script's rules: "ak47" AK-47 ...). The weapon in hand goes by its
// item definition (CS2's designer name is the base weapon's for some: a USP-S can read "weapon_hkp2000"). The knives are one weapon:
// whatever knife is in hand takes the knife model, and is turned into the kind the model is made for (karambit, butterfly...: its
// animations fit the model) through the inventory changer's knife code. A model picked for a kind of weapon is kept for it (the
// "weapons.models" setting: "ak47=weapons/.../x.vmdl;knife=..."), and set on the held weapon whenever it is out, on the game thread
// after the network update (precached, then the game's SetModel: client.dll "40 53 48 83 EC ? 48 8B D9 4C 8B C2 48 8B 0D ? ? ? ? 48 8D
// 54 24", the script's SIG_MODEL, through the inventory's model setter). Taken off (or switched off), the weapon gets the model it had
// back (a knife: its kind, model and finish too). A model that comes back as the error model is not tried again.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace weapon_models {

struct Model {
    std::string name;    // the file's name
    std::string skin;    // its name as shown: the file's name without the weapon's and the usual prefixes
                         // ("v_rif_ak47_fire_serpent" -> "fire serpent"; a file named by number: its material folder's name)
    std::string path;    // "weapons/.../x.vmdl"
    std::string gun;     // the label ("AK-47", "Knife", "?" when nothing names one)
    std::string key;     // the keyword ("ak47", "knife"; "" none)
    std::string kind;    // a knife's kind ("Karambit"; "" any other weapon, or a knife of no known kind)
    uint16_t knife = 0;  // that kind's item definition (507), 0 none
    std::string pack;    // the folder the pack put it in ("aur1c", "exg"; "" none)
    std::string variant; // "view" / "world" (files named v_ / w_), "" neither
};

// The models found (the folders are read the first time, and again by rescan()).
const std::vector<Model>& list();
void rescan();

// Every kind of weapon (keywords, in the buy menu's order; then any other the models name, "" = the models nothing named last), a keyword's label
// and its picture (the game's art, as ui::icons names it: "econ/weapons/base_weapons/weapon_ak47"; "" none).
std::vector<std::string> weapons();
std::string label_of(const std::string& key);
std::string icon_of(const std::string& key);

// The weapon in hand as the game thread last saw it: its keyword ("" none) and label.
std::string held_key();
std::string held_label();

// The model kept for a keyword ("" none) / set it ("" takes it off). The setting's text is rewritten.
std::string model_for(const std::string& key);
void set_model_for(const std::string& key, const std::string& path);
// The screenshot tool: the csgo folder scanned (else the one client.dll was loaded from).
void set_root_for_tests(const std::string& csgo_folder);

// The game thread, after the network update (inventory_hooks.cpp, after the player model): the held weapon's model.
void frame();

// What frame() reads off the weapon in hand and the game calls it makes on it (the tests pass their own).
struct Held {
    uint32_t handle = 0;     // its entity handle (0: none in hand)
    uint16_t definition = 0; // its item definition (61 the USP-S...), 0 unread
    std::string designer;    // its designer name
};
struct Engine {
    std::function<std::string()> model;                                    // its model now
    std::function<bool(const char* path)> set_model;                       // the game's SetModel
    std::function<std::string(uint16_t kind, const std::string& path)> knife; // inv::custom_knife on it
};
void frame_with(const Held& held, const Engine& engine);
void reset_for_tests();

} // namespace weapon_models
