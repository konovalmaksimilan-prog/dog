// The sub-tick auto strafe: the planner in strafe_core.hpp (the user's autostrafe.txt), fed from the game and written back into the
// command as yaw turns.
#include "autostrafe.hpp"

#include "../config.hpp"
#include "../input.hpp"
#include "bhop_core.hpp"

#include <vector>

namespace feat {
namespace {

strafe::Controller g_controller;

// The command's existing steps as the planner replays them: when, and the yaw / forward / side changes they carry (a field without its
// presence bit is no change). Forward / side are turned into "positive = forward / left" like the rest of the pipeline.
std::vector<strafe::NativeStep> read_native(const sdk::BaseCmd& base, float fwd_sign, float left_sign) {
    using namespace sdk::layout;
    std::vector<strafe::NativeStep> out;
    const int n = base.subtick_count();
    out.reserve(n > 0 ? static_cast<size_t>(n) : 0);
    for (int i = 0; i < n; ++i) {
        uint8_t* s = base.subtick(i);
        strafe::NativeStep step;
        if (s) {
            const uint32_t bits = *reinterpret_cast<uint32_t*>(s + kStepHasBits);
            if (bits & kStepHasWhen) step.when = *reinterpret_cast<float*>(s + kStepWhen);
            if (bits & kStepHasYaw) step.yaw_delta = *reinterpret_cast<float*>(s + kStepYawDelta);
            if (bits & kStepHasFwd) step.forward_delta = *reinterpret_cast<float*>(s + kStepFwdDelta) * fwd_sign;
            if (bits & kStepHasLeft) step.left_delta = *reinterpret_cast<float*>(s + kStepLeftDelta) * left_sign;
        }
        out.push_back(step);
    }
    return out;
}

} // namespace

void reset_autostrafe() { g_controller.reset(); }

void run_autostrafe_with(Ctx& c, bool contact_this_tick) {
    using sdk::Buttons;
    const Env& e = *c.env;
    // The tick's own velocity when it could be read: the drawn one drifts between commands, more with ping.
    const sdk::Vec3 vel = c.s.has_tick ? c.s.tick_vel : c.s.vel;

    strafe::Frame frame;
    frame.command = static_cast<std::uint32_t>(c.cmd.sequence());
    frame.readable = c.s.valid && c.base.has_view();
    frame.enabled = true; // checked by the caller
    frame.airborne = !c.s.on_ground;
    frame.movement_allowed = !input::menu_open();
    frame.contact_this_tick = contact_this_tick;
    frame.using_item = c.holding(Buttons::use);
    // Another feature already decided the yaw or holds the movement keys at zero (the edge bug): its tick.
    frame.basis_owned_elsewhere = c.view_written || c.pixelsurf_active || c.edgebug_active;
    frame.velocity = {vel.x, vel.y};
    frame.command_yaw = c.base.view_yaw();
    // Opening axes: what the movement code holds from the previous command (m_flCmdForwardMove / m_flCmdLeftMove); then this command's.
    frame.opening_forward = c.s.last_cmd_fwd * c.fwd_sign;
    frame.opening_left = c.s.last_cmd_left * c.left_sign;
    frame.forward = c.base.forward() * c.fwd_sign;
    frame.left = c.base.left() * c.left_sign;
    frame.air_accelerate = e.air_accelerate;
    frame.speed_bound = c.s.max_speed;
    frame.air_cap = e.air_max_wishspeed;
    frame.friction = c.s.surface_friction;
    frame.interval = sdk::kTickInterval;
    frame.reserved_steps = 0; // it runs last: every other feature's steps are in the command already

    const std::vector<strafe::NativeStep> native = read_native(c.base, c.fwd_sign, c.left_sign);

    size_t turns = 0;
    const auto write = [&](const strafe::Plan& plan) {
        float when[strafe::capacity], yaw[strafe::capacity];
        for (size_t i = 0; i < plan.count; ++i) {
            when[i] = plan.turns[i].when;
            yaw[i] = plan.turns[i].yaw_delta;
        }
        if (!sdk::subtick_append_turns(c.base, when, yaw, plan.count))
            return false;
        turns = plan.count;
        return true;
    };

    // The controller keeps the side it last turned to; it reseeds the velocity on every new command number.
    const strafe::Result result = g_controller.run(frame, std::span<const strafe::NativeStep>(native.data(), native.size()), write);
    if (result == strafe::Result::restore_required) {
        g_controller.reset(); // the command number went backwards (new map / reconnect): start over
        return;
    }
    if (result == strafe::Result::written && turns > 0)
        c.fired_strafe = true;
}

// Auto strafe (strafe_core.hpp). In the air with a movement key held: heading = the camera + the keys; the command's keys and view stay
// as they are, the yaw is turned inside the tick by sub-tick steps (as many as fit) so every slice of the tick accelerates the best way.
void run_autostrafe(Ctx& c) {
    if (!cfg::active(cfg::get().autostrafe))
        return;
    if (!game::ok(game::Sig::SubtickStepAlloc) || !game::ok(game::Sig::RepeatedAddAlloc))
        return;

    // Contact this tick: this tick's motion (its gravity included) sweeps into a surface it can stand on. Without the engine's trace it
    // cannot be known and the tick is strafed.
    bool contact = false;
    if (!c.s.on_ground && game::trace_available()) {
        const sdk::Vec3 vel = c.s.has_tick ? c.s.tick_vel : c.s.vel;
        const sdk::Vec3 origin = c.s.has_tick ? c.s.tick_origin : c.s.origin;
        bhop::Motion m;
        m.origin = {origin.x, origin.y, origin.z};
        m.velocity = {vel.x, vel.y, vel.z};
        m.hull.mins = {c.s.mins.x, c.s.mins.y, c.s.mins.z};
        m.hull.maxs = {c.s.maxs.x, c.s.maxs.y, c.s.maxs.z};
        m.gravity = c.env->gravity;
        m.gravity_scale = c.s.gravity_scale;
        m.standable_normal = c.env->standable_normal;
        const auto trace = [&](const bhop::Vec3& a, const bhop::Vec3& b, const bhop::Hull& h) -> std::optional<bhop::Hit> {
            game::TraceOut t;
            if (!game::trace_hull(c.s.pawn, c.s.ms, sdk::Vec3{a.x, a.y, a.z}, sdk::Vec3{b.x, b.y, b.z}, sdk::Vec3{h.mins.x, h.mins.y, h.mins.z},
                                  sdk::Vec3{h.maxs.x, h.maxs.y, h.maxs.z}, t))
                return std::nullopt;
            return bhop::Hit{t.fraction, {t.normal.x, t.normal.y, t.normal.z}, t.all_solid, t.all_solid};
        };
        contact = bhop::predict_landing(0, m, trace).has_value();
    }
    run_autostrafe_with(c, contact);
}

} // namespace feat
