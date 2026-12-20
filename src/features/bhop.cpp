// The subtick bhop: the planner in bhop_core.hpp (the user's subtick bhop.txt), fed from the game and written back into the command.
#include "bhop.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../input.hpp"

#include <vector>

namespace feat {
namespace {

bhop::Controller g_controller;
bool g_warned_clock = false;

// The command's existing steps as the planner sees them: when, and whether it is a jump button step (those are dropped while the
// planner owns the jump; every other step - other buttons, analog movement, view deltas - is kept as it is).
std::vector<bhop::NativeStep> read_native(const sdk::BaseCmd& base) {
    std::vector<bhop::NativeStep> out;
    const int n = base.subtick_count();
    out.reserve(n > 0 ? static_cast<size_t>(n) : 0);
    for (int i = 0; i < n; ++i) {
        uint8_t* s = base.subtick(i);
        bhop::NativeStep step;
        if (s) {
            const uint32_t bits = *reinterpret_cast<uint32_t*>(s + sdk::layout::kStepHasBits);
            step.when = (bits & sdk::layout::kStepHasWhen) ? *reinterpret_cast<float*>(s + sdk::layout::kStepWhen) : 0.f;
            step.jump = (bits & sdk::layout::kStepHasButton) && *reinterpret_cast<uint64_t*>(s + sdk::layout::kStepButton) == sdk::Buttons::jump;
        }
        out.push_back(step);
    }
    return out;
}

// A time the movement code recorded (tick + fraction), or none when it has not recorded one (a tick below 0). The movement code stamps
// these with the ticks of the commands it ran, so one later than this command's own tick cannot be in the same numbering: it is left
// out rather than allowed to block every press (and logged once).
std::optional<bhop::Time> recorded(int tick, float fraction, std::int64_t now, const char* what) {
    if (tick < 0)
        return std::nullopt;
    if (tick > now) {
        if (!g_warned_clock) {
            g_warned_clock = true;
            LOGW("bhop: the last %s is stamped tick %d, after this command's tick %lld - left out", what, tick, static_cast<long long>(now));
        }
        return std::nullopt;
    }
    return bhop::Time{tick, fraction};
}

} // namespace

void reset_bhop() { g_controller.reset(); }

void run_bhop_with(Ctx& c, const BhopTrace& trace) {
    using sdk::Buttons;
    const Env& e = *c.env;

    // The tick this command runs on, in the numbering the movement code stamps the landing and the jump press with (the jump bug uses
    // the same clock).
    std::int64_t tick = c.base.client_tick();
    if (tick <= 0)
        tick = game::tick_count();
    // The tick's own velocity and origin when they could be read: the drawn ones drift between commands, more with ping.
    const sdk::Vec3 vel = c.s.has_tick ? c.s.tick_vel : c.s.vel;
    const sdk::Vec3 origin = c.s.has_tick ? c.s.tick_origin : c.s.origin;

    bhop::Frame frame;
    frame.command = static_cast<std::uint32_t>(c.cmd.sequence());
    frame.tick = tick;
    frame.readable = c.s.valid && tick > 0;
    frame.enabled = true;                  // checked by the caller
    frame.held = c.holding(Buttons::jump); // what the player is doing, not what earlier features wrote
    frame.movement_allowed = !input::menu_open();
    frame.grounded = c.s.on_ground;
    frame.falling = vel.z < 0.f;
    frame.jump_owned_elsewhere = c.jumpbug_active || c.edgebug_active || c.edgebug_owns_jump;
    frame.penalty = e.jump_spam_penalty;
    frame.actual_press = recorded(c.s.jump_press_tick, c.s.jump_press_frac, tick, "jump press");
    frame.landed = recorded(c.s.landed_tick, c.s.landed_frac, tick, "landing");

    bhop::Motion motion;
    motion.origin = {origin.x, origin.y, origin.z};
    motion.velocity = {vel.x, vel.y, vel.z};
    motion.hull.mins = {c.s.mins.x, c.s.mins.y, c.s.mins.z};
    motion.hull.maxs = {c.s.maxs.x, c.s.maxs.y, c.s.maxs.z};
    motion.gravity = e.gravity;
    motion.gravity_scale = c.s.gravity_scale;
    motion.standable_normal = e.standable_normal;

    const std::vector<bhop::NativeStep> native = read_native(c.base);

    bool owns = false, down = false;
    const auto write = [&](const bhop::Batch& batch) {
        sdk::StepSpec specs[bhop::capacity];
        for (size_t i = 0; i < batch.count; ++i) {
            const bhop::Step& s = batch.steps[i];
            if (s.source >= 0)
                specs[i] = {s.source, s.when, 0, false};
            else
                specs[i] = {-1, s.when, Buttons::jump, s.down};
        }
        if (!sdk::subtick_replace(c.base, specs, batch.count))
            return false;
        // While the planner owns the jump, the button the command ends the tick with is its own: held after its press, up otherwise.
        if (batch.owns_jump)
            set_button(c, Buttons::jump, batch.jump_down);
        owns = batch.owns_jump;
        down = batch.jump_down;
        return true;
    };

    // The controller keeps the last press / first press / follow-up; it only decides on a new command number.
    const bhop::Result result = g_controller.run_with_prediction(frame, motion, std::span<const bhop::NativeStep>(native.data(), native.size()), trace, write);
    if (result == bhop::Result::restore_required) {
        g_controller.reset(); // the command number went backwards (new map / reconnect): start over
        return;
    }
    if (result != bhop::Result::written || !owns)
        return;
    c.bhop_active = true; // the other features keep their hands off the jump button this tick
    if (down) {
        c.jump_this_tick = true;
        c.fired_bhop = true;
    }
}

// Subtick bhop (bhop_core.hpp). Holding jump: on the ground it presses at the start of the tick; falling onto a surface this tick it
// presses just after the predicted touchdown; a landing that did not take off gets the follow-up press. Between presses the jump is up.
void run_bhop(Ctx& c) {
    if (!cfg::active(cfg::get().bhop))
        return;
    if (!game::ok(game::Sig::SubtickStepAlloc) || !game::ok(game::Sig::RepeatedAddAlloc))
        return;

    const BhopTrace trace = [&](const bhop::Vec3& a, const bhop::Vec3& b, const bhop::Hull& h) -> std::optional<bhop::Hit> {
        game::TraceOut t;
        if (!game::trace_hull(c.s.pawn, c.s.ms, sdk::Vec3{a.x, a.y, a.z}, sdk::Vec3{b.x, b.y, b.z}, sdk::Vec3{h.mins.x, h.mins.y, h.mins.z},
                              sdk::Vec3{h.maxs.x, h.maxs.y, h.maxs.z}, t))
            return std::nullopt;
        // The engine trace exposes all-solid; a start inside solid always comes back with fraction 0, which the planner rejects.
        return bhop::Hit{t.fraction, {t.normal.x, t.normal.y, t.normal.z}, t.all_solid, t.all_solid};
    };
    run_bhop_with(c, trace);
}

} // namespace feat
