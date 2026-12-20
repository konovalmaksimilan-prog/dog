#include <Windows.h> // GetTickCount64 (first: skin.hpp undoes what it defines)

#include "intel.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/game.hpp"
#include "../sdk/offsets.hpp"
#include "skin.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace ui::intel {
namespace {

using sdk::Vec3;
using skin::accent;
using skin::grey;

template <class T>
T rd(uintptr_t addr, T fallback = T{}) {
    return mem::read_or<T>(addr, fallback);
}

float text_width(ImFont* f, const char* s) { return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.f, s).x; }
ImU32 to_u32(const cfg::Rgba& c, float alpha = 1.f) {
    return IM_COL32(std::clamp(c.r, 0, 255), std::clamp(c.g, 0, 255), std::clamp(c.b, 0, 255), static_cast<int>(std::clamp(c.a, 0, 255) * alpha));
}

constexpr float kPi = 3.14159265f;
constexpr float kUnitsToMeters = 0.0254f;

struct Player {
    Vec3 pos{};
    float yaw = 0.f;
    bool enemy = false;
    bool carrier = false; // has the bomb
};

enum class BombState { None, Carried, Dropped, Planted };

struct Bomb {
    BombState state = BombState::None;
    Vec3 pos{};
    bool carrier_is_you = false;
    int site = -1;       // planted: 0 A, 1 B
    float left = 0.f, length = 40.f;
    bool defusing = false;
    float defuse_left = 0.f;
};

struct Frame {
    bool match = false;
    bool have_me = false;
    Vec3 me{};
    float yaw = 0.f; // camera yaw, degrees
    bool have_matrix = false;
    float m[16] = {};
    std::vector<Player> players;
    Bomb bomb;
};
Frame g;

// ---- the bomb entities: looked for 4 times a second by designer name (the name string is shared by every entity of a kind) ----------
enum class Kind : uint8_t { Other, Planted, Carryable };
std::unordered_map<uintptr_t, Kind> g_kinds; // designer name string -> kind
uintptr_t g_planted = 0, g_c4 = 0;
unsigned long long g_next_scan = 0;

Kind kind_of(uintptr_t entity) {
    const uintptr_t name = ents::designer_name_ptr(entity);
    if (!name)
        return Kind::Other;
    const auto it = g_kinds.find(name);
    if (it != g_kinds.end())
        return it->second;
    char buf[40];
    Kind k = Kind::Other;
    if (ents::read_text(name, buf, sizeof(buf)))
        k = std::strcmp(buf, "planted_c4") == 0 ? Kind::Planted : std::strcmp(buf, "weapon_c4") == 0 ? Kind::Carryable : Kind::Other;
    if (k == Kind::Other && ents::schema_class_name(entity, buf, sizeof(buf))) // the class, whatever the designer name
        k = std::strcmp(buf, "C_PlantedC4") == 0 ? Kind::Planted : std::strcmp(buf, "C_C4") == 0 ? Kind::Carryable : Kind::Other;
    if (g_kinds.size() > 4096)
        g_kinds.clear();
    g_kinds.emplace(name, k);
    return k;
}

void scan_visit(uintptr_t entity, void*) {
    const Kind k = kind_of(entity);
    if (k == Kind::Planted && (!g_planted || rd<uint8_t>(entity + off::C_PlantedC4_m_bBombTicking)))
        g_planted = entity;
    else if (k == Kind::Carryable && !g_c4)
        g_c4 = entity;
}

void scan_bomb(uintptr_t es, unsigned long long now) {
    if (now < g_next_scan && (!g_planted || kind_of(g_planted) == Kind::Planted) && (!g_c4 || kind_of(g_c4) == Kind::Carryable))
        return;
    g_next_scan = now + 250;
    g_planted = g_c4 = 0;
    ents::for_each(es, scan_visit, nullptr);
}

Vec3 origin_of(uintptr_t entity) {
    const uintptr_t node = rd<uintptr_t>(entity + off::C_BaseEntity_m_pGameSceneNode);
    return node >= 0x10000 ? rd<Vec3>(node + off::CGameSceneNode_m_vecAbsOrigin) : Vec3{};
}

