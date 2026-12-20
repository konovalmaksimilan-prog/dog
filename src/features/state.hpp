#pragma once
#include "../sdk/vec.hpp"

#include <cstdint>

namespace feat {

constexpr uint32_t kFlOnGround = 1u << 0;
constexpr uint8_t kMoveWalk = 2;
constexpr uint8_t kMoveNoclip = 7;
constexpr uint8_t kMoveObserver = 8;
constexpr uint8_t kMoveLadder = 9;

// Everything the features need to know about the local player at the START of this command (the pawn still holds the
// result of the previous tick's prediction).
struct PawnState {
    bool valid = false;
    uintptr_t pawn = 0;
    uintptr_t ms = 0; // CCSPlayer_MovementServices

    uint32_t flags = 0;
    bool on_ground = false;
    uint8_t move_type = 0;
    float water_level = 0.f;
    int health = 0;

    sdk::Vec3 vel{};    // m_vecAbsVelocity / m_vecAbsOrigin: what every feature uses, smoothed per frame for drawing
    sdk::Vec3 origin{};
    // The tick's own velocity and origin (the networked, predicted ones the movement code moves from). The drawn ones above drift from
    // them by a few u/s and units between commands, more with ping; the edge bug and the jump bug, which work on less than a unit, use these.
    sdk::Vec3 tick_vel{}, tick_origin{};
    bool has_tick = false; // they were read and agree with the drawn ones within reason
    sdk::Vec3 ladder_normal{}; // m_vecLadderNormal (the fast ladder)
    sdk::Vec3 mins{};
    sdk::Vec3 maxs{};
    float speed2d = 0.f;

    float duck_amount = 0.f;
    float duck_speed = 0.f;     // m_flDuckSpeed
    float last_duck_time = 0.f; // m_flLastDuckTime (game time, seconds)
    int last_jump_tick = 0;     // m_nLastJumpTick
    // The movement code's last landing and last jump press (CCSPlayerModernJump: m_nLastLandedTick / m_flLastLandedFrac,
    // m_nLastActualJumpPressTick / m_flLastActualJumpPressFrac): the tick (the command's client_tick numbering) and how far into it.
    // A tick below 0 means none recorded.
    int landed_tick = -1;
    float landed_frac = 0.f;
    int jump_press_tick = -1;
    float jump_press_frac = 0.f;
    bool ducked = false;
    bool ducking = false;
    bool desires_duck = false; // m_bDesiresDuck: the duck button as the movement code last saw it (each change costs 2 duck speed)

    float max_speed = 250.f;
    float surface_friction = 1.f;
    float gravity_scale = 1.f;
    float fall_velocity = 0.f;
    float last_cmd_fwd = 0.f; // forward/left the movement code processed for the previous command
    float last_cmd_left = 0.f;
};

// Server/game rules the physics depends on (cvars, refreshed about once a second, stock defaults if unavailable).
struct Env {
    float gravity = 800.f;
    float accelerate = 5.5f;
    float friction = 5.2f;
    float stop_speed = 80.f;
    float standable_normal = 0.7f;
    float step_size = 18.f;
    // sv_jump_spam_penalty_time: a jump press this soon after the previous one is ignored (default 1/64 s)
    float jump_spam_penalty = 0.015625f;
    float time_between_ducks = 0.4f; // sv_timebetweenducks
    float air_accelerate = 12.f;     // sv_airaccelerate
    float air_max_wishspeed = 30.f;  // sv_air_max_wishspeed
};

bool read_pawn_state(uintptr_t pawn, PawnState& out);

// Walking-style movement the features are written for. Excludes noclip, ladders, observers, "none" and swimming.
bool movement_supported(const PawnState& s);
const Env& env(); // cached, refreshes itself

} // namespace feat
