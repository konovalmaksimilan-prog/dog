// Offline tests: run the REAL feature code against a small Source-engine movement simulation and against fake
// CUserCmd memory with the verified layout. No game required.
#include "config.hpp"
#include "core/memory.hpp"
#include "core/watchdog.hpp"
#include "features/graph.hpp"
#include "input.hpp"
#include "features/movement.hpp"
#include "features/jumpbug.hpp"
#include "features/pixelsurf.hpp"
#include "features/pixelfinder.hpp"
#include "features/edgebug_sim.hpp"
#include "sdk/subtick.hpp"
#include "sdk/usercmd.hpp"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>

using namespace sdk;
namespace ebsim = feat::ebsim;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (cond) {                                       \
            ++g_pass;                                     \
        } else {                                          \
            ++g_fail;                                     \
            std::printf("  FAIL %s:%d  %s\n    ", __FILE__, __LINE__, #cond); \
            std::printf(__VA_ARGS__);                     \
            std::printf("\n");                            \
        }                                                 \
    } while (0)

// ---- fake command memory with the real layout -------------------------------------------------------------------
struct FakeCmd {
    static constexpr int kMaxSteps = 32;
    alignas(16) uint8_t cmd[0x98];
    alignas(16) uint8_t base[0x100];
    alignas(16) uint8_t steps[kMaxSteps][0x40];
    alignas(16) uint8_t rep[8 + 8 * kMaxSteps];
    alignas(16) uint8_t angles[0x30]; // CMsgQAngle: has_bits +0x10, x +0x18, y +0x1C, z +0x20

    FakeCmd(int preallocated_steps = 0) {
        memset(cmd, 0, sizeof(cmd));
        memset(base, 0, sizeof(base));
        memset(steps, 0, sizeof(steps));
        memset(rep, 0, sizeof(rep));
        memset(angles, 0, sizeof(angles));
        *reinterpret_cast<uint8_t**>(cmd + layout::kCmdBase) = base;
        *reinterpret_cast<uint8_t**>(base + layout::kBaseViewAngles) = angles;
        if (preallocated_steps > 0) {
            *reinterpret_cast<int*>(rep) = preallocated_steps; // allocated_size
            for (int i = 0; i < preallocated_steps; ++i)
                reinterpret_cast<uint8_t**>(rep + 8)[i] = steps[i];
            *reinterpret_cast<uint8_t**>(base + layout::kBaseSubtick + layout::kRepRep) = rep;
            *reinterpret_cast<int*>(base + layout::kBaseSubtick + 0xC) = preallocated_steps; // total_size
        }
    }
};

static feat::Ctx make_ctx(FakeCmd& f) {
    feat::Ctx c;
    c.cmd = UserCmd(f.cmd);
    c.base = BaseCmd(f.base);
    static feat::Env env;
    c.env = &env;
    c.s.valid = true;
    c.s.move_type = feat::kMoveWalk;
    c.s.max_speed = 250.f;
    c.s.surface_friction = 1.f;
    c.s.gravity_scale = 1.f;
    return c;
}

// ---- Source movement simulation (AirAccelerate / Friction+Accelerate) -----------------------------------------------
struct Sim {
    float vx, vy;
    float speed() const { return std::sqrt(vx * vx + vy * vy); }
    float yaw() const { return std::atan2(vy, vx) * kRad2Deg; }

    // wish in the command's view frame -> world
    static void wish_world(float fwd, float left, float view_yaw, float max_speed, float& wx, float& wy, float& wishspeed) {
        const float y = view_yaw * kDeg2Rad;
        const float fx = std::cos(y), fy = std::sin(y), lx = -std::sin(y), ly = std::cos(y);
        float dx = fx * fwd + lx * left, dy = fy * fwd + ly * left;
        float mag = std::sqrt(dx * dx + dy * dy);
        wishspeed = std::fmin(mag, 1.f) * max_speed;
        if (mag > 1e-6f) {
            wx = dx / mag;
            wy = dy / mag;
        } else {
            wx = wy = 0.f;
        }
    }

    void air_move(float fwd, float left, float view_yaw, float max_speed, float airaccel, float cap, float dt) {
        float wx, wy, ws;
        wish_world(fwd, left, view_yaw, max_speed, wx, wy, ws);
        if (ws <= 0.f)
            return;
        const float wishspd = std::fmin(ws, cap);
        const float current = vx * wx + vy * wy;
        const float add = wishspd - current;
        if (add <= 0.f)
            return;
        const float accel = std::fmin(airaccel * ws * dt, add); // accelspeed uses the UNcapped wishspeed
        vx += accel * wx;
        vy += accel * wy;
    }

    void ground_move(float fwd, float left, float view_yaw, float max_speed, float accelerate, float friction, float stopspeed, float dt) {
        const float sp = speed();
        if (sp > 0.1f) {
            const float drop = std::fmax(sp, stopspeed) * friction * dt;
            const float ns = std::fmax(sp - drop, 0.f);
            vx *= ns / sp;
            vy *= ns / sp;
        }
        float wx, wy, ws;
        wish_world(fwd, left, view_yaw, max_speed, wx, wy, ws);
        if (ws <= 0.f)
            return;
        const float current = vx * wx + vy * wy;
        const float add = ws - current;
        if (add <= 0.f)
            return;
        const float a = std::fmin(accelerate * ws * dt, add);
        vx += a * wx;
        vy += a * wy;
    }
};

static float angdiff(float a, float b) { return normalize_yaw(a - b); }

// ---- tests -------------------------------------------------------------------------------------------------------
static void test_layout_helpers() {
    std::printf("[layout / subtick]\n");
    FakeCmd f(8);
    UserCmd cmd(f.cmd);
    BaseCmd base(cmd.base());
    CHECK(base.valid(), "base pointer must come from cmd+0x40");

    base.set_forward(0.5f);
    base.set_left(-1.f);
    CHECK(base.forward() == 0.5f && base.left() == -1.f, "move floats at +0x58/+0x5C");
    CHECK((base.has_bits() & layout::kHasForward) && (base.has_bits() & layout::kHasLeft), "presence bits set for non-zero");
    base.set_forward(0.f);
    CHECK(!(base.has_bits() & layout::kHasForward), "presence bit cleared for zero");

    // steps added with DECREASING when must come out sorted
    CHECK(subtick_add_button(base, Buttons::jump, true, 0.8f), "add step 1 (reused allocation)");
    CHECK(subtick_add_button(base, Buttons::duck, true, 0.2f), "add step 2");
    CHECK(subtick_add_analog(base, 0.5f, 0.25f, -0.5f), "add analog step");
    CHECK(base.subtick_count() == 3, "three steps, got %d", base.subtick_count());
    subtick_sort(base);
    float prev = -1.f;
    bool sorted = true;
    for (int i = 0; i < base.subtick_count(); ++i) {
        uint8_t* s = base.subtick(i);
        const float w = *reinterpret_cast<float*>(s + layout::kStepWhen);
        sorted &= w >= prev;
        prev = w;
    }
    CHECK(sorted, "subtick steps sorted ascending by when");
    uint8_t* analog = base.subtick(1);
    CHECK(*reinterpret_cast<float*>(analog + layout::kStepFwdDelta) == 0.25f, "analog forward delta stored");
    CHECK((*reinterpret_cast<uint32_t*>(analog + layout::kStepHasBits) & layout::kStepHasButton) == 0, "analog step must NOT carry a button presence bit");

    // override_move: deltas must add up to (new - previous)
    FakeCmd g(8);
    BaseCmd b2(UserCmd(g.cmd).base());
    subtick_add_analog(b2, 0.1f, 0.9f, 0.9f); // the player's own recorded sample, to be replaced
    override_move(b2, 0.3f, -0.6f, 1.0f, 0.0f);
    float sum_f = 0.f, sum_l = 0.f;
    for (int i = 0; i < b2.subtick_count(); ++i) {
        uint8_t* s = b2.subtick(i);
        const uint32_t bits = *reinterpret_cast<uint32_t*>(s + layout::kStepHasBits);
        if (bits & layout::kStepHasFwd) sum_f += *reinterpret_cast<float*>(s + layout::kStepFwdDelta);
        if (bits & layout::kStepHasLeft) sum_l += *reinterpret_cast<float*>(s + layout::kStepLeftDelta);
    }
    CHECK(std::fabs((1.0f + sum_f) - 0.3f) < 1e-5f && std::fabs((0.0f + sum_l) - (-0.6f)) < 1e-5f, "analog deltas sum to the new move (f=%.3f l=%.3f)", sum_f, sum_l);
}