bool dormant(uintptr_t entity) {
    const uintptr_t node = rd<uintptr_t>(entity + off::C_BaseEntity_m_pGameSceneNode);
    return node < 0x10000 || rd<uint8_t>(node + off::CGameSceneNode_m_bDormant) != 0;
}

bool plausible(const Vec3& v) { return v.finite() && std::fabs(v.x) < 65536.f && std::fabs(v.y) < 65536.f && std::fabs(v.z) < 65536.f; }

// A planted bomb that has not gone off or been defused, with its time still running (`now` < blow + 1 s).
bool live_planted(uintptr_t c4, float now) {
    if (c4 < 0x10000 || rd<uint8_t>(c4 + off::C_PlantedC4_m_bBombDefused) || rd<uint8_t>(c4 + off::C_PlantedC4_m_bHasExploded))
        return false;
    const float blow = rd<float>(c4 + off::C_PlantedC4_m_flC4Blow, -1.f);
    return std::isfinite(blow) && blow > 0.f && now >= 0.f && blow - now > -1.f && blow - now < 120.f;
}

// The game's own list of planted bombs (the PlantedC4 global: the first C_PlantedC4, the next one at +0x1280; client.dll walks it
// the same way, +0xCB36F0 on 1.41.9.1).
constexpr uintptr_t kPlantedNext = 0x1280;
uintptr_t planted_from_list(float now) {
    const uintptr_t head = game::addr(game::Sig::PlantedC4);
    uintptr_t c4 = head ? rd<uintptr_t>(head) : 0;
    for (int i = 0; i < 8 && c4 >= 0x10000; ++i, c4 = rd<uintptr_t>(c4 + kPlantedNext))
        if (live_planted(c4, now))
            return c4;
    return 0;
}

void read_bomb(uintptr_t es, const ents::Local& loc, float now) {
    Bomb& b = g.bomb;
    b = Bomb{};
    uintptr_t planted = planted_from_list(now);
    const bool from_list = planted != 0;
    if (!planted && live_planted(g_planted, now))
        planted = g_planted;
    if (planted) {
        b.pos = origin_of(planted);
        b.site = rd<int>(planted + off::C_PlantedC4_m_nBombSite);
        const float blow = rd<float>(planted + off::C_PlantedC4_m_flC4Blow);
        const float length = rd<float>(planted + off::C_PlantedC4_m_flTimerLength);
        if (plausible(b.pos)) {
            b.state = BombState::Planted;
            b.length = std::isfinite(length) && length > 1.f && length < 120.f ? length : 40.f;
            b.left = std::clamp(blow - now, 0.f, b.length);
            b.defusing = rd<uint8_t>(planted + off::C_PlantedC4_m_bBeingDefused) != 0;
            const float done = rd<float>(planted + off::C_PlantedC4_m_flDefuseCountDown);
            b.defuse_left = b.defusing && std::isfinite(done) ? std::clamp(done - now, 0.f, 15.f) : 0.f;
        }
        static uintptr_t logged = 0;
        if (planted != logged) {
            logged = planted;
            LOGI("bomb: planted bomb found (%s): site %d, %.1f s left of %.1f, game time %.2f", from_list ? "game's list" : "entity scan", b.site,
                 b.left, b.length, now);
        }
        return;
    }
    if (!g_c4)
        return;
    const uintptr_t owner = ents::entity_from_handle(es, rd<uint32_t>(g_c4 + off::C_BaseEntity_m_hOwnerEntity));
    if (owner && ents::is_player_pawn(owner)) {
        b.state = BombState::Carried;
        b.pos = origin_of(owner);
        b.carrier_is_you = owner == loc.pawn || owner == loc.viewed;
        for (Player& p : g.players)
            if (std::fabs(p.pos.x - b.pos.x) < 0.5f && std::fabs(p.pos.y - b.pos.y) < 0.5f)
                p.carrier = true;
    } else {
        b.state = BombState::Dropped;
        b.pos = origin_of(g_c4);
    }
    if (!plausible(b.pos) || (b.pos.x == 0.f && b.pos.y == 0.f && b.pos.z == 0.f))
        b.state = BombState::None;
}

