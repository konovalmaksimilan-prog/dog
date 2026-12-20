// The legitbot (aim_internal.hpp), written for this DLL. With its key held: among the enemy
// hitboxes inside the fov from where the bullets go (the view plus the aim punch), one in sight, not through a smoke; the target is the one nearest the crosshair (or the nearest enemy, or the
// lowest health), kept while it stays valid (sticky). A new target waits the switch delay after the last one was lost, then the
// reaction time; then every tick the view turns a part of the way towards it (smooth, at most the top speed a tick), the recoil taken out
// (rcs: the view moved against the punch from the chosen bullet of the spray). With no target, the spray's recoil alone is taken out
// (standalone rcs). Without the rcs, the player's own pull against the recoil is kept (the view held between the target and the target
// less the punch). Off while flashed, in the air, unscoped with a sniper, and (option) when not shooting. The view is written to the
// command and the camera.
#include "../config.hpp"
#include "../esp/esp.hpp"
#include "../core/memory.hpp"
#include "../sdk/offsets.hpp"
#include "../sdk/schema.hpp"
#include "aim_internal.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <random>
#include <vector>

namespace feat::aim {
namespace {

using sdk::Vec3;
using Clock = std::chrono::steady_clock;

// The weapon groups: 0 general, 1 pistol, 2 rifle, 3 sniper, 4 smg, 5 shotgun, 6 machine gun (the game's types 1 pistol, 2 smg, 3 rifle,
// 4 shotgun, 5 sniper, 6 machine gun).
int group_index(int type) {
    switch (type) {
    case 1: return 1;
    case 2: return 4;
    case 3: return 2;
    case 4: return 5;
    case 5: return 3;
    case 6: return 6;
    default: return 0;
    }
}

const cfg::Settings::LegitGroup& group_for(int type) {
    const auto& S = cfg::get();
    const int i = group_index(type);
    return i > 0 && S.legit[i].override_general ? S.legit[i] : S.legit[0];
}

// ---- legitbot state -------------------------------------------------------------------------------

struct State {
    uintptr_t target = 0;
    Clock::time_point since{}; // the current target taken
    Clock::time_point lost{};  // the last target lost
    bool lost_valid = false;
    Vec3 rcs_applied{}; // how far the view has been moved against this spray's punch
    std::mt19937 rng{static_cast<uint32_t>(Clock::now().time_since_epoch().count())};
} g;
std::atomic<float> g_fov{0.f};

} // namespace

void reset_legitbot() {
    g = State{};
    g_fov = 0.f;
}

float legit_fov_now() { return g_fov.load(); }

// Humanization helpers
static float humanize_smooth(float base, int level, std::mt19937& rng) {
    if (level <= 0) return base;
    std::uniform_real_distribution<float> d(0.85f, 1.15f);
    float m = d(rng); if (level >= 2) m *= d(rng); if (level >= 3) m *= d(rng);
    return base * m;
}
static int humanize_reaction(int base, int level, std::mt19937& rng) {
    if (level <= 0) return base;
    std::uniform_int_distribution<int> d(-15, 15);
    int v = d(rng); if (level >= 2) v += d(rng); if (level >= 3) v += d(rng);
    return std::max(0, base + v);
}
static float humanize_speed(float base, int level, std::mt19937& rng) {
    if (base <= 0 || level <= 0) return base;
    std::uniform_real_distribution<float> d(0.9f, 1.1f);
    float m = d(rng); if (level >= 2) m *= d(rng); if (level >= 3) m *= d(rng);
    return base * m;
}
static void jitter(float& yaw, float& pitch, int level, std::mt19937& rng) {
    if (level <= 0) return;
    std::uniform_real_distribution<float> d(-0.02f, 0.02f);
    yaw += d(rng) * level * 0.5f;
    pitch += d(rng) * level * 0.3f;
}

// Convert angle delta to mouse counts (approximate: 1 count = sensitivity * 0.022 degrees)
static void angle_to_mouse(float yaw_deg, float pitch_deg, float sens, float& out_yaw, float& out_pitch) {
    const float yaw_mult = 1.f / (sens * 0.022f);
    const float pitch_mult = 1.f / (sens * 0.022f * 0.66f);
    out_yaw = yaw_deg * yaw_mult;
    out_pitch = -pitch_deg * pitch_mult;
}

void run_legitbot(Ctx& c, Shooter& sh) {
    const auto& S = cfg::get();
    const auto& G = group_for(sh.w.type);
    const bool on = cfg::active(S.legitbot);
    g_fov = S.legitbot.enabled ? std::max(0.f, G.fov) : 0.f;
    if (!on) {
        g.target = 0;
        g.rcs_applied = {};
        return;
    }
    const auto now = Clock::now();

    // the recoil: the bullets go to the view plus the punch; the rcs moves the view against the part of it chosen, from the chosen bullet
    const bool rcs_now = G.rcs && sh.attacking && sh.shots >= G.rcs_start;
    const Vec3 comp{rcs_now ? sh.punch.x * static_cast<float>(G.rcs_x) / 100.f : 0.f, rcs_now ? sh.punch.y * static_cast<float>(G.rcs_y) / 100.f : 0.f,
                    0.f};
    const Vec3 crosshair{sh.view.x + sh.punch.x, sh.view.y + sh.punch.y, 0.f};

    const bool blocked = (S.legit_jump && !sh.on_ground) || (S.legit_scope && sh.w.type == 5 && !sh.scoped) || (S.legit_flash && feat::aim::flashed(sh.loc.pawn, 50)) ||
                         (S.legit_on_shot && !sh.attacking);

    // the target: per enemy its best hitbox (nearest the crosshair, or the first in head ... legs order), then the best enemy
    uintptr_t best = 0;
    Vec3 best_angle{};
    float best_score = 1e30f;
    if (!blocked && G.fov > 0.f) {
        static std::vector<Enemy> list;
        feat::aim::enemies(sh, list);
        const bool parts[kParts] = {G.head, G.neck, G.chest, G.stomach, G.pelvis, G.legs};
        for (const Enemy& e : list) {
            bool found = false;
            float e_fov = 1e9f;
            Vec3 e_angle{};
            for (int p = 0; p < kParts && !(found && !G.nearest); ++p) {
                if (!parts[p])
                    continue;
                for (int side = 0; side < (p == kLegs ? 2 : 1); ++side) {
                    Vec3 point;
                    if (!esp::bone_pos(e.pawn, feat::aim::bone_of(static_cast<Part>(p), side), point))
                        continue;
                    const Vec3 ang = feat::aim::angles_to(sh.eye, point);
                    const float f = feat::aim::fov_between(crosshair, ang);
                    if (f > G.fov || (found && f >= e_fov))
                        continue;
                    if (S.legit_smoke && feat::aim::through_smoke(sh.eye, point))
                        continue;
                    if (!feat::aim::in_sight(c, sh, point, e.pawn))
                        continue;
                    found = true;
                    e_fov = f;
                    e_angle = ang;
                }
            }
            if (!found)
                continue;
            float score = e_fov;
            if (S.legit_target == 1)
                score = (e.origin - sh.eye).length();
            else if (S.legit_target == 2)
                score = static_cast<float>(e.health);
            if (S.legit_sticky && e.pawn == g.target)
                score = -1.f; // the current target stays while it is valid
            if (score < best_score) {
                best_score = score;
                best = e.pawn;
                best_angle = e_angle;
            }
        }
    }

    if (!best) {
        if (g.target) {
            g.target = 0;
            g.lost = now;
            g.lost_valid = true;
        }
        // standalone rcs: the spray's recoil taken out with no target (only what was added since the last tick, so the player's own
        // mouse keeps working)
        if (rcs_now && G.rcs_standalone && !blocked) {
            if (G.mouse_move) {
                float yd = g.rcs_applied.y - comp.y, pd = g.rcs_applied.x - comp.x;
                float my, mp; angle_to_mouse(yd, pd, G.mouse_sens, my, mp);
                jitter(my, mp, G.humanize, g.rng);
                float when = 0.5f;
                sdk::subtick_append_turns(c.base, &when, &my, 1, &mp);
                g.rcs_applied = comp;
            } else {
                const Vec3 v{sh.view.x + g.rcs_applied.x - comp.x, sh.view.y + g.rcs_applied.y - comp.y, 0.f};
                g.rcs_applied = comp;
                feat::aim::write_view(c, v, true);
                sh.view = sh.shot_view = feat::aim::normalized(v);
            }
        } else if (!sh.attacking) {
            g.rcs_applied = {};
        }
        return;
    }

    // a new target: the switch delay after the last one was lost, then the reaction time
    if (best != g.target) {
        if (g.lost_valid && now - g.lost < std::chrono::milliseconds(std::clamp(G.switch_delay, 0, 1000)))
            return;
        g.target = best;
        g.since = now;
        g.lost_valid = false;
    }
    int reaction = humanize_reaction(G.reaction, G.humanize, g.rng);
    if (now - g.since < std::chrono::milliseconds(std::clamp(reaction, 0, 1000)))
        return;

    // the view a part of the way towards the target, the recoil taken out
    const Vec3 want = feat::aim::normalized(Vec3{best_angle.x - comp.x, best_angle.y - comp.y, 0.f});
    Vec3 step{want.x - sh.view.x, sdk::normalize_yaw(want.y - sh.view.y), 0.f};

    float smooth = humanize_smooth(G.smooth, G.humanize, g.rng);
    step = step * (1.f / std::max(1.f, smooth));
    float max_spd = humanize_speed(G.max_speed, G.humanize, g.rng);
    float len = std::sqrt(step.x * step.x + step.y * step.y);
    if (max_spd > 0.f && len > max_spd)
        step = step * (max_spd / len);

    const Vec3 v = feat::aim::normalized(Vec3{sh.view.x + step.x, sh.view.y + step.y, 0.f});

    if (G.mouse_move) {
        float yd = v.y - sh.view.y, pd = v.x - sh.view.x;
        if (yd > 180) yd -= 360; else if (yd < -180) yd += 360;
        float my, mp; angle_to_mouse(yd, pd, G.mouse_sens, my, mp);
        jitter(my, mp, G.humanize, g.rng);

        int steps = 1; if (G.humanize >= 2) steps = 2; if (G.humanize >= 3) steps = 3;
        if (steps == 1) {
            float when = 0.5f;
            sdk::subtick_append_turns(c.base, &when, &my, 1, &mp);
        } else {
            std::vector<float> ws(steps), ys(steps), ps(steps);
            for (int i = 0; i < steps; ++i) {
                float t = (i + 1) / float(steps + 1);
                ws[i] = t; ys[i] = my / steps; ps[i] = mp / steps;
            }
            sdk::subtick_append_turns(c.base, ws.data(), ys.data(), steps, ps.data());
        }
        g.rcs_applied = comp;
    } else {
        feat::aim::write_view(c, v, true);
        sh.view = sh.shot_view = v;
        g.rcs_applied = comp;
    }
}

} // namespace feat::aim