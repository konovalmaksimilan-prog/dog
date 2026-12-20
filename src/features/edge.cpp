#include "../config.hpp"
#include "movement.hpp"

#include <algorithm>
#include <cmath>

namespace feat {

// How far out from the origin the four corner rays are cast: 14 units, 13 with the routine's safety on ("14 is just too high sometimes").
float edge_scan_offset() { return cfg::get().edgejump_safety ? 13.f : 14.f; }

// Four rays from `origin` to the corners of a square of half-width `offset`, kDepth units below. True when none of them hits
// anything within 98% of its length, i.e. the whole footprint is hanging over a drop. A ray that could not be traced means
// "can't tell" and answers false: a bad trace must never turn into a jump.
bool edge_scan_over_void(const sdk::Vec3& origin, float offset, const RayFn& ray) {
    constexpr float kDepth = 30.f;
    constexpr float kClear = 0.98f;
    const sdk::Vec3 corners[4] = {
        {origin.x - offset, origin.y - offset, origin.z - kDepth},
        {origin.x - offset, origin.y + offset, origin.z - kDepth},
        {origin.x + offset, origin.y - offset, origin.z - kDepth},
        {origin.x + offset, origin.y + offset, origin.z - kDepth},
    };
    for (const sdk::Vec3& corner : corners) {
        float fraction = 0.f;
        if (!ray(origin, corner, fraction) || !(fraction > kClear))
            return false;
    }
    return true;
}

// Edge jump: jump the moment all four corners of the footprint are over a drop (edge_scan_over_void). This is the routine the
// user supplied (edgejump.txt), ported. It has no speed condition (it also fires when you stand on a lip) and no ground check; the
// ground check is added here, because a jump press in the air does nothing useful and could buffer into the next landing. While the
// subtick bhop owns the jump button it is left to it.
void run_edgejump(Ctx& c) {
    auto& S = cfg::get();
    using sdk::Buttons;

    if (!cfg::active(S.edgejump))
        return;
    if (!c.s.on_ground || c.jump_this_tick || c.bhop_active || (c.cmd.buttons() & Buttons::jump))
        return;
    if (c.s.move_type == kMoveLadder || !game::trace_available())
        return;

    // Rays are zero-size hull sweeps with the same filter / mask the movement code uses.
    const RayFn ray = [&](const sdk::Vec3& from, const sdk::Vec3& to, float& fraction) {
        game::TraceOut t;
        if (!game::trace_hull(c.s.pawn, c.s.ms, from, to, sdk::Vec3{}, sdk::Vec3{}, t))
            return false;
        fraction = t.fraction;
        return true;
    };

    if (!edge_scan_over_void(c.s.origin, edge_scan_offset(), ray))
        return;

    set_button(c, Buttons::jump, true);
    c.jump_this_tick = true;
    c.fired_edgejump = true;
}

} // namespace feat