bool world_to_screen(const Vec3& p, ImVec2& out) {
    const float* m = g.m;
    const float w = m[12] * p.x + m[13] * p.y + m[14] * p.z + m[15];
    if (!(w > 0.01f))
        return false;
    const float x = (m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3]) / w;
    const float y = (m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7]) / w;
    const ImVec2 s = ImGui::GetIO().DisplaySize;
    out = ImVec2(s.x * 0.5f * (1.f + x), s.y * 0.5f * (1.f - y));
    return std::isfinite(out.x) && std::isfinite(out.y);
}

const char* site_name(int site) { return site == 0 ? "A" : site == 1 ? "B" : "?"; }

void panel_rule(ImDrawList* dl, float x0, float x1, float y) { skin::draw_rule(dl, x0, x1, y); }

} // namespace

bool in_match() { return g.match; }
bool bomb_planted() { return g.bomb.state == BombState::Planted; }

void update() {
    const auto& S = cfg::get();
    g.match = false;
    g.have_me = g.have_matrix = false;
    g.players.clear();
    g.bomb = Bomb{};
    if (!(S.bomb_timer || S.radar_reveal || S.radar))
        return;
    const uintptr_t es = ents::entity_system();
    if (!es)
        return;
    const ents::Local loc = ents::find_local(es);
    if (!loc.controller)
        return;
    g.match = true;

    if (const uintptr_t vm = game::addr(game::Sig::ViewMatrix); vm && mem::read_raw(vm, g.m, sizeof(g.m))) {
        g.have_matrix = std::isfinite(g.m[12]) && std::isfinite(g.m[13]) && (g.m[12] != 0.f || g.m[13] != 0.f);
        if (g.have_matrix)
            g.yaw = std::atan2(g.m[13], g.m[12]) * 180.f / kPi; // the depth row points along the camera's forward
    }
    Vec3 ang{};
    if (!g.have_matrix && loc.pawn && game::view_angles(ang))
        g.yaw = ang.y;
    if (loc.viewed) {
        g.me = origin_of(loc.viewed);
        g.have_me = plausible(g.me);
    }

    const int my_team = loc.team;
    for (int i = 1; i <= 64; ++i) {
        const uintptr_t ctrl = ents::entity_at(es, i);
        if (!ctrl || !rd<uint8_t>(ctrl + off::CCSPlayerController_m_bPawnIsAlive))
            continue;
        const uintptr_t pawn = ents::entity_from_handle(es, rd<uint32_t>(ctrl + off::CCSPlayerController_m_hPlayerPawn));
        if (!pawn || pawn == loc.viewed || rd<int>(pawn + off::C_BaseEntity_m_iHealth) <= 0)
            continue;
        const int team = rd<uint8_t>(pawn + off::C_BaseEntity_m_iTeamNum);
        if (team < 2)
            continue;
        const bool enemy = my_team >= 2 ? team != my_team : true;
        if (enemy && S.radar_reveal) {
            const uint8_t spotted = 1;
            mem::write_raw(pawn + off::C_CSPlayerPawn_m_entitySpottedState + off::EntitySpottedState_t_m_bSpotted, &spotted, 1);
        }
        if (dormant(pawn))
            continue;
        Player p;
        p.pos = origin_of(pawn);
        p.yaw = rd<float>(pawn + off::C_CSPlayerPawn_m_angEyeAngles + 4);
        p.enemy = enemy;
        if (plausible(p.pos))
            g.players.push_back(p);
    }

    if (S.bomb_timer || (S.radar && S.radar_bomb)) {
        scan_bomb(es, GetTickCount64());
        read_bomb(es, loc, game::cur_time());
    }
}