static void test_pattern_scanner() {
    std::printf("[pattern scanner]\n");
    std::vector<uint8_t> code(4096, 0x90);
    const uint8_t sig[] = {0x48, 0x8B, 0x05, 0x11, 0x22, 0x33, 0x44, 0x4C, 0x8D};
    memcpy(&code[1000], sig, sizeof(sig));
    mem::Module m;
    m.base = reinterpret_cast<uintptr_t>(code.data());
    m.size = code.size();
    m.text = m.base;
    m.text_size = code.size();
    size_t n = 0;
    uintptr_t hit = mem::find_pattern(m, "48 8B 05 ? ? ? ? 4C 8D", &n);
    CHECK(hit == m.base + 1000 && n == 1, "wildcard match at +1000 (count %zu)", n);
    memcpy(&code[2000], sig, sizeof(sig));
    mem::find_pattern(m, "48 8B 05 ? ? ? ? 4C 8D", &n);
    CHECK(n == 2, "duplicate detected (uniqueness check), got %zu", n);
    CHECK(mem::find_pattern(m, "DE AD BE EF", &n) == 0 && n == 0, "no match returns 0");
    CHECK(mem::rel32(m.base + 1003) == m.base + 1003 + 4 + 0x44332211, "rel32 resolution");
}

// ---- a command's sub-tick steps, read back ------------------------------------------------------------------------------
struct StepRec {
    float when = 0.f, d_fwd = 0.f, d_left = 0.f, d_yaw = 0.f;
    uint32_t bits = 0;
    uint64_t button = 0;
    bool pressed = false;
};

static std::vector<StepRec> read_steps(const BaseCmd& base) {
    std::vector<StepRec> out;
    for (int i = 0; i < base.subtick_count(); ++i) {
        uint8_t* s = base.subtick(i);
        StepRec r;
        r.bits = *reinterpret_cast<uint32_t*>(s + layout::kStepHasBits);
        if (r.bits & layout::kStepHasWhen) r.when = *reinterpret_cast<float*>(s + layout::kStepWhen);
        if (r.bits & layout::kStepHasFwd) r.d_fwd = *reinterpret_cast<float*>(s + layout::kStepFwdDelta);
        if (r.bits & layout::kStepHasLeft) r.d_left = *reinterpret_cast<float*>(s + layout::kStepLeftDelta);
        if (r.bits & layout::kStepHasYaw) r.d_yaw = *reinterpret_cast<float*>(s + layout::kStepYawDelta);
        if (r.bits & layout::kStepHasButton) r.button = *reinterpret_cast<uint64_t*>(s + layout::kStepButton);
        if (r.bits & layout::kStepHasPressed) r.pressed = *reinterpret_cast<uint8_t*>(s + layout::kStepPressed) != 0;
        out.push_back(r);
    }
    return out;
}

static void test_edge_scan() {
    std::printf("[edge jump: four-ray scan over a drop]\n");

    // Synthetic ledge along the y axis: solid for x <= 0 at and below z = 0, nothing for x > 0. The player's origin sits at
    // z = 0 on the floor, like the real pawn origin. A ray starting inside the solid reports fraction 0 (what the engine does).
    const feat::RayFn ledge = [](const Vec3& a, const Vec3& b, float& f) {
        if (a.x <= 0.f) {
            f = 0.f;
            return true;
        }
        const float dx = b.x - a.x;
        f = dx >= 0.f ? 1.f : std::fmin(-a.x / dx, 1.f); // where the descending ray crosses x = 0
        return true;
    };

    const auto over = [&](float x, float offset) { return feat::edge_scan_over_void({x, 0.f, 0.f}, offset, ledge); };
    CHECK(!over(-20.f, 14.f) && !over(0.f, 14.f), "standing on the floor must not jump");
    CHECK(!over(8.f, 14.f), "half the footprint still over floor: no jump");
    CHECK(!over(13.5f, 14.f), "a sliver of the inner corners still touches the floor: no jump");
    CHECK(over(13.8f, 14.f), "all four corners over the drop: jump");
    CHECK(over(40.f, 14.f), "far past the edge: jump");

    // a failed trace never jumps
    const feat::RayFn broken = [](const Vec3&, const Vec3&, float&) { return false; };
    CHECK(!feat::edge_scan_over_void({40.f, 0.f, 0.f}, 14.f, broken), "an untraceable ray answers 'don't jump'");
    int traced = 0;
    const feat::RayFn counting = [&](const Vec3&, const Vec3&, float& f) {
        ++traced;
        f = 1.f;
        return true;
    };
    CHECK(feat::edge_scan_over_void({0.f, 0.f, 0.f}, 14.f, counting) && traced == 4, "all four corners are traced (%d)", traced);

    // the feature wrapper fails closed without the engine trace and never fires in the air
    cfg::reset_defaults();
    auto& S = cfg::get();
    S.master = true;
    S.edgejump.enabled = true;
    S.edgejump.live = true;
    {
        FakeCmd f;
        feat::Ctx c = make_ctx(f);
        c.s.on_ground = true;
        feat::run_edgejump(c);
        CHECK(!c.fired_edgejump && !(c.cmd.buttons() & Buttons::jump), "no engine trace available: no jump");
        c.s.on_ground = false;
        feat::run_edgejump(c);
        CHECK(!c.fired_edgejump, "never fires in the air");
    }
}

static void test_quickstop() {
    std::printf("[quick stop vs Source ground friction]\n");
    auto& S = cfg::get();
    cfg::reset_defaults();
    S.master = true;
    S.quickstop.enabled = true;
    S.quickstop.live = true;
    feat::Env env;
    const float dt = kTickInterval;

    for (float start : {250.f, 180.f, 90.f, 40.f}) {
        for (float heading : {0.f, 135.f, -70.f}) {
            const float dx = std::cos(heading * kDeg2Rad), dy = std::sin(heading * kDeg2Rad);
            Sim s{dx * start, dy * start};
            int ticks = 0;
            float worst_reverse = 0.f; // how far we overshoot into the opposite direction
            for (; ticks < 30 && s.speed() > 2.f; ++ticks) {
                FakeCmd f;
                feat::Ctx c = make_ctx(f);
                c.view_yaw = 33.f;
                c.s.on_ground = true;
                c.s.vel = {s.vx, s.vy, 0.f};
                c.s.speed2d = s.speed();
                feat::run_quickstop(c);
                s.ground_move(c.base.forward(), c.base.left(), c.view_yaw, 250.f, env.accelerate, env.friction, env.stop_speed, dt);
                worst_reverse = std::fmin(worst_reverse, s.vx * dx + s.vy * dy);
            }
            // reference: friction alone
            Sim idle{std::cos(heading * kDeg2Rad) * start, std::sin(heading * kDeg2Rad) * start};
            int idle_ticks = 0;
            for (; idle_ticks < 300 && idle.speed() > 2.f; ++idle_ticks)
                idle.ground_move(0.f, 0.f, 0.f, 250.f, env.accelerate, env.friction, env.stop_speed, dt);
            std::printf("    %3.0f u/s heading %4.0f: %2d ticks to stop (friction alone: %d), worst overshoot %.1f\n", start, heading, ticks, idle_ticks, worst_reverse);
            // Physical limit: ground accelerate (5.5*250/64 = 21.5 u/s per tick) + friction (~16-20 u/s per tick) is ~40 u/s
            // of deceleration per tick, so 250 u/s needs 6-8 ticks. Demand "close to that limit" and "much better than friction".
            CHECK(ticks <= 9 && ticks * 2 <= idle_ticks, "stop time %d ticks vs friction-only %d", ticks, idle_ticks);
            CHECK(worst_reverse > -6.f, "must not overshoot into the opposite direction (%.1f)", worst_reverse);
        }
    }

    // never fight a movement key
    FakeCmd f;
    feat::Ctx c = make_ctx(f);
    c.s.on_ground = true;
    c.s.vel = {200.f, 0.f, 0.f};
    c.s.speed2d = 200.f;
    c.user_buttons = Buttons::forward;
    c.user_fwd = 1.f;
    feat::run_quickstop(c);
    CHECK(c.base.forward() == 0.f, "quick stop must stay out while a key is held");
}

// A box (top z = 0, solid for x <= 0) with a pixel on its edge - a moving hull meets the top out to `band` past the edge, the straight-down
// trace only up to the edge. The trace stops 1/32 short of what it hits, like the engine. (The pixel finder's test.)
static bool ps_box_trace(const Vec3& from, const Vec3& to, const Vec3& mins, const Vec3& maxs, game::TraceOut& out, float band, bool box) {
    out = game::TraceOut{};
    out.fraction = 1.f;
    out.end_pos = to;
    if (!box)
        return true;
    const bool vertical = from.x == to.x && from.y == to.y;
    const float edge = vertical ? 0.f : band;
    const float lo[3] = {-4000.f - maxs.x, -1e6f, -4000.f - maxs.z}, hi[3] = {edge - mins.x, 1e6f, 0.f - mins.z};
    const float s[3] = {from.x, from.y, from.z}, d[3] = {to.x - from.x, to.y - from.y, to.z - from.z};
    float tin = -1e30f, tout = 1e30f, sign = 0.f;
    int axis = -1;
    for (int i = 0; i < 3; ++i) {
        if (d[i] == 0.f) {
            if (s[i] <= lo[i] || s[i] >= hi[i])
                return true;
            continue;
        }
        float t1 = (lo[i] - s[i]) / d[i], t2 = (hi[i] - s[i]) / d[i], n = -1.f;
        if (t1 > t2) {
            std::swap(t1, t2);
            n = 1.f;
        }
        if (t1 > tin) {
            tin = t1;
            axis = i;
            sign = n;
        }
        tout = std::min(tout, t2);
    }
    if (tin >= tout || tout <= 0.f || tin > 1.f)
        return true;
    if (tin < 0.f || axis < 0) {
        out.all_solid = true;
        out.fraction = 0.f;
        out.end_pos = from;
        return true;
    }
    const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    out.fraction = std::max(0.f, tin - 0.03125f / len);
    out.end_pos = from + (to - from) * out.fraction;
    out.normal = Vec3{axis == 0 ? sign : 0.f, axis == 1 ? sign : 0.f, axis == 2 ? sign : 0.f};
    return true;
}

