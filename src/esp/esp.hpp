#pragma once
// The ESP (visuals tab): the port of celerity's (features/visuals/esp, visuals_shared), on our own entity readers (ents::), schema
// offsets (off::, validated against the game at startup) and ImGui drawing.
//
//   players   enemies and teammates apart: corner box, name, weapon (icon / text), health (bar / gradient / number, the bar eases
//             down), skeleton, and for enemies the ammo (bar / gradient / number) and the flags (distance, cash, armour, scoped,
//             bomb). Small text is celerity's 5x5 pixel font, outlined; the weapon icons are its icon font.
//   world     grenades (icon, name, distance, the time left), the path each one flew, where the one in your hand lands, the bomb
//             (planted or on the ground) and dropped weapons (icon, name, ammo, distance, glow), smokes coloured by team.
//             celerity lists these options without drawing them; here they are made with the same look.
//
// Read on the render thread every frame (SEH-guarded reads, no engine calls); the landing point of the grenade in your hand is
// simulated on the game thread (it traces), in trajectory_tick().
#include "../config.hpp"
#include "../sdk/vec.hpp"

#include <cstdint>
#include <vector>

struct ImDrawList;

namespace esp {

// Bone ids used by the skeleton (the game's bone ids).
namespace bone {
constexpr int pelvis = 1, spine_1 = 2, spine_2 = 3, spine_3 = 4, neck = 6, head = 7, left_shoulder = 9, left_elbow = 10,
              left_hand = 11, right_shoulder = 13, right_elbow = 14, right_hand = 15, left_hip = 17, left_knee = 18,
              left_foot = 19, right_hip = 20, right_knee = 21, right_foot = 22, chest = 23;
constexpr int count = 24;
} // namespace bone

struct Player {
    int index = 0;         // the controller's entity index (the health bar's easing is kept per index)
    sdk::Vec3 pos{};       // feet (abs origin)
    float height = 72.f;   // the collision box's height
    int health = 0, team = 0, armor = 0, money = -1;
    bool enemy = true, scoped = false, helmet = false, has_c4 = false;
    char name[64] = {};
    char weapon[32] = {}; // the weapon's key, lower case without "weapon_" ("ak47", "m4a1_silencer")
    int clip = -1, max_clip = 0;
    sdk::Vec3 bones[bone::count] = {};
    bool has_bone[bone::count] = {};
};

enum class PropKind { grenade, bomb, drop };

struct Prop {
    uintptr_t entity = 0;
    sdk::Vec3 pos{};
    PropKind kind = PropKind::drop;
    char key[32] = {};      // icon / name key: "hegrenade", "smokegrenade", "molotov", "c4", "ak47"...
    float dist_m = 0.f;     // from you
    float time_left = -1.f; // seconds (grenades: fuse / smoke / fire; the planted bomb), -1 none
    float time_total = 0.f;
    bool planted = false;   // the bomb: planted (else lying on the ground)
    char site = 0;          // the planted bomb's site: 'A' / 'B'
    int clip = -1, max_clip = 0; // dropped weapons
};

struct Frame {
    bool match = false;
    sdk::Vec3 me{};
    int my_team = 0;
    float m[16] = {};
    bool have_matrix = false;
    std::vector<Player> players;
    std::vector<Prop> props;
};

// Fills a frame from game memory (render thread). Always safe to call.
void collect(Frame& f);
// The game's world-to-screen matrix (render thread); false when it cannot be read.
bool view_matrix(float out[16]);
// Draws the frame with the current config. Safe to call with an empty frame.
void draw_frame(ImDrawList* dl, const Frame& f);
// Render-thread entry point, called once per frame from the HUD: collects and draws when any ESP option is on, keeps the smokes'
// colour.
void draw();

// Game thread, every command (movement.cpp): while the pin of the grenade in your hand is pulled, where it would fly.
void trajectory_tick(uintptr_t pawn);

// The visuals tab's preview (preview.cpp): the ESP of `c` over the model's picture, a square of `side` at `img` (celerity's layout),
// and its pixel-font message line.
void draw_preview(ImDrawList* dl, float img_x, float img_y, float side, const cfg::EspPlayers& c, bool enemy);
void preview_message(ImDrawList* dl, float x0, float y0, float x1, float y1, const char* text);

// Bone world position out of the model state's bone array; false when unreadable.
bool bone_pos(uintptr_t pawn, int id, sdk::Vec3& out);

// The chams materials, in the menu's order (chams.cpp).
inline constexpr const char* kChamsMaterials[] = {"metallic", "matte", "flat", "bloom", "outlines", "glow", "pearl", "galaxy",
                                                  "electric", "fire", "hologram", "rainbow", "glitter", "ghost", "plasma"};
inline constexpr int kChamsMaterialCount = 15;

// Chams (chams.cpp) and glow (glow.cpp): hook the first time an option is on. Render thread, every frame.
void chams_tick();
void glow_tick();
// Game thread (cmd_hook.cpp, every command): makes the chams materials once they are wanted.
void chams_game_tick();

} // namespace esp
