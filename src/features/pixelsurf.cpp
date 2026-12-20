// Pixel surf, the port of ps.txt as it was on 2026-10-13 (that day's release, with that evening's "tick's own state"), restored on request
// (again on 2026-10-24: the versions since are in backup\2026-10-24-pixelsurf): see pixelsurf.hpp. The only addition: it marks the tick as
// its own (Ctx::pixelsurf_active) so the edge bug, the jump bug and the strafers, added since, leave it alone. The "second" method (the
// user's source, as given) is run_pixelsurf_second_with below.
#include "pixelsurf.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../sdk/subtick.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace feat {
namespace {

constexpr float kScanStep = 1.f;
constexpr float kMaxNormalZ = 0.7f;
constexpr float kPlayerRadius = 24.f;
constexpr float kGroundTrace = 2048.f;
constexpr float kGroundOffset = 8.f;
constexpr float kRetryOffset = 32.f;
constexpr float kSlipLow = -8.293333f, kSlipHigh = -5.628950f;
constexpr float kFastFall = -28.f;
// A pixel surf (the indicator, the chat line, the Lua event): beside the wall with the vertical speed in the slip band this many ticks in a
// row (counted once a tick: the hook runs every frame, 5-6 calls on one tick's command); told again after falling faster than this.
constexpr int kSurfTicks = 2;
constexpr float kRearmSpeed = 20.f;
// The wall lost by the scans for a tick or two while the fall is still caught (the slip band): its yaw and key held this many ticks.
constexpr int kHoldTicks = 3;
// The assist: a wall within this of the hull (level sweeps from the origin, 16 directions) is gone to - the command run along it the way
// the player moves, the side key pressing toward it (the air adds 30 u/s at most toward it, the wall stops the hull flush) - until the
// routine's own 1-unit scans find it.
constexpr float kAssistRange = 32.f;
constexpr int kAssistDirs = 16;

struct Candidate {
    float target_yaw = 0.f;
    float distance = std::numeric_limits<float>::max();
    bool surface_side = false;
    bool found = false;
    sdk::Vec3 normal{};
};

struct State {
    std::int64_t tick = -1; // the tick the counts last moved on
    int surf_ticks = 0;     // ticks in a row beside the wall in the slip band
    bool notified = false;
    Candidate last;         // the last wall the scans found
    bool have_last = false;
    int missed = 0;         // ticks in a row the scans found no wall
    bool accel_wrote = false; // this call's command yaw is the acceleration push, not the view along the wall (the camera is held)
} g_ps;
int g_logged = 0;

void log_end(const char* why, int ticks, float vz) {
    if (g_logged < 200) {
        ++g_logged;
        LOGI("pixel surf: ended after %d tick(s) - %s (vz %.2f)", ticks, why, vz);
    }
}

float turn_angle_for_speed(float speed, bool slipping) {
    if (speed < 60.f)
        return 10.f;
    return std::asin(sdk::clampf((slipping ? 30.006001f : 29.933001f) / speed, -1.f, 1.f)) * sdk::kRad2Deg;
}

// The assist (see kAssistRange): the nearest wall around, the command along it and the side key toward it.
void assist(Ctx& c, const HullTrace& trace, const sdk::Vec3& origin, const sdk::Vec3& vel, float pitch, const ViewSetter& set_view) {
    const PawnState& s = c.s;
    float best = 2.f;
    sdk::Vec3 n{};
    for (int i = 0; i < kAssistDirs; ++i) {
        const float a = static_cast<float>(i) * (360.f / kAssistDirs) * sdk::kDeg2Rad;
        const sdk::Vec3 to{origin.x + std::cos(a) * kAssistRange, origin.y + std::sin(a) * kAssistRange, origin.z};
        game::TraceOut t;
        if (!trace(origin, to, s.mins, s.maxs, t) || t.all_solid || !(t.fraction < best) || !(std::fabs(t.normal.z) < kMaxNormalZ))
            continue;
        best = t.fraction;
        n = t.normal;
    }
    const float len = std::sqrt(n.x * n.x + n.y * n.y);
    if (best >= 1.f || len < 0.1f)
        return;
    const float nx = n.x / len, ny = n.y / len;
    // along the wall, the way the player moves (the view's way when slow)
    const float speed = std::sqrt(vel.x * vel.x + vel.y * vel.y);
    const float heading = speed > 30.f ? std::atan2(vel.y, vel.x) : sdk::normalize_yaw(c.view_yaw) * sdk::kDeg2Rad;
    const float tx = -ny, ty = nx; // a direction along the wall
    const bool flip = tx * std::cos(heading) + ty * std::sin(heading) < 0.f;
    const float yaw = std::atan2(flip ? -ty : ty, flip ? -tx : tx) * sdk::kRad2Deg;
    if (std::fabs(sdk::normalize_yaw(yaw - c.view_yaw)) > static_cast<float>(cfg::get().pixelsurf_fov))
        return; // its run is further off the view than the "fov" setting
    // the side key toward the wall: left (yaw + 90) when that points into it
    const float lr = (yaw + 90.f) * sdk::kDeg2Rad;
    const float left = std::cos(lr) * -nx + std::sin(lr) * -ny > 0.f ? 1.f : -1.f;
    if (!cfg::get().pixelsurf_silent && set_view)
        set_view(pitch, yaw);
    sdk::subtick_strip_yaw(c.base);
    c.base.set_view_yaw(yaw);
    c.view_written = true;
    c.pixelsurf_active = true;
    set_move(c, 0.f, left);
    set_move_keys(c, 0.f, left);
    static int logged = 0;
    if (logged < 40 && g_ps.missed == 1) {
        ++logged;
        LOGI("pixel surf: assist - a wall %.1f units off (normal %.2f %.2f), going to it along yaw %.1f", best * kAssistRange, nx, ny, yaw);
    }
}


// ---- the second method: the user's source (2026-10-24) as given ----------------------------------------------------------------------
// Four 1-unit hull sweeps from the drawn origin for a wall (|normal.z| < 0.7), the closest giving the yaw along it leaned by asin(30.006 /
// speed) slipping or asin(29.933 / speed) otherwise (10 degrees under 60 u/s), the lean's side flipped when the motion runs against the
// view; none found: from 32 units down-left-under, then from 8 above the ground. The command's yaw (and the camera unless "Silent"), the
// side key. "pixelsurfed" once a wall is beside the player coming from a fall (faster than 7 u/s), level (0.5 u/s) or 2 ticks running;
// again after falling faster than 20 u/s. Ported: the hook runs every frame (5-6 calls a tick), so its counters move once a tick, and
// the tick is marked as the pixel surf's (the jump bug, the edge bug and the strafers leave it).
struct Second {
    std::int64_t tick = -1;
    int surf_ticks = 0;
    bool notified = false;
    float last_z = 0.f;
} g_second;

} // namespace

