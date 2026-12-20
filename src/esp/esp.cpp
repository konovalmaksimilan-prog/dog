#include "esp.hpp"

#include "../config.hpp"
#include "../core/memory.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/game.hpp"
#include "../sdk/offsets.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace esp {
namespace {

using sdk::Vec3;

template <class T>
T rd(uintptr_t addr, T fallback = T{}) {
    return mem::read_or<T>(addr, fallback);
}

bool finite3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && v.length() < 100000.f;
}

Vec3 origin_of(uintptr_t entity) {
    const uintptr_t node = rd<uintptr_t>(entity + off::C_BaseEntity_m_pGameSceneNode);
    return node >= 0x10000 ? rd<Vec3>(node + off::CGameSceneNode_m_vecAbsOrigin) : Vec3{};
}

bool dormant(uintptr_t entity) {
    const uintptr_t node = rd<uintptr_t>(entity + off::C_BaseEntity_m_pGameSceneNode);
    return node < 0x10000 || rd<uint8_t>(node + off::CGameSceneNode_m_bDormant) != 0;
}

// The weapon's key from its designer name: lower case, without "weapon_" ("weapon_ak47" -> "ak47").
bool weapon_key(const char* designer, char* out, size_t cap) {
    if (!designer || !out || cap == 0)
        return false;
    if (std::strncmp(designer, "weapon_", 7) == 0)
        designer += 7;
    if (!*designer || std::strcmp(designer, "none") == 0)
        return false;
    size_t n = 0;
    for (; designer[n] && n + 1 < cap; ++n)
        out[n] = static_cast<char>(std::tolower(static_cast<unsigned char>(designer[n])));
    out[n] = 0;
    return n > 0;
}

// The weapon's clip and its VData's full clip (the subclass's data pointer sits 8 bytes after m_nSubclassID).
void weapon_clip(uintptr_t weapon, int& clip, int& max_clip) {
    clip = rd<int>(weapon + off::C_BasePlayerWeapon_m_iClip1, -1);
    const uintptr_t vdata = rd<uintptr_t>(weapon + off::C_BaseEntity_m_nSubclassID + 8);
    max_clip = vdata >= 0x10000 ? rd<int>(vdata + off::CBasePlayerWeaponVData_m_iMaxClip1, 0) : 0;
    if (max_clip < 0 || max_clip > 1000)
        max_clip = 0;
}

// The pawn's weapons (CUtlVector<CHandle>: size, then the element pointer).
bool carries(uintptr_t es, uintptr_t pawn, const char* designer) {
    const uintptr_t ws = rd<uintptr_t>(pawn + off::C_BasePlayerPawn_m_pWeaponServices);
    if (!ws)
        return false;
    const int n = rd<int>(ws + off::CPlayer_WeaponServices_m_hMyWeapons, 0);
    const uintptr_t elems = rd<uintptr_t>(ws + off::CPlayer_WeaponServices_m_hMyWeapons + 8);
    if (n <= 0 || n > 64 || !elems)
        return false;
    for (int i = 0; i < n; ++i) {
        const uintptr_t w = ents::entity_from_handle(es, rd<uint32_t>(elems + 4u * static_cast<uintptr_t>(i)));
        char dn[48];
        if (w && ents::designer_name(w, dn, sizeof(dn)) && std::strcmp(dn, designer) == 0)
            return true;
    }
    return false;
}

int team_of_thrower(uintptr_t es, uintptr_t grenade) {
    const uintptr_t pawn = ents::entity_from_handle(es, rd<uint32_t>(grenade + off::C_BaseGrenade_m_hThrower));
    return pawn ? rd<int>(pawn + off::C_BaseEntity_m_iTeamNum, 0) : 0;
}

struct VisitCtx {
    Frame* frame;
    uintptr_t es;
    float now;
    int tick;
};