// The pixel surf (the port of ps.txt as on 2026-10-13) against a wall at x = 100 (solid beyond): on the ground and with no wall it writes
// nothing; beside the wall in the slip band and falling it writes the yaw along the wall (leaned toward / away from it) and the sideways
// key; the camera turns unless "Silent" is on.
static void test_pixelsurf() {
    std::printf("[pixel surf]\n");
    auto& S = cfg::get();
    cfg::reset_defaults();
    bool wall = true;
    const feat::HullTrace trace = [&](const Vec3& from, const Vec3& to, const Vec3&, const Vec3& maxs, game::TraceOut& out) {
        out = game::TraceOut{};
        out.fraction = 1.f;
        out.end_pos = to;
        const float face = 100.f - maxs.x; // where the hull's centre meets the wall
        if (!wall || to.x <= from.x || to.x < face)
            return true;
        out.fraction = std::clamp((face - from.x) / (to.x - from.x), 0.f, 1.f);
        out.normal = Vec3{-1.f, 0.f, 0.f};
        out.end_pos = from + (to - from) * out.fraction;
        return true;
    };
    struct Run {
        bool active = false;
        float yaw = 0.f, left = 0.f;
        bool camera = false;
        float camera_yaw = 0.f;
    };
    const auto run = [&](float vz, bool ground, bool silent) {
        FakeCmd f(16);
        feat::Ctx c = make_ctx(f);
        c.s.on_ground = ground;
        c.s.health = 100;
        c.s.origin = c.s.tick_origin = Vec3{100.f - 16.f - 0.03125f, 0.f, 50.f}; // flush with the wall
        c.s.vel = c.s.tick_vel = Vec3{0.f, 250.f, vz};                         // running along it (+y)
        c.s.has_tick = true;
        c.s.mins = Vec3{-16.f, -16.f, 0.f};
        c.s.maxs = Vec3{16.f, 16.f, 72.f};
        c.base.set_view_yaw(90.f);
        c.view_yaw = 90.f;
        S.pixelsurf_silent = silent;
        Run r;
        feat::reset_pixelsurf();
        feat::run_pixelsurf_with(c, trace, [&](float, float yaw) {
            r.camera = true;
            r.camera_yaw = yaw;
        });
        r.active = c.pixelsurf_active;
        r.yaw = c.base.view_yaw();
        r.left = c.base.left() * c.left_sign;
        return r;
    };
    {
        const Run r = run(-6.25f, true, false);
        CHECK(!r.active && !r.camera, "on the ground: nothing written");
    }
    {
        wall = false;
        const Run r = run(-6.25f, false, false);
        CHECK(!r.active, "no wall: nothing written");
        wall = true;
    }
    const float lean_slip = std::asin(30.006001f / 250.f) * kRad2Deg, lean_fall = std::asin(29.933001f / 250.f) * kRad2Deg;
    {
        const Run r = run(-6.25f, false, false);
        const float off = std::fabs(normalize_yaw(r.yaw - 90.f));
        CHECK(r.active && std::fabs(off - lean_slip) < 0.05f, "slipping beside the wall: the yaw along it leaned %.3f (expected %.3f)", off, lean_slip);
        CHECK(std::fabs(std::fabs(r.left) - 1.f) < 0.01f, "the sideways key held (left %.2f)", r.left);
        CHECK(r.camera && std::fabs(normalize_yaw(r.camera_yaw - r.yaw)) < 0.01f, "the camera turned with it");
    }
    {
        const Run r = run(-120.f, false, false);
        const float off = std::fabs(normalize_yaw(r.yaw - 90.f));
        CHECK(r.active && std::fabs(off - lean_fall) < 0.05f, "falling beside the wall: leaned %.3f (expected %.3f)", off, lean_fall);
    }
    {
        const Run slip = run(-6.25f, false, false), fall = run(-120.f, false, false);
        CHECK(slip.left * fall.left < 0.f, "the key flips between slipping and falling (%.0f / %.0f)", slip.left, fall.left);
    }
    {
        const Run r = run(-6.25f, false, true);
        CHECK(r.active && !r.camera, "silent: the command turns, the camera does not");
    }
    S.pixelsurf_silent = false;
    {
        // the second method (the user's source): the same yaw, key and camera beside the wall; "pixelsurfed" told once, on the 2nd tick
        // slipping (or the 1st coming from a fall), once a tick however many calls a tick has
        const auto second = [&](float vz, int t, bool reset, bool& fired) {
            FakeCmd f(16);
            *reinterpret_cast<int*>(f.base + layout::kBaseClientTick) = 700 + t;
            feat::Ctx c = make_ctx(f);
            c.s.health = 100;
            c.s.origin = c.s.tick_origin = Vec3{100.f - 16.f - 0.03125f, 0.f, 50.f};
            c.s.vel = c.s.tick_vel = Vec3{0.f, 250.f, vz};
            c.s.has_tick = true;
            c.s.mins = Vec3{-16.f, -16.f, 0.f};
            c.s.maxs = Vec3{16.f, 16.f, 72.f};
            c.base.set_view_yaw(90.f);
            c.view_yaw = 90.f;
            if (reset)
                feat::reset_pixelsurf();
            Run r;
            feat::run_pixelsurf_second_with(c, trace, [&](float, float yaw) {
                r.camera = true;
                r.camera_yaw = yaw;
            });
            fired = c.fired_pixelsurf;
            r.active = c.pixelsurf_active;
            r.yaw = c.base.view_yaw();
            r.left = c.base.left() * c.left_sign;
            return r;
        };
        bool fired = false;
        const Run slip = second(-6.25f, 0, true, fired);
        const float off = std::fabs(normalize_yaw(slip.yaw - 90.f));
        CHECK(slip.active && std::fabs(off - lean_slip) < 0.05f && std::fabs(std::fabs(slip.left) - 1.f) < 0.01f && slip.camera,
              "second method, slipping beside the wall: leaned %.3f, key %.0f, camera %d", off, slip.left, slip.camera);
        CHECK(!fired, "second method: not told on its first tick slipping");
        int told = 0;
        for (int call = 0; call < 6; ++call) {
            second(-6.25f, 1, false, fired);
            told += fired ? 1 : 0;
        }
        CHECK(told == 1, "second method: told once on the 2nd tick, 6 calls (%d)", told);
        const Run fall = second(-120.f, 0, true, fired);
        CHECK(fall.active && fall.left * slip.left < 0.f, "second method: the key flips falling (%.0f / %.0f)", fall.left, slip.left);
        second(-6.25f, 1, false, fired);
        CHECK(fired, "second method: told on the 1st tick beside the wall coming from a fall");
        wall = false;
        const Run none = second(-6.25f, 2, true, fired);
        CHECK(!none.active, "second method: no wall, nothing written");
        wall = true;
    }
    {
        // the surf's detection: told after 2 ticks in the slip band beside the wall, counted once a tick (the hook runs 6 times a tick);
        // a touch while rising or falling fast is not one
        const auto ticks = [&](float vz, int n) {
            feat::reset_pixelsurf();
            int fired_on = -1;
            for (int t = 1; t <= n; ++t)
                for (int call = 0; call < 6; ++call) {
                    FakeCmd f(16);
                    *reinterpret_cast<int*>(f.base + layout::kBaseClientTick) = 500 + t;
                    feat::Ctx c = make_ctx(f);
                    c.s.health = 100;
                    c.s.origin = c.s.tick_origin = Vec3{100.f - 16.f - 0.03125f, 0.f, 50.f};
                    c.s.vel = c.s.tick_vel = Vec3{0.f, 250.f, vz};
                    c.s.has_tick = true;
                    c.s.mins = Vec3{-16.f, -16.f, 0.f};
                    c.s.maxs = Vec3{16.f, 16.f, 72.f};
                    c.base.set_view_yaw(90.f);
                    c.view_yaw = 90.f;
                    feat::run_pixelsurf_with(c, trace, nullptr);
                    if (c.fired_pixelsurf && fired_on < 0)
                        fired_on = t;
                }
            return fired_on;
        };
        CHECK(ticks(-6.25f, 1) < 0, "one tick in the slip band (6 calls): not told yet");
        CHECK(ticks(-6.25f, 3) == 2, "two ticks in the slip band: told on the second (%d)", ticks(-6.25f, 3));
        CHECK(ticks(290.f, 5) < 0 && ticks(-120.f, 5) < 0, "beside the wall rising or falling fast: never told");
    }
    {
        // the wall lost for a few ticks while still slipping: its yaw and key held 3 ticks, then let go; lost while falling: not held
        const auto lost = [&](float vz_after, int lost_ticks) {
            feat::reset_pixelsurf();
            float yaw_seen = 0.f;
            bool written_last = false;
            float yaw_last = 0.f;
            for (int t = 1; t <= 3 + lost_ticks; ++t) {
                wall = t <= 3;
                FakeCmd f(16);
                *reinterpret_cast<int*>(f.base + layout::kBaseClientTick) = 700 + t;
                feat::Ctx c = make_ctx(f);
                c.s.health = 100;
                c.s.origin = c.s.tick_origin = Vec3{100.f - 16.f - 0.03125f, 0.f, 50.f};
                c.s.vel = c.s.tick_vel = Vec3{0.f, 250.f, t <= 3 ? -6.25f : vz_after};
                c.s.has_tick = true;
                c.s.mins = Vec3{-16.f, -16.f, 0.f};
                c.s.maxs = Vec3{16.f, 16.f, 72.f};
                c.base.set_view_yaw(90.f);
                c.view_yaw = 90.f;
                feat::run_pixelsurf_with(c, trace, nullptr);
                if (t == 3)
                    yaw_seen = c.base.view_yaw();
                written_last = c.pixelsurf_active;
                yaw_last = c.base.view_yaw();
            }
            wall = true;
            return std::make_pair(written_last, yaw_last - yaw_seen);
        };
        const auto held = lost(-6.25f, 3), dropped = lost(-6.25f, 4), falling = lost(-120.f, 1);
        CHECK(held.first && std::fabs(held.second) < 0.01f, "the wall lost 3 ticks while slipping: its yaw held (%d, %.2f)", held.first, held.second);
        CHECK(!dropped.first, "lost a 4th tick: let go");
        CHECK(!falling.first, "lost while falling (not slipping): not held");
    }
    {
        // the assist, played by the air simulation, falling along the wall: on - pressed onto it (flush, where the routine's own scans take
        // over) at the air's 30 u/s toward it (4 units off: ~9 ticks, 12 off: ~26); off - nothing written
        const auto play = [&](bool assist_on, float off) {
            S.pixelsurf_assist = assist_on;
            feat::reset_pixelsurf();
            ebsim::Body b;
            b.origin = Vec3{100.f - 16.f - off, 0.f, 200.f};
            b.vel = Vec3{0.f, 250.f, -20.f};
            b.mins = Vec3{-16.f, -16.f, 0.f};
            b.maxs = Vec3{16.f, 16.f, 72.f};
            ebsim::World w;
            int first_flush = -1, written = 0;
            for (int t = 1; t <= 30; ++t) {
                FakeCmd f(16);
                *reinterpret_cast<int*>(f.base + layout::kBaseClientTick) = 900 + t;
                feat::Ctx c = make_ctx(f);
                c.s.health = 100;
                c.s.origin = c.s.tick_origin = b.origin;
                c.s.vel = c.s.tick_vel = b.vel;
                c.s.has_tick = true;
                c.s.mins = b.mins;
                c.s.maxs = b.maxs;
                c.base.set_view_yaw(90.f);
                c.view_yaw = 90.f;
                feat::run_pixelsurf_with(c, trace, nullptr);
                ebsim::Input in;
                if (c.pixelsurf_active) {
                    ++written;
                    const float y = (c.base.view_yaw() + 90.f) * kDeg2Rad, l = c.base.left() * c.left_sign;
                    in.wish = Vec3{std::cos(y) * l, std::sin(y) * l, 0.f} * 250.f;
                    if (first_flush < 0 && 100.f - 16.f - b.origin.x < 1.f)
                        first_flush = t;
                }
                ebsim::tick(b, w, trace, in);
            }
            S.pixelsurf_assist = false;
            return std::make_pair(written, first_flush);
        };
        const auto close_by = play(true, 4.f), farther = play(true, 12.f), off = play(false, 12.f);
        CHECK(close_by.second > 0 && close_by.second <= 12, "assist, 4 units off: flush on tick %d", close_by.second);
        CHECK(farther.second > 0 && farther.second <= 28, "assist, 12 units off: flush on tick %d", farther.second);
        CHECK(off.first == 0, "assist off: nothing written 12 units off (%d)", off.first);
    }
    {
        // fov: the wall's run (+y) 60 degrees off the view (yaw 30) - taken at fov 90, not at fov 30
        const auto at_view = [&](float view, int fov) {
            S.pixelsurf_fov = fov;
            FakeCmd f(16);
            feat::Ctx c = make_ctx(f);
            c.s.health = 100;
            c.s.origin = c.s.tick_origin = Vec3{100.f - 16.f - 0.03125f, 0.f, 50.f};
            c.s.vel = c.s.tick_vel = Vec3{0.f, 250.f, -6.25f};
            c.s.has_tick = true;
            c.s.mins = Vec3{-16.f, -16.f, 0.f};
            c.s.maxs = Vec3{16.f, 16.f, 72.f};
            c.base.set_view_yaw(view);
            c.view_yaw = view;
            feat::reset_pixelsurf();
            feat::run_pixelsurf_with(c, trace, nullptr);
            S.pixelsurf_fov = 90;
            return c.pixelsurf_active;
        };
        CHECK(at_view(30.f, 90) && !at_view(30.f, 30) && at_view(80.f, 30), "fov: a wall 60 degrees off taken at 90, not at 30; 10 off taken at 30");
    }
    {
        // acceleration: on the pixel the push, played by the air simulation beside the wall, adds speed along it and none off it
        S.pixelsurf_accel = true;
        FakeCmd f(16);
        feat::Ctx c = make_ctx(f);
        c.s.health = 100;
        ebsim::Body b;
        b.origin = Vec3{100.f - 16.f - 0.03125f, 0.f, 50.f};
        b.vel = Vec3{0.f, 250.f, -6.25f};
        b.mins = Vec3{-16.f, -16.f, 0.f};
        b.maxs = Vec3{16.f, 16.f, 72.f};
        c.s.origin = c.s.tick_origin = b.origin;
        c.s.vel = c.s.tick_vel = b.vel;
        c.s.has_tick = true;
        c.s.mins = b.mins;
        c.s.maxs = b.maxs;
        c.base.set_view_yaw(90.f);
        c.view_yaw = 90.f;
        float camera = -999.f;
        feat::reset_pixelsurf();
        feat::run_pixelsurf_with(c, trace, [&](float, float y) { camera = y; });
        const float y = c.base.view_yaw() * kDeg2Rad, fwd = c.base.forward() * c.fwd_sign;
        ebsim::Input in;
        in.wish = Vec3{std::cos(y) * fwd, std::sin(y) * fwd, 0.f} * 250.f;
        ebsim::World w;
        ebsim::tick(b, w, trace, in);
        CHECK(c.pixelsurf_active && b.vel.y > 250.5f && b.vel.x <= 0.01f, "acceleration: speed along the wall %.2f -> %.2f, across %.3f", 250.f,
              b.vel.y, b.vel.x);
        CHECK(std::fabs(normalize_yaw(camera - 90.f)) < 15.f, "acceleration: the camera stays along the wall (%.1f)", camera);
        S.pixelsurf_accel = false;
    }
    {
        // a diagonal wall (face x + y = 200) 0.8 units off the hull's corner: a 1-unit axis sweep comes only 0.71 closer (missed), the
        // diagonal sweep reaches it
        const float n = 0.70710678f;
        const feat::HullTrace diag = [&](const Vec3& from, const Vec3& to, const Vec3&, const Vec3& maxs, game::TraceOut& out) {
            out = game::TraceOut{};
            out.fraction = 1.f;
            out.end_pos = to;
            const float gap = (200.f - (from.x + from.y)) * n - (maxs.x + maxs.y) * n;
            const float move = ((to.x - from.x) + (to.y - from.y)) * n;
            if (move <= 0.f || move < gap)
                return true;
            out.fraction = std::clamp(gap / move, 0.f, 1.f);
            out.normal = Vec3{-n, -n, 0.f};
            out.end_pos = from + (to - from) * out.fraction;
            return true;
        };
        FakeCmd f(16);
        feat::Ctx c = make_ctx(f);
        c.s.health = 100;
        const float xy = (200.f - (0.8f + 32.f * n) / n) * 0.5f;
        c.s.origin = c.s.tick_origin = Vec3{xy, xy, 50.f};
        c.s.vel = c.s.tick_vel = Vec3{250.f * n, -250.f * n, -6.25f};
        c.s.has_tick = true;
        c.s.mins = Vec3{-16.f, -16.f, 0.f};
        c.s.maxs = Vec3{16.f, 16.f, 72.f};
        c.base.set_view_yaw(-45.f);
        c.view_yaw = -45.f;
        feat::reset_pixelsurf();
        feat::run_pixelsurf_with(c, diag, nullptr);
        const float off = std::fabs(normalize_yaw(c.base.view_yaw() + 45.f));
        CHECK(c.pixelsurf_active && std::fabs(off - lean_slip) < 0.05f, "a diagonal wall 0.8 units off: found, the yaw along it leaned %.3f", off);
    }
    feat::reset_pixelsurf();

    {
        // the pixel finder around a player 40 units off the box: it finds the box's face and finishes; nothing marked on a box with no pixel.
        // (Its edge check probes the overlaps just past the step to landing, where the game's pixels were when it found them in game on
        // 2026-10-22; this synthetic box has its pixel on the other side of the step, so it is not asked to find that one.)
        for (const float band : {0.05f, 0.f}) {
            const feat::HullTrace box = [&](const Vec3& from, const Vec3& to, const Vec3& mins, const Vec3& maxs, game::TraceOut& out) {
                return ps_box_trace(from, to, mins, maxs, out, band, true);
            };
            feat::PixelFinder finder;
            finder.start(Vec3{56.f, 0.f, 0.03125f}, Vec3{-16.f, -16.f, 0.f}, Vec3{16.f, 16.f, 72.f});
            ebsim::World w;
            for (int i = 0; i < 2000 && !finder.step(w, box, 400); ++i) {
            }
            if (band > 0.f)
                CHECK(finder.done() && finder.faces() > 0 && finder.edges() > 0, "pixel finder: the box's face and edge scanned (%d faces, %d edges)",
                      finder.faces(), finder.edges());
            else
                CHECK(finder.done() && finder.spots().empty(), "pixel finder: nothing on a box with no pixel (%zu)", finder.spots().size());
        }
    }
}

