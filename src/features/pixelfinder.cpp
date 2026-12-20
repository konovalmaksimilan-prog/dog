// Pixel finder (pixelfinder.hpp).
#include "pixelfinder.hpp"

#include "../config.hpp"
#include "../core/log.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>

namespace feat {
namespace {

constexpr int kDirs = 24;
constexpr float kRadius = 256.f;
constexpr float kLevels[] = {0.f, 40.f, -40.f};
constexpr int kLevelN = static_cast<int>(sizeof(kLevels) / sizeof(kLevels[0]));
constexpr float kMaxNormalZ = 0.7f;
constexpr float kColumnStep = 8.f;
constexpr int kColumnsEachWay = 8; // 64 units each way
constexpr float kAbove = 72.f;     // the drops start this far over the face's height
constexpr float kDropBelow = 160.f; // and go down to this far under it
constexpr int kEdgeSteps = 22;
constexpr float kEdgeTries[] = {1e-6f, 1e-5f, 5e-5f, 1e-4f, 3e-4f, 1e-3f, 3e-3f}; // past the step to landing on the face's top
constexpr float kAlongSpeed = 250.f;
constexpr float kSlipLow = -8.293333f, kSlipHigh = -5.628950f;
constexpr int kCheckTicks = 3;
constexpr float kSameSpot = 6.f;
constexpr size_t kMaxSpots = 64;
constexpr float kRescan = 96.f;  // a finished scan is made again this far on
constexpr float kRestart = 256.f; // an unfinished one is started over this far on
constexpr int kBudget = 400;      // traces a tick in game

int surf_ticks(const ebsim::World& w, const HullTrace& trace, const sdk::Vec3& at, const sdk::Vec3& along, float nx, float ny, bool press,
               const sdk::Vec3& mins, const sdk::Vec3& maxs) {
    return pixel_surf_ticks(w, trace, at, along, nx, ny, press, mins, maxs, kCheckTicks);
}

} // namespace

int pixel_surf_ticks(const ebsim::World& w, const HullTrace& trace, const sdk::Vec3& at, const sdk::Vec3& along, float nx, float ny, bool press,
                     const sdk::Vec3& mins, const sdk::Vec3& maxs, int ticks) {
    ebsim::Body b;
    b.origin = at;
    b.vel = sdk::Vec3{along.x, along.y, -w.gravity * w.dt * 0.5f};
    b.mins = mins;
    b.maxs = maxs;
    b.crouched = maxs.z < w.stand_height - 1.f;
    b.duck_held = b.crouched;
    ebsim::Input in;
    in.duck = b.crouched;
    if (press)
        in.wish = sdk::Vec3{-nx * w.max_speed, -ny * w.max_speed, 0.f};
    int run = 0;
    for (int k = 0; k < ticks; ++k) {
        const ebsim::TickResult r = ebsim::tick(b, w, trace, in);
        if (r.stuck || r.on_ground || !r.touched_up || !(b.vel.z >= kSlipLow && b.vel.z <= kSlipHigh))
            break;
        ++run;
    }
    return run;
}

void PixelFinder::start(const sdk::Vec3& origin, const sdk::Vec3& mins, const sdk::Vec3& maxs) {
    centre_ = origin;
    mins_ = mins;
    maxs_ = maxs;
    phase_ = 0;
    dir_ = face_ = col_ = 0;
    columns_ = edges_ = 0;
    traces_ = 0;
    faces_.clear();
    spots_.clear();
}

void PixelFinder::add(const PixelSpot& s) {
    for (const PixelSpot& o : spots_)
        if ((o.at - s.at).length() < kSameSpot)
            return;
    if (spots_.size() < kMaxSpots)
        spots_.push_back(s);
}

void PixelFinder::column(const ebsim::World& w, const HullTrace& trace, const Face& f, float along) {
    const float tx = -f.ny, ty = f.nx;
    const sdk::Vec3 c{f.at.x + tx * along, f.at.y + ty * along, f.at.z};
    // flush with the face here: a sweep into it from 4 units out
    game::TraceOut r;
    const sdk::Vec3 a{c.x + f.nx * 4.f, c.y + f.ny * 4.f, c.z}, b{c.x - f.nx * 4.f, c.y - f.ny * 4.f, c.z};
    if (!trace(a, b, mins_, maxs_, r) || r.all_solid || !(r.fraction < 1.f))
        return;
    const float h = std::sqrt(r.normal.x * r.normal.x + r.normal.y * r.normal.y);
    if (h < 0.1f || (r.normal.x * f.nx + r.normal.y * f.ny) / h < 0.95f)
        return;
    const sdk::Vec3 flush = r.end_pos;
    // where the drops start: 72 over the face's height, lower when that is inside something
    sdk::Vec3 top{flush.x, flush.y, c.z};
    bool free = false;
    for (const float up : {kAbove, kAbove * 0.5f, 0.f}) {
        top.z = c.z + up;
        game::TraceOut s;
        if (trace(top, top, mins_, maxs_, s) && !s.all_solid) {
            free = true;
            break;
        }
    }
    if (!free)
        return;
    const auto drop = [&](const sdk::Vec3& from, sdk::Vec3& at, float& nz) {
        game::TraceOut d;
        const sdk::Vec3 to{from.x, from.y, c.z - kDropBelow};
        if (!trace(from, to, mins_, maxs_, d) || d.all_solid || !(d.fraction < 1.f))
            return false;
        at = d.end_pos;
        nz = d.normal.z;
        return true;
    };
    const sdk::Vec3 along_vel{tx * kAlongSpeed, ty * kAlongSpeed, 0.f};

    // beside the face: where the hull flush with it comes to rest (a ledge on it, a crease with a slope, a floor)
    sdk::Vec3 rest{};
    float nz = 0.f;
    const bool rested = drop(top, rest, nz);
    if (rested && nz > 0.05f) {
        for (const bool press : {true, false}) {
            const int n = surf_ticks(w, trace, rest, along_vel, f.nx, f.ny, press, mins_, maxs_);
            if (n >= 2) {
                add(PixelSpot{rest, f.nx, f.ny, false, press, 0.f, n});
                break;
            }
        }
    }

    // over the face: when the hull fits over it up there, the step from falling past it to landing on its top, narrowed down, and the
    // overlaps just past it
    const sdk::Vec3 over{top.x - f.nx, top.y - f.ny, top.z};
    game::TraceOut s;
    if (!trace(over, over, mins_, maxs_, s) || s.all_solid)
        return;
    sdk::Vec3 on_top{};
    float nzt = 0.f;
    if (!drop(over, on_top, nzt) || (rested && on_top.z < rest.z + 1.f))
        return;
    ++edges_;
    float lo = 0.f, hi = 1.f; // how far in from flush: lo falls past, hi lands on the top
    for (int i = 0; i < kEdgeSteps; ++i) {
        const float m = 0.5f * (lo + hi);
        sdk::Vec3 at{};
        float z = 0.f;
        const bool landed = drop(sdk::Vec3{top.x - f.nx * m, top.y - f.ny * m, top.z}, at, z) && at.z > on_top.z - 0.5f;
        (landed ? hi : lo) = m;
    }
    for (const float e : kEdgeTries) {
        const float d = hi + e;
        sdk::Vec3 at{};
        float z = 0.f;
        if (!drop(sdk::Vec3{top.x - f.nx * d, top.y - f.ny * d, top.z}, at, z) || at.z < on_top.z - 0.5f)
            continue;
        for (const bool press : {false, true}) {
            const int n = surf_ticks(w, trace, at, along_vel, f.nx, f.ny, press, mins_, maxs_);
            if (n >= 2) {
                add(PixelSpot{at, f.nx, f.ny, true, press, d, n});
                return;
            }
        }
    }
}

bool PixelFinder::step(const ebsim::World& w, const HullTrace& trace, int budget) {
    const long long until = traces_ + budget;
    const HullTrace counted = [&](const sdk::Vec3& from, const sdk::Vec3& to, const sdk::Vec3& mins, const sdk::Vec3& maxs, game::TraceOut& out) {
        ++traces_;
        return trace(from, to, mins, maxs, out);
    };
    while (phase_ != 2 && traces_ < until) {
        if (phase_ == 0) {
            if (dir_ >= kDirs * kLevelN) {
                phase_ = 1;
                continue;
            }
            const int level = dir_ / kDirs, d = dir_ % kDirs;
            ++dir_;
            const float a = static_cast<float>(d) * (6.2831853f / static_cast<float>(kDirs));
            const sdk::Vec3 from{centre_.x, centre_.y, centre_.z + kLevels[level]};
            const sdk::Vec3 to{from.x + std::cos(a) * kRadius, from.y + std::sin(a) * kRadius, from.z};
            game::TraceOut r;
            if (!counted(from, to, mins_, maxs_, r) || r.all_solid || !(r.fraction < 1.f) || !(std::fabs(r.normal.z) < kMaxNormalZ))
                continue;
            const float h = std::sqrt(r.normal.x * r.normal.x + r.normal.y * r.normal.y);
            if (h < 0.1f)
                continue;
            const Face f{r.end_pos, r.normal.x / h, r.normal.y / h};
            // one per plane and height, unless far along it
            bool known = false;
            for (const Face& g : faces_) {
                const sdk::Vec3 off = f.at - g.at;
                if (g.nx * f.nx + g.ny * f.ny > 0.98f && std::fabs(off.x * g.nx + off.y * g.ny) < 1.f && std::fabs(off.z) < 40.f &&
                    std::fabs(-off.x * g.ny + off.y * g.nx) < 2.f * kColumnStep * kColumnsEachWay) {
                    known = true;
                    break;
                }
            }
            if (!known)
                faces_.push_back(f);
            continue;
        }
        if (face_ >= static_cast<int>(faces_.size())) {
            phase_ = 2;
            break;
        }
        column(w, counted, faces_[face_], static_cast<float>(col_ - kColumnsEachWay) * kColumnStep);
        ++columns_;
        if (++col_ > 2 * kColumnsEachWay) {
            col_ = 0;
            ++face_;
        }
    }
    return phase_ == 2;
}

namespace {

PixelFinder g_finder;
bool g_running = false;
size_t g_seen = 0; // spots of the running scan already handed on
std::mutex g_lock;
std::vector<PixelSpot> g_found; // every spot found so far (the nearest kMaxSpots)
sdk::Vec3 g_player{};           // the player's feet on the last scanned tick
bool g_have_player = false;
int g_logged = 0, g_summaries = 0;

} // namespace

void run_pixelfinder(Ctx& c) {
    const auto& S = cfg::get();
    if (!S.pixelsurf_finder || !game::trace_available() || !c.s.valid || !c.env) {
        if (g_running) {
            g_running = false;
            std::lock_guard<std::mutex> l(g_lock);
            g_found.clear();
        }
        return;
    }
    if (!c.new_tick)
        return;
    const sdk::Vec3 origin = c.s.has_tick ? c.s.tick_origin : c.s.origin;
    {
        std::lock_guard<std::mutex> l(g_lock);
        g_player = origin;
        g_have_player = true;
    }
    const sdk::Vec3 off = origin - g_finder.centre();
    const float moved = std::sqrt(off.x * off.x + off.y * off.y);
    if (!g_running || (g_finder.done() ? moved > kRescan || std::fabs(off.z) > 64.f : moved > kRestart)) {
        g_finder.start(origin, c.s.mins, c.s.maxs);
        g_running = true;
        g_seen = 0;
    }
    if (g_finder.done())
        return;
    ebsim::World w;
    w.gravity = c.s.gravity_scale * c.env->gravity;
    w.standable = c.env->standable_normal;
    w.air_accelerate = c.env->air_accelerate;
    w.air_cap = c.env->air_max_wishspeed;
    w.max_speed = c.s.max_speed > 1.f ? c.s.max_speed : 250.f;
    w.time_between_ducks = c.env->time_between_ducks;
    const HullTrace trace = [&](const sdk::Vec3& from, const sdk::Vec3& to, const sdk::Vec3& mins, const sdk::Vec3& maxs, game::TraceOut& out) {
        return game::trace_hull(c.s.pawn, c.s.ms, from, to, mins, maxs, out);
    };
    const bool finished = g_finder.step(w, trace, kBudget);

    const auto& spots = g_finder.spots();
    for (; g_seen < spots.size(); ++g_seen) {
        const PixelSpot& s = spots[g_seen];
        if (g_logged < 60) {
            ++g_logged;
            if (s.edge)
                LOGI("pixel finder: pixel at %.2f %.2f %.3f - on the face's edge, %.6f in from flush, face normal (%.2f, %.2f), %s, held %d ticks", s.at.x,
                     s.at.y, s.at.z, s.offset, s.nx, s.ny, s.pressed ? "pushing into it" : "no push", s.ticks);
            else
                LOGI("pixel finder: pixel at %.2f %.2f %.3f - beside the face (a ledge or a crease), face normal (%.2f, %.2f), %s, held %d ticks", s.at.x,
                     s.at.y, s.at.z, s.nx, s.ny, s.pressed ? "pushing into it" : "no push", s.ticks);
        }
        std::lock_guard<std::mutex> l(g_lock);
        bool known = false;
        for (const PixelSpot& o : g_found)
            if ((o.at - s.at).length() < kSameSpot)
                known = true;
        if (!known)
            g_found.push_back(s);
        if (g_found.size() > kMaxSpots) {
            std::sort(g_found.begin(), g_found.end(),
                      [&](const PixelSpot& a, const PixelSpot& b) { return (a.at - origin).length() < (b.at - origin).length(); });
            g_found.resize(kMaxSpots);
        }
    }
    if (finished && g_summaries < 60) {
        ++g_summaries;
        LOGI("pixel finder: done around %.0f %.0f %.0f - %d faces, %d columns, %d edges narrowed down, %d pixels (%lld traces)", g_finder.centre().x,
             g_finder.centre().y, g_finder.centre().z, g_finder.faces(), g_finder.columns(), g_finder.edges(), static_cast<int>(spots.size()),
             g_finder.traces());
    }
}

void reset_pixelfinder() {
    g_running = false;
    std::lock_guard<std::mutex> l(g_lock);
    g_found.clear();
    g_have_player = false;
}

void pixelfinder_spots(std::vector<PixelSpot>& out) {
    std::lock_guard<std::mutex> l(g_lock);
    out = g_found;
}

bool pixelfinder_player(sdk::Vec3& out) {
    std::lock_guard<std::mutex> l(g_lock);
    out = g_player;
    return g_have_player;
}

} // namespace feat
