#pragma once
#include "../sdk/vec.hpp"

#include <cstdint>

namespace feat {

constexpr uint32_t kFlOnGround = 1u << 0;
constexpr uint8_t kMoveNoclip = 7;
constexpr uint8_t kMoveLadder = 9;

// What the subtick bhop needs from the local pawn at the START of this command (the pawn still holds the result of the
// previous tick's prediction).
struct PawnState {
    bool valid = false;
    uintptr_t pawn = 0;
    uintptr_t ms = 0; // CCSPlayer_MovementServices

    uint32_t flags = 0;
    bool on_ground = false;
    uint8_t move_type = 0;
    float water_level = 0.f;
    int health = 0;

    sdk::Vec3 vel{};
    sdk::Vec3 origin{};
    // Networked velocity / origin the movement code integrates. The drawn ones drift between commands.
    sdk::Vec3 tick_vel{}, tick_origin{};
    bool has_tick = false;
    sdk::Vec3 mins{};
    sdk::Vec3 maxs{};

    float gravity_scale = 1.f;
    // CCSPlayerModernJump: last landing and last real jump press, in the command's client_tick numbering.
    // A tick below 0 means none recorded.
    int landed_tick = -1;
    float landed_frac = 0.f;
    int jump_press_tick = -1;
    float jump_press_frac = 0.f;
};

// Convars the bhop planner reads. Stock defaults until cvars::init() can see them.
struct Env {
    float gravity = 800.f;
    float standable_normal = 0.7f;
    // sv_jump_spam_penalty_time: a jump press this soon after the previous one is ignored (default 1/64 s).
    float jump_spam_penalty = 0.015625f;
};

bool read_pawn_state(uintptr_t pawn, PawnState& out);

// Walking-style movement. Excludes noclip, ladders, observers, "none" and swimming.
bool movement_supported(const PawnState& s);
const Env& env();

} // namespace feat