// The jump bug (the user's jumpbug.cpp) as the game calls it: 6 times on each tick's command (the frames), all with the tick's start state.
// Falling onto a floor at z 0 with the jump held. 3 units up at 300 u/s: the contact is in this tick (0.61) - every call writes the same
// five steps (the crouch at 0, out with the jump let go and pressed a unit above the floor, pressed again just after the contact),
// counted once. 6 units up: the contact is early in the next tick - the crouch in now and out at the tick's end, the next command
// presses the jump again at its start.
struct StepRec2 {
    uint64_t button;
    bool pressed;
    float when;
};
static std::vector<StepRec2> steps_of(const feat::Ctx& c) {
    std::vector<StepRec2> out;
    for (int i = 0; i < c.base.subtick_count(); ++i) {
        const uint8_t* st = c.base.subtick(i);
        if (st)
            out.push_back({*reinterpret_cast<const uint64_t*>(st + layout::kStepButton), *(st + layout::kStepPressed) != 0,
                           *reinterpret_cast<const float*>(st + layout::kStepWhen)});
    }
    return out;
}

static void test_jumpbug_frames() {
    std::printf("[jump bug (jumpbug.cpp), 6 calls a tick]\n");
    auto& S = cfg::get();
    cfg::reset_defaults();
    S.jumpbug.enabled = true;
    S.jumpbug.live = true;
    const feat::EdgebugTrace trace = [](const Vec3& from, const Vec3& to, const Vec3& mins, const Vec3&, game::TraceOut& out) {
        out = game::TraceOut{};
        const float floor = 0.f - mins.z; // the hull's origin on the floor
        if (to.z >= from.z || to.z > floor) {
            out.fraction = 1.f;
            out.end_pos = to;
            return true;
        }
        out.fraction = std::clamp((from.z - floor) / (from.z - to.z), 0.f, 1.f);
        out.normal = Vec3{0.f, 0.f, 1.f};
        out.end_pos = from + (to - from) * out.fraction;
        return true;
    };
    const auto call = [&](int seq, float z, float vz, bool ground, feat::Ctx& c, FakeCmd& f) {
        c = make_ctx(f);
        c.s.on_ground = ground;
        c.s.origin = c.s.tick_origin = Vec3{0.f, 0.f, z};
        c.s.vel = c.s.tick_vel = Vec3{200.f, 0.f, vz};
        c.s.has_tick = true;
        c.s.mins = Vec3{-16.f, -16.f, 0.f};
        c.s.maxs = Vec3{16.f, 16.f, 72.f};
        c.s.duck_speed = 8.f;
        c.s.last_duck_time = -1000.f;
        c.s.last_jump_tick = 400;
        c.cmd.buttons() |= Buttons::jump; // the player holds the jump
        *reinterpret_cast<int*>(f.cmd + layout::kCmdSequence) = seq;
        *reinterpret_cast<int*>(f.base + layout::kBaseClientTick) = seq;
        feat::run_jumpbug_with(c, trace);
    };
    const auto is = [](const StepRec2& s, uint64_t button, bool pressed, float when) {
        return s.button == button && s.pressed == pressed && std::fabs(s.when - when) < 0.001f;
    };

    feat::reset_jumpbug();
    int right = 0, fired = 0;
    std::vector<StepRec2> first;
    for (int k = 0; k < 6; ++k) {
        FakeCmd f(8);
        feat::Ctx c;
        call(500, 3.f, -300.f, false, c, f);
        const std::vector<StepRec2> st = steps_of(c);
        if (k == 0)
            first = st;
        right += st.size() == 5 && is(st[0], Buttons::duck, true, 0.f) && is(st[1], Buttons::duck, false, 26.f / 64.f) &&
                         is(st[2], Buttons::jump, false, 26.f / 64.f) && is(st[3], Buttons::jump, true, 26.f / 64.f) &&
                         is(st[4], Buttons::jump, true, 42.f / 64.f) && c.jumpbug_active
                     ? 1
                     : 0;
        fired += c.fired_jumpbug ? 1 : 0;
    }
    CHECK(right == 6, "in this tick: all 6 calls write the crouch at 0, out with the jump re-pressed at 26/64, pressed again at 42/64 (%d)", right);
    for (const StepRec2& s : first)
        std::printf("      step %s %s at %.4f\n", s.button == Buttons::jump ? "jump" : s.button == Buttons::duck ? "duck" : "other",
                    s.pressed ? "down" : "up", s.when);
    CHECK(fired == 1, "counted once (%d)", fired);
    {
        FakeCmd f(8);
        feat::Ctx c;
        call(501, 1.f, -12.f, false, c, f);
        CHECK(steps_of(c).empty() && !c.jumpbug_active, "once a fall: the next tick writes nothing");
    }

    feat::reset_jumpbug();
    {
        FakeCmd f(8);
        feat::Ctx c;
        call(600, 6.f, -300.f, false, c, f);
        const std::vector<StepRec2> st = steps_of(c);
        CHECK(st.size() == 2 && is(st[0], Buttons::duck, true, 0.f) && is(st[1], Buttons::duck, false, 1.f) && !c.fired_jumpbug,
              "across ticks: the crouch in at 0 and out at the tick's end (%zu steps)", st.size());
        FakeCmd g(8);
        feat::Ctx d;
        call(601, 1.f, -312.f, false, d, g);
        const std::vector<StepRec2> nx = steps_of(d);
        CHECK(nx.size() == 2 && is(nx[0], Buttons::jump, false, 0.f) && is(nx[1], Buttons::jump, true, 0.f) && d.fired_jumpbug,
              "the next command: the jump let go and pressed at its start (%zu steps)", nx.size());
    }

    {
        FakeCmd f(8);
        feat::Ctx c;
        c = make_ctx(f);
        c.cmd.buttons() |= Buttons::jump | Buttons::duck;
        c.s.origin = c.s.tick_origin = Vec3{0.f, 0.f, 3.f};
        c.s.vel = c.s.tick_vel = Vec3{200.f, 0.f, -300.f};
        c.s.has_tick = true;
        c.s.mins = Vec3{-16.f, -16.f, 0.f};
        c.s.maxs = Vec3{16.f, 16.f, 72.f};
        c.s.duck_speed = 8.f;
        c.s.last_duck_time = -1000.f;
        *reinterpret_cast<int*>(f.cmd + layout::kCmdSequence) = 800;
        feat::reset_jumpbug();
        feat::run_jumpbug_with(c, trace);
        CHECK(steps_of(c).empty() && !c.jumpbug_active, "the crouch held: nothing");
    }
    feat::reset_jumpbug();
}

