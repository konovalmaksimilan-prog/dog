#include "state.hpp"

#include "../core/memory.hpp"
#include "../sdk/cvars.hpp"
#include "../sdk/offsets.hpp"

#include <Windows.h>

#include <cmath>

namespace feat {

bool read_pawn_state(uintptr_t pawn, PawnState& s) {
    s = PawnState{};
    if (!pawn)
        return false;

    s.pawn = pawn;
    s.health = mem::read_or<int>(pawn + off::C_BaseEntity_m_iHealth);
    const uint8_t life = mem::read_or<uint8_t>(pawn + off::C_BaseEntity_m_lifeState, 1);
    if (s.health <= 0 || life != 0)
        return false;

    s.ms = mem::read_or<uintptr_t>(pawn + off::C_BasePlayerPawn_m_pMovementServices);
    const uintptr_t node = mem::read_or<uintptr_t>(pawn + off::C_BaseEntity_m_pGameSceneNode);
    if (!s.ms || !node)
        return false;

    s.flags = mem::read_or<uint32_t>(pawn + off::C_BaseEntity_m_fFlags);
    s.on_ground = (s.flags & kFlOnGround) != 0;
    s.move_type = mem::read_or<uint8_t>(pawn + off::C_BaseEntity_m_nActualMoveType);
    s.water_level = mem::read_or<float>(pawn + off::C_BaseEntity_m_flWaterLevel);

    s.vel = mem::read_or<sdk::Vec3>(pawn + off::C_BaseEntity_m_vecAbsVelocity);
    s.origin = mem::read_or<sdk::Vec3>(node + off::CGameSceneNode_m_vecAbsOrigin);
    const uintptr_t col = pawn + off::C_BaseModelEntity_m_Collision;
    s.mins = mem::read_or<sdk::Vec3>(col + off::CCollisionProperty_m_vecMins);
    s.maxs = mem::read_or<sdk::Vec3>(col + off::CCollisionProperty_m_vecMaxs);
    if (!s.vel.finite() || !s.origin.finite() || !s.mins.finite() || !s.maxs.finite())
        return false;
    s.speed2d = s.vel.length2d();
    {
        const uintptr_t v = pawn + off::C_BaseEntity_m_vecVelocity;
        const sdk::Vec3 tv{mem::read_or<float>(v + off::CNetworkVelocityVector_m_vecX), mem::read_or<float>(v + off::CNetworkVelocityVector_m_vecY),
                           mem::read_or<float>(v + off::CNetworkVelocityVector_m_vecZ)};
        const uintptr_t o = node + off::CGameSceneNode_m_vecOrigin;
        sdk::Vec3 to{mem::read_or<float>(o + off::CNetworkOriginCellCoordQuantizedVector_m_vecX), mem::read_or<float>(o + off::CNetworkOriginCellCoordQuantizedVector_m_vecY),
                     mem::read_or<float>(o + off::CNetworkOriginCellCoordQuantizedVector_m_vecZ)};
        // The networked origin is kept inside a 1024-unit cell; the drawn origin is never more than a few units from it, so the cell is
        // the multiple of 1024 that brings the two together.
        const auto uncell = [](float tick, float drawn) { return tick + 1024.f * std::round((drawn - tick) / 1024.f); };
        to = {uncell(to.x, s.origin.x), uncell(to.y, s.origin.y), uncell(to.z, s.origin.z)};
        const bool sane = tv.finite() && to.finite() && (tv - s.vel).length() < 120.f && (to - s.origin).length() < 24.f;
        if (sane) {
            s.tick_vel = tv;
            s.tick_origin = to;
            s.has_tick = true;
        }
    }

    s.duck_amount = mem::read_or<float>(s.ms + off::CCSPlayer_MovementServices_m_flDuckAmount);
    s.ducked = mem::read_or<uint8_t>(s.ms + off::CCSPlayer_MovementServices_m_bDucked) != 0;
    s.ducking = mem::read_or<uint8_t>(s.ms + off::CCSPlayer_MovementServices_m_bDucking) != 0;
    s.desires_duck = mem::read_or<uint8_t>(s.ms + off::CCSPlayer_MovementServices_m_bDesiresDuck) != 0;
    s.duck_speed = mem::read_or<float>(s.ms + off::CCSPlayer_MovementServices_m_flDuckSpeed);
    s.last_duck_time = mem::read_or<float>(s.ms + off::CCSPlayer_MovementServices_m_flLastDuckTime);
    s.last_jump_tick = mem::read_or<int>(s.ms + off::CCSPlayer_MovementServices_m_nLastJumpTick);
    {
        const uintptr_t mj = s.ms + off::CCSPlayer_MovementServices_m_ModernJump; // embedded CCSPlayerModernJump
        s.landed_tick = mem::read_or<int>(mj + off::CCSPlayerModernJump_m_nLastLandedTick, -1);
        s.landed_frac = mem::read_or<float>(mj + off::CCSPlayerModernJump_m_flLastLandedFrac);
        s.jump_press_tick = mem::read_or<int>(mj + off::CCSPlayerModernJump_m_nLastActualJumpPressTick, -1);
        s.jump_press_frac = mem::read_or<float>(mj + off::CCSPlayerModernJump_m_flLastActualJumpPressFrac);
    }

    const float ms_speed = mem::read_or<float>(s.ms + off::CPlayer_MovementServices_m_flMaxspeed, 250.f);
    s.max_speed = (ms_speed > 1.f && ms_speed < 2000.f) ? ms_speed : 250.f;
    s.surface_friction = mem::read_or<float>(s.ms + off::CPlayer_MovementServices_Humanoid_m_flSurfaceFriction, 1.f);
    if (!(s.surface_friction > 0.f && s.surface_friction < 10.f))
        s.surface_friction = 1.f;
    s.gravity_scale = mem::read_or<float>(pawn + off::C_BaseEntity_m_flGravityScale, 1.f);
    if (!(s.gravity_scale > 0.f && s.gravity_scale < 10.f))
        s.gravity_scale = 1.f;
    s.fall_velocity = mem::read_or<float>(s.ms + off::CPlayer_MovementServices_Humanoid_m_flFallVelocity);
    s.last_cmd_fwd = mem::read_or<float>(s.ms + off::CPlayer_MovementServices_m_flCmdForwardMove);
    s.last_cmd_left = mem::read_or<float>(s.ms + off::CPlayer_MovementServices_m_flCmdLeftMove);
    s.ladder_normal = mem::read_or<sdk::Vec3>(s.ms + off::CCSPlayer_MovementServices_m_vecLadderNormal);

    s.valid = true;
    return true;
}

bool movement_supported(const PawnState& s) {
    switch (s.move_type) {
    case 0:           // none
    case kMoveNoclip: // 7
    case 8:           // observer
    case kMoveLadder: // 9
        return false;
    default:
        return !(s.water_level > 0.3f); // also false for NaN
    }
}

const Env& env() {
    static Env e;
    static ULONGLONG next_refresh = 0;
    const ULONGLONG now = GetTickCount64();
    if (now >= next_refresh) {
        next_refresh = now + 1000;
        e.gravity = cvars::get_float("sv_gravity", 800.f);
        e.accelerate = cvars::get_float("sv_accelerate", 5.5f);
        e.friction = cvars::get_float("sv_friction", 5.2f);
        e.stop_speed = cvars::get_float("sv_stopspeed", 80.f);
        e.standable_normal = cvars::get_float("sv_standable_normal", 0.7f);
        e.step_size = cvars::get_float("sv_stepsize", 18.f);
        e.jump_spam_penalty = cvars::get_float("sv_jump_spam_penalty_time", 0.015625f);
        e.time_between_ducks = cvars::get_float("sv_timebetweenducks", 0.4f);
        e.air_accelerate = cvars::get_float("sv_airaccelerate", 12.f);
        e.air_max_wishspeed = cvars::get_float("sv_air_max_wishspeed", 30.f);
    }
    return e;
}

} // namespace feat
