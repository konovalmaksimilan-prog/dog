// The aim tab's lock (aim.hpp). The aimbot and the triggerbot themselves are vesta's (src/vesta, third_party/vesta), on their own threads;
// what this file keeps is the check they and the blockbot go by, made on every command.
#include "aim.hpp"
#include "aim_internal.hpp"

#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/schema.hpp"
#include "../sdk/offsets.hpp"

#include <Windows.h>

#include <atomic>
#include <string>
#include <cstring>
#include <cmath>
#include <vector>
#include <algorithm>

namespace feat::aim {

// The lock: the aim tab, the triggerbot and the blockbot work only when the game was started with -insecure AND every other player in
// the match is a bot.
static std::atomic<bool> g_allowed{false};

// Forward declarations for functions used before definition
int history_size(uint8_t* cmd);
uint8_t* history_entry(uint8_t* cmd, int i);
uint8_t* entry_angles(uint8_t* entry);
void write_q(uint8_t* q, const sdk::Vec3& a);
bool clear_line(const Ctx& c, const sdk::Vec3& eye, const sdk::Vec3& dir, float dist);
sdk::Vec3 normalized(sdk::Vec3 a);
void write_view(Ctx& c, const sdk::Vec3& angles, bool camera);

// The game's command line has the -insecure token (read once).
static bool insecure_launch() {
    static const bool found = [] {
        const wchar_t* line = GetCommandLineW();
        bool has = false;
        for (const wchar_t* p = line; p && *p;) {
            while (*p == L' ' || *p == L'\t')
                ++p;
            const wchar_t* start = p;
            bool quoted = false;
            while (*p && (quoted || (*p != L' ' && *p != L'\t'))) {
                if (*p == L'"')
                    quoted = !quoted;
                ++p;
            }
            std::wstring token(start, p);
            token.erase(std::remove(token.begin(), token.end(), L'"'), token.end());
            if (_wcsicmp(token.c_str(), L"-insecure") == 0)
                has = true;
        }
        if (has)
            LOGI("aim: the game was started with -insecure");
        else
            LOGI("aim: the game was not started with -insecure (the aim tab and the blockbot stay locked)");
        return has;
    }();
    return found;
}

// Every other player controller in the entity system is a bot (a bot has no Steam id).
static bool only_bots(uintptr_t es, uintptr_t local_controller) {
    static int steam_off = -1;
    if (steam_off < 0)
        steam_off = schema::find_offset("CBasePlayerController", "m_steamID");
    if (steam_off <= 0)
        return false;
    for (int i = 1; i <= 64; ++i) {
        const uintptr_t ctrl = ents::entity_at(es, i);
        if (!ctrl || ctrl == local_controller)
            continue;
        if (mem::read_or<uint64_t>(ctrl + static_cast<uintptr_t>(steam_off), 0) != 0)
            return false;
    }
    return true;
}

bool update_lock(uintptr_t es, uintptr_t local_controller) {
    const bool open = insecure_launch() && es && local_controller && only_bots(es, local_controller);
    g_allowed = open;
    return open;
}

// ---- feat::aim helper functions (from original legitbot) ----------------------------------------------

using sdk::Vec3;
constexpr float kPi = 3.14159265358979f;

float fov_between(const Vec3& a, const Vec3& b) {
    const float p = a.x - b.x, y = sdk::normalize_yaw(a.y - b.y);
    return std::sqrt(p * p + y * y);
}

void enemies(const Shooter& sh, std::vector<Enemy>& out) {
    out.clear();
    for (int i = 1; i <= 64; ++i) {
        const uintptr_t ctrl = ents::entity_at(sh.es, i);
        if (!ctrl || !mem::read_or<uint8_t>(ctrl + off::CCSPlayerController_m_bPawnIsAlive))
            continue;
        const uintptr_t pawn = ents::entity_from_handle(sh.es, mem::read_or<uint32_t>(ctrl + off::CCSPlayerController_m_hPlayerPawn));
        if (!pawn || !is_enemy(sh, pawn))
            continue;
        const uintptr_t node = mem::read_or<uintptr_t>(pawn + off::C_BaseEntity_m_pGameSceneNode);
        Enemy e;
        e.pawn = pawn;
        e.health = mem::read_or<int>(pawn + off::C_BaseEntity_m_iHealth, 0);
        e.origin = mem::read_or<Vec3>(node + off::CGameSceneNode_m_vecAbsOrigin);
        out.push_back(e);
    }
}

sdk::Vec3 angles_to(const Vec3& from, const Vec3& to) {
    const sdk::Vec3 d = to - from;
    const float hyp = std::sqrt(d.x * d.x + d.y * d.y);
    return normalized(sdk::Vec3{std::atan2(-d.z, hyp) * 180.f / kPi, std::atan2(d.y, d.x) * 180.f / kPi, 0.f});
}

bool flashed(uintptr_t pawn, int percent) {
    const int flash_off = schema::find_offset("C_CSPlayerPawnBase", "m_flFlashOverlayAlpha");
    if (pawn == 0 || pawn < 0x10000)
        return false;
    const float a = mem::read_or<float>(pawn + flash_off, 0.f);
    return std::isfinite(a) && a >= 2.55f * std::clamp(percent, 1, 100);
}

int bone_of(Part p, int side) {
    switch (p) {
    case kHead: return 7;
    case kNeck: return 6;
    case kChest: return 4;
    case kStomach: return 2;
    case kPelvis: return 1;
    default: return side ? 21 : 18; // the knees
    }
}

bool through_smoke(const sdk::Vec3& a, const sdk::Vec3& b) {
    // Simplified: no smoke check for now
    (void)a; (void)b;
    return false;
}

sdk::Vec3 normalized(sdk::Vec3 a) {
    a.x = std::clamp(a.x, -89.f, 89.f);
    a.y = sdk::normalize_yaw(a.y);
    a.z = 0.f;
    return a;
}

void write_view(Ctx& c, const sdk::Vec3& angles, bool camera) {
    const sdk::Vec3 a = normalized(angles);
    sdk::subtick_strip_yaw(c.base);
    sdk::subtick_strip_pitch(c.base);
    c.base.set_view_pitch(a.x);
    c.base.set_view_yaw(a.y);
    uint8_t* cmd = c.cmd.raw();
    const int n = history_size(cmd);
    for (int i = 0; i < n; ++i)
        write_q(entry_angles(history_entry(cmd, i)), a);
    c.view_yaw = a.y;
    c.view_written = true;
    if (camera)
        game::set_view_angles(c.input, a);
}

bool in_sight(Ctx& c, const Shooter& sh, const sdk::Vec3& point, uintptr_t target) {
    sdk::Vec3 dir = point - sh.eye;
    const float dist = dir.length();
    if (dist < 1.f)
        return false;
    return clear_line(c, sh.eye, dir * (1.f / dist), dist);
}

bool is_enemy(const Shooter& sh, uintptr_t pawn) {
    if (!pawn || pawn == sh.loc.pawn || mem::read_or<int>(pawn + off::C_BaseEntity_m_iHealth, 0) <= 0)
        return false;
    const int team = mem::read_or<int>(pawn + off::C_BaseEntity_m_iTeamNum, 0);
    if (team < 2 || team == sh.loc.team)
        return false;
    const uintptr_t node = mem::read_or<uintptr_t>(pawn + off::C_BaseEntity_m_pGameSceneNode);
    return node >= 0x10000 && mem::read_or<uint8_t>(node + off::CGameSceneNode_m_bDormant) == 0;
}

bool clear_line(const Ctx& c, const sdk::Vec3& eye, const sdk::Vec3& dir, float dist) {
    if (dist <= 30.f)
        return true;
    const sdk::Vec3 end = eye + dir * (dist - 30.f);
    game::TraceOut t;
    const sdk::Vec3 none{};
    if (!game::trace_hull(c.s.pawn, c.s.ms, eye, end, none, none, t))
        return false;
    return !t.all_solid && t.fraction >= 0.999f;
}

int history_size(uint8_t* cmd) {
    constexpr uintptr_t kCmdHistorySize = 0x30;
    return mem::read_or<int>(reinterpret_cast<uintptr_t>(cmd) + kCmdHistorySize, 0);
}

uint8_t* history_entry(uint8_t* cmd, int i) {
    constexpr uintptr_t kCmdHistoryRep = 0x38;
    const uintptr_t rep = mem::read_or<uintptr_t>(reinterpret_cast<uintptr_t>(cmd) + kCmdHistoryRep);
    if (rep < 0x10000 || i < 0 || i >= history_size(cmd))
        return nullptr;
    return reinterpret_cast<uint8_t*>(mem::read_or<uintptr_t>(rep + 8 + 8u * static_cast<uintptr_t>(i)));
}

uint8_t* entry_angles(uint8_t* entry) {
    if (!entry)
        return nullptr;
    constexpr uintptr_t kEntryAngles = 0x18;
    const uintptr_t q = mem::read_or<uintptr_t>(reinterpret_cast<uintptr_t>(entry) + kEntryAngles);
    return q >= 0x10000 ? reinterpret_cast<uint8_t*>(q) : nullptr;
}

void write_q(uint8_t* q, const sdk::Vec3& a) {
    if (!q)
        return;
    constexpr uintptr_t kQX = 0x18, kQY = 0x1C, kQZ = 0x20;
    constexpr uint32_t kQHas = 0x10;
    *reinterpret_cast<float*>(q + kQX) = a.x;
    *reinterpret_cast<float*>(q + kQY) = a.y;
    *reinterpret_cast<float*>(q + kQZ) = a.z;
    *reinterpret_cast<uint32_t*>(q + kQHas) |= 0x7u;
}

bool read_shooter(Ctx& c, Shooter& sh) {
    sh.es = ents::entity_system();
    sh.loc = sh.es ? ents::find_local(sh.es) : ents::Local{};
    if (!sh.loc.pawn || !sh.loc.controller)
        return false;

    // tick_base is at offset 0x4 from m_hPlayerPawn in CCSPlayerController
    sh.tick_base = mem::read_or<int>(sh.loc.controller + off::CCSPlayerController_m_hPlayerPawn + 0x4, 0);
    if (sh.tick_base <= 0)
        return false;

    // the weapon
    Weapon& w = sh.w;
    const uintptr_t ws = mem::read_or<uintptr_t>(sh.loc.pawn + off::C_BasePlayerPawn_m_pWeaponServices);
    if (ws < 0x10000)
        return false;
    w.ent = ents::entity_from_handle(sh.es, mem::read_or<uint32_t>(ws + off::CPlayer_WeaponServices_m_hActiveWeapon));
    if (!w.ent)
        return false;
    w.vdata = mem::read_or<uintptr_t>(w.ent + off::C_BaseEntity_m_nSubclassID + 8);
    if (w.vdata < 0x10000)
        return false;

    // Use schema to find weapon offsets dynamically
    static int type_off = -1, bullets_off = -1, item_def_off = -1, spread_off = -1, recoil_off = -1, next_attack_off = -1, clip1_off = -1, weapon_mode_off = -1;
    if (type_off == -1) {
        type_off = schema::find_offset("CCSWeaponBaseVData", "m_WeaponType");
        bullets_off = schema::find_offset("CCSWeaponBaseVData", "m_nNumBullets");
        item_def_off = schema::find_offset("C_EconItemView", "m_iItemDefinitionIndex");
        spread_off = schema::find_offset("CCSWeaponBaseVData", "m_flSpread");
        recoil_off = schema::find_offset("C_CSWeaponBase", "m_flRecoilIndex");
        next_attack_off = schema::find_offset("C_BasePlayerWeapon", "m_nNextPrimaryAttackTick");
        clip1_off = schema::find_offset("C_BasePlayerWeapon", "m_iClip1");
        weapon_mode_off = schema::find_offset("C_CSWeaponBase", "m_weaponMode");
    }
    if (type_off < 0 || bullets_off < 0 || item_def_off < 0 || spread_off < 0 || recoil_off < 0 || next_attack_off < 0 || clip1_off < 0)
        return false;

    w.type = mem::read_or<int>(w.vdata + type_off, -1);
    if (w.type < 1 || w.type > 6)
        return false;
    w.bullets = std::max(1, mem::read_or<int>(w.vdata + bullets_off, 1));
    w.item_def = mem::read_or<uint16_t>(w.ent + item_def_off, 0);
    w.spread = mem::read_or<float>(w.vdata + spread_off + 4u * mem::read_or<int>(w.ent + weapon_mode_off, 0), 0.f);
    w.recoil = mem::read_or<float>(w.ent + recoil_off, 0.f);
    if (!std::isfinite(w.spread) || !std::isfinite(w.recoil))
        return false;
    w.ready = mem::read_or<int>(w.ent + off::C_BasePlayerWeapon_m_iClip1, 0) > 0 &&
              mem::read_or<int>(w.ent + next_attack_off, 1 << 30) <= sh.tick_base;

    // the eye, the view, the shot's entry and tick, the punch
    const Vec3 origin = c.s.has_tick ? c.s.tick_origin : c.s.origin;
    sh.eye = origin + mem::read_or<Vec3>(sh.loc.pawn + off::C_BaseModelEntity_m_vecViewOffset);
    sh.view = Vec3{c.base.view_pitch(), c.base.view_yaw(), 0.f};
    uint8_t* cmd = c.cmd.raw();
    const int n = history_size(cmd);
    sh.at = mem::read_or<int>(reinterpret_cast<uintptr_t>(cmd) + 0x4C, -1);
    if (sh.at < 0 || sh.at >= n)
        sh.at = n > 0 ? 0 : -1;
    uint8_t* entry = history_entry(cmd, sh.at);
    sh.shot_view = sh.view;
    if (uint8_t* q = entry_angles(entry))
        sh.shot_view = Vec3{mem::read_or<float>(reinterpret_cast<uintptr_t>(q) + 0x18), mem::read_or<float>(reinterpret_cast<uintptr_t>(q) + 0x1C), 0.f};
    sh.tick = entry ? mem::read_or<int>(reinterpret_cast<uintptr_t>(entry) + 0x68, 0) : 0;
    if (sh.tick <= 0)
        sh.tick = sh.tick_base;
    sh.punch = {};
    if (auto punch_fn = reinterpret_cast<sdk::Vec3*(__fastcall*)(uintptr_t, sdk::Vec3*, bool)>(game::addr(game::Sig::AimPunch))) {
        sdk::Vec3 p{};
        punch_fn(sh.loc.pawn, &p, true);
        if (std::isfinite(p.x) && std::isfinite(p.y) && std::fabs(p.x) < 90.f && std::fabs(p.y) < 90.f)
            sh.punch = Vec3{p.x, p.y, 0.f};
    }
    sh.shots = mem::read_or<int>(sh.loc.pawn + schema::find_offset("C_CSPlayerPawn", "m_iShotsFired"), 0);
    sh.on_ground = c.s.on_ground;
    sh.scoped = mem::read_or<uint8_t>(sh.loc.pawn + schema::find_offset("C_CSPlayerPawn", "m_bIsScoped"), 0) != 0;
    sh.attacking = (c.cmd.buttons() & (1ull << 0)) != 0;
    return true;
}

} // namespace feat::aim

namespace feat {

bool aim_allowed() { return feat::aim::g_allowed.load(); }

void reset_aim() { feat::aim::g_allowed = false; }

void run_aim(Ctx& c) {
    const uintptr_t es = ents::entity_system();
    if (!feat::aim::update_lock(es, es ? ents::find_local(es).controller : 0)) {
        feat::aim::reset_legitbot();
        return;
    }

    feat::aim::Shooter sh;
    if (feat::aim::read_shooter(c, sh)) {
        feat::aim::run_legitbot(c, sh);
    }
}

} // namespace feat