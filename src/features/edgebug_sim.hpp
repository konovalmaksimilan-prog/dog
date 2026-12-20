#pragma once
// The air movement of one tick as CS2's client.dll makes it (read from the game's own code, 2026-10-19 build: PlayerMove 0x8DF090,
// FullWalkMove 0x8DF700, Duck 0x8C8E70, FinishDuck 0x8CB440, FinishUnDuck 0x8CBB80, CanUnduck 0x8C2140, AirMove 0x8E57B0,
// AirAccelerate 0x8BFA30, CategorizePosition 0x8C2810), on a hull trace the caller gives (the game's own player trace in the DLL, a
// synthetic ledge offline). The edge bug uses it to find, a few ticks ahead, the inputs that end a tick still in the air with the fall cut.
//
// A tick is one piece, or two when the duck button changes part way through it (a sub-tick step); each piece:
//   1. the duck button: a change of it costs 2 of duck speed (m_flDuckSpeed, never below 0); it comes back towards 8 at 3 a second
//   2. Duck(): in the air the crouch is instant. Crouching (the button held, duck speed 1.5 or more, and sv_timebetweenducks since the
//      last crouch) lifts the feet half the hull difference (9) and sets the time of the last crouch; standing up (the button up) lowers
//      them 9, only when the standing hull sweeps down those 9 units without touching anything (no standing up 9 units over a floor)
//   3. crouched, the keys and the max speed are scaled by 0.34
//   4. AirMove: half the gravity off, then AirAccelerate gives half its push now (the wish speed capped to 30 for the gain, the full wish
//      speed for the rate) and keeps the rest; TryPlayerMove (4 bumps; the first air impact clipped with overbounce 1: a floor takes the
//      vertical speed away and the hull slides on); then the kept push and the other half of the gravity
//   5. CategorizePosition: the hull traced 2 units down; ground on a surface with normal z >= sv_standable_normal (the four quarter boxes
//      when the whole hull met something steeper). Rising faster than 140 u/s: never ground. On the ground the vertical speed is 0
//
// An edge bug is a tick that starts falling, touches a floor plane, and ends in the air: its vertical speed ends at -g/128 (-6.25).
#include "../sdk/vec.hpp"
#include "../sdk/game.hpp"

#include <algorithm>
#include <cmath>
#include <functional>