static void test_graph() {
    std::printf("[velocity graph buffer]\n");
    feat::graph_clear();
    std::vector<feat::GraphSample> v;
    CHECK(feat::graph_copy(v, 10) == 0 && v.empty(), "an empty buffer yields nothing");

    for (int i = 0; i < 100; ++i)
        feat::graph_push({static_cast<float>(i), 0.f, i % 2 == 0});
    CHECK(feat::graph_copy(v, 30) == 30 && v.front().speed == 70.f && v.back().speed == 99.f, "newest 30 samples, oldest first");
    CHECK(feat::graph_copy(v, 500) == 100 && v.front().speed == 0.f && v.back().speed == 99.f, "asking for more than exists returns what exists");
    CHECK(v[3].ground == false && v[4].ground == true, "flags survive the copy");

    // wrap around the ring
    for (int i = 0; i < feat::kGraphCapacity + 50; ++i)
        feat::graph_push({1000.f + static_cast<float>(i), 0.f, false});
    const int got = feat::graph_copy(v, feat::kGraphCapacity + 10);
    CHECK(got == feat::kGraphCapacity, "capped at the ring size, got %d", got);
    CHECK(v.front().speed == 1050.f && v.back().speed == 1000.f + static_cast<float>(feat::kGraphCapacity + 49), "oldest samples dropped, order kept (%.0f .. %.0f)", v.front().speed, v.back().speed);
    bool ordered = true;
    for (size_t i = 1; i < v.size(); ++i)
        ordered &= v[i].speed == v[i - 1].speed + 1.f;
    CHECK(ordered, "samples stay contiguous across the wrap");

    feat::graph_clear();
    CHECK(feat::graph_copy(v, 10) == 0, "cleared");
}

