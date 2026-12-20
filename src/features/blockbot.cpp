// Blockbot, the port of blockbot.lua (blockbot.hpp). The script's frame is a command here (64 a second, its prediction frames are ticks).
#include "blockbot.hpp"

#include "../config.hpp"
#include "../core/memory.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/offsets.hpp"
#include "aim.hpp"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <mutex>

namespace feat {
namespace {

using sdk::Vec3;

constexpr float kMaxPlayerSpeed = 250.f;
constexpr float kDt = sdk::kTickInterval;
constexpr float kAutojumpVz = 200.f;
constexpr float kMaxCorrection = 100.f;

constexpr int kOnHeadFrames = 10;
constexpr float kOnHeadDeadzone = 1.f;
constexpr float kOnHeadHeight = 72.f;
constexpr float kOnHeadZ = 5.f;
constexpr float kOnHeadXY = 15.f;

constexpr float kFrontDistance = 35.f;
constexpr float kFrontDeadzone = 5.f;
constexpr int kFrontFrames = 4;
constexpr float kFrontTimescale = 0.15f;
constexpr float kFrontGain = 35.f;
constexpr float kFrontDirSpeed = 50.f;

constexpr float kStrafePower = 1.f;
constexpr float kPredMin = 1.f, kPredMax = 4.f, kPredAdad = 1.f;
constexpr float kAccelDamping = 0.85f;
constexpr float kDeadzoneBase = 0.2f, kDeadzoneAdad = 0.05f;
constexpr float kMinPrevFrame = 0.001f;

constexpr float kAdadMinSpeed = 70.f;
constexpr float kAdadDuration = 0.3f;
constexpr float kAdadMinOffset = 0.1f;
constexpr float kAdadWindow = 0.15f;
constexpr int kAdadMinCount = 2;

constexpr float kFindRange = 800.f, kKeepRange = 1000.f;

template <class T>
T rd(uintptr_t a, T fallback = T{}) {
    return mem::read_or<T>(a, fallback);
}

struct State {
    uintptr_t target = 0; // the teammate's pawn
    uintptr_t accel_ref = 0;
    bool have_prev = false;
    Vec3 prev_vel{};
    float prev_dt = kDt;
    int prev_sign = 0;
    float adad_timer = 0.f;
    float last_change = 0.f;
    int streak = 0;
} g_bb;

std::mutex g_view_lock;
BlockbotView g_view;
ULONGLONG g_view_at = 0;

void reset_adad() {
    g_bb.prev_sign = 0;
    g_bb.adad_timer = 0.f;
    g_bb.last_change = 0.f;
    g_bb.streak = 0;
}

struct Mate {
    uintptr_t pawn = 0, controller = 0;
    Vec3 origin{}, vel{};
};

// A teammate's pawn that is alive and in the snapshot (not dormant), with its origin.
bool alive_at(uintptr_t pawn, Vec3& origin) {
    if (!pawn || rd<int>(pawn + off::C_BaseEntity_m_iHealth, 0) <= 0)
        return false;
    const uintptr_t node = rd<uintptr_t>(pawn + off::C_BaseEntity_m_pGameSceneNode);
    if (node < 0x10000 || rd<uint8_t>(node + off::CGameSceneNode_m_bDormant) != 0)
        return false;
    origin = rd<Vec3>(node + off::CGameSceneNode_m_vecAbsOrigin);
    return std::isfinite(origin.x) && std::isfinite(origin.y) && std::isfinite(origin.z);
}

// FindBlockTeammate: the one held while it stays alive and within 1000 units, else the nearest teammate within 800.
bool find_mate(uintptr_t es, const ents::Local& loc, const Vec3& me, Mate& out) {
    const int team = rd<uint8_t>(loc.pawn + off::C_BaseEntity_m_iTeamNum, 0);
    uintptr_t best_pawn = 0, best_ctrl = 0, held_ctrl = 0;
    float best = kFindRange;
    Vec3 best_origin{}, held_origin{};
    bool held_ok = false;
    for (int i = 1; i <= 64; ++i) {
        const uintptr_t ctrl = ents::entity_at(es, i);
        if (!ctrl || ctrl == loc.controller || !rd<uint8_t>(ctrl + off::CCSPlayerController_m_bPawnIsAlive))
            continue;
        const uintptr_t pawn = ents::entity_from_handle(es, rd<uint32_t>(ctrl + off::CBasePlayerController_m_hPawn));
        if (!pawn || pawn == loc.pawn || rd<uint8_t>(pawn + off::C_BaseEntity_m_iTeamNum, 0) != team)
            continue;
        Vec3 o;
        if (!alive_at(pawn, o))
            continue;
        const float d = (o - me).length();
        if (pawn == g_bb.target && d < kKeepRange) {
            held_ok = true;
            held_ctrl = ctrl;
            held_origin = o;
        }
        if (d > 1.f && d < best) {
            best = d;
            best_pawn = pawn;
            best_ctrl = ctrl;
            best_origin = o;
        }
    }
    if (held_ok) {
        out.pawn = g_bb.target;
        out.controller = held_ctrl;
        out.origin = held_origin;
    } else {
        g_bb.target = best_pawn;
        if (!best_pawn) {
            reset_adad();
            return false;
        }
        out.pawn = best_pawn;
        out.controller = best_ctrl;
        out.origin = best_origin;
    }
    out.vel = rd<Vec3>(out.pawn + off::C_BaseEntity_m_vecAbsVelocity);
    if (!std::isfinite(out.vel.x) || !std::isfinite(out.vel.y) || !std::isfinite(out.vel.z))
        out.vel = {};
    return true;
}

// The command's move towards a world direction `n` (unit, horizontal) at `scale` of a full key, as the view has it.
void move_towards(const Vec3& n, float scale, float yaw_deg, float& forward, float& left) {
    const float y = yaw_deg * sdk::kDeg2Rad, cy = std::cos(y), sy = std::sin(y);
    forward = std::clamp((n.x * cy + n.y * sy) * scale, -1.f, 1.f);
    left = std::clamp((-n.x * sy + n.y * cy) * scale, -1.f, 1.f);
}

void publish(const Vec3& target, const Vec3& local, bool on_head) {
    std::lock_guard<std::mutex> l(g_view_lock);
    g_view = BlockbotView{target, local, on_head};
    g_view_at = GetTickCount64();
}

} // namespace

void reset_blockbot() {
    g_bb = State{};
}

bool blockbot_view(BlockbotView& out) {
    std::lock_guard<std::mutex> l(g_view_lock);
    if (GetTickCount64() - g_view_at > 100)
        return false;
    out = g_view;
    return true;
}

void run_blockbot(Ctx& c) {
    const auto& S = cfg::get();
    if (!cfg::active(S.blockbot) || !aim_allowed()) {
        reset_blockbot();
        return;
    }
    const uintptr_t es = ents::entity_system();
    const ents::Local loc = es ? ents::find_local(es) : ents::Local{};
    if (!loc.pawn) {
        reset_blockbot();
        return;
    }
    const Vec3 me = c.s.origin;
    Mate mate;
    if (!find_mate(es, loc, me, mate)) {
        g_bb.accel_ref = 0;
        g_bb.have_prev = false;
        return;
    }

    // the pings (ms) as seconds of prediction: the player's and the teammate's
    const float ping = static_cast<float>(std::clamp(rd<int>(loc.controller + off::CCSPlayerController_m_iPing, 0), 0, 1000)) / 1000.f;
    const float mate_ping = static_cast<float>(std::clamp(rd<int>(mate.controller + off::CCSPlayerController_m_iPing, 0), 0, 1000)) / 1000.f;
    const Vec3 tp = mate.origin, tv = mate.vel;
    const float tspeed = std::sqrt(tv.x * tv.x + tv.y * tv.y);

    // their acceleration, from the velocity a command ago (damped)
    float ax = 0.f, ay = 0.f;
    if (g_bb.accel_ref != mate.pawn || !g_bb.have_prev) {
        g_bb.accel_ref = mate.pawn;
        g_bb.have_prev = true;
    } else if (g_bb.prev_dt > kMinPrevFrame) {
        ax = (tv.x - g_bb.prev_vel.x) / g_bb.prev_dt * kAccelDamping;
        ay = (tv.y - g_bb.prev_vel.y) / g_bb.prev_dt * kAccelDamping;
    }
    g_bb.prev_vel = tv;
    g_bb.prev_dt = kDt;

    const bool on_head = (me.z - tp.z) > kOnHeadZ && std::fabs(me.x - tp.x) <= kOnHeadXY && std::fabs(me.y - tp.y) <= kOnHeadXY;
    if (S.blockbot_autojump && !on_head && std::fabs(tv.z) > kAutojumpVz && c.s.on_ground)
        set_button(c, sdk::Buttons::jump, true);

    if (g_bb.adad_timer > 0.f)
        g_bb.adad_timer = std::max(0.f, g_bb.adad_timer - kDt);
    bool adad = g_bb.adad_timer > 0.f;

    const float yaw = c.base.view_yaw();
    float forward = c.base.forward() * c.fwd_sign, left = c.base.left() * c.left_sign;
    if (on_head) {
        // on their head: to where they will be, at their speed plus a catch-up
        const float t = kDt * static_cast<float>(kOnHeadFrames) + ping + mate_ping;
        const Vec3 aim{tp.x + tv.x * t, tp.y + tv.y * t, tp.z + tv.z * t + kOnHeadHeight};
        const Vec3 need{aim.x - me.x, aim.y - me.y, 0.f};
        const float dist = std::sqrt(need.x * need.x + need.y * need.y);
        forward = left = 0.f;
        if (dist > kOnHeadDeadzone) {
            const float corr = std::min(dist / kMaxCorrection, 1.f);
            const float desired = std::min(tspeed + kMaxPlayerSpeed * corr, kMaxPlayerSpeed);
            move_towards(need * (1.f / dist), desired / kMaxPlayerSpeed, yaw, forward, left);
        }
    } else if (S.blockbot_mode == 0) {
        // view angles: the side keys keep them on the view's line
        left = 0.f;
        const float speed_factor = std::clamp(tspeed / kMaxPlayerSpeed, 0.f, 1.f);
        const float frames = adad ? kPredAdad : kPredMin + (kPredMax - kPredMin) * speed_factor;
        const float t = kDt * frames + ping + mate_ping;
        const float px = tp.x + tv.x * t + 0.5f * ax * t * t, py = tp.y + tv.y * t + 0.5f * ay * t * t;
        const float y = yaw * sdk::kDeg2Rad;
        const float lateral = (px - me.x) * std::sin(y) + (py - me.y) * -std::cos(y); // along the view's right

        const int sign = std::fabs(lateral) > kAdadMinOffset ? (lateral > 0.f ? 1 : -1) : 0;
        const float now = static_cast<float>(c.base.client_tick()) * kDt;
        if (tspeed > kAdadMinSpeed && sign != 0 && g_bb.prev_sign != 0 && sign != g_bb.prev_sign) {
            const float since = now - g_bb.last_change;
            g_bb.streak = (since > 0.f && since <= kAdadWindow) ? g_bb.streak + 1 : 1;
            g_bb.last_change = now;
            if (g_bb.streak >= kAdadMinCount) {
                g_bb.adad_timer = kAdadDuration;
                adad = true;
            }
        } else {
            g_bb.streak = 0;
            g_bb.last_change = now;
        }
        g_bb.prev_sign = sign;

        const float deadzone = adad ? kDeadzoneAdad : kDeadzoneBase;
        if (std::fabs(lateral) > deadzone)
            left = lateral > 0.f ? -kStrafePower : kStrafePower;
    } else {
        // front block: 35 units in front of them
        reset_adad();
        const float t = kDt * static_cast<float>(kFrontFrames) + ping + mate_ping;
        const Vec3 pred{tp.x + tv.x * t, tp.y + tv.y * t, tp.z};
        float dir = 0.f;
        if (tspeed > kFrontDirSpeed && (tv.x != 0.f || tv.y != 0.f))
            dir = std::atan2(tv.y, tv.x) * sdk::kRad2Deg;
        else
            dir = rd<float>(mate.pawn + off::C_CSPlayerPawn_m_angEyeAngles + 4, 0.f);
        if (!std::isfinite(dir))
            dir = 0.f;
        const float dr = dir * sdk::kDeg2Rad;
        const Vec3 block{pred.x + std::cos(dr) * kFrontDistance, pred.y + std::sin(dr) * kFrontDistance, pred.z};
        const Vec3 need{block.x - me.x, block.y - me.y, 0.f};
        const float dist = std::sqrt(need.x * need.x + need.y * need.y);
        forward = left = 0.f;
        if (dist > kFrontDeadzone) {
            const float corr_t = std::max(1e-5f, kDt * std::max(0.001f, kFrontTimescale));
            const float desired = std::min(tspeed + (dist / corr_t) * kFrontGain, kMaxPlayerSpeed);
            move_towards(need * (1.f / dist), desired / kMaxPlayerSpeed, yaw, forward, left);
        }
    }
    set_move(c, forward, left);
    set_move_keys(c, forward, left);

    publish(Vec3{tp.x + tv.x * kDt * 4.f, tp.y + tv.y * kDt * 4.f, tp.z + tv.z * kDt * 4.f}, me, on_head);
}

} // namespace feat
