// The jump styles: mini jump, long jump (botox's, with its adaptive key cancelling), crouch hop.
#include "../config.hpp"
#include "movement.hpp"

#include <cmath>

namespace feat {
namespace {

// long jump: the air phase started with a jump (two ticks of crouch from the takeoff) or off a ledge (two from the first air tick)
bool g_lj_jumped = false;
// adaptive key cancelling: the key the player moves along (picked on the ground), let go from the takeoff until a stop
struct Adaptive {
    bool armed = false;
    uint64_t key = 0;
    int64_t tick = 0;
} g_adaptive;

int64_t now_tick(const Ctx& c) { return c.base.client_tick() > 0 ? c.base.client_tick() : game::tick_count(); }

} // namespace

void run_jump_styles(Ctx& c) {
    auto& S = cfg::get();
    using sdk::Buttons;

    if (c.edgebug_active || c.pixelsurf_active)
        return; // the edge bug / the pixel surf decides the crouch this tick

    const bool user_duck = c.holding(Buttons::duck);
    const bool jumping = c.s.on_ground && (c.cmd.buttons() & Buttons::jump) != 0;

    // Crouch-hop: stay crouched in the air while hopping so the legs are tucked for the whole flight.
    if (cfg::active(S.crouchhop) && c.holding(Buttons::jump) && !user_duck && !c.s.on_ground) {
        set_button(c, Buttons::duck, true);
        c.fired_jumpstyle = true;
    }

    // Mini jump: jump and duck on the same tick, let go of the duck on the first air tick.
    if (cfg::active(S.minijump) && !user_duck) {
        if (jumping) {
            set_button(c, Buttons::duck, true);
            c.fired_jumpstyle = true;
        } else if (!c.s.on_ground && c.ticks_in_air <= 1) {
            set_button(c, Buttons::duck, false);
        }
    }

    // Long jump (botox): the crouch held on the tick the player leaves the ground and the next one (two ticks at 64)
    bool lj_takeoff = false;
    if (cfg::active(S.longjump)) {
        if (c.s.on_ground)
            g_lj_jumped = jumping;
        if (jumping || (!c.s.on_ground && c.ticks_in_air <= (g_lj_jumped ? 1 : 2))) {
            set_button(c, Buttons::duck, true);
            c.fired_jumpstyle = true;
            lj_takeoff = jumping || c.ticks_in_air == 1;
        }
    }

    // Adaptive key cancelling (botox): from the long jump's takeoff, the key the player was moving along is let go (its move axis 0)
    // until they let go of it, land, or the time is up (none ticked: on landing), or the auto strafe takes over
    Adaptive& a = g_adaptive;
    if (!cfg::active(S.longjump) || !S.longjump_adaptive) {
        a.armed = false;
        return;
    }
    const int64_t now = now_tick(c);
    if (!a.armed && c.s.on_ground) {
        a.key = 0;
        const sdk::Vec3& v = c.s.vel;
        if (v.length2d() > 1.f) {
            // view - velocity yaw: 0 forward, 180 back, -90 = moving to the left
            const float rel = sdk::normalize_yaw(c.view_yaw - std::atan2(v.y, v.x) * sdk::kRad2Deg);
            if (std::fabs(rel) <= 45.f)
                a.key = Buttons::forward;
            else if (std::fabs(rel) >= 135.f)
                a.key = Buttons::back;
            else
                a.key = rel < 0.f ? Buttons::moveleft : Buttons::moveright;
        }
    }
    if (!a.armed && lj_takeoff && a.key) {
        a.armed = true;
        a.tick = now;
    }
    if (!a.armed)
        return;
    const bool stop_let_go = S.longjump_stop_let_go, stop_timed = S.longjump_stop_time;
    const bool stop_landed = S.longjump_stop_landed || (!stop_let_go && !stop_timed);
    const bool landed = now > a.tick && c.s.on_ground;
    if (cfg::active(S.autostrafe) || (stop_let_go && !c.holding(a.key)) || (stop_landed && landed) ||
        (stop_timed && now - a.tick >= static_cast<int64_t>(std::lround(S.longjump_adaptive_time / sdk::kTickInterval)))) {
        a.armed = false;
        return;
    }
    float f = c.base.forward() * c.fwd_sign, l = c.base.left() * c.left_sign;
    if (a.key == Buttons::forward || a.key == Buttons::back)
        f = 0.f;
    else
        l = 0.f;
    c.cmd.buttons() &= ~a.key;
    set_move(c, f, l);
}

} // namespace feat