// ---- jump bug planner ------------------------------------------------------------------------------------------------------
static const char* key_name_of(const StepRec& s) { return s.button == Buttons::jump ? "jump" : (s.button == Buttons::duck ? "duck" : "other"); }

static void test_subtick_replace() {
    std::printf("[sub-tick step list rewrite]\n");
    FakeCmd f(FakeCmd::kMaxSteps);
    BaseCmd base(UserCmd(f.cmd).base());
    subtick_add_analog(base, 0.10f, 0.5f, 0.f);                 // 0: analog (kept)
    subtick_add_button(base, Buttons::jump, true, 0.20f);       // 1: jump press (dropped below)
    subtick_add_button(base, Buttons::duck, true, 0.30f);       // 2: duck press (dropped below)
    subtick_add_button(base, 1ull << 7, true, 0.40f);           // 3: some other button (kept)

    // identical list: nothing happens
    {
        const StepSpec same[4] = {{0}, {1}, {2}, {3}};
        CHECK(subtick_replace(base, same, 4) && base.subtick_count() == 4, "the unchanged list is accepted as is");
    }
    // invalid: source out of range, source used twice -> refused, list untouched
    {
        const StepSpec bad_range[2] = {{0}, {9}};
        const StepSpec twice[2] = {{1}, {1}};
        CHECK(!subtick_replace(base, bad_range, 2) && base.subtick_count() == 4, "an out-of-range source is refused");
        CHECK(!subtick_replace(base, twice, 2) && base.subtick_count() == 4, "a source used twice is refused");
    }
    // keep 0 and 3, drop the jump / duck presses, add a duck down / up pair in between; times are kept as given (1.0 stays 1.0)
    {
        const StepSpec specs[4] = {{0}, {-1, 0.25f, Buttons::duck, true}, {3}, {-1, 1.0f, Buttons::duck, false}};
        CHECK(subtick_replace(base, specs, 4), "rewrite accepted");
        const auto steps = read_steps(base);
        CHECK(steps.size() == 4, "four steps, got %zu", steps.size());
        if (steps.size() == 4) {
            CHECK(steps[0].d_fwd == 0.5f && std::fabs(steps[0].when - 0.10f) < 1e-6f, "the analog step is kept untouched");
            CHECK(steps[1].button == Buttons::duck && steps[1].pressed && std::fabs(steps[1].when - 0.25f) < 1e-6f && steps[1].bits == 0x07, "new duck press: %s bits %02X", key_name_of(steps[1]), steps[1].bits);
            CHECK(steps[2].button == (1ull << 7) && std::fabs(steps[2].when - 0.40f) < 1e-6f, "the other button's step is kept");
            CHECK(steps[3].button == Buttons::duck && !steps[3].pressed && steps[3].when == 1.0f, "new duck release at exactly 1.0 (got %.4f)", steps[3].when);
        }
    }
    // the dropped steps were not lost: a later add can reuse them and the field stays consistent
    {
        CHECK(subtick_add_button(base, Buttons::jump, true, 0.5f) && base.subtick_count() == 5, "adding after a rewrite works");
    }
    // reorder only
    {
        FakeCmd g(FakeCmd::kMaxSteps);
        BaseCmd b2(UserCmd(g.cmd).base());
        subtick_add_analog(b2, 0.6f, 1.f, 0.f);
        subtick_add_analog(b2, 0.2f, 0.f, 1.f);
        const StepSpec swap[2] = {{1}, {0}};
        CHECK(subtick_replace(b2, swap, 2), "reorder accepted");
        const auto steps = read_steps(b2);
        CHECK(steps.size() == 2 && steps[0].d_left == 1.f && steps[1].d_fwd == 1.f, "the two steps swapped places");
    }
    // growing past the preallocated storage without an engine allocator fails cleanly and leaves the list alone
    {
        FakeCmd g(2);
        BaseCmd b2(UserCmd(g.cmd).base());
        subtick_add_analog(b2, 0.1f, 1.f, 0.f);
        subtick_add_analog(b2, 0.2f, 1.f, 0.f);
        const StepSpec grow[3] = {{0}, {1}, {-1, 0.3f, Buttons::duck, true}};
        CHECK(!subtick_replace(b2, grow, 3) && b2.subtick_count() == 2, "no allocator: refused, list untouched (%d)", b2.subtick_count());
    }
}


static void test_config() {
    std::printf("[config round trip]\n");
    cfg::reset_defaults();
    auto& S = cfg::get();
    S.minijump.enabled = true;
    S.minijump.bind.key = 0x20;
    S.minijump.bind.mode = 1;
    S.cam_fov_value = 42.5f;
    S.edgejump.enabled = true;
    S.graph = true;
    S.graph_w = 411;
    S.graph_x = 412.5f;
    S.graph_y = 77.25f;
    S.graph_fill = true;
    S.menu_color = 6;
    S.snap = false;
    S.fastladder.enabled = true;
    S.fastladder.bind.key = 0x51;
    S.fastladder.bind.mode = 2;
    S.vis_fog_color = {11, 22, 33, 44};
    CHECK(cfg::save(), "save");
    S.fastladder.enabled = false;
    S.fastladder.bind = cfg::Bind{};
    S.vis_fog_color = cfg::Rgba{};
    S.minijump.enabled = false;
    S.minijump.bind.key = 0;
    S.cam_fov_value = 0.f;
    S.edgejump.enabled = false;
    S.graph = false;
    S.graph_w = 0;
    S.graph_x = -1.f;
    S.graph_y = -1.f;
    S.graph_fill = false;
    S.menu_color = 0;
    S.snap = true;
    cfg::load();
    auto& L = cfg::get();
    CHECK(L.graph && L.graph_w == 411 && L.graph_fill && L.menu_color == 6 && !L.snap, "graph / menu colour / snap settings round trip");
    CHECK(std::fabs(L.graph_x - 412.5f) < 1e-3f && std::fabs(L.graph_y - 77.25f) < 1e-3f, "graph position round trip");
    CHECK(L.minijump.enabled && L.minijump.bind.key == 0x20 && L.minijump.bind.mode == 1, "bind round trip");
    CHECK(std::fabs(L.cam_fov_value - 42.5f) < 1e-3f, "float round trip");
    CHECK(L.edgejump.enabled, "feature flag round trip");
    CHECK(L.fastladder.enabled && L.fastladder.bind.key == 0x51 && L.fastladder.bind.mode == 2, "fast ladder feature + bind round trip");
    CHECK(L.vis_fog_color.r == 11 && L.vis_fog_color.g == 22 && L.vis_fog_color.b == 33 && L.vis_fog_color.a == 44, "colour round trip");
    cfg::reset_defaults();
    CHECK(!cfg::get().edgejump.enabled && !cfg::get().vis_world && !cfg::get().fastladder.enabled, "defaults: every optional feature is off");
    cfg::save(); // leave a clean default file behind
}