void visit_world(uintptr_t e, void* user) {
    VisitCtx& ctx = *static_cast<VisitCtx*>(user);
    Frame& fr = *ctx.frame;
    char dn[48];
    if (!ents::designer_name(e, dn, sizeof(dn)))
        return;
    Prop pr;
    pr.entity = e;
    if (std::strcmp(dn, "planted_c4") == 0) {
        if (rd<uint8_t>(e + off::C_PlantedC4_m_bBombDefused) || rd<uint8_t>(e + off::C_PlantedC4_m_bHasExploded))
            return;
        pr.kind = PropKind::bomb;
        pr.planted = true;
        std::snprintf(pr.key, sizeof(pr.key), "c4");
        const int site = rd<int>(e + off::C_PlantedC4_m_nBombSite, 0);
        pr.site = site == 0 ? 'A' : (site == 1 ? 'B' : 0);
        const float blow = rd<float>(e + off::C_PlantedC4_m_flC4Blow, 0.f);
        const float length = rd<float>(e + off::C_PlantedC4_m_flTimerLength, 40.f);
        pr.time_total = std::isfinite(length) && length > 1.f && length < 300.f ? length : 40.f;
        if (std::isfinite(blow) && std::isfinite(ctx.now) && ctx.now > 0.f)
            pr.time_left = std::fmax(0.f, blow - ctx.now);
    } else if (std::strncmp(dn, "weapon_", 7) == 0) {
        const uint32_t owner = rd<uint32_t>(e + off::C_BaseEntity_m_hOwnerEntity, 0);
        if (owner != 0 && owner != 0xFFFFFFFFu)
            return; // carried, not lying around
        if (!weapon_key(dn, pr.key, sizeof(pr.key)))
            return;
        if (std::strcmp(pr.key, "c4") == 0) {
            pr.kind = PropKind::bomb;
        } else {
            pr.kind = PropKind::drop;
            weapon_clip(e, pr.clip, pr.max_clip);
        }
    } else if (const char* tail = std::strstr(dn, "_projectile")) {
        pr.kind = PropKind::grenade;
        const size_t n = static_cast<size_t>(tail - dn);
        if (n == 0 || n >= sizeof(pr.key))
            return;
        std::memcpy(pr.key, dn, n);
        pr.key[n] = 0;
        if (std::strcmp(pr.key, "molotov") == 0 && team_of_thrower(ctx.es, e) == 3)
            std::snprintf(pr.key, sizeof(pr.key), "incgrenade");
        const float spawn = rd<float>(e + off::C_BaseCSGrenadeProjectile_m_flSpawnTime, 0.f);
        if (std::strcmp(pr.key, "hegrenade") == 0 || std::strcmp(pr.key, "flashbang") == 0) {
            if (rd<int>(e + off::C_BaseCSGrenadeProjectile_m_nExplodeEffectTickBegin, 0) > 0)
                return; // went off
            pr.time_total = 1.5f;
            if (spawn > 0.f && std::isfinite(ctx.now))
                pr.time_left = std::fmax(0.f, 1.5f - (ctx.now - spawn));
        } else if (std::strcmp(pr.key, "smokegrenade") == 0) {
            const int begin = rd<int>(e + off::C_SmokeGrenadeProjectile_m_nSmokeEffectTickBegin, 0);
            if (begin > 0 && ctx.tick > 0) {
                pr.time_total = 22.f;
                pr.time_left = 22.f - static_cast<float>(ctx.tick - begin) / 64.f;
                if (pr.time_left <= 0.f)
                    return; // cleared
            }
        }
    } else if (std::strcmp(dn, "inferno") == 0) {
        pr.kind = PropKind::grenade;
        std::snprintf(pr.key, sizeof(pr.key), "%s", team_of_thrower(ctx.es, e) == 3 ? "incgrenade" : "molotov");
        const int begin = rd<int>(e + off::C_Inferno_m_nFireEffectTickBegin, 0);
        float life = rd<float>(e + off::C_Inferno_m_nFireLifetime, 7.f);
        if (!std::isfinite(life) || life < 1.f || life > 60.f)
            life = 7.03f;
        if (begin > 0 && ctx.tick > 0) {
            pr.time_total = life;
            pr.time_left = life - static_cast<float>(ctx.tick - begin) / 64.f;
            if (pr.time_left <= 0.f)
                return;
        }
    } else {
        return;
    }
    if (dormant(e))
        return;
    pr.pos = origin_of(e);
    if (!finite3(pr.pos) || pr.pos.length() < 1.f)
        return;
    pr.dist_m = (pr.pos - fr.me).length() * 0.0254f;
    fr.props.push_back(pr);
}

} // namespace

bool bone_pos(uintptr_t pawn, int id, Vec3& out) {
    if (id < 0 || id >= bone::count)
        return false;
    const uintptr_t node = rd<uintptr_t>(pawn + off::C_BaseEntity_m_pGameSceneNode);
    if (node < 0x10000)
        return false;
    const uintptr_t cache = rd<uintptr_t>(node + off::CSkeletonInstance_m_modelState + 0x80);
    if (cache < 0x10000)
        return false;
    const Vec3 p = rd<Vec3>(cache + 32u * static_cast<uintptr_t>(id));
    if (!finite3(p) || p.length() < 1.f)
        return false;
    out = p;
    return true;
}