void run_pixelsurf_second_with(Ctx& c, const HullTrace& trace, const ViewSetter& set_view) {
    const PawnState& s = c.s;
    if (s.on_ground) {
        g_second = Second{};
        return;
    }
    if (!c.base.has_view())
        return;
    const sdk::Vec3 origin = s.origin, vel = s.vel;
    const float speed = vel.length2d();
    const float pitch = c.base.view_pitch();
    const float yaw = sdk::normalize_yaw(c.view_yaw);
    const bool slipping = vel.z >= kSlipLow && vel.z <= kSlipHigh;
    const float turn = turn_angle_for_speed(speed, slipping);
    const float view_rad = yaw * sdk::kDeg2Rad;
    const bool reversed = speed >= 5.f && std::fabs(sdk::normalize_yaw(std::atan2(vel.y, vel.x) * sdk::kRad2Deg - yaw)) > 90.f;

    const auto scan = [&](const sdk::Vec3& at, Candidate* out) {
        static const float dirs[4][2] = {{1.f, 0.f}, {0.f, 1.f}, {-1.f, 0.f}, {0.f, -1.f}};
        *out = Candidate{};
        for (const auto& d : dirs) {
            const sdk::Vec3 end{at.x + d[0] * kScanStep, at.y + d[1] * kScanStep, at.z};
            game::TraceOut t;
            if (!trace(at, end, s.mins, s.maxs, t))
                continue;
            if (t.fraction >= 1.f || t.all_solid || std::fabs(t.normal.z) >= kMaxNormalZ)
                continue;
            const float normal_yaw = sdk::normalize_yaw(std::atan2(t.normal.y, t.normal.x) * sdk::kRad2Deg);
            const float normal_rad = normal_yaw * sdk::kDeg2Rad;
            const bool side = std::sin(normal_rad) * std::cos(view_rad) - std::cos(normal_rad) * std::sin(view_rad) > 0.f;
            const float parallel = sdk::normalize_yaw(normal_yaw + (side ? -90.f : 90.f));
            const bool add_turn = slipping ^ reversed ^ side;
            const float target = sdk::normalize_yaw(parallel + (add_turn ? turn : -turn));
            const float dx = t.end_pos.x - at.x, dy = t.end_pos.y - at.y;
            const float distance = std::sqrt(dx * dx + dy * dy) - kPlayerRadius;
            if (distance >= out->distance)
                continue;
            out->target_yaw = target;
            out->distance = distance;
            out->surface_side = side;
            out->found = true;
            out->normal = t.normal;
        }
    };

    Candidate best;
    scan(origin, &best);
    if (!best.found) {
        const sdk::Vec3 ground_end{origin.x, origin.y, origin.z - kGroundTrace};
        const sdk::Vec3 none{};
        game::TraceOut g;
        if (trace(origin, ground_end, none, none, g) && g.fraction < 1.f && !g.all_solid) {
            const float ground_distance = origin.z - g.end_pos.z;
            scan({origin.x - kRetryOffset, origin.y - kRetryOffset, origin.z - kRetryOffset}, &best);
            if (!best.found)
                scan({origin.x, origin.y, origin.z - ground_distance + kGroundOffset}, &best);
        }
    }

    const std::int64_t tick = command_tick(c);
    const bool fresh = tick <= 0 || tick != g_second.tick;
    if (fresh)
        g_second.tick = tick;
    if (!best.found) {
        if (fresh) {
            g_second.surf_ticks = 0;
            if (vel.z <= -kRearmSpeed)
                g_second.notified = false;
            g_second.last_z = vel.z;
        }
        return;
    }
    if (fresh) {
        ++g_second.surf_ticks;
        const bool level = std::fabs(vel.z) <= 0.5f;
        const bool from_fall = g_second.last_z <= -7.f;
        if (!g_second.notified && (from_fall || level || g_second.surf_ticks >= 2)) {
            g_second.notified = true;
            c.fired_pixelsurf = true;
            if (g_logged < 40) {
                ++g_logged;
                LOGI("pixel surf (second): pixelsurfed - vz %.3f, speed %.0f, normal (%.2f, %.2f, %.2f), yaw %.2f", vel.z, speed, best.normal.x,
                     best.normal.y, best.normal.z, best.target_yaw);
            }
        }
        g_second.last_z = vel.z;
    }

    if (!cfg::get().pixelsurf_silent && set_view)
        set_view(pitch, best.target_yaw);
    c.base.set_view_pitch(pitch);
    c.base.set_view_yaw(best.target_yaw);
    c.view_written = true;
    c.pixelsurf_active = true;
    const bool move_right = best.surface_side ^ slipping;
    const float left = move_right ? -1.f : 1.f;
    set_move(c, 0.f, left);
    set_move_keys(c, 0.f, left);
}

