// The edge bug, closed loop, offline: falls past a box's edge, the feature planning every tick from the "game"'s state, the game being
// CS2's air movement (edgebug_sim.hpp) run on what the feature wrote into the command, with a small error on every tick (the game and
// the prediction never agree to the last hundredth: the 2026-10-24 log has plans lost to 0.01 units). Prints how many falls each method
// turned into an edge bug, and why the others were missed. Usage: edgebug_bench [falls] [noise units] [seed] [method] [fall]
//   method: 0 nothing, 1 assisted, 2 classic as it was (strafe.one's first), 3 classic as it is (the assisted search first), 4 the oracle
//   (is any fixed plan from the first tick an edge bug: the bound the search is measured against; slow). Given: that one only, with its
//   log (bin/tests/edgebug_bench_log.txt, a line per fall); with a fall number too: only that fall, a line per tick.
#include "config.hpp"
#include "core/log.hpp"
#include "features/edgebug.hpp"
#include "features/edgebug_sim.hpp"
#include "features/strafe_one.hpp"
#include "sdk/subtick.hpp"
#include "sdk/usercmd.hpp"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>

using namespace sdk;
namespace ebsim = feat::ebsim;

struct FakeCmd {
    static constexpr int kMaxSteps = 32;
    alignas(16) uint8_t cmd[0x98];
    alignas(16) uint8_t base[0x100];
    alignas(16) uint8_t steps[kMaxSteps][0x40];
    alignas(16) uint8_t rep[8 + 8 * kMaxSteps];
    alignas(16) uint8_t angles[0x30];

    FakeCmd() {
        memset(this, 0, sizeof(*this));
        *reinterpret_cast<uint8_t**>(cmd + layout::kCmdBase) = base;
        *reinterpret_cast<uint8_t**>(base + layout::kBaseViewAngles) = angles;
        *reinterpret_cast<int*>(rep) = kMaxSteps;
        for (int i = 0; i < kMaxSteps; ++i)
            reinterpret_cast<uint8_t**>(rep + 8)[i] = steps[i];
        *reinterpret_cast<uint8_t**>(base + layout::kBaseSubtick + layout::kRepRep) = rep;
        *reinterpret_cast<int*>(base + layout::kBaseSubtick + 0xC) = kMaxSteps;
    }
};

