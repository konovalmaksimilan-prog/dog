// The "classic" edge bug, strafe.one's (strafe_one.hpp), with two more ways to find one:
//   the crouch changed later   the two whole falls (keys up, the crouch held or not) find nothing: from every tick of each, the crouch
//                              switched there (crouching, or standing up) and the next 3 ticks looked at; the earliest that edge bugs is
//                              taken (the game's own rules on when a crouch can change are in the copy of its movement)
//   a plan that drifts         while one is held, the real origin is checked against the planned path each tick; 2 units off, the plan is
//                              dropped and looked for again from there
#include "strafe_one.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../sdk/subtick.hpp"
#include "edgebug_sim.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace feat {
namespace {

// the reverse's constants
constexpr float kSlipLow = -8.293333f;  // 0xC104B17E
constexpr float kSlipHigh = -5.628950f; // 0xC0B4205C
constexpr int kMaxRadius = 128;         // dword_9C4BE8 (64): ticks looked ahead, here the "ticks" setting

constexpr float kStandHeight = 72.f;
constexpr float kCrouchHeight = 54.f;
constexpr int kTraceBudget = 1200;     // the two whole falls
constexpr int kSwitchBudget = 1600;    // the crouch switched along them
constexpr int kSwitchLook = 3;         // ticks looked at after a switch
constexpr float kDriftDrop = 2.f;      // the plan dropped when the real origin is this far off its path

bool in_window(float vz) { return vz < 0.f && vz >= kSlipLow && vz <= kSlipHigh; }

bool same(const sdk::Vec3& a, const sdk::Vec3& b) { return std::fabs(a.x - b.x) < 0.05f && std::fabs(a.y - b.y) < 0.05f && std::fabs(a.z - b.z) < 0.05f; }

struct EbState {
    bool active = false;   // sub_19CFB0's state->active: a pass found it, its crouch is held until then
    std::int64_t due = -1; // the tick the edge bug is due in
    bool duck = false;     // the pass: 0 without the crouch, 1 with it (from duck_tick on)
    bool pre_duck = false; // the crouch before duck_tick (a crouch switched later along the fall)
    std::int64_t duck_tick = -1;
    // the state's own tick: a state read again in a later command (the game builds a tick's command over several frames) is not new
    sdk::Vec3 seen_origin{}, seen_vel{};
    std::int64_t seen_tick = -1;
    std::int64_t searched_tick = -1;
    // the hit: the state at the due tick, judged by the first one after it
    bool judge = false;
    float due_vz = 0.f;
    sdk::Vec3 due_origin{}, due_vel{};
    // the found pass's path (path[k]: the end of tick found_tick + k) and the view when it was found ("lock camera")
    sdk::Vec3 path[kMaxRadius]{};
    int path_n = 0;
    std::int64_t found_tick = -1;
    float lock_yaw = 0.f, lock_pitch = 0.f;
} g_eb;
int g_eb_logged = 0;

} // namespace

void reset_strafe_one() { g_eb = EbState{}; }