void reset_pixelsurf() {
    g_ps = State{};
    g_second = Second{};
}

void run_pixelsurf_with(Ctx& c, const HullTrace& trace, const ViewSetter& set_view) {
    const PawnState& s = c.s;
    if (s.on_ground || c.jumpbug_active) {
        if (g_ps.surf_ticks >= kSurfTicks)
            log_end(s.on_ground ? "landed" : "the jump bug took the tick", g_ps.surf_ticks, s.vel.z);
        reset_pixelsurf();
        return;
    }
    if (!c.base.has_view())
        return;

    // The tick's own velocity and origin when they could be read: the drawn ones drift by a few units and u/s between commands, more
    // with ping, which is enough to miss a wall a unit away or to read "falling" for "slipping" (a band 2.7 u/s wide).
    const sdk::Vec3 vel = s.has_tick ? s.tick_vel : s.vel;
    const sdk::Vec3 origin = s.has_tick ? s.tick_origin : s.origin;
    const float speed = vel.length2d();
    const float vz = vel.z;
    const float pitch = c.base.view_pitch();
    const float yaw = sdk::normalize_yaw(c.view_yaw);
    const bool slipping = vz >= kSlipLow && vz <= kSlipHigh;
    const float turn = turn_angle_for_speed(speed, slipping);
    const bool reversed = speed >= 5.f && std::fabs(sdk::normalize_yaw(std::atan2(vel.y, vel.x) * sdk::kRad2Deg - yaw)) > 90.f;
    const float view_rad = yaw * sdk::kDeg2Rad;
    const float fov = static_cast<float>(cfg::get().pixelsurf_fov);

    // the four axis sweeps and the four diagonals (the box hull meets a diagonal wall with its corner: a 1-unit sweep along an axis comes
    // only ~0.7 units closer to it, so a diagonal wall a unit off was missed)
    const auto scan = [&](const sdk::Vec3& at, Candidate* best) {
        constexpr float r = 0.70710678f;
        static const float dirs[8][2] = {{1.f, 0.f}, {0.f, 1.f}, {-1.f, 0.f}, {0.f, -1.f}, {r, r}, {-r, r}, {-r, -r}, {r, -r}};
        *best = Candidate{};
        for (const auto& d : dirs) {
            const sdk::Vec3 end{at.x + d[0] * kScanStep, at.y + d[1] * kScanStep, at.z};
            game::TraceOut t;
            if (!trace(at, end, s.mins, s.maxs, t))
                continue;
            if (!(t.fraction < 1.f) || t.all_solid || !(std::fabs(t.normal.z) < kMaxNormalZ))
                continue;
            const float normal_yaw = sdk::normalize_yaw(std::atan2(t.normal.y, t.normal.x) * sdk::kRad2Deg);
            const float normal_rad = normal_yaw * sdk::kDeg2Rad;
            const bool side = std::sin(normal_rad) * std::cos(view_rad) - std::cos(normal_rad) * std::sin(view_rad) > 0.f;
            const float parallel = sdk::normalize_yaw(normal_yaw + (side ? -90.f : 90.f));
            if (std::fabs(sdk::normalize_yaw(parallel - yaw)) > fov)
                continue; // its run is further off the view than the "fov" setting
            const bool add_turn = slipping ^ reversed ^ side;
            const float target = sdk::normalize_yaw(parallel + (add_turn ? turn : -turn));
            const float dx = t.end_pos.x - at.x, dy = t.end_pos.y - at.y;
            const float distance = std::sqrt(dx * dx + dy * dy) - kPlayerRadius;
            if (distance >= best->distance)
                continue;
            best->target_yaw = target;
            best->distance = distance;
            best->surface_side = side;
            best->found = true;
            best->normal = t.normal;
        }
    };

    Candidate best;
    scan(origin, &best);
    if (!best.found && s.has_tick)
        scan(s.origin, &best); // the drawn origin too (it can be the one beside the wall, with ping)
    if (!best.found) {
        const sdk::Vec3 ground_end{origin.x, origin.y, origin.z - kGroundTrace};
        const sdk::Vec3 none{};
        game::TraceOut g;
        if (trace(origin, ground_end, none, none, g) && g.fraction < 1.f && !g.all_solid) {
            const float ground_distance = origin.z - g.end_pos.z;
            scan({origin.x - kRetryOffset, origin.y - kRetryOffset, origin.z - kRetryOffset}, &best);
            if (!best.found)
                scan({origin.x, origin.y, origin.z - ground_distance + kGroundOffset}, &best);
        }
    }

    // the wall the scans missed this tick while the fall is still caught: the last one held (a few ticks), so the player's own keys and yaw
    // do not run for that tick and push the hull off it
    const std::int64_t tick = command_tick(c);
    const bool fresh = tick <= 0 || tick != g_ps.tick;
    const bool seen = best.found;
    if (fresh)
        g_ps.missed = seen ? 0 : g_ps.missed + 1;
    if (seen) {
        g_ps.last = best;
        g_ps.have_last = true;
    } else if (g_ps.have_last && slipping && g_ps.missed <= kHoldTicks) {
        best = g_ps.last;
    }

    // the surf's detection, once a tick: the slip band beside the wall kSurfTicks ticks in a row (a touch while rising or falling is not one)
    if (fresh) {
        g_ps.tick = tick;
        const int before = g_ps.surf_ticks;
        g_ps.surf_ticks = best.found && slipping ? g_ps.surf_ticks + 1 : 0;
        if (before >= kSurfTicks && g_ps.surf_ticks == 0)
            log_end(!best.found ? "no wall any more" : (vz > kSlipHigh ? "pushed up off it" : "fell off it"), before, vz);
        if (vz <= -kRearmSpeed)
            g_ps.notified = false;
    }
    if (!best.found) {
        if (cfg::get().pixelsurf_assist)
            assist(c, trace, origin, vel, pitch, set_view);
        return;
    }
    if (!g_ps.notified && g_ps.surf_ticks >= kSurfTicks) {
        g_ps.notified = true;
        c.fired_pixelsurf = true;
        if (g_logged < 40) {
            ++g_logged;
            LOGI("pixel surf: surfing - vz %.3f, speed %.0f, normal (%.2f, %.2f, %.2f), yaw %.2f, %s", vz, speed, best.normal.x, best.normal.y,
                 best.normal.z, best.target_yaw, s.has_tick ? "tick state" : "drawn state (the tick's could not be read)");
        }
    }

    if (!cfg::get().pixelsurf_silent && set_view)
        set_view(pitch, best.target_yaw);

    sdk::subtick_strip_yaw(c.base); // the whole tick runs with the yaw below, not that plus the mouse's steps
    c.view_written = true;
    c.pixelsurf_active = true;
    g_ps.accel_wrote = false;
    // "acceleration", on the pixel: the forward key at the angle phi from the motion, toward the wall, with cos(phi) = 15 / speed - the
    // air then adds (30 - speed cos(phi)) along it, the most speed along the wall a tick (225 / speed u/s), the part into the wall taken by
    // the wall. The camera stays on the routine's yaw along the wall.
    const float nh = std::sqrt(best.normal.x * best.normal.x + best.normal.y * best.normal.y);
    if (cfg::get().pixelsurf_accel && slipping && speed > 30.f && nh > 0.1f) {
        const float vx = vel.x / speed, vy = vel.y / speed;
        float ix = -best.normal.x / nh, iy = -best.normal.y / nh; // into the wall, across the motion
        const float along = ix * vx + iy * vy;
        ix -= along * vx;
        iy -= along * vy;
        const float il = std::sqrt(ix * ix + iy * iy);
        if (il > 0.1f) {
            const float cphi = 15.f / speed, sphi = std::sqrt(std::max(0.f, 1.f - cphi * cphi));
            const float wx = cphi * vx + sphi * ix / il, wy = cphi * vy + sphi * iy / il;
            c.base.set_view_yaw(std::atan2(wy, wx) * sdk::kRad2Deg);
            set_move(c, 1.f, 0.f);
            set_move_keys(c, 1.f, 0.f);
            g_ps.accel_wrote = true;
            return;
        }
    }
    c.base.set_view_yaw(best.target_yaw);
    const bool move_right = best.surface_side ^ slipping;
    const float left = move_right ? -1.f : 1.f;
    set_move(c, 0.f, left);
    set_move_keys(c, 0.f, left);
}