bool view_matrix(float out[16]) {
    const uintptr_t vm = game::addr(game::Sig::ViewMatrix);
    float m[16];
    if (!vm || !mem::read_raw(vm, m, sizeof(m)))
        return false;
    float mag = 0.f;
    for (float v : m)
        mag += std::fabs(v);
    if (!std::isfinite(mag) || mag <= 0.001f)
        return false;
    std::memcpy(out, m, sizeof(m));
    return true;
}

void collect(Frame& f) {
    f.match = false;
    f.have_matrix = false;
    f.players.clear();
    f.props.clear();
    const uintptr_t es = ents::entity_system();
    if (!es)
        return;
    const ents::Local loc = ents::find_local(es);
    if (!loc.controller)
        return;
    f.match = true;
    f.my_team = loc.team;
    f.me = loc.viewed ? origin_of(loc.viewed) : Vec3{};

    f.have_matrix = view_matrix(f.m);
    if (!f.have_matrix)
        return;

    const auto& S = cfg::get();
    const bool want_bones = S.esp_enemy.skeleton || S.esp_team.skeleton;
    for (int i = 1; i <= 64; ++i) {
        const uintptr_t ctrl = ents::entity_at(es, i);
        if (!ctrl || ctrl == loc.controller || !rd<uint8_t>(ctrl + off::CCSPlayerController_m_bPawnIsAlive))
            continue;
        const uintptr_t pawn = ents::entity_from_handle(es, rd<uint32_t>(ctrl + off::CBasePlayerController_m_hPawn));
        if (!pawn || pawn == loc.viewed || pawn == loc.pawn)
            continue;
        const int health = rd<int>(pawn + off::C_BaseEntity_m_iHealth, 0);
        if (health <= 0 || dormant(pawn))
            continue;
        const Vec3 pos = origin_of(pawn);
        if (!finite3(pos))
            continue;
        Player p;
        p.index = i;
        p.pos = pos;
        p.health = health;
        p.team = rd<int>(pawn + off::C_BaseEntity_m_iTeamNum, 0);
        p.enemy = f.my_team >= 2 ? p.team != f.my_team : true;
        const uintptr_t col = pawn + off::C_BaseModelEntity_m_Collision;
        const float h = rd<float>(col + off::CCollisionProperty_m_vecMaxs + 8, 72.f) - rd<float>(col + off::CCollisionProperty_m_vecMins + 8, 0.f);
        p.height = std::isfinite(h) && h > 8.f && h < 120.f ? h : 72.f;
        p.scoped = rd<uint8_t>(pawn + off::C_CSPlayerPawn_m_bIsScoped, 0) != 0;
        p.armor = rd<int>(pawn + off::C_CSPlayerPawn_m_ArmorValue, 0);
        if (const uintptr_t items = rd<uintptr_t>(pawn + off::C_BasePlayerPawn_m_pItemServices))
            p.helmet = rd<uint8_t>(items + off::CCSPlayer_ItemServices_m_bHasHelmet, 0) != 0;
        if (const uintptr_t money = rd<uintptr_t>(ctrl + off::CCSPlayerController_m_pInGameMoneyServices))
            p.money = rd<int>(money + off::CCSPlayerController_InGameMoneyServices_m_iAccount, -1);
        if (p.enemy && S.esp_enemy.flags && S.esp_enemy.flag_bomb)
            p.has_c4 = carries(es, pawn, "weapon_c4");
        ents::read_text(rd<uintptr_t>(ctrl + off::CCSPlayerController_m_sSanitizedPlayerName), p.name, sizeof(p.name));
        if (const uintptr_t ws = rd<uintptr_t>(pawn + off::C_BasePlayerPawn_m_pWeaponServices)) {
            const uintptr_t weapon = ents::entity_from_handle(es, rd<uint32_t>(ws + off::CPlayer_WeaponServices_m_hActiveWeapon));
            if (weapon) {
                char dn[48];
                if (ents::designer_name(weapon, dn, sizeof(dn)))
                    weapon_key(dn, p.weapon, sizeof(p.weapon));
                weapon_clip(weapon, p.clip, p.max_clip);
            }
        }
        if (want_bones)
            for (int b = 0; b < bone::count; ++b)
                p.has_bone[b] = bone_pos(pawn, b, p.bones[b]);
        f.players.push_back(p);
    }

    if (S.esp_grenades || S.esp_grenade_trails || S.esp_bomb || S.esp_drops || S.esp_smoke_color) {
        VisitCtx ctx{&f, es, game::cur_time(), game::tick_count()};
        ents::for_each(es, &visit_world, &ctx);
    }
}

} // namespace esp