// ---- bomb panel ----------------------------------------------------------------------------------------------------------------------
constexpr float kPanelW = 190.f, kPanelHead = 26.f, kPanelRow = 16.f, kPanelPad = 10.f;

ImVec2 bomb_panel_size() {
    const bool defuse = g.bomb.state == BombState::Planted && g.bomb.defusing;
    return ImVec2(kPanelW, kPanelHead + 12.f + (defuse ? kPanelRow + 2.f : 0.f));
}

void draw_bomb_panel(ImDrawList* dl, ImVec2 p) {
    if (!dl)
        return;
    const auto& S = cfg::get();
    const bool real = g.bomb.state == BombState::Planted;
    Bomb b = g.bomb;
    if (!real) { // placing it with the menu open
        b.site = 0;
        b.left = 32.f;
        b.length = 40.f;
        b.defusing = false;
    }
    const ImVec2 size = bomb_panel_size();
    const float x = std::floor(p.x), y = std::floor(p.y), w = size.x;
    skin::draw_panel(dl, ImVec2(x, y), ImVec2(x + w, y + size.y), real ? 240 : 150);
    ImFont* bold = skin::fonts().bold;
    ImFont* regular = skin::fonts().regular;
    const float ty = y + (kPanelHead - bold->FontSize) * 0.5f - 1.f;
    const int fade = real ? 255 : 130;

    // "bomb" and the site (in the menu colour), the seconds left at the right, red under 10 s
    skin::text_shadow(dl, bold, ImVec2(x + kPanelPad, ty), grey(238, fade), "bomb");
    if (S.bomb_site) {
        char site[8];
        snprintf(site, sizeof(site), "%s", site_name(b.site));
        skin::text_shadow(dl, bold, ImVec2(x + kPanelPad + text_width(bold, "bomb  "), ty), accent(real ? 1.f : 0.5f), site);
    }
    char secs[16];
    snprintf(secs, sizeof(secs), "%.1f", b.left);
    const ImU32 secs_col = b.left < 10.f ? IM_COL32(235, 85, 70, fade) : grey(238, fade);
    skin::text_shadow(dl, bold, ImVec2(x + w - kPanelPad - text_width(bold, secs) - text_width(regular, " s"), ty), secs_col, secs);
    skin::text_shadow(dl, regular, ImVec2(x + w - kPanelPad - text_width(regular, " s"), ty), grey(140, fade), " s");

    // the time left as the accent bar
    const float by = y + kPanelHead + 2.f, bx0 = x + kPanelPad, bx1 = x + w - kPanelPad;
    const float frac = std::clamp(b.length > 0.f ? b.left / b.length : 0.f, 0.f, 1.f);
    dl->AddRectFilled(ImVec2(bx0, by), ImVec2(bx1, by + 3.f), grey(30, fade));
    dl->AddRectFilled(ImVec2(bx0, by), ImVec2(bx0 + (bx1 - bx0) * frac, by + 3.f), accent(real ? 1.f : 0.5f));

    if (real && b.defusing) {
        const bool in_time = b.defuse_left <= b.left;
        char d[32];
        snprintf(d, sizeof(d), "%.1f", b.defuse_left);
        const float ry = by + 9.f;
        panel_rule(dl, x + 8.f, x + w - 8.f, ry - 2.f);
        skin::text_shadow(dl, regular, ImVec2(x + kPanelPad, ry + 1.f), grey(205), "defusing");
        skin::text_shadow(dl, bold, ImVec2(x + w - kPanelPad - text_width(bold, d), ry + 1.f), in_time ? IM_COL32(90, 220, 110, 255) : IM_COL32(235, 85, 70, 255), d);
    }
}

// ---- radar ---------------------------------------------------------------------------------------------------------------------------
ImVec2 radar_size() {
    const float s = static_cast<float>(std::clamp(cfg::get().radar_size, 120, 400));
    return ImVec2(s, s);
}