void run_pixelsurf(Ctx& c) {
    if (!cfg::active(cfg::get().pixelsurf) || !game::trace_available()) {
        reset_pixelsurf();
        return;
    }
    const HullTrace trace = [&](const sdk::Vec3& from, const sdk::Vec3& to, const sdk::Vec3& mins, const sdk::Vec3& maxs, game::TraceOut& out) {
        return game::trace_hull(c.s.pawn, c.s.ms, from, to, mins, maxs, out);
    };
    // fast fall: the surf only takes the command once the fall is under kFastFall (or already holds the slip band)
    if (cfg::get().pixelsurf_fast_fall && !c.s.on_ground) {
        const float vz = c.s.has_tick ? c.s.tick_vel.z : c.s.vel.z;
        const bool holding = (cfg::get().pixelsurf_method == 1 ? g_second.surf_ticks : g_ps.surf_ticks) > 0;
        if (!holding && !(vz >= kSlipLow && vz <= kSlipHigh) && vz > kFastFall)
            return;
    }
    // free yaw: the camera stays with the mouse (not turned, and kept where it is when the game would copy the command's yaw to it)
    void* input = c.input;
    if (cfg::get().pixelsurf_method == 1) {
        run_pixelsurf_second_with(c, trace, [input](float pitch, float yaw) { game::set_view_angles(input, sdk::Vec3{pitch, yaw, 0.f}); });
        return;
    }
    const bool free_yaw = cfg::get().pixelsurf_free_yaw;
    const ViewSetter view = free_yaw ? ViewSetter{} : ViewSetter{[input](float pitch, float yaw) { game::set_view_angles(input, sdk::Vec3{pitch, yaw, 0.f}); }};
    run_pixelsurf_with(c, trace, view);
    if ((free_yaw || g_ps.accel_wrote) && c.pixelsurf_active)
        keep_camera(); // the acceleration push's yaw is not copied to the camera either
    g_ps.accel_wrote = false;
}

} // namespace feat
