#pragma once
// What the triggerbot (aim.cpp) and the legitbot (legitbot.cpp) share: the weapon, the shot's angles and input
// history entry, the recoil, smokes, flashes, the enemies and their hitboxes. Game thread.
#include "movement.hpp"

#include "../sdk/entities.hpp"

#include <cstdint>
#include <vector>

namespace feat::aim {

struct Weapon {
    uintptr_t ent = 0, vdata = 0;
    int type = 0, bullets = 1, item_def = 0;
    float inaccuracy = 0.f, spread = 0.f, recoil = 0.f;
    bool ready = false; // a bullet in the clip and the next shot allowed by this tick
};

// One command's shooter.
struct Shooter {
    uintptr_t es = 0;
    ents::Local loc;
    int tick_base = 0;
    Weapon w;
    sdk::Vec3 eye{};
    sdk::Vec3 view{};      // the command's view (where the camera is): what aiming moves
    sdk::Vec3 shot_view{}; // the angles of the attack's input history entry (the shot goes out at them)
    sdk::Vec3 punch{};     // the aim punch the shot adds to them
    int tick = 0;          // the shot's tick (the spread seed's)
    int at = -1;           // the attack's input history entry
    int shots = 0;         // shots of the current spray (m_iShotsFired)
    bool on_ground = true, scoped = false, attacking = false;
};

// The lock: true (and aim_allowed() with it) only with -insecure on the command line and no other player but bots.
bool update_lock(uintptr_t es, uintptr_t local_controller);
// The shooter of this command; false when there is no weapon that shoots bullets or nothing could be read.
bool read_shooter(Ctx& c, Shooter& sh);

// The parts of an enemy aimed at and their bones (esp::bone).
enum Part { kHead, kNeck, kChest, kStomach, kPelvis, kLegs, kParts };
int bone_of(Part p, int side = 0); // legs: 0 left, 1 right

struct Enemy {
    uintptr_t pawn = 0;
    int health = 0;
    sdk::Vec3 origin{};
};
void enemies(const Shooter& sh, std::vector<Enemy>& out);
bool is_enemy(const Shooter& sh, uintptr_t pawn);

bool flashed(uintptr_t pawn, int percent);           // the flash's white over the screen at least `percent` of full
bool through_smoke(const sdk::Vec3& a, const sdk::Vec3& b); // the line passes through a smoke that is up

sdk::Vec3 angles_to(const sdk::Vec3& from, const sdk::Vec3& to);
sdk::Vec3 forward(const sdk::Vec3& angles);
sdk::Vec3 normalized(sdk::Vec3 angles); // pitch clamped to +-89, yaw to +-180, no roll
float fov_between(const sdk::Vec3& a, const sdk::Vec3& b);

// The view this command's shots and movement run with: the command's angles, every input history entry, the sub-tick view changes
// dropped; with `camera`, the camera too.
void write_view(Ctx& c, const sdk::Vec3& angles, bool camera);

// Nothing a shot stops at between the eye and `point` (`target` itself and other players aside; the game's shot trace, no player clips).
bool in_sight(Ctx& c, const Shooter& sh, const sdk::Vec3& point, uintptr_t target);

void run_legitbot(Ctx& c, Shooter& sh);
void reset_legitbot();
float legit_fov_now(); // the fov the legitbot works in right now (degrees), 0 when it is off

} // namespace feat::aim
