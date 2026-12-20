#pragma once
// The grenade helper (visuals tab, world page): smoke / flash / molotov / HE lineups for the map being played.
//   built in    ReneRebsdorf/CS2-annotations (MIT; third_party\cs2_annotations, packed into nade_data.inc by tools\make_nade_data.py):
//               429 lineups on ancient, anubis, dust2, inferno, mirage, nuke, overpass, train, vertigo - where to stand, where to aim
//               (the point and the angles), where it lands, jump throw or not, and its own hint text
//   the player's own   C:\doliprane_cs2\grenades.txt, one a line ("map|type|jump|stand x y z|aim pitch yaw|title"), saved from the menu
//               where the player stands, with the view and the grenade in hand; any map
// The map: the last game_newmap's (sdk/game_events), else engine2's GetLevelNameShort (engine2.dll "48 83 EC ? E8 ? ? ? ? 84 C0 74 ? 48 8D 05
// ... 48 8B 0D", cspatterns.dev's GETLEVELNAMESHORT, unique on 1.41.9.2).
#include "../sdk/vec.hpp"

#include <string>
#include <vector>

namespace nades {

enum Type { kSmoke = 0, kFlash = 1, kMolotov = 2, kHe = 3 };
inline constexpr const char* kTypeNames[] = {"smoke", "flash", "molotov", "he"};

struct Spot {
    int type = 0;
    bool jump = false;
    sdk::Vec3 stand{};       // where the feet go
    sdk::Vec3 aim{};         // a point the crosshair goes on
    float pitch = 0.f, yaw = 0.f;
    sdk::Vec3 land{};        // where it lands
    bool has_land = false;
    std::string title, desc;
    bool mine = false;       // the player's own (grenades.txt)
};

// The map being played ("" none / not known yet).
std::string map();
// The lineups of the map being played (copied; the list is rebuilt when the map changes or one is saved / removed).
void current(std::vector<Spot>& out);
// The grenade a weapon's designer name is (-1 none): weapon_smokegrenade, weapon_flashbang, weapon_molotov / weapon_incgrenade, weapon_hegrenade.
int type_of(const char* designer);
// Saves a lineup for this map: the feet at `stand`, the view (pitch, yaw) from `eye`, the grenade `type`, jump throw or not. `message`
// says what was done.
bool save(const sdk::Vec3& stand, const sdk::Vec3& eye, float pitch, float yaw, int type, bool jump, std::string& message);
// Removes the player's own lineup nearest `at` (within 64 units).
bool remove_near(const sdk::Vec3& at, std::string& message);
// The local player, alive: the feet, the eyes, the grenade in hand (-1 none). False when not in a match or dead.
bool local(sdk::Vec3& feet, sdk::Vec3& eye, int& held);

} // namespace nades