// Named configs (settings tab) in a scratch folder: never C:\doliprane_cs2.
static void test_named_configs() {
    std::printf("[named configs]\n");
    const char* root = "bin\\tests\\cfgroot";
    // a clean folder with only an old single config.txt in it (what a user of the old version has)
    CreateDirectoryA(root, nullptr);
    CreateDirectoryA("bin\\tests\\cfgroot\\configs", nullptr);
    WIN32_FIND_DATAA fd{};
    const HANDLE h = FindFirstFileA("bin\\tests\\cfgroot\\configs\\*.txt", &fd); // whatever an earlier run left
    if (h != INVALID_HANDLE_VALUE) {
        do
            DeleteFileA((std::string("bin\\tests\\cfgroot\\configs\\") + fd.cFileName).c_str());
        while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    for (const char* f : {"bin\\tests\\cfgroot\\current_config.txt", "bin\\tests\\cfgroot\\config.txt"})
        DeleteFileA(f);
    cfg::reset_defaults();
    cfg::get().graph_w = 333;
    cfg::set_path("bin\\tests\\cfgroot\\config.txt");
    CHECK(cfg::save(), "an old-style config.txt");
    cfg::set_config_root(root);
    cfg::set_path(nullptr);
    cfg::init_configs();
    std::vector<std::string> all = cfg::configs();
    CHECK(all.size() == 1 && all[0] == "default" && cfg::current_config() == "default", "the old config.txt becomes \"default\" and is in use");
    CHECK(GetFileAttributesA("bin\\tests\\cfgroot\\config.txt") != INVALID_FILE_ATTRIBUTES, "config.txt itself is kept");
    cfg::load();
    CHECK(cfg::get().graph_w == 333, "\"default\" holds its settings");

    auto& S = cfg::get();
    S.graph_w = 411;
    CHECK(cfg::create_config("alpha") == cfg::ConfigResult::Ok && cfg::current_config() == "alpha", "create \"alpha\": now in use");
    S.graph_w = 222;
    S.menu_color = 4;
    CHECK(cfg::create_config("Beta 2") == cfg::ConfigResult::Ok, "create \"Beta 2\"");
    CHECK(cfg::create_config("ALPHA") == cfg::ConfigResult::Exists, "a name that is there already (any case) is refused");
    for (const char* bad : {"", " x", "x ", "../evil", "a\\b", "a/b", "c:", "dots.txt", "123456789012345678901234567890123"})
        CHECK(cfg::create_config(bad) == cfg::ConfigResult::BadName, "a bad name is refused: '%s'", bad);
    all = cfg::configs();
    CHECK(all.size() == 3 && all[0] == "alpha" && all[1] == "Beta 2" && all[2] == "default", "the list: alpha, Beta 2, default (%zu)", all.size());

    CHECK(cfg::load_config("alpha") == cfg::ConfigResult::Ok && cfg::get().graph_w == 411 && cfg::get().menu_color != 4, "load \"alpha\": its own settings");
    CHECK(cfg::current_config() == "alpha", "\"alpha\" in use");
    cfg::get().graph_w = 999;
    CHECK(cfg::save_config("Beta 2") == cfg::ConfigResult::Ok, "save into \"Beta 2\"");
    CHECK(cfg::load_config("alpha") == cfg::ConfigResult::Ok && cfg::get().graph_w == 411, "\"alpha\" untouched by that");
    CHECK(cfg::load_config("Beta 2") == cfg::ConfigResult::Ok && cfg::get().graph_w == 999, "\"Beta 2\" has what was saved into it");
    CHECK(cfg::load_config("nope") == cfg::ConfigResult::Missing, "loading one that is not there");

    // the one in use is remembered for the next start
    cfg::init_configs();
    CHECK(cfg::current_config() == "Beta 2", "after a restart: \"Beta 2\" again (%s)", cfg::current_config().c_str());
    CHECK(cfg::save(), "save() writes the config in use");
    cfg::get().graph_w = 1;
    cfg::load();
    CHECK(cfg::get().graph_w == 999, "load() reads the config in use");

    // rename: the file moves, it stays in use
    CHECK(cfg::rename_config("Beta 2", "beta two") == cfg::ConfigResult::Ok && cfg::current_config() == "beta two", "rename the one in use");
    CHECK(cfg::rename_config("beta two", "alpha") == cfg::ConfigResult::Exists, "renaming onto a name that is taken");
    CHECK(cfg::rename_config("beta two", "a/b") == cfg::ConfigResult::BadName, "renaming to a bad name");
    CHECK(cfg::rename_config("beta two", "Beta 2") == cfg::ConfigResult::Ok && cfg::current_config() == "Beta 2", "and back");
    CHECK(cfg::load_config("Beta 2") == cfg::ConfigResult::Ok && cfg::get().graph_w == 999, "its settings came along");

    // the autosave: the config in use, a second after the last change
    {
        uint64_t t = 1000000;
        cfg::autosave(t);
        cfg::get().graph_w = 555;
        CHECK(!cfg::autosave(t += 600), "a change: not saved at once");
        CHECK(!cfg::autosave(t += 600), "nor while it might still be changing");
        CHECK(cfg::autosave(t += 600), "saved a second after it stopped changing");
        CHECK(!cfg::autosave(t += 600), "nothing new: nothing saved");
        cfg::get().graph_w = 1;
        cfg::load();
        CHECK(cfg::get().graph_w == 555, "the file has the change");
    }

    // import as a new config: named after the code, made unique
    cfg::get().graph_w = 777;
    const std::string code = cfg::export_code();
    cfg::get().graph_w = 1;
    cfg::ImportResult ir = cfg::import_as_config(code);
    CHECK(ir.status == cfg::ImportStatus::Ok && ir.name == "Beta 3" && cfg::current_config() == "Beta 3" && cfg::get().graph_w == 777,
          "imported as \"%s\" (the code's name \"Beta 2\" was taken)", ir.name.c_str());
    CHECK(cfg::load_config("Beta 2") == cfg::ConfigResult::Ok && cfg::get().graph_w == 555, "\"Beta 2\" untouched by the import");
    CHECK(cfg::delete_config("Beta 3") == cfg::ConfigResult::Ok, "delete the imported one");
    CHECK(cfg::load_config("Beta 2") == cfg::ConfigResult::Ok, "back to \"Beta 2\"");

    CHECK(cfg::delete_config("Beta 2") == cfg::ConfigResult::Ok, "delete \"Beta 2\"");
    all = cfg::configs();
    CHECK(all.size() == 2 && cfg::current_config() == "alpha" && cfg::get().graph_w == 411, "it is gone; the first one left is loaded and in use");
    CHECK(cfg::delete_config("Beta 2") == cfg::ConfigResult::Missing, "deleting it again");
    CHECK(cfg::delete_config("../config") == cfg::ConfigResult::BadName, "nothing outside the folder can be deleted");
    CHECK(GetFileAttributesA("bin\\tests\\cfgroot\\config.txt") != INVALID_FILE_ATTRIBUTES, "config.txt is still there");

    // back to the scratch file the other tests use
    cfg::set_config_root(nullptr);
    cfg::set_path("bin\\tests\\scratch_config.txt");
    cfg::reset_defaults();
}

// Export / import: a config as one line of text, and back; codes from other versions; damaged ones; a pasted config file.
static void test_export_import() {
    std::printf("[export / import]\n");
    CHECK(cfg::code_ids_unique(), "every setting has its own id in a code");
    cfg::reset_defaults();
    CHECK(cfg::export_code().size() < 40, "the defaults make a tiny code (%zu characters)", cfg::export_code().size());

    // a config that differs a lot: features, binds, colours, floats
    auto& S = cfg::get();
    S.minijump.enabled = true;
    S.minijump.bind.key = 0x20;
    S.minijump.bind.mode = 1;
    S.cam_fov_value = 42.5f;
    S.edgejump.enabled = true;
    S.jumpbug.bind.key = 0x06;
    S.fastladder.enabled = true;
    S.thirdperson.enabled = true;
    S.thirdperson_distance = 120.f;
    S.cam_vm_x = -7.5f;
    S.scope_overlay = true;
    S.scope_style = 2;
    S.scope_color = {12, 34, 56, 78};
    S.vis_fog_color = {200, 10, 20, 90};
    S.radio_volume = 35;
    S.spectator_list = true;
    S.vis_gamma_value = 2.7f;
    S.vis_dof_far_blurry = -123.4567f;
    S.menu_color = 8;
    // what belongs to this PC
    S.menu_key = 0x2E;
    S.menu_scale = 150;
    S.graph_x = 1591.5f;
    strcpy_s(S.buddy_name, "mine");
    const cfg::Settings before = S;
    const std::string code = cfg::export_code();
    std::printf("  code: %zu characters\n", code.size());
    CHECK(code.rfind("dlp3.", 0) == 0, "it starts with dlp3.");
    CHECK(code.size() < 320, "short enough for a chat message (%zu)", code.size());
    CHECK(S.minijump.enabled && S.menu_key == 0x2E && S.thirdperson_distance == 120.f && before.cam_vm_x == S.cam_vm_x, "exporting changes nothing");
    bool clean = true;
    for (size_t i = 5; i < code.size(); ++i)
        clean = clean && ((code[i] >= '0' && code[i] <= '9') || (code[i] >= 'A' && code[i] <= 'Z' && !std::strchr("ILOU", code[i])));
    CHECK(clean, "after dlp3. only digits and capitals: nothing a chat app formats (no _ for italics, no * or ~)");

    // the friend's PC: other settings of its own, then the code
    cfg::reset_defaults();
    S.menu_key = 0x2D;
    S.menu_scale = 100;
    S.graph_x = 10.f;
    strcpy_s(S.buddy_name, "theirs");
    S.quickstop.enabled = true; // not in the code: back to its default
    cfg::ImportResult r = cfg::import_code("  " + code.substr(0, 20) + "\n" + code.substr(20) + " \n");
    CHECK(r.status == cfg::ImportStatus::Ok, "the code loads (spaces and a line break in it)");
    CHECK(r.applied > 15 && r.unknown == 0, "it held the changed settings (%d, %d unknown)", r.applied, r.unknown);
    CHECK(S.minijump.enabled && S.minijump.bind.key == 0x20 && S.minijump.bind.mode == 1 && S.edgejump.enabled && S.jumpbug.bind.key == 0x06 &&
              S.fastladder.enabled && S.thirdperson.enabled,
          "features and binds");
    CHECK(std::fabs(S.cam_fov_value - 42.5f) < 1e-4f && std::fabs(S.vis_gamma_value - 2.7f) < 1e-4f && std::fabs(S.vis_dof_far_blurry + 123.4567f) < 1e-3f &&
              S.thirdperson_distance == 120.f && S.cam_vm_x == -7.5f,
          "floats, negative too");
    CHECK(S.scope_overlay && S.scope_style == 2 && S.scope_color.r == 12 && S.scope_color.a == 78 && S.vis_fog_color.g == 10 && S.vis_fog_color.a == 90,
          "colours");
    CHECK(S.radio_volume == 35 && S.spectator_list && S.menu_color == 8, "the radio's volume, the spectator list, the menu colour");
    CHECK(!S.quickstop.enabled, "a setting not in the code is the default again");
    CHECK(S.menu_key == 0x2D && S.menu_scale == 100 && S.graph_x == 10.f && std::strcmp(S.buddy_name, "theirs") == 0,
          "the menu key, menu size, box position and texts stay this PC's");

    // what chat apps do to a code on its way: a code block around it, line wraps, spaces, invisible characters, all lower case, text after it
    {
        std::string mangled = "here: ```\n";
        for (size_t i = 0; i < code.size(); ++i) {
            const char ch = code[i];
            mangled += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (i % 40 == 39)
                mangled += "\r\n";
            else if (i % 17 == 16)
                mangled += "\xE2\x80\x8B"; // a zero-width space
            else if (i % 23 == 22)
                mangled += "\xC2\xA0"; // a no-break space
        }
        mangled += "\n``` thanks bro, use it well!";
        cfg::reset_defaults();
        const cfg::ImportResult m = cfg::import_code(mangled);
        CHECK(m.status == cfg::ImportStatus::Ok && m.applied == r.applied && S.minijump.enabled && S.thirdperson_distance == 120.f,
              "a code mangled by a chat still loads (%d settings)", m.applied);
    }
    // the codes of before (dlp2., base64url) still load when they arrive whole; one that lost its "_" (Discord's italics) is damaged
    {
        std::string v2;
        for (int v = 1; v < 400 && v2.find('_') == std::string::npos; ++v)
            v2 = cfg::encode_code_for_tests("old", {{"minijump.enabled", 0, 1}, {"camera.fov.value", 2, 1000 + v * 7919}}, 2);
        cfg::reset_defaults();
        CHECK(v2.rfind("dlp2.", 0) == 0 && cfg::import_code(v2).status == cfg::ImportStatus::Ok && S.minijump.enabled, "a whole dlp2. code loads");
        std::string eaten;
        for (const char c : v2)
            if (c != '_')
                eaten += c;
        CHECK(v2.find('_') != std::string::npos && cfg::import_code(eaten).status == cfg::ImportStatus::Damaged,
              "a dlp2. code whose \"_\" a chat took for italics: damaged (why the format changed)");
    }

    // another version: a setting this build does not have is skipped, the rest still loads
    const std::string future = cfg::encode_code_for_tests("future", {{"minijump.enabled", 0, 1}, {"some.new.option", 1, 7}, {"camera.fov.value", 2, 335000}});
    cfg::reset_defaults();
    r = cfg::import_code(future);
    CHECK(r.status == cfg::ImportStatus::Ok && r.applied == 2 && r.unknown == 1 && r.name == "future", "a code from another version: %d applied, %d skipped", r.applied, r.unknown);
    CHECK(S.minijump.enabled && std::fabs(S.cam_fov_value - 33.5f) < 1e-4f, "its known settings are there");
    // out-of-range values are kept inside the setting's range
    r = cfg::import_code(cfg::encode_code_for_tests("x", {{"scope.color.r", 1, 900}, {"minijump.key", 1, -5}, {"minijump.mode", 1, 9}}));
    CHECK(r.status == cfg::ImportStatus::Ok && S.scope_color.r == 255 && S.minijump.bind.key == 0 && S.minijump.bind.mode == 2, "values clamped: %d %d %d",
          S.scope_color.r, S.minijump.bind.key, S.minijump.bind.mode);

    // a config file's text pasted instead of a code
    cfg::reset_defaults();
    r = cfg::import_code("# doliprane config\r\nminijump.enabled=1\r\ncamera.fov.value=12.5000\r\nnot.a.setting=3\r\nmenu_key=70\r\n");
    CHECK(r.status == cfg::ImportStatus::Ok && r.applied == 2 && r.unknown == 1, "pasted key=value lines: %d applied, %d unknown", r.applied, r.unknown);
    CHECK(S.minijump.enabled && std::fabs(S.cam_fov_value - 12.5f) < 1e-4f && S.menu_key == 0x2D, "their values, the menu key stays");

    // the spectator list's old name (from when it was part of the ESP) still loads
    cfg::reset_defaults();
    r = cfg::import_code("esp.spectators=1\nesp.no_such_setting=1\n");
    CHECK(r.status == cfg::ImportStatus::Ok && S.spectator_list && r.applied == 1 && r.unknown == 1,
          "esp.spectators -> the spectator list; a setting that does not exist is skipped (%d, %d)", r.applied, r.unknown);

    // what is not a working code changes nothing
    cfg::reset_defaults();
    S.minijump.enabled = false;
    CHECK(cfg::import_code("").status == cfg::ImportStatus::Empty, "empty");
    CHECK(cfg::import_code("hello there").status == cfg::ImportStatus::NotACode, "plain text: not a code");
    CHECK(cfg::import_code("dlp1.AQIDBAUGBwg").status == cfg::ImportStatus::OldCode, "a share code of before: old");
    CHECK(cfg::import_code(code.substr(0, code.size() - 6)).status == cfg::ImportStatus::Damaged, "a code cut short: damaged");
    std::string changed = code;
    changed[changed.size() / 2] = changed[changed.size() / 2] == 'A' ? 'B' : 'A';
    CHECK(cfg::import_code(changed).status == cfg::ImportStatus::Damaged, "one character changed: damaged");
    CHECK(cfg::import_code("dlp2.!!!").status == cfg::ImportStatus::Damaged, "not base64: damaged");
    CHECK(cfg::import_code("dlp3.").status == cfg::ImportStatus::Damaged && cfg::import_code("dlp3.ZZZZ").status == cfg::ImportStatus::Damaged,
          "a dlp3. code with nothing (or too little) after it: damaged");
    CHECK(!S.minijump.enabled, "none of those changed anything");
    cfg::reset_defaults();
}

static void test_watchdog() {
    const unsigned long long t = GetTickCount64();
    watchdog::begin(watchdog::kRender, "menu: inventory");
    watchdog::check(t + 500);
    CHECK(std::strlen(watchdog::last_report_for_tests()) == 0, "a half-second frame is not reported: \"%s\"", watchdog::last_report_for_tests());
    watchdog::stage(watchdog::kRender, "hud and watermark");
    watchdog::check(t + watchdog::kStuckMs + 600);
    const std::string stuck = watchdog::last_report_for_tests();
    CHECK(stuck.find("render thread") != std::string::npos && stuck.find("\"hud and watermark\"") != std::string::npos,
          "stuck report names the thread and its step: \"%s\"", stuck.c_str());
    watchdog::check(t + watchdog::kStuckMs + 900);
    CHECK(stuck == watchdog::last_report_for_tests(), "reported once per stuck frame: \"%s\"", watchdog::last_report_for_tests());
    watchdog::end(watchdog::kRender);
    watchdog::check(t + watchdog::kStuckMs + 1500);
    const std::string back = watchdog::last_report_for_tests();
    CHECK(back.find("came back") != std::string::npos && back.find("\"hud and watermark\"") != std::string::npos,
          "the comeback is reported with the step: \"%s\"", back.c_str());
    // a new quick frame on the main thread: nothing more
    watchdog::begin(watchdog::kMain, "inventory: equipping");
    watchdog::end(watchdog::kMain);
    watchdog::check(t + 10000);
    CHECK(back == watchdog::last_report_for_tests(), "ended frames are never stuck: \"%s\"", watchdog::last_report_for_tests());
}

int main() {
    // Never touch the real config: save()/load() in these tests go to a scratch file next to the test binary.
    cfg::set_path("bin\\tests\\scratch_config.txt");
    test_layout_helpers();
    test_pattern_scanner();
    test_quickstop();
    test_edge_scan();
    test_pixelsurf();
    test_jumpbug_frames();
    test_subtick_replace();
    test_graph();
    test_config();
    test_named_configs();
    test_export_import();
    test_watchdog();
    std::printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
