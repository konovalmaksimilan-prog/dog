// Edge bug (edgebug.hpp): a look-ahead on CS2's own air movement (edgebug_sim.hpp) for the inputs that end a tick on the edge, then
// those inputs held. The plan is followed again from the real state every tick: kept while it still ends on the edge (its key strength
// moved back to the middle of what still works), replaced when it does not.
//
// Nothing that cannot be taken back is done early: the keys are a steady strength held to the touchdown (turned up or down every tick as
// the real path drifts from the predicted one; a back key pressed hard early could not be undone, there is no key that speeds you up in
// the air), and the crouch is changed as late as it still works.
#include "edgebug.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../sdk/subtick.hpp"
#include "edgebug_sim.hpp"
#include "strafe_one.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

namespace feat {
namespace {

using ebsim::Body;
using ebsim::Input;
using ebsim::World;

constexpr float kStandHeight = 72.f;
constexpr float kCrouchHeight = 54.f;
constexpr int kMaxAhead = 128;      // the most ticks the plain path is followed (the "ticks" setting, 2 s)
constexpr int kMargin = 4;          // ticks past its touchdown a changed path is followed
constexpr int kMaxPath = kMaxAhead + kMargin;
constexpr int kTraceBudget = 1200;  // hull traces one command may spend (more with a longer look-ahead)
constexpr float kFloorTol = 1.f;    // a touchdown down to this below the floor's height (or 2.5 above it) is on that floor
constexpr float kSteps[] = {0.0625f, 0.125f, 0.25f, 0.5f, 1.f};          // the steady keys: part of every tick
constexpr float kFrontSteps[] = {1.f, 2.f, 3.f, 4.f, 6.f, 8.f, 10.f, 13.f}; // whole ticks from now
constexpr int kBisect = 9;          // halvings between "falls past" and "lands"
constexpr int kRim = 6;             // halvings for each rim of the strengths that work

// The inputs from a tick on:
//   the crouch kept as it is, or changed (crouch when standing, stand up when crouched) at `change_tick`, `change_at` of it, then held
//   keys: none, or one of the 8 whole-key combinations (as the view has them), held for the first `amount` of every tick (whole keys:
//   sv_quantize_movement_input, on by default, rounds the movement input to them)
struct Combo {
    int f, l;
    const char* name;
};
constexpr Combo kCombos[9] = {{0, 0, "none"},     {1, 0, "forward"}, {1, 1, "forward-left"}, {0, 1, "left"},         {-1, 1, "back-left"},
                              {-1, 0, "back"},    {-1, -1, "back-right"}, {0, -1, "right"}, {1, -1, "forward-right"}};
constexpr int kNone = 0;
float g_view_yaw = 0.f; // the command's view yaw (degrees): what the combinations are relative to
float g_yaw_rate = 0.f; // how far the view turned since the last command (degrees): the player's own keys are followed turning with it
int g_ahead = 26;       // ticks the plain path is followed this command (the setting)
bool g_strict = false;  // "only by velocity": only a fall cut to nothing on a floor counts (else any fall slowed in the air)

bool caught(const ebsim::TickResult& r, const Body& after, const World& w) {
    return g_strict ? ebsim::is_edgebug(r, after, w) : ebsim::fall_slowed(r, after);
}
// "lock camera": while a plan holds, the view stays where it was when the plan was made (its keys are relative to that yaw)
struct Lock {
    bool on = false;
    float yaw = 0.f, pitch = 0.f;
} g_lock;

// A combination's direction in the world (with the view turned `turn` degrees further).
sdk::Vec3 combo_dir(int i, float turn = 0.f) {
    const float y = (g_view_yaw + turn) * sdk::kDeg2Rad, cy = std::cos(y), sy = std::sin(y);
    const float f = static_cast<float>(kCombos[i].f), l = static_cast<float>(kCombos[i].l);
    sdk::Vec3 d{f * cy - l * sy, f * sy + l * cy, 0.f};
    const float len = std::sqrt(d.x * d.x + d.y * d.y);
    return len > 0.f ? d * (1.f / len) : d;
}

struct Choice {
    bool change = false;
    int change_tick = 0;
    float change_at = 0.f;
    int dir = kNone;
    float amount = 0.f;
    bool front = false; // the keys whole ticks from now instead: `amount` of them (the last one in part), then up
    bool user = false;  // the player's own keys, every tick, the view going on turning as it did
};

enum class Out { edgebug, landed, past, other };
struct Result {
    Out out = Out::other;
    int at = -1;   // the tick (from now) of the edge bug / the touchdown
    float z = 0.f; // the height there
    int up = -1;   // the first tick (from now) the path ran into anything facing up
};

Input input_for(const Choice& ch, int k, const Body& b, bool crouch0, const World& w) {
    Input in;
    in.duck = (ch.change && k >= ch.change_tick) ? !crouch0 : crouch0;
    in.duck_at = (ch.change && k == ch.change_tick) ? ch.change_at : 0.f;
    if (ch.dir != kNone && ch.amount > 0.f) {
        const float a = ch.front ? std::min(1.f, ch.amount - static_cast<float>(k)) : ch.amount;
        if (a > 0.f) {
            in.wish = combo_dir(ch.dir, ch.user ? g_yaw_rate * static_cast<float>(k) : 0.f) * w.max_speed;
            in.wish_until = a >= 0.999f ? 1.f : a;
        }
    }
    (void)b;
    return in;
}

// A choice followed to its end. With a floor known: a touchdown on it is "landed", going below it without one "past". Then the part of the
// path high over that floor is simulated without traces (the air there is checked once, by sweeping a hull a few units bigger along its
// chord, when the path comes down near the floor; anything in the way and the whole path is traced tick by tick instead).
Result follow(const Body& b0, bool crouch0, const World& w, const ebsim::Trace& trace, const Choice& ch, int horizon, bool have_floor, float floor_z,
              sdk::Vec3* path = nullptr, bool exact = false) {
    static const ebsim::Trace open_air = [](const sdk::Vec3&, const sdk::Vec3& to, const sdk::Vec3&, const sdk::Vec3&, game::TraceOut& out) {
        out = game::TraceOut{};
        out.end_pos = to;
        return true;
    };
    World wf = w;
    wf.floor_known = have_floor;
    wf.floor_z = floor_z;
    Body b = b0;
    bool in_air = false;
    sdk::Vec3 chord_from{};
    int up = -1;
    const auto done = [&](Out o, int at, float z) {
        Result res{o, at, z};
        res.up = up;
        return res;
    };
    for (int k = 0; k < horizon; ++k) {
        const bool high = have_floor && !exact && b.origin.z > floor_z + 12.f + 2.f * std::fabs(b.vel.z) * w.dt;
        if (high && !in_air) {
            in_air = true;
            chord_from = b.origin;
        } else if (!high && in_air) {
            in_air = false;
            const sdk::Vec3 lo{b0.mins.x - 3.f, b0.mins.y - 3.f, b0.mins.z - 3.f}, hi{b0.maxs.x + 3.f, b0.maxs.y + 3.f, w.stand_height + 3.f};
            game::TraceOut t;
            if (!trace(chord_from, b.origin, lo, hi, t) || t.all_solid || t.fraction < 1.f)
                return follow(b0, crouch0, w, trace, ch, horizon, have_floor, floor_z, path, true);
        }
        const ebsim::TickResult r = ebsim::tick(b, wf, high ? open_air : trace, input_for(ch, k, b, crouch0, w));
        if (path)
            path[k] = b.origin;
        if (up < 0 && r.touched_up)
            up = k;
        if (r.stuck)
            return done(Out::other, k, b.origin.z);
        if (caught(r, b, w))
            return done(Out::edgebug, k, b.origin.z);
        if (r.on_ground) {
            if (!have_floor || (b.origin.z > floor_z - kFloorTol && b.origin.z < floor_z + 2.5f))
                return done(Out::landed, k, b.origin.z);
            return done(b.origin.z < floor_z ? Out::past : Out::other, k, b.origin.z);
        }
        if (have_floor && b.origin.z < floor_z - kFloorTol)
            return done(Out::past, k, b.origin.z);
    }
    return done(Out::other, horizon, b.origin.z);
}

// The plan being followed.
struct Plan {
    bool valid = false;
    std::int64_t start = -1; // the tick its choice's tick 0 is
    bool crouch0 = false;    // the crouch its change is from
    Choice ch;
    std::int64_t eb_tick = -1;
    float floor_z = 0.f;
    sdk::Vec3 path[kMaxPath]{};
    int path_len = 0;
} g_plan;

// A plan lost to a small error, while nothing new is found: still followed (its input written) until its edge bug's tick, so the fall
// stays where the next search can catch it again (the game drifts back into the window as often as out of it; with nothing written the
// fall leaves it for good). Not counted as a plan: nothing is fired from it.
struct Hold {
    bool on = false;
    std::int64_t start = -1, until = -1;
    bool crouch0 = false;
    Choice ch;
} g_hold;
constexpr float kHoldError = 0.5f; // the most a plan may be off when lost to still be followed
// A search that tried everything and found nothing, with the plain path it was made on: while the real path stays on it there is nothing
// new to find (later is only less time to act), so it is not made again.
struct Failed {
    std::int64_t tick = -1;
    sdk::Vec3 path[kMaxAhead]{};
    int n = 0;
} g_failed;
// The tick whose search found nothing: the hook runs every frame (5-6 calls a tick, the same start state), the later calls do not search
// again.
std::int64_t g_nothing_tick = -1;
// What the first call of a tick wrote: the later calls of that tick (the same start state) write it again instead of planning again.
struct Replay {
    std::int64_t tick = -1;
    Input in;
    Choice ch;
    bool duck_held = false;
    bool lock = false;
    bool fired = false;
} g_replay;

// What the last commands sent (a state a tick behind is simulated forward with them).
struct Sent {
    std::int64_t tick = -1;
    Input in;
} g_sent[8];

int g_logged = 0;
// The tick an edge bug was due in, and the state then (the first fresh state after it says whether it worked).
std::int64_t g_acted_tick = -1;
float g_acted_vz = 0.f;
sdk::Vec3 g_acted_origin{}, g_acted_vel{};
sdk::Vec3 g_acted_pred{}; // where the plan had the end of that tick
std::int64_t g_judged_tick = -1;
// The pawn state as last seen and the command tick it was first seen in: when the game builds two commands in one frame, the second
// reads the same state (the first tick is not simulated yet), a tick behind (the 18:07 log: "tapped", then 3 ms later the same vz).
sdk::Vec3 g_seen_origin{}, g_seen_vel{};
std::int64_t g_seen_tick = -1;
// the ticks after an edge bug are logged (height, vertical speed, ground, crouch) to see what the game made of it
int g_trace_left = 0;

bool same(const sdk::Vec3& a, const sdk::Vec3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

const char* crouch_text(const Choice& ch, bool crouch0) {
    if (!ch.change)
        return crouch0 ? "kept (crouched)" : "kept (standing)";
    return crouch0 ? "stand up" : "crouch";
}

// The plan's input written into the command: the crouch where it wants it (a sub-tick step for a change), the keys (or none, so the path
// stays the one predicted), the jump and the strafer kept out. False: the crouch step could not be added.
bool write_input(Ctx& c, const Input& in, const Choice& plan_ch, bool duck_held) {
    if (c.base.subtick_count() > 0)
        sdk::subtick_replace(c.base, nullptr, 0);
    if (in.duck != duck_held && !sdk::subtick_add_button(c.base, sdk::Buttons::duck, in.duck, std::clamp(in.duck_at, 0.f, 0.99f)))
        return false;
    set_button(c, sdk::Buttons::duck, in.duck);
    const bool pushing = plan_ch.dir != kNone && plan_ch.amount > 0.f;
    const float kf = pushing ? static_cast<float>(kCombos[plan_ch.dir].f) : 0.f, kl = pushing ? static_cast<float>(kCombos[plan_ch.dir].l) : 0.f;
    if (!pushing || in.wish_until >= 1.f) {
        set_move(c, kf, kl);
        set_move_keys(c, kf, kl);
    } else {
        // the keys for the start of the tick only: pressed at its start, released `wish_until` into it (two analog samples, the command
        // ending with them up)
        const float F = kf * c.fwd_sign, L = kl * c.left_sign;
        c.base.set_forward(0.f);
        c.base.set_left(0.f);
        sdk::subtick_strip_analog(c.base);
        const float dF = F - c.s.last_cmd_fwd, dL = L - c.s.last_cmd_left;
        if (dF != 0.f || dL != 0.f)
            sdk::subtick_add_analog(c.base, 0.f, dF, dL);
        sdk::subtick_add_analog(c.base, in.wish_until, -F, -L);
        set_move_keys(c, 0.f, 0.f);
    }
    c.edgebug_active = true;
    c.edgebug_owns_jump = true;
    return true;
}

// The camera held at the plan's yaw (and the pitch it had), the command turned there for the whole tick.
void write_lock(Ctx& c) {
    sdk::subtick_strip_yaw(c.base);
    c.base.set_view_yaw(g_lock.yaw);
    c.base.set_view_pitch(g_lock.pitch);
    c.view_written = true;
    game::set_view_angles(c.input, sdk::Vec3{g_lock.pitch, g_lock.yaw, 0.f});
}

} // namespace

void reset_edgebug() {
    g_acted_tick = -1;
    g_judged_tick = -1;
    g_seen_tick = -1;
    g_trace_left = 0;
    g_plan.valid = false;
    g_hold.on = false;
    g_failed.tick = -1;
    g_nothing_tick = -1;
    g_replay.tick = -1;
    g_lock.on = false;
    for (Sent& s : g_sent)
        s.tick = -1;
}

// ---- the path to the coming edge bug, for drawing ------------------------------------------------------------------------------------
namespace {
std::mutex g_draw_lock;
std::vector<sdk::Vec3> g_draw_path;
std::chrono::steady_clock::time_point g_draw_at{};
} // namespace

void publish_edgebug_path(const sdk::Vec3* pts, int n) {
    std::lock_guard<std::mutex> l(g_draw_lock);
    g_draw_path.assign(pts, pts + std::max(0, n));
    g_draw_at = std::chrono::steady_clock::now();
}

bool edgebug_path(std::vector<sdk::Vec3>& out) {
    std::lock_guard<std::mutex> l(g_draw_lock);
    if (g_draw_path.size() < 2 || std::chrono::steady_clock::now() - g_draw_at > std::chrono::milliseconds(100))
        return false;
    out = g_draw_path;
    return true;
}

void run_edgebug_with(Ctx& c, const EdgebugTrace& raw_trace) {
    const auto& S = cfg::get();
    const PawnState& s = c.s;
    const auto log = [](const char* fmt, auto... args) {
        if (g_logged < 1500) {
            ++g_logged;
            LOGI(fmt, args...);
        }
    };
    std::int64_t tick = c.base.client_tick();
    if (tick <= 0)
        tick = game::tick_count();
    const sdk::Vec3 vel0 = s.has_tick ? s.tick_vel : s.vel;
    const sdk::Vec3 origin0 = s.has_tick ? s.tick_origin : s.origin;
    c.edgebug_chance = -1.f;
    g_ahead = std::clamp(S.edgebug_ticks, 8, kMaxAhead);
    g_strict = S.edgebug_only_velocity;
    const int budget = std::max(kTraceBudget, g_ahead * 16);
    g_view_yaw = c.view_yaw;
    {
        static float last_yaw = 0.f;
        static std::int64_t last_yaw_tick = -1;
        g_yaw_rate = last_yaw_tick == tick - 1 ? std::clamp(sdk::normalize_yaw(c.view_yaw - last_yaw), -12.f, 12.f) : 0.f;
        last_yaw = c.view_yaw;
        last_yaw_tick = tick;
    }
    // the camera locked by a plan: the plans are made on the yaw it is held at, which does not turn
    const bool lock = S.edgebug_lock_camera;
    if (lock) {
        g_yaw_rate = 0.f;
        if (g_lock.on)
            g_view_yaw = g_lock.yaw;
    }
    // no plan held at the end of this command: the camera is the player's again
    bool holding = false;
    struct Release {
        bool& holding;
        ~Release() {
            if (!holding)
                g_lock.on = false;
        }
    } release{holding};

    // How many ticks the state is behind this command: 0 normally, 1 for the second command of a frame.
    if (g_seen_tick < 0 || !same(origin0, g_seen_origin) || !same(vel0, g_seen_vel) || tick < g_seen_tick) {
        g_seen_origin = origin0;
        g_seen_vel = vel0;
        g_seen_tick = tick;
    }
    const std::int64_t behind = tick - g_seen_tick;

    static std::int64_t traced_tick = -1;
    if (g_trace_left > 0 && tick != traced_tick && behind == 0) {
        traced_tick = tick;
        --g_trace_left;
        log("edge bug:   tick +%lld - z %.2f, vz %.2f, speed %.0f, %s, %s", static_cast<long long>(tick - g_acted_tick), origin0.z, vel0.z,
            vel0.length2d(), s.on_ground ? "on ground" : "in air", s.maxs.z < kStandHeight - 1.f ? "crouched" : "standing");
    }

    // After an edge bug was due, the first state the game simulated past it: did it catch? (a stale state says nothing yet; 4 ticks at most)
    const bool fresh = !same(origin0, g_acted_origin) || !same(vel0, g_acted_vel);
    if (g_acted_tick >= 0 && tick > g_acted_tick && g_judged_tick != g_acted_tick && ((fresh && behind == 0) || tick > g_acted_tick + 4)) {
        g_judged_tick = g_acted_tick;
        const bool hit = !s.on_ground && (g_strict ? vel0.z > g_acted_vz * 0.5f && vel0.z > -40.f : vel0.z > g_acted_vz);
        c.edgebug_hit = hit;
        log("edge bug: %s - vz %.2f (was %.2f), speed %.0f; %lld tick(s) on, at %.2f %.2f %.2f (the plan had %.2f %.2f %.2f after the tick)",
            hit ? "hit" : (s.on_ground ? "missed - landed" : "missed"), vel0.z, g_acted_vz, vel0.length2d(), static_cast<long long>(tick - g_acted_tick),
            origin0.x, origin0.y, origin0.z, g_acted_pred.x, g_acted_pred.y, g_acted_pred.z);
    }

    if (!S.edgebug.enabled || !cfg::active(S.edgebug)) {
        g_plan.valid = false;
        g_hold.on = false;
        return;
    }
    // its key held, falling: the landing is the edge bug's, not a bhop's
    if (!s.on_ground && vel0.z <= 0.f)
        c.edgebug_owns_jump = true;
    // (rising too: with a long look-ahead the edge bug after the jump's top is found while there is still time to act for it)
    if (s.on_ground || s.move_type == kMoveLadder || s.move_type == kMoveNoclip || c.jumpbug_active || c.pixelsurf_active || !c.env) {
        g_plan.valid = false;
        g_hold.on = false;
        g_failed.tick = -1;
        return;
    }
    if (g_hold.on && tick > g_hold.until)
        g_hold.on = false;
    if (!g_plan.valid && g_nothing_tick == tick && behind == 0)
        return; // searched on an earlier call of this tick: nothing
    if (g_replay.tick == tick && behind == 0) { // planned on an earlier call of this tick: written again
        if (!write_input(c, g_replay.in, g_replay.ch, g_replay.duck_held))
            return;
        if (g_replay.lock && g_lock.on) {
            holding = true;
            write_lock(c);
        }
        c.fired_edgebug = g_replay.fired;
        return;
    }
    // the last search found nothing and the fall goes on as it predicted: nothing new to find (a hundredth off it can be: the edge
    // bug's window is often that narrow)
    if (!g_plan.valid && !g_hold.on && g_failed.tick >= 0 && behind == 0) {
        const std::int64_t k = tick - g_failed.tick;
        if (k >= 1 && k <= g_failed.n && (origin0 - g_failed.path[k - 1]).length() < 0.05f)
            return;
        g_failed.tick = -1;
    }
    if (behind > 2)
        return; // the game is not simulating (paused, loading): no plan from this state

    int traces = 0;
    const ebsim::Trace trace = [&](const sdk::Vec3& from, const sdk::Vec3& to, const sdk::Vec3& mins, const sdk::Vec3& maxs, game::TraceOut& out) {
        if (++traces > budget)
            return false;
        return raw_trace(from, to, mins, maxs, out);
    };

    World w;
    w.gravity = s.gravity_scale * c.env->gravity;
    w.standable = c.env->standable_normal;
    w.stand_height = kStandHeight;
    w.crouch_height = kCrouchHeight;
    w.air_accelerate = c.env->air_accelerate;
    w.air_cap = c.env->air_max_wishspeed;
    w.max_speed = s.max_speed > 1.f ? s.max_speed : 250.f;
    w.time_between_ducks = c.env->time_between_ducks;

    Body now;
    now.origin = origin0;
    now.vel = vel0;
    now.mins = s.mins;
    now.maxs = s.maxs;
    now.crouched = s.maxs.z < kStandHeight - 1.f;
    now.duck_held = s.desires_duck;
    now.duck_speed = s.duck_speed;
    now.last_duck_time = s.last_duck_time;
    now.time = static_cast<float>(tick - behind) * w.dt;
    // a stale state (the second command of a frame): the ticks it is behind first, with what those commands sent (a contact in them:
    // that tick's own command decided it)
    for (std::int64_t k = 0; k < behind; ++k) {
        const std::int64_t t = tick - behind + k;
        const Sent& sent = g_sent[t & 7];
        Input in;
        if (sent.tick == t)
            in = sent.in;
        else
            in.duck = c.holding(sdk::Buttons::duck);
        const ebsim::TickResult r = ebsim::tick(now, w, trace, in);
        if (r.stuck || r.on_ground || r.touched_floor || ebsim::fall_slowed(r, now))
            return;
    }

    Choice plan_ch;
    Result plan_res;
    bool crouch0 = now.crouched;
    bool found = false, kept = false, have_floor = false;
    float floor_z = 0.f;
    sdk::Vec3 path[kMaxPath];
    int horizon = g_ahead, contact = -1;
    const auto eval = [&](const Choice& ch) { return follow(now, crouch0, w, trace, ch, horizon, have_floor, floor_z, path); };
    const auto take = [&](const Choice& ch, const Result& r) {
        plan_ch = ch;
        plan_res = r;
        found = true;
    };
    const bool keys_ok = now.vel.length2d() > 30.f;
    // the combinations tried: the one most against the motion first, the next one if it is also against it (they only bring the
    // touchdown further in), then the ones across it
    float dots[9] = {};
    int order[8], n_order = 0;
    {
        const float hs = now.vel.length2d();
        const sdk::Vec3 back = hs > 1.f ? sdk::Vec3{-now.vel.x / hs, -now.vel.y / hs, 0.f} : sdk::Vec3{};
        int idx[8];
        for (int i = 1; i <= 8; ++i) {
            const sdk::Vec3 d = combo_dir(i);
            dots[i] = d.x * back.x + d.y * back.y;
            idx[i - 1] = i;
        }
        std::sort(idx, idx + 8, [&](int a, int b) { return dots[a] > dots[b]; });
        order[n_order++] = idx[0];
        if (dots[idx[1]] > 0.5f)
            order[n_order++] = idx[1];
        for (int i = 0; i < 8 && n_order < 6; ++i)
            if (std::fabs(dots[idx[i]]) < 0.45f)
                order[n_order++] = idx[i];
    }
    const int brake_combo = order[0];
    int user_combo = kNone;
    {
        const int f = c.user_fwd > 0.5f ? 1 : (c.user_fwd < -0.5f ? -1 : 0), l = c.user_left > 0.5f ? 1 : (c.user_left < -0.5f ? -1 : 0);
        for (int i = 1; i <= 8; ++i)
            if (kCombos[i].f == f && kCombos[i].l == l)
                user_combo = i;
    }

    // The middle of the strengths around the plan's that still end on the edge: a plan on the rim of them is lost to the smallest
    // difference between the prediction and the game, one in their middle is not. A plan without keys is measured along the back key.
    const auto center = [&]() {
        if (!keys_ok || plan_ch.user || traces > budget - 150)
            return;
        Choice ch = plan_ch;
        if (ch.dir == kNone) {
            ch.dir = brake_combo;
            ch.amount = 0.f;
            ch.front = false;
        }
        const float k0 = ch.amount;
        const float bottom = ch.front ? std::max(0.f, k0 - 1.5f) : 0.f, top = ch.front ? k0 + 1.5f : 1.f;
        float x = bottom, y = k0, lo = k0;
        if (k0 > bottom) {
            ch.amount = bottom;
            if (eval(ch).out == Out::edgebug) {
                lo = bottom;
            } else {
                for (int i = 0; i < kRim; ++i) { // the lower rim, in (bottom, k0]
                    ch.amount = (x + y) * 0.5f;
                    (eval(ch).out == Out::edgebug ? y : x) = ch.amount;
                }
                lo = y;
            }
        } else {
            lo = bottom;
        }
        x = k0;
        y = top;
        ch.amount = top;
        float hi = top;
        if (eval(ch).out != Out::edgebug) {
            for (int i = 0; i < kRim; ++i) { // the upper rim, in [k0, top)
                ch.amount = (x + y) * 0.5f;
                (eval(ch).out == Out::edgebug ? x : y) = ch.amount;
            }
            hi = x;
        }
        ch.amount = (lo + hi) * 0.5f;
        if (std::fabs(ch.amount - k0) < 0.004f || (plan_ch.dir == kNone && hi < 0.01f))
            return;
        const Result r = eval(ch);
        if (r.out == Out::edgebug)
            take(ch, r);
    };

    // 1. the plan being followed, from the real state (and centred again)
    if (g_plan.valid && tick > g_plan.start && tick <= g_plan.eb_tick) {
        const int e = static_cast<int>(tick - g_plan.start);
        Choice ch = g_plan.ch;
        ch.change_tick -= e;
        if (ch.front)
            ch.amount = std::max(0.f, ch.amount - static_cast<float>(e));
        const float err = e - 1 < g_plan.path_len ? (now.origin - g_plan.path[e - 1]).length() : 0.f;
        crouch0 = g_plan.crouch0;
        floor_z = g_plan.floor_z;
        have_floor = true;
        contact = static_cast<int>(g_plan.eb_tick - tick);
        horizon = std::min(kMaxPath, contact + kMargin);
        // a plan on the player's own keys holds only while those are still the keys held
        const Result r = ch.user && ch.dir != user_combo ? Result{} : eval(ch);
        if (r.out == Out::edgebug) {
            take(ch, r);
            kept = true;
            // centred again when the path drifted from the prediction, every 4th tick, and every tick near the touchdown
            if (err > 0.02f || contact <= 6 || (e & 3) == 0)
                center();
            if (err > 0.25f)
                log("edge bug: %.2f units off the plan, still on it", err);
        } else {
            const sdk::Vec3 at = e - 1 < g_plan.path_len ? g_plan.path[e - 1] : now.origin;
            log("edge bug: plan lost %d tick(s) in, %.2f units off it (x %+.3f y %+.3f z %+.3f; now %s)", e, err, now.origin.x - at.x,
                now.origin.y - at.y, now.origin.z - at.z, r.out == Out::landed ? "lands" : (r.out == Out::past ? "falls past" : "neither"));
            if (err < kHoldError && !ch.user)
                g_hold = Hold{true, g_plan.start, g_plan.eb_tick, g_plan.crouch0, g_plan.ch};
            crouch0 = now.crouched;
            have_floor = false;
        }
        g_plan.valid = false;
    }

    // Nothing found this tick: the plan lost to a small error still followed (see Hold), else nothing written.
    const auto nothing = [&]() {
        if (g_hold.on) {
            const int e = static_cast<int>(tick - g_hold.start);
            Choice ch = g_hold.ch;
            ch.change_tick -= e;
            if (ch.front)
                ch.amount = std::max(0.f, ch.amount - static_cast<float>(e));
            const Input in = input_for(ch, 0, now, g_hold.crouch0, w);
            if (write_input(c, in, ch, now.duck_held)) {
                g_sent[tick & 7] = Sent{tick, in};
                g_replay = Replay{tick, in, ch, now.duck_held, false, false};
                return;
            }
        }
        if (behind == 0)
            g_nothing_tick = tick;
    };

    // 2. a new one: the plain path first (the crouch as it is, no keys), then the crouch changed, then keys
    if (!found) {
        const Choice keep{};
        horizon = g_ahead;
        contact = -1;
        const Result plain = eval(keep);
        float plain_z[kMaxAhead];
        sdk::Vec3 plain_path[kMaxAhead];
        for (int k = 0; k < g_ahead; ++k) {
            plain_z[k] = path[k].z;
            plain_path[k] = path[k];
        }
        bool fell_past = false;
        if (plain.out == Out::edgebug) {
            floor_z = plain.z;
            contact = plain.at;
            have_floor = true;
        } else if (plain.out == Out::landed || (plain.out == Out::other && plain.at >= g_ahead)) {
            // the highest floor the path passes over and falls below without touching it (the hull traced down from the path), the edge
            // of it is the one to catch; else the floor it lands on
            const int path_n = plain.out == Out::landed ? plain.at + 1 : g_ahead;
            const float end_z = path[path_n - 1].z;
            float best = -1e9f;
            for (int k = 0; k < path_n - 1; k += 2) {
                game::TraceOut d;
                const sdk::Vec3 below{path[k].x, path[k].y, path[k].z - 160.f};
                if (trace(path[k], below, now.mins, now.maxs, d) && !d.all_solid && d.fraction < 1.f && d.normal.z >= w.standable &&
                    d.end_pos.z > end_z + 2.5f && d.end_pos.z > best)
                    best = d.end_pos.z;
            }
            if (best > -1e8f) {
                floor_z = best;
                have_floor = fell_past = true;
                for (int k = 0; k < path_n; ++k)
                    if (plain_z[k] < floor_z) {
                        contact = k;
                        break;
                    }
            } else if (plain.out == Out::landed) {
                // the floor's own height: a landing can stop up to 2 units over it (the ground check reaches that far down)
                floor_z = plain.z;
                game::TraceOut d;
                const sdk::Vec3 at = path[plain.at], below{at.x, at.y, at.z - 4.f};
                if (trace(at, below, now.mins, now.maxs, d) && !d.all_solid && d.fraction < 1.f)
                    floor_z = d.end_pos.z;
                contact = plain.at;
                have_floor = true;
            }
        }
        if (!have_floor || contact < 0) {
            // no floor under the path to aim for (a slope, a steep or rounded edge, nothing in reach yet): the crouch changed from now and
            // just before the tick the plain path first runs into something facing up (the hackvshack DLL's two passes, crouch held and
            // released, find these), traced all the way
            {
                const int last = plain.up >= 0 ? plain.up : g_ahead - 1;
                int first = 0;
                if (!now.crouched) {
                    first = -1;
                    for (int k = 0; k <= last; ++k) {
                        Body probe = now;
                        probe.duck_speed = std::max(0.f, probe.duck_speed - (probe.duck_held ? 0.f : ebsim::kDuckSpeedPerChange));
                        if (ebsim::crouch_ready(probe, w, now.time + static_cast<float>(k) * w.dt)) {
                            first = k;
                            break;
                        }
                    }
                }
                if (first >= 0) {
                    horizon = plain.up >= 0 ? std::min(kMaxPath, plain.up + kMargin) : g_ahead;
                    const int at[4] = {first, plain.up - 2, plain.up - 1, plain.up};
                    for (int i = 0; i < (plain.up >= 0 ? 4 : 1) && !found && traces <= budget; ++i) {
                        if (at[i] < first || (i > 0 && at[i] == at[i - 1]) || (i > 1 && at[i] <= at[0]))
                            continue;
                        const Choice ch{true, at[i], 0.f, kNone, 0.f};
                        const Result r = eval(ch);
                        if (r.out == Out::edgebug) {
                            take(ch, r);
                            floor_z = r.z;
                            contact = r.at;
                            have_floor = true;
                        }
                    }
                }
            }
            if (!found) {
                nothing(); // nothing to make an edge bug of yet (searched again next tick: the floor may come in reach)
                return;
            }
        }
        horizon = std::min(kMaxPath, contact + kMargin);
        if (found) {
            // the crouch around a contact without a floor (above)
        } else if (plain.out == Out::edgebug) {
            take(keep, plain);
            center();
        } else {
            const Result r_plain = fell_past ? Result{Out::past, contact, floor_z} : plain;

            // the crouch changed, as late as it still works: standing up while 9 units of room are left under the feet (crouched), or
            // crouching two ticks before the touchdown, or at the first tick the game lets it if that is later (standing); then at the
            // earliest
            Choice bases[3] = {keep, keep, keep};
            Result base_res[3] = {r_plain, {}, {}};
            int nb = 1;
            if (now.crouched) {
                int late = -1;
                for (int k = 0; k < contact && k < g_ahead; ++k)
                    if ((k == 0 ? now.origin.z : plain_z[k - 1]) > floor_z + 9.5f)
                        late = k;
                if (late > 0)
                    bases[nb++] = Choice{true, late, 0.f, kNone, 0.f};
                if (late >= 0)
                    bases[nb++] = Choice{true, 0, 0.f, kNone, 0.f};
            } else {
                int first = -1;
                for (int k = 0; k < contact; ++k) {
                    Body probe = now;
                    probe.duck_speed = std::max(0.f, probe.duck_speed - (probe.duck_held ? 0.f : ebsim::kDuckSpeedPerChange));
                    if (ebsim::crouch_ready(probe, w, now.time + static_cast<float>(k) * w.dt)) {
                        first = k;
                        break;
                    }
                }
                if (first >= 0) {
                    const int late = std::max(first, contact - 2);
                    bases[nb++] = Choice{true, late, 0.f, kNone, 0.f};
                    if (late != first)
                        bases[nb++] = Choice{true, first, 0.f, kNone, 0.f};
                }
            }
            // the player's own keys first (nothing taken from them), with the crouch as it is and changed
            if (user_combo != kNone) {
                for (int i = 0; i < nb && !found; ++i) {
                    Choice ch = bases[i];
                    ch.dir = user_combo;
                    ch.amount = 1.f;
                    ch.user = true;
                    const Result r = eval(ch);
                    if (r.out == Out::edgebug)
                        take(ch, r);
                }
            }
            for (int i = 1; i < nb && !found; ++i) {
                base_res[i] = eval(bases[i]);
                if (base_res[i].out == Out::edgebug) {
                    take(bases[i], base_res[i]);
                    center();
                }
            }

            // the keys: from a base whose path falls past or lands, the strength where that turns into the other, by halving, then the
            // middle of the strengths that work there
            const auto boundary = [&](const Choice& base, int dir, const Result& r0, bool front) {
                if (dots[dir] > 0.5f && r0.out != Out::past)
                    return false; // the back key only brings the touchdown further in
                if (r0.out != Out::past && r0.out != Out::landed)
                    return false;
                float lo = 0.f;
                const float* steps = front ? kFrontSteps : kSteps;
                const int n_steps = front ? static_cast<int>(sizeof(kFrontSteps) / sizeof(float)) : static_cast<int>(sizeof(kSteps) / sizeof(float));
                for (int si = 0; si < n_steps; ++si) {
                    const float k = steps[si];
                    if (traces > budget || (front && k > static_cast<float>(contact + 1)))
                        break;
                    Choice ch = base;
                    ch.dir = dir;
                    ch.amount = k;
                    ch.front = front;
                    const Result r = eval(ch);
                    if (r.out == Out::edgebug) {
                        take(ch, r);
                        center();
                        return true;
                    }
                    if (r.out == Out::other)
                        return false;
                    if (r.out != r0.out) {
                        float a = lo, b = k;
                        for (int i = 0; i < kBisect && traces <= budget; ++i) {
                            ch.amount = (a + b) * 0.5f;
                            const Result m = eval(ch);
                            if (m.out == Out::edgebug) {
                                take(ch, m);
                                center();
                                return true;
                            }
                            if (m.out == Out::other)
                                return false;
                            (m.out == r0.out ? a : b) = ch.amount;
                        }
                        return false;
                    }
                    lo = k;
                }
                return false;
            };
            if (keys_ok) {
                // per combination: steady first (it can still be turned up or down later), then whole ticks from now (more push, none of
                // it undone)
                for (int o = 0; o < n_order && !found; ++o)
                    for (const bool front : {false, true})
                        for (int i = 0; i < nb && !found; ++i)
                            boundary(bases[i], order[o], base_res[i], front);
            }
            if (!found && traces <= budget && behind == 0 && !g_hold.on) {
                g_failed.tick = tick;
                g_failed.n = std::min(contact + 1, g_ahead);
                for (int k = 0; k < g_failed.n; ++k)
                    g_failed.path[k] = plain_path[k];
            }
            static std::int64_t nothing_logged = -1000;
            if (!found && contact <= 8 && tick - nothing_logged > 32) {
                nothing_logged = tick;
                log("edge bug: nothing found - the path %s in %d tick(s), floor at %.1f, vz %.0f, speed %.0f%s", plain.out == Out::landed ? "lands" : "falls past",
                    contact, floor_z, vel0.z, vel0.length2d(), traces > budget ? " (out of traces)" : "");
            }
        }
    }
    if (!found) {
        nothing();
        return;
    }
    g_hold.on = false;
    follow(now, crouch0, w, trace, plan_ch, horizon, have_floor, floor_z, path); // the plan's own path, for the next tick's check

    // the plan's input for this tick: the crouch where it wants it (a sub-tick step for a change), the keys (or none, so the path stays
    // the one predicted), the jump and the strafer kept out
    const Input in = input_for(plan_ch, 0, now, crouch0, w);
    if (!write_input(c, in, plan_ch, now.duck_held))
        return;
    g_sent[tick & 7] = Sent{tick, in};
    if (lock) {
        if (!g_lock.on)
            g_lock = Lock{true, g_view_yaw, c.base.view_pitch()};
        holding = true;
        write_lock(c);
    }
    g_replay = Replay{tick, in, plan_ch, now.duck_held, lock, plan_res.at == 0};
    // the path to it, from where the player is
    if (S.edgebug_draw_path) {
        sdk::Vec3 pts[kMaxPath + 1];
        pts[0] = origin0;
        const int n = std::min(plan_res.at + 1, kMaxPath);
        for (int k = 0; k < n; ++k)
            pts[k + 1] = path[k];
        publish_edgebug_path(pts, n + 1);
    }

    const std::int64_t eb_tick = tick + plan_res.at;
    g_plan.valid = plan_res.at > 0;
    g_plan.start = tick;
    g_plan.crouch0 = crouch0;
    g_plan.ch = plan_ch;
    g_plan.eb_tick = eb_tick;
    g_plan.floor_z = floor_z;
    g_plan.path_len = std::min(horizon, kMaxPath);
    for (int k = 0; k < g_plan.path_len; ++k)
        g_plan.path[k] = path[k];
    if (!kept) {
        log("edge bug: plan - crouch %s%s, keys %s %.2f%s - edge bug in %d tick(s), vz %.1f, speed %.0f, z %.2f%s (%d traces)", crouch_text(plan_ch, crouch0),
            plan_ch.change && plan_ch.change_tick > 0 ? " later" : "", kCombos[plan_ch.dir].name, plan_ch.amount, plan_ch.front ? " tick(s) from now" : " of every tick", plan_res.at, vel0.z,
            vel0.length2d(), origin0.z, behind > 0 ? ", state a tick behind" : "", traces);
    }
    if (plan_res.at == 0) {
        c.fired_edgebug = true;
        if (g_acted_tick != tick) {
            g_acted_tick = tick;
            g_acted_vz = vel0.z;
            g_acted_origin = origin0;
            g_acted_vel = vel0;
            g_acted_pred = path[0];
            g_trace_left = 3;
        }
    }
}

void run_edgebug_method(Ctx& c, const EdgebugTrace& trace) {
    if (cfg::get().edgebug_method == 1) {
        // the assisted search first (it is followed again every tick), strafe.one's one-shot plan (keys up, the crouch) only when it
        // holds nothing this tick: classic first took the touchdown over from a held plan and missed it (the 2026-10-24 log: 17 of
        // 20 classic plans missed, most of them taken over from an assisted plan a few ticks before its edge bug)
        run_edgebug_with(c, trace);
        if (c.edgebug_active) {
            reset_strafe_one(); // its plan, if it had one, is not the one held
            return;
        }
        run_edgebug_s1(c, trace);
    } else {
        run_edgebug_with(c, trace);
    }
}

// Edge bug (edgebug.hpp): with its key, falling in the air.
void run_edgebug(Ctx& c) {
    if (!game::ok(game::Sig::SubtickStepAlloc) || !game::ok(game::Sig::RepeatedAddAlloc))
        return;
    const EdgebugTrace trace = [&](const sdk::Vec3& from, const sdk::Vec3& to, const sdk::Vec3& mins, const sdk::Vec3& maxs, game::TraceOut& out) {
        return game::trace_hull(c.s.pawn, c.s.ms, from, to, mins, maxs, out);
    };
    run_edgebug_method(c, trace);
}

} // namespace feat