// A box: x <= 0, z <= 0 solid (its top edge runs along y at x 0, z 0); nothing else.
bool box_trace(const Vec3& from, const Vec3& to, const Vec3& mins, const Vec3& maxs, game::TraceOut& out) {
    out = game::TraceOut{};
    out.fraction = 1.f;
    out.end_pos = to;
    const float lo[3] = {-4000.f - maxs.x, -1e6f, -4000.f - maxs.z}, hi[3] = {0.f - mins.x, 1e6f, 0.f - mins.z};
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

// What the command asks of the tick: the crouch (and when it changes), the keys (as a world wish, held to `wish_until`).
ebsim::Input decode(const feat::Ctx& c, float last_f, float last_l, float yaw, bool duck_before) {
    ebsim::Input in;
    in.duck = (c.cmd.buttons() & Buttons::duck) != 0;
    in.duck_at = 0.f;
    float F = last_f, L = last_l, until = -1.f;
    bool any = false;
    struct S {
        float when, df, dl;
        bool analog;
    };
    S st[32];
    int n = 0;
    for (int i = 0; i < c.base.subtick_count() && n < 32; ++i) {
        const uint8_t* p = c.base.subtick(i);
        if (!p)
            continue;
        const uint32_t has = *reinterpret_cast<const uint32_t*>(p + layout::kStepHasBits);
        const float when = *reinterpret_cast<const float*>(p + layout::kStepWhen);
        if (has & layout::kStepHasButton) {
            if (*reinterpret_cast<const uint64_t*>(p + layout::kStepButton) == Buttons::duck && in.duck != duck_before)
                in.duck_at = when;
            continue;
        }
        const float df = (has & layout::kStepHasFwd) ? *reinterpret_cast<const float*>(p + layout::kStepFwdDelta) : 0.f;
        const float dl = (has & layout::kStepHasLeft) ? *reinterpret_cast<const float*>(p + layout::kStepLeftDelta) : 0.f;
        st[n++] = S{when, df, dl, true};
    }
    std::sort(st, st + n, [](const S& a, const S& b) { return a.when < b.when; });
    float on_f = 0.f, on_l = 0.f;
    for (int i = 0; i < n; ++i) {
        F += st[i].df;
        L += st[i].dl;
        if (std::fabs(F) > 0.01f || std::fabs(L) > 0.01f) {
            on_f = F;
            on_l = L;
            any = true;
        } else if (any && until < 0.f) {
            until = st[i].when;
        }
    }
    if (n == 0) {
        on_f = F;
        on_l = L;
        any = std::fabs(F) > 0.01f || std::fabs(L) > 0.01f;
    }
    if (any) {
        const float y = yaw * kDeg2Rad, cy = std::cos(y), sy = std::sin(y);
        Vec3 d{on_f * cy - on_l * sy, on_f * sy + on_l * cy, 0.f};
        const float len = std::sqrt(d.x * d.x + d.y * d.y);
        if (len > 0.f)
            in.wish = d * (250.f / len);
        in.wish_until = until < 0.f ? 1.f : until;
    }
    return in;
}


// The oracle: is there any fixed plan from the first tick (the crouch at any tick, any whole-key combination at any strength, steady or
// whole ticks from now) that ends a tick on the edge? Noise-free, a grid on the strength with halving where the outcome flips.
enum class Res { eb, landed, past, other };
Res play(ebsim::Body b, const ebsim::World& w, int crouch_tick, int dir, float amount, bool front, float yaw) {
    static const int F[9] = {0, 1, 1, 0, -1, -1, -1, 0, 1}, L[9] = {0, 0, 1, 1, 1, 0, -1, -1, -1};
    const float y = yaw * kDeg2Rad, cy = std::cos(y), sy = std::sin(y);
    Vec3 d{F[dir] * cy - L[dir] * sy, F[dir] * sy + L[dir] * cy, 0.f};
    const float len = std::sqrt(d.x * d.x + d.y * d.y);
    if (len > 0.f)
        d = d * (250.f / len);
    for (int k = 0; k < 160; ++k) {
        ebsim::Input in;
        in.duck = crouch_tick >= 0 && k >= crouch_tick;
        if (dir > 0) {
            const float a = front ? std::min(1.f, amount - static_cast<float>(k)) : amount;
            if (a > 0.f) {
                in.wish = d;
                in.wish_until = a >= 0.999f ? 1.f : a;
            }
        }
        const ebsim::TickResult r = ebsim::tick(b, w, box_trace, in);
        if (ebsim::fall_slowed(r, b) && !r.on_ground)
            return Res::eb;
        if (r.stuck)
            return Res::other;
        if (r.on_ground)
            return Res::landed;
        if (b.origin.z < -40.f)
            return Res::past;
    }
    return Res::other;
}

bool oracle(const ebsim::Body& b, const ebsim::World& w, float yaw) {
    for (int ct = -1; ct < 48; ++ct) {
        if (play(b, w, ct, 0, 0.f, false, yaw) == Res::eb)
            return true;
        for (int dir = 1; dir <= 8; ++dir)
            for (const bool front : {false, true}) {
                const int n = front ? 40 : 24;
                Res prev = Res::other;
                float prev_a = 0.f;
                for (int i = 1; i <= n; ++i) {
                    const float a = front ? static_cast<float>(i) * 0.75f : static_cast<float>(i) / n;
                    const Res r = play(b, w, ct, dir, a, front, yaw);
                    if (r == Res::eb)
                        return true;
                    if (i > 1 && r != prev && (r == Res::landed || r == Res::past) && (prev == Res::landed || prev == Res::past)) {
                        float lo = prev_a, hi = a;
                        for (int j = 0; j < 14; ++j) {
                            const float m = (lo + hi) * 0.5f;
                            const Res rm = play(b, w, ct, dir, m, front, yaw);
                            if (rm == Res::eb)
                                return true;
                            (rm == prev ? lo : hi) = m;
                        }
                    }
                    prev = r;
                    prev_a = a;
                }
            }
    }
    return false;
}

enum Method { kNone, kAssisted, kClassicOld, kClassicNew, kOracle };
int only = -1; // one method (0 ... 4), with its log
int one_fall = -1; // only this fall played (the others drawn and skipped)

struct Outcome {
    int hits = 0, falls = 0;
    int fired_missed = 0;  // the plan had the edge bug on this tick, the game did not
    int planned_end = 0;   // a plan was held on the last tick, the fall still landed / went past
    int never = 0;         // no plan at any tick
    int landed = 0, past = 0;
    double ms = 0.0;
};

Outcome run(Method m, int falls, float noise, unsigned seed) {
    auto& S = cfg::get();
    cfg::reset_defaults();
    S.master = true;
    S.edgebug.enabled = true;
    S.edgebug.live = true;
    S.edgebug_ticks = 64;
    S.edgebug_method = m == kAssisted ? 0 : 1;
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> U(0.f, 1.f);
    static feat::Env env;
    Outcome o;
    const auto t0 = std::chrono::steady_clock::now();
    const feat::EdgebugTrace trace = box_trace;
    for (int f = 0; f < falls; ++f) {
        feat::reset_edgebug();
        feat::reset_strafe_one();
        // a fall that crosses the box's top (z 0) with the hull's back side within 24 units of the edge, moving away from it
        const float vx = 60.f + 290.f * U(rng), vy = -60.f + 120.f * U(rng), vz0 = -250.f + 500.f * U(rng), h = 20.f + 180.f * U(rng);
        const float g = 800.f, T = (vz0 + std::sqrt(vz0 * vz0 + 2.f * g * h)) / g;
        const float u = -24.f + 48.f * U(rng);
        ebsim::Body b;
        b.origin = Vec3{u + 16.f - vx * T, 0.f, h};
        const float b0x = b.origin.x;
        b.vel = Vec3{vx, vy, vz0};
        b.mins = Vec3{-16.f, -16.f, 0.f};
        b.maxs = Vec3{16.f, 16.f, 72.f};
        const float yaw = -180.f + 360.f * U(rng);
        std::mt19937 noise_rng(seed * 7919u + static_cast<unsigned>(f)); // the same falls for every method, whatever each one draws
        if (one_fall >= 0 && f != one_fall)
            continue;
        ebsim::World w;
        std::int64_t tick = 1000 + f * 400;
        b.time = static_cast<float>(tick) * w.dt;
        float last_f = 0.f, last_l = 0.f;
        if (m == kOracle) {
            const bool can = oracle(b, w, yaw);
            o.hits += can ? 1 : 0;
            ++o.falls;
            if (only >= 0)
                LOGI("bench: fall %d %s - start x %.2f z %.2f, v %.1f %.1f %.1f, edge crossing %.2f", f, can ? "POSSIBLE" : "impossible", b0x, h, vx, vy, vz0, u);
            continue;
        }
        bool hit = false, fired_end = false, active_end = false, ever = false, on_top = false;
        for (int k = 0; k < 160; ++k, ++tick) {
            FakeCmd fc;
            feat::Ctx c;
            c.cmd = UserCmd(fc.cmd);
            c.base = BaseCmd(fc.base);
            c.env = &env;
            c.s.valid = true;
            c.s.move_type = feat::kMoveWalk;
            c.s.max_speed = 250.f;
            c.s.surface_friction = 1.f;
            c.s.gravity_scale = 1.f;
            c.s.health = 100;
            c.s.origin = c.s.tick_origin = b.origin;
            c.s.vel = c.s.tick_vel = b.vel;
            c.s.has_tick = true;
            c.s.mins = b.mins;
            c.s.maxs = b.maxs;
            c.s.on_ground = false;
            c.s.desires_duck = b.duck_held;
            c.s.duck_speed = b.duck_speed;
            c.s.last_duck_time = b.last_duck_time;
            c.s.last_cmd_fwd = last_f;
            c.s.last_cmd_left = last_l;
            c.view_yaw = yaw;
            c.base.set_view_yaw(yaw);
            *reinterpret_cast<int*>(fc.base + layout::kBaseClientTick) = static_cast<int>(tick);
            if (b.duck_held)
                c.cmd.buttons() |= Buttons::duck;
            c.user_buttons = c.cmd.buttons();
            if (m == kAssisted) {
                feat::run_edgebug_with(c, trace);
            } else if (m == kClassicOld) {
                feat::run_edgebug_s1(c, trace);
                if (!c.edgebug_active)
                    feat::run_edgebug_with(c, trace);
            } else if (m == kClassicNew) {
                feat::run_edgebug_method(c, trace);
            }
            const ebsim::Input in = decode(c, last_f, last_l, yaw, b.duck_held);
            if (one_fall >= 0)
                LOGI("bench:   tick %d - x %.3f z %.3f, v %.2f %.2f %.2f%s; wrote %s, keys %.0f %.0f until %.3f, duck %d at %.2f", k, b.origin.x, b.origin.z,
                     b.vel.x, b.vel.y, b.vel.z, b.crouched ? " crouched" : "", c.edgebug_active ? "a plan" : "nothing", in.wish.x, in.wish.y,
                     in.wish_until, in.duck ? 1 : 0, in.duck_at);
            last_f = c.base.forward();
            last_l = c.base.left();
            const ebsim::TickResult r = ebsim::tick(b, w, trace, in);
            fired_end = c.fired_edgebug;
            active_end = c.edgebug_active;
            ever = ever || c.edgebug_active;
            if (ebsim::fall_slowed(r, b) && !r.on_ground) {
                hit = true;
                break;
            }
            if (r.on_ground || r.stuck || b.origin.z < -40.f) {
                on_top = r.on_ground;
                break;
            }
            // the game and the prediction part: a little off every tick
            b.origin.x += noise * (2.f * U(noise_rng) - 1.f);
            b.origin.y += noise * (2.f * U(noise_rng) - 1.f);
            b.vel.x += noise * 8.f * (2.f * U(noise_rng) - 1.f);
        }
        if (only >= 0)
            LOGI("bench: fall %d %s - start x %.2f z %.2f, v %.1f %.1f %.1f, edge crossing %.2f", f, hit ? "HIT" : "miss", b0x, h, vx, vy, vz0, u);
        o.hits += hit ? 1 : 0;
        if (!hit) {
            o.fired_missed += fired_end ? 1 : 0;
            o.planned_end += !fired_end && active_end ? 1 : 0;
            o.never += ever ? 0 : 1;
            (on_top ? o.landed : o.past) += 1;
        }
        ++o.falls;
    }
    o.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return o;
}

int main(int argc, char** argv) {
    cfg::set_path("bin\\tests\\scratch_bench_config.txt");
    const int falls = argc > 1 ? std::atoi(argv[1]) : 300;
    const float noise = argc > 2 ? static_cast<float>(std::atof(argv[2])) : 0.01f;
    const unsigned seed = argc > 3 ? static_cast<unsigned>(std::atoi(argv[3])) : 7u;
    only = argc > 4 ? std::atoi(argv[4]) : -1; // its log: bin/tests/edgebug_bench_log.txt
    one_fall = argc > 5 ? std::atoi(argv[5]) : -1;
    if (only >= 0)
        logger::init("bin/tests/edgebug_bench_log.txt");
    const char* names[] = {"nothing", "assisted", "classic, strafe.one's first", "classic, the assisted first", "oracle (any fixed plan)"};
    for (const Method m : {kNone, kAssisted, kClassicOld, kClassicNew, kOracle}) {
        if (only >= 0 ? m != only : m == kOracle)
            continue;
        const Outcome o = run(m, falls, noise, seed);
        std::printf("%-32s %4d / %d (%.1f%%) %5.0f ms | misses: %d landed, %d past; fired on the tick %d, plan held to the end %d, never planned %d\n",
                    names[m], o.hits, o.falls, 100.0 * o.hits / o.falls, o.ms, o.landed, o.past, o.fired_missed, o.planned_end, o.never);
    }
    return 0;
}