// sub_19CFB0 (with sub_19D7F0's window and sub_19D680's two passes).
void run_edgebug_s1(Ctx& c, const EdgebugTrace& raw_trace) {
    const auto& S = cfg::get();
    const PawnState& s = c.s;
    std::int64_t tick = c.base.client_tick();
    if (tick <= 0)
        tick = game::tick_count();
    const sdk::Vec3 vel = s.has_tick ? s.tick_vel : s.vel;
    const sdk::Vec3 origin = s.has_tick ? s.tick_origin : s.origin;
    if (g_eb.seen_tick < 0 || !same(origin, g_eb.seen_origin) || !same(vel, g_eb.seen_vel) || tick < g_eb.seen_tick) {
        g_eb.seen_origin = origin;
        g_eb.seen_vel = vel;
        g_eb.seen_tick = tick;
    }
    const std::int64_t behind = tick - g_eb.seen_tick; // 1 for the second command of a frame

    // the edge bug that was due: did it catch? (the first state simulated past it; 4 ticks at most)
    const bool fresh = !same(origin, g_eb.due_origin) || !same(vel, g_eb.due_vel);
    if (g_eb.judge && tick > g_eb.due && ((fresh && behind == 0) || tick > g_eb.due + 4)) {
        g_eb.judge = false;
        const bool hit = !s.on_ground && (S.edgebug_only_velocity ? vel.z > g_eb.due_vz * 0.5f && vel.z > -40.f : vel.z > g_eb.due_vz);
        c.edgebug_hit = hit;
        if (g_eb_logged < 400) {
            ++g_eb_logged;
            LOGI("edge bug (classic): %s - vz %.2f (was %.2f), speed %.0f", hit ? "hit" : (s.on_ground ? "missed - landed" : "missed"), vel.z,
                 g_eb.due_vz, vel.length2d());
        }
    }

    if (!S.edgebug.enabled || !cfg::active(S.edgebug)) {
        g_eb.active = false;
        return;
    }
    if (!s.on_ground && vel.z <= 0.f)
        c.edgebug_owns_jump = true; // the landing is the edge bug's, not the bhop's
    if (s.on_ground || s.move_type == kMoveLadder || s.move_type == kMoveNoclip || c.jumpbug_active || c.pixelsurf_active || !c.env) {
        g_eb.active = false;
        return;
    }
    if (g_eb.active && tick > g_eb.due)
        g_eb.active = false; // one-shot: its tick has gone by
    if (behind > 2)
        return; // the game is not simulating (paused, loading)
    // a plan the real path has left: dropped, looked for again this tick
    if (g_eb.active && behind == 0 && tick > g_eb.found_tick && tick < g_eb.due) {
        const std::int64_t k = tick - g_eb.found_tick - 1;
        if (k >= 0 && k < g_eb.path_n) {
            const sdk::Vec3 d = origin - g_eb.path[k];
            if (d.length() > kDriftDrop) {
                g_eb.active = false;
                g_eb.searched_tick = -1;
                if (g_eb_logged < 400) {
                    ++g_eb_logged;
                    LOGI("edge bug (classic): plan dropped - %.1f units off its path, looking again", d.length());
                }
            }
        }
    }

    // the look-ahead, once per tick, from the tick's own state
    if (!g_eb.active && behind == 0 && g_eb.searched_tick != tick) {
        g_eb.searched_tick = tick;
        int traces = 0;
        const ebsim::Trace trace = [&](const sdk::Vec3& from, const sdk::Vec3& to, const sdk::Vec3& mins, const sdk::Vec3& maxs, game::TraceOut& out) {
            if (++traces > kTraceBudget)
                return false;
            return raw_trace(from, to, mins, maxs, out);
        };
        ebsim::World w;
        w.gravity = s.gravity_scale * c.env->gravity;
        w.standable = c.env->standable_normal;
        w.stand_height = kStandHeight;
        w.crouch_height = kCrouchHeight;
        w.air_accelerate = c.env->air_accelerate;
        w.air_cap = c.env->air_max_wishspeed;
        w.max_speed = s.max_speed > 1.f ? s.max_speed : 250.f;
        w.time_between_ducks = c.env->time_between_ducks;
        ebsim::Body now;
        now.origin = origin;
        now.vel = vel;
        now.mins = s.mins;
        now.maxs = s.maxs;
        now.crouched = s.maxs.z < kStandHeight - 1.f;
        now.duck_held = s.desires_duck;
        now.duck_speed = s.duck_speed;
        now.last_duck_time = s.last_duck_time;
        now.time = static_cast<float>(tick) * w.dt;
        const int radius = std::clamp(S.edgebug_ticks, 8, kMaxRadius);
        static ebsim::Body starts[2][kMaxRadius]; // each pass's body at the start of its ticks (the crouch switched from there)
        static sdk::Vec3 paths[2][kMaxRadius];
        int lens[2] = {0, 0};
        for (int pass = 0; pass < 2 && !g_eb.active; ++pass) {
            ebsim::Body b = now;
            ebsim::Input in; // the keys up (sub_19D680 clears forward / side / up)
            in.duck = pass == 1;
            float before = b.vel.z;
            for (int i = 0; i < radius; ++i) {
                starts[pass][i] = b;
                const ebsim::TickResult r = ebsim::tick(b, w, trace, in);
                if (r.stuck || r.on_ground)
                    break; // on the ground: no longer falling
                paths[pass][i] = b.origin;
                lens[pass] = i + 1;
                g_eb.path[i] = b.origin;
                // the slip window after a fall faster than it ("only by velocity"), else any fall slowed in the air
                if (S.edgebug_only_velocity ? in_window(b.vel.z) && before < kSlipLow : ebsim::fall_slowed(r, b)) {
                    g_eb.active = true;
                    g_eb.due = tick + i;
                    g_eb.duck = pass == 1;
                    g_eb.pre_duck = g_eb.duck;
                    g_eb.duck_tick = tick;
                    g_eb.path_n = i + 1;
                    g_eb.found_tick = tick;
                    g_eb.lock_yaw = c.view_yaw;
                    g_eb.lock_pitch = c.base.view_pitch();
                    if (g_eb_logged < 400) {
                        ++g_eb_logged;
                        LOGI("edge bug (classic): found in %d tick(s), pass %d (%s) - vz %.1f, speed %.0f, z %.2f (%d traces)", i, pass,
                             pass ? "crouch held" : "no crouch", vel.z, vel.length2d(), origin.z, traces);
                    }
                    break;
                }
                before = b.vel.z;
            }
        }
        // the crouch switched later: from each tick of either fall (the earliest first), the other crouch and the next ticks
        int switch_traces = 0;
        const ebsim::Trace trace2 = [&](const sdk::Vec3& from, const sdk::Vec3& to, const sdk::Vec3& mins, const sdk::Vec3& maxs, game::TraceOut& out) {
            if (++switch_traces > kSwitchBudget)
                return false;
            return raw_trace(from, to, mins, maxs, out);
        };
        const int longest = std::max(lens[0], lens[1]);
        for (int i = 1; i < longest && !g_eb.active && switch_traces <= kSwitchBudget; ++i) {
            for (int pass = 0; pass < 2 && !g_eb.active; ++pass) {
                if (i >= lens[pass])
                    continue;
                ebsim::Body b = starts[pass][i];
                {
                    // nothing within reach under the feet in the ticks looked at: nothing to switch for
                    const float reach = std::fabs(b.vel.z) * w.dt * kSwitchLook + w.gravity * w.dt * w.dt * kSwitchLook * kSwitchLook + 12.f;
                    game::TraceOut under;
                    const sdk::Vec3 to{b.origin.x + b.vel.x * w.dt * kSwitchLook, b.origin.y + b.vel.y * w.dt * kSwitchLook, b.origin.z - reach};
                    if (!trace2(b.origin, to, b.mins, b.maxs, under) || under.fraction >= 1.f)
                        continue;
                }
                ebsim::Input in;
                in.duck = pass != 1;
                float before = b.vel.z;
                for (int j = 0; j < kSwitchLook && i + j < kMaxRadius; ++j) {
                    const ebsim::TickResult r = ebsim::tick(b, w, trace2, in);
                    if (r.stuck || r.on_ground)
                        break;
                    if (S.edgebug_only_velocity ? in_window(b.vel.z) && before < kSlipLow : ebsim::fall_slowed(r, b)) {
                        g_eb.active = true;
                        g_eb.due = tick + i + j;
                        g_eb.pre_duck = pass == 1;
                        g_eb.duck = pass != 1;
                        g_eb.duck_tick = tick + i;
                        for (int k = 0; k < i; ++k)
                            g_eb.path[k] = paths[pass][k];
                        g_eb.path[i + j] = b.origin;
                        g_eb.path_n = i + j + 1;
                        g_eb.found_tick = tick;
                        g_eb.lock_yaw = c.view_yaw;
                        g_eb.lock_pitch = c.base.view_pitch();
                        if (g_eb_logged < 400) {
                            ++g_eb_logged;
                            LOGI("edge bug (classic): found in %d tick(s), the crouch %s at tick %d - vz %.1f, speed %.0f, z %.2f (%d + %d traces)", i + j,
                                 pass == 1 ? "let go" : "pressed", i, vel.z, vel.length2d(), origin.z, traces, switch_traces);
                        }
                        break;
                    }
                    if (i + j < kMaxRadius)
                        g_eb.path[i + j] = b.origin;
                    before = b.vel.z;
                }
            }
        }
    }
    if (!g_eb.active)
        return;

    // the pass's inputs until the tick: its crouch, the keys up, the jump and the strafer kept out
    if (c.base.subtick_count() > 0)
        sdk::subtick_replace(c.base, nullptr, 0);
    const bool want_duck = tick >= g_eb.duck_tick ? g_eb.duck : g_eb.pre_duck;
    if (want_duck != s.desires_duck && !sdk::subtick_add_button(c.base, sdk::Buttons::duck, want_duck, 0.f))
        return;
    set_button(c, sdk::Buttons::duck, want_duck);
    set_move(c, 0.f, 0.f);
    set_move_keys(c, 0.f, 0.f);
    c.edgebug_active = true;
    c.edgebug_owns_jump = true;
    if (S.edgebug_lock_camera) {
        sdk::subtick_strip_yaw(c.base);
        c.base.set_view_yaw(g_eb.lock_yaw);
        c.base.set_view_pitch(g_eb.lock_pitch);
        c.view_written = true;
        game::set_view_angles(c.input, sdk::Vec3{g_eb.lock_pitch, g_eb.lock_yaw, 0.f});
    }
    if (S.edgebug_draw_path) {
        sdk::Vec3 pts[kMaxRadius + 1];
        int n = 0;
        pts[n++] = origin;
        for (int k = static_cast<int>(std::max<std::int64_t>(0, tick - g_eb.found_tick)); k < g_eb.path_n; ++k)
            pts[n++] = g_eb.path[k];
        publish_edgebug_path(pts, n);
    }
    if (tick == g_eb.due) {
        c.fired_edgebug = true;
        if (!g_eb.judge) {
            g_eb.judge = true;
            g_eb.due_vz = vel.z;
            g_eb.due_origin = origin;
            g_eb.due_vel = vel;
        }
    }
}

} // namespace feat