void draw_radar(ImDrawList* dl, ImVec2 p) {
    if (!dl)
        return;
    const auto& S = cfg::get();
    const ImVec2 size = radar_size();
    const float x0 = std::floor(p.x), y0 = std::floor(p.y), x1 = x0 + size.x, y1 = y0 + size.y;
    skin::draw_panel(dl, ImVec2(x0, y0), ImVec2(x1, y1), static_cast<int>(std::clamp(S.radar_alpha, 0, 100) * 2.55f));
    const ImVec2 c(std::floor((x0 + x1) * 0.5f), std::floor((y0 + y1) * 0.5f));
    const float half = size.x * 0.5f - 6.f;

    dl->PushClipRect(ImVec2(x0 + 2.f, y0 + 2.f), ImVec2(x1 - 2.f, y1 - 2.f), true);
    dl->AddLine(ImVec2(x0 + 6.f, c.y), ImVec2(x1 - 6.f, c.y), grey(45));
    dl->AddLine(ImVec2(c.x, y0 + 6.f), ImVec2(c.x, y1 - 6.f), grey(45));
    dl->AddCircle(c, half * 0.5f, grey(38), 48);
    panel_rule(dl, x0 + 8.f, x1 - 8.f, y0 + 3.f);

    // you: the menu colour, pointing up (the camera's facing)
    dl->AddTriangleFilled(ImVec2(c.x, c.y - 6.f), ImVec2(c.x + 4.5f, c.y + 4.f), ImVec2(c.x - 4.5f, c.y + 4.f), accent());

    if (g.have_me) {
        const float range = static_cast<float>(std::clamp(S.radar_range, 500, 6000));
        const float scale = half / range;
        const float yr = g.yaw * kPi / 180.f, cy = std::cos(yr), sy = std::sin(yr);
        // world -> radar: forward is up, right is right
        const auto place = [&](const Vec3& w, bool* clamped) {
            const float dx = w.x - g.me.x, dy = w.y - g.me.y;
            float fwd = dx * cy + dy * sy, right = dx * sy - dy * cy;
            fwd *= scale;
            right *= scale;
            const float m = std::fmax(std::fabs(fwd), std::fabs(right));
            *clamped = m > half;
            if (*clamped) {
                fwd *= half / m;
                right *= half / m;
            }
            return ImVec2(c.x + right, c.y - fwd);
        };

        if (S.radar_bomb && (g.bomb.state == BombState::Planted || g.bomb.state == BombState::Dropped)) {
            bool clamped = false;
            const ImVec2 q = place(g.bomb.pos, &clamped);
            const ImU32 bc = to_u32(S.bomb_color, clamped ? 0.5f : 1.f);
            dl->AddRectFilled(ImVec2(q.x - 4.f, q.y - 4.f), ImVec2(q.x + 4.f, q.y + 4.f), IM_COL32(0, 0, 0, 200));
            dl->AddRectFilled(ImVec2(q.x - 3.f, q.y - 3.f), ImVec2(q.x + 3.f, q.y + 3.f), bc);
        }

        for (const Player& pl : g.players) {
            if (!pl.enemy && !S.radar_team)
                continue;
            bool clamped = false;
            const ImVec2 q = place(pl.pos, &clamped);
            const float a = clamped ? 0.45f : 1.f;
            const ImU32 col = to_u32(pl.enemy ? S.radar_enemy : S.radar_teammate, a);
            // facing: a short line from the dot, turned into the radar's frame
            const float rel = (pl.yaw - g.yaw) * kPi / 180.f;
            const ImVec2 tip(q.x - std::sin(rel) * 9.f, q.y - std::cos(rel) * 9.f);
            if (!clamped)
                dl->AddLine(q, tip, col, 1.5f);
            const float r = clamped ? 2.5f : 3.5f;
            dl->AddCircleFilled(q, r + 1.f, IM_COL32(0, 0, 0, static_cast<int>(200 * a)), 12);
            dl->AddCircleFilled(q, r, col, 12);
            if (pl.carrier && S.radar_bomb)
                dl->AddCircle(q, r + 3.f, to_u32(S.bomb_color, a), 12, 1.5f);
        }
    }
    dl->PopClipRect();
}

} // namespace ui::intel