namespace feat::ebsim {

using Trace = std::function<bool(const sdk::Vec3& from, const sdk::Vec3& to, const sdk::Vec3& mins, const sdk::Vec3& maxs, game::TraceOut& out)>;

struct Body {
    sdk::Vec3 origin{}, vel{};
    sdk::Vec3 mins{}, maxs{};      // the hull now (crouched: maxs.z = crouch_height)
    bool crouched = false;         // m_bDucked
    bool duck_held = false;        // m_bDesiresDuck: the duck button as the movement code last saw it
    float duck_speed = 8.f;        // m_flDuckSpeed
    float last_duck_time = -1000.f; // m_flLastDuckTime
    float time = 0.f;              // game time at the start of the next tick
};

struct World {
    float gravity = 800.f;      // sv_gravity * the pawn's gravity scale
    float standable = 0.7f;     // sv_standable_normal
    float stand_height = 72.f;
    float crouch_height = 54.f;
    float duck_offset = 9.f;    // half the hull difference: how far the feet move when the crouch changes in the air
    float dt = sdk::kTickInterval;
    float air_accelerate = 12.f; // sv_airaccelerate
    float air_cap = 30.f;        // sv_air_max_wishspeed
    float max_speed = 250.f;     // the pawn's max speed (the weapon's)
    float time_between_ducks = 0.4f; // sv_timebetweenducks
    // The planner's floor, once it knows it: higher than this above it, the 2 unit ground check cannot find it and is skipped (the paths
    // it compares stay within a few units of one that was traced in full).
    bool floor_known = false;
    float floor_z = 0.f;
};

constexpr float kDuckSpeedFull = 8.f, kDuckSpeedMin = 1.5f, kDuckSpeedPerChange = 2.f, kDuckSpeedRecover = 3.f;
constexpr float kCrouchedSpeed = 0.34f;

// One tick's input: the duck button (taking `duck` at `duck_at` of the tick; 0 = from its start) and the keys, as the world wish velocity
// (|wish| = max_speed for a key; z ignored), held from the start of the tick to `wish_until` of it (the movement input is digital in
// CS2, sv_quantize_movement_input rounds it to whole keys: less than a whole tick of a key is how a weaker push is made).
struct Input {
    bool duck = false;
    float duck_at = 0.f;
    sdk::Vec3 wish{};
    float wish_until = 1.f;
};

struct TickResult {
    bool on_ground = false;  // the tick ended on standable ground (a landing)
    bool touched_floor = false;
    bool touched_up = false; // ran into anything facing up (a floor, a slope, a bevelled or rounded edge)
    bool stuck = false;      // started in solid / no trace: the prediction stops
    bool crouch_changed = false;
    bool crouch_blocked = false; // the button asked for a change the game would not make (no room, too soon, duck speed)
    float vz_before = 0.f;
};

inline float approach(float target, float value, float speed) {
    const float d = target - value;
    if (d > speed)
        return value + speed;
    if (d < -speed)
        return value - speed;
    return target;
}

// AirAccelerate: half the push now, the rest into `later` (added after the move).
inline void air_accelerate(sdk::Vec3& vel, sdk::Vec3 wish, float max_speed, const World& w, float dt, float friction, sdk::Vec3& later) {
    wish.z = 0.f;
    float speed = wish.length();
    if (speed < 0.001f)
        return;
    const sdk::Vec3 dir = wish * (1.f / speed);
    speed = std::min(speed, max_speed);
    const float add = std::min(speed, w.air_cap) - vel.dot(dir);
    if (add <= 0.f)
        return;
    const float accel = w.air_accelerate * speed * friction * dt;
    const float half = accel * 0.5f;
    float now = half, rest = half;
    if (half > add) {
        now = add;
        rest = 0.f;
    } else if (accel > add) {
        rest = add - half;
    }
    vel = vel + dir * now;
    later = later + dir * rest;
}

inline sdk::Vec3 clip(const sdk::Vec3& in, const sdk::Vec3& n) {
    const float back = in.dot(n);
    sdk::Vec3 out = in - n * back;
    const float adjust = out.dot(n);
    if (adjust < 0.f)
        out = out - n * adjust;
    return out;
}

inline sdk::Vec3 cross(const sdk::Vec3& a, const sdk::Vec3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

// TryPlayerMove for `time` seconds (in the air: the first plane reflects with overbounce 1).
inline bool try_move(Body& b, float time, const Trace& trace, bool& floor_hit, bool& up_hit) {
    sdk::Vec3 planes[5];
    int numplanes = 0;
    const sdk::Vec3 primal = b.vel;
    sdk::Vec3 original = b.vel;
    float time_left = time, all = 0.f;
    for (int bump = 0; bump < 4; ++bump) {
        if (b.vel.length() == 0.f)
            break;
        const sdk::Vec3 end = b.origin + b.vel * time_left;
        game::TraceOut t;
        if (!trace(b.origin, end, b.mins, b.maxs, t))
            return false;
        all += t.fraction;
        if (t.all_solid) {
            b.vel = {};
            return false;
        }
        if (t.fraction > 0.f) {
            b.origin = t.fraction >= 1.f ? end : t.end_pos;
            original = b.vel;
            numplanes = 0;
        }
        if (t.fraction >= 1.f)
            break;
        if (t.normal.z > 0.7f)
            floor_hit = true;
        if (t.normal.z > 0.01f)
            up_hit = true;
        time_left -= time_left * t.fraction;
        if (numplanes >= 5) {
            b.vel = {};
            break;
        }
        planes[numplanes++] = t.normal;
        if (numplanes == 1) { // in the air, the first impact
            b.vel = clip(original, planes[0]);
            original = b.vel;
        } else {
            int i = 0;
            for (; i < numplanes; ++i) {
                b.vel = clip(original, planes[i]);
                int j = 0;
                for (; j < numplanes; ++j)
                    if (j != i && b.vel.dot(planes[j]) < 0.f)
                        break;
                if (j == numplanes)
                    break;
            }
            if (i == numplanes) {
                if (numplanes != 2) {
                    b.vel = {};
                    break;
                }
                sdk::Vec3 dir = cross(planes[0], planes[1]);
                const float len = dir.length();
                if (len > 0.f)
                    dir = dir * (1.f / len);
                b.vel = dir * dir.dot(b.vel);
            }
            if (b.vel.dot(primal) <= 0.f) {
                b.vel = {};
                break;
            }
        }
    }
    if (all == 0.f)
        b.vel = {};
    return true;
}

// CategorizePosition: on standable ground 2 units below (the whole hull, then its four quarters)? `failed`: a trace could not be made
// (the prediction cannot tell, and must stop: taken as "in the air" it would look like an edge bug).
inline bool on_ground(const Body& b, const World& w, const Trace& trace, bool* failed = nullptr) {
    if (b.vel.z > 140.f)
        return false;
    const sdk::Vec3 to{b.origin.x, b.origin.y, b.origin.z - 2.f};
    game::TraceOut t;
    if (!trace(b.origin, to, b.mins, b.maxs, t)) {
        if (failed)
            *failed = true;
        return false;
    }
    if (t.fraction >= 1.f && !t.all_solid)
        return false; // nothing under the whole hull: nothing under its quarters either
    if (t.fraction < 1.f && t.normal.z >= w.standable)
        return true;
    const sdk::Vec3 lo = b.mins, hi = b.maxs;
    const sdk::Vec3 q[4][2] = {{lo, {std::min(0.f, hi.x), std::min(0.f, hi.y), hi.z}},
                               {{std::max(0.f, lo.x), std::max(0.f, lo.y), lo.z}, hi},
                               {{lo.x, std::max(0.f, lo.y), lo.z}, {std::min(0.f, hi.x), hi.y, hi.z}},
                               {{std::max(0.f, lo.x), lo.y, lo.z}, {hi.x, std::min(0.f, hi.y), hi.z}}};
    for (const auto& box : q) {
        game::TraceOut s;
        if (!trace(b.origin, to, box[0], box[1], s)) {
            if (failed)
                *failed = true;
            return false;
        }
        if (s.fraction < 1.f && s.normal.z >= w.standable)
            return true;
    }
    return false;
}

// Can the crouch be taken now (Duck: duck speed, and sv_timebetweenducks since the last crouch unless already crouched)?
inline bool crouch_ready(const Body& b, const World& w, float now) {
    return b.duck_speed >= kDuckSpeedMin && (b.crouched || now >= b.last_duck_time + w.time_between_ducks);
}

// CanUnduck in the air: the standing hull swept from here down to 9 lower without touching anything.
inline bool can_stand(const Body& b, const World& w, const Trace& trace, bool* failed = nullptr) {
    sdk::Vec3 hi = b.maxs;
    hi.z = w.stand_height;
    const sdk::Vec3 to{b.origin.x, b.origin.y, b.origin.z - w.duck_offset};
    game::TraceOut t;
    if (!trace(b.origin, to, b.mins, hi, t)) {
        if (failed)
            *failed = true;
        return false;
    }
    return !t.all_solid && t.fraction >= 1.f;
}

// One piece of a tick (`len` of it), the duck button `held`, from game time `now`.
inline void piece(Body& b, const World& w, const Trace& trace, bool held, const sdk::Vec3& wish, float len, float now, TickResult& r) {
    const float dt = w.dt * len;
    if (held != b.duck_held) {
        b.duck_speed = std::max(0.f, b.duck_speed - kDuckSpeedPerChange);
        b.duck_held = held;
    }
    const bool want = held && crouch_ready(b, w, now);
    b.duck_speed = approach(kDuckSpeedFull, b.duck_speed, kDuckSpeedRecover * dt);
    if (want && !b.crouched) {
        // FinishDuck: up half the hull difference; FixPlayerCrouchStuck: stuck there, up a unit at a time (36 at most)
        const sdk::Vec3 from = b.origin;
        b.origin.z += w.duck_offset;
        b.maxs.z = w.crouch_height;
        b.crouched = true;
        b.last_duck_time = now;
        r.crouch_changed = true;
        game::TraceOut t;
        if (!trace(b.origin, b.origin, b.mins, b.maxs, t)) {
            r.stuck = true;
            return;
        }
        if (t.all_solid) {
            int i = 0;
            for (; i < 36; ++i) {
                b.origin.z += 1.f;
                game::TraceOut u;
                if (!trace(b.origin, b.origin, b.mins, b.maxs, u)) {
                    r.stuck = true;
                    return;
                }
                if (!u.all_solid)
                    break;
            }
            if (i == 36)
                b.origin = sdk::Vec3{from.x, from.y, from.z + w.duck_offset};
        }
    } else if (!held && b.crouched) {
        bool failed = false;
        const bool room = can_stand(b, w, trace, &failed);
        if (failed) {
            r.stuck = true;
            return;
        }
        if (room) {
            b.origin.z -= w.duck_offset;
            b.maxs.z = w.stand_height;
            b.crouched = false;
            r.crouch_changed = true;
        } else {
            r.crouch_blocked = true;
        }
    } else if (held && !b.crouched) {
        r.crouch_blocked = true;
    }
    const float scale = b.crouched ? kCrouchedSpeed : 1.f;
    const float friction = b.vel.z > 0.f ? 0.25f : 1.f; // CategorizePosition's in the air: 0.25 while rising
    b.vel.z -= w.gravity * 0.5f * dt;
    sdk::Vec3 later{};
    air_accelerate(b.vel, wish * scale, w.max_speed * scale, w, dt, friction, later);
    bool floor = false, up = false;
    if (!try_move(b, dt, trace, floor, up)) {
        r.stuck = true;
        return;
    }
    r.touched_floor = r.touched_floor || floor;
    r.touched_up = r.touched_up || up;
    b.vel = b.vel + later;
    b.vel.z -= w.gravity * 0.5f * dt;
    bool failed = false;
    r.on_ground = (w.floor_known && !floor && b.origin.z > w.floor_z + 2.5f) ? false : on_ground(b, w, trace, &failed);
    if (failed) {
        r.stuck = true;
        return;
    }
    if (r.on_ground)
        b.vel.z = 0.f;
}

// One tick in the air with `in`: a duck change or a key release part way through splits it into pieces, with a ground check after each.
inline TickResult tick(Body& b, const World& w, const Trace& trace, const Input& in) {
    TickResult r;
    r.vz_before = b.vel.z;
    const float t0 = b.time;
    const bool duck_split = in.duck != b.duck_held && in.duck_at > 0.f && in.duck_at < 1.f;
    const bool keys = in.wish.x != 0.f || in.wish.y != 0.f;
    const bool key_split = keys && in.wish_until > 0.f && in.wish_until < 1.f;
    float cuts[3];
    int n = 0;
    if (duck_split)
        cuts[n++] = in.duck_at;
    if (key_split && !(duck_split && in.wish_until == in.duck_at))
        cuts[n++] = in.wish_until;
    if (n == 2 && cuts[0] > cuts[1])
        std::swap(cuts[0], cuts[1]);
    cuts[n++] = 1.f;
    const bool held0 = b.duck_held;
    float from = 0.f;
    for (int i = 0; i < n && !r.stuck && !r.on_ground; ++i) {
        const bool held = duck_split && from < in.duck_at ? held0 : in.duck;
        const bool pushing = keys && (in.wish_until >= 1.f || from < in.wish_until);
        piece(b, w, trace, held, pushing ? in.wish : sdk::Vec3{}, cuts[i] - from, t0 + from * w.dt, r);
        from = cuts[i];
    }
    b.time = t0 + w.dt;
    return r;
}

// The edge bug's signature: falling into the tick, a floor touched, still in the air with the fall all but gone ("only by velocity").
inline bool is_edgebug(const TickResult& r, const Body& after, const World& w) {
    return !r.stuck && !r.on_ground && r.touched_floor && r.vz_before < -w.gravity * w.dt && after.vel.z > -w.gravity * w.dt;
}

// The looser one (the default, the hackvshack DLL's): falling into the tick, still in the air after it, and falling slower than before it.
// Anything facing up that the tick ran into cut into the fall: a floor's edge, the edge of a slope, a rounded or bevelled corner, a steep
// ramp, a corner that stops the player dead.
inline bool fall_slowed(const TickResult& r, const Body& after) {
    return !r.stuck && !r.on_ground && r.vz_before < 0.f && after.vel.z > r.vz_before;
}

} // namespace feat::ebsim
