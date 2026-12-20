#include "esp.hpp"

#include "../config.hpp"
#include "../core/memory.hpp"
#include "../features/pixelfinder.hpp"
#include "../sdk/cvars.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/game.hpp"
#include "../sdk/offsets.hpp"
#include "../features/nades.hpp"
#include "../features/blockbot.hpp"
#include "../features/edgebug.hpp"
#include "../ui/skin.hpp"
#include "pixel_font.hpp"
#include "weapon_icons.hpp"

#include <imgui.h>

#include <Windows.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace esp {
namespace {

using sdk::Vec3;

ImU32 col(const cfg::Rgba& c, float alpha = 1.f) {
    const auto ch = [](int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); };
    return IM_COL32(ch(c.r), ch(c.g), ch(c.b), static_cast<int>(static_cast<float>(ch(c.a)) * std::clamp(alpha, 0.f, 1.f)));
}

ImVec4 vec(const cfg::Rgba& c) { return ImVec4(c.r / 255.f, c.g / 255.f, c.b / 255.f, c.a / 255.f); }

ImU32 mix(const cfg::Rgba& lo, const cfg::Rgba& hi, float t) {
    const ImVec4 a = vec(lo), b = vec(hi);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t));
}

bool project(const float m[16], const Vec3& p, ImVec2& out) {
    const float w = m[12] * p.x + m[13] * p.y + m[14] * p.z + m[15];
    if (w < 0.0001f)
        return false;
    const ImVec2 d = ImGui::GetIO().DisplaySize;
    out.x = d.x * 0.5f + ((m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3]) / w) * d.x * 0.5f;
    out.y = d.y * 0.5f - ((m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7]) / w) * d.y * 0.5f;
    return std::isfinite(out.x) && std::isfinite(out.y);
}

std::string lower(const char* s) {
    std::string r = s ? s : "";
    for (char& c : r)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c + 32);
    return r;
}

const char* weapon_text(const char* key) {
    const auto& t = weapon_icons::display_table();
    const auto it = t.find(key);
    return it != t.end() && it->second && it->second[0] ? it->second : key;
}

const char* weapon_icon(const char* key) {
    const auto& t = weapon_icons::icon_table();
    const auto it = t.find(key);
    return it != t.end() && !it->second.empty() ? it->second.c_str() : nullptr;
}

// ---- celerity's 5x5 pixel font, outlined ---------------------------------------------------------------------------------------------
const pixel_font_5x5::glyph_t* pixel_glyph(char c) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc >= pixel_font_5x5::glyphs.size())
        return nullptr;
    const char lo = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
    const auto& g = pixel_font_5x5::glyphs[static_cast<unsigned char>(lo)];
    return g.width > 0 ? &g : nullptr;
}

void pixel_text(ImDrawList* dl, ImVec2 pos, ImU32 color, const char* text) {
    if (!dl || !text)
        return;
    float x = std::floor(pos.x);
    const float y = std::floor(pos.y);
    const ImU32 outline = IM_COL32(0, 0, 0, (color >> IM_COL32_A_SHIFT) & 0xFF);
    for (const char* c = text; *c; ++c) {
        const auto* g = pixel_glyph(*c);
        if (!g) {
            x += 5.f;
            continue;
        }
        const auto on = [&](int px, int py) { return px >= 0 && py >= 0 && px < g->width && py < g->height && ((g->rows[py] >> (g->width - 1 - px)) & 1); };
        for (int py = 0; py < g->height; ++py)
            for (int px = 0; px < g->width; ++px) {
                if (!on(px, py))
                    continue;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        if ((dx || dy) && !on(px + dx, py + dy))
                            dl->AddRectFilled(ImVec2(x + px + dx, y + py + dy), ImVec2(x + px + dx + 1.f, y + py + dy + 1.f), outline);
            }
        for (int py = 0; py < g->height; ++py)
            for (int px = 0; px < g->width; ++px)
                if (on(px, py))
                    dl->AddRectFilled(ImVec2(x + px, y + py), ImVec2(x + px + 1.f, y + py + 1.f), color);
        x += g->width + 1.f;
    }
}

ImVec2 pixel_size(const char* text) {
    float w = 0.f;
    for (const char* c = text; c && *c; ++c) {
        const auto* g = pixel_glyph(*c);
        w += g ? g->width + 1.f : 5.f;
    }
    return ImVec2(w, 5.f);
}
constexpr float kPixelH = 5.f;

void pixel_centered(ImDrawList* dl, float cx, float y, ImU32 color, const char* text) {
    pixel_text(dl, ImVec2(std::floor(cx - pixel_size(text).x * 0.5f), y), color, text);
}

void small_text(ImDrawList* dl, ImVec2 pos, ImU32 color, const char* text) {
    ImFont* f = ui::skin::fonts().regular;
    dl->AddText(f, f->FontSize, ImVec2(pos.x + 1.f, pos.y + 1.f), IM_COL32(0, 0, 0, (color >> IM_COL32_A_SHIFT) & 0xFF), text);
    dl->AddText(f, f->FontSize, pos, color, text);
}

// An icon of the weapon font, centred on x (by its glyph's own width).
float icon_centered(ImDrawList* dl, float cx, float y, ImU32 color, const char* icon) {
    ImFont* f = ui::skin::fonts().weapon_icons;
    if (!f || !icon || !*icon)
        return 0.f;
    unsigned int cp = 0;
    ImTextCharFromUtf8(&cp, icon, nullptr);
    const ImFontGlyph* g = cp ? f->FindGlyphNoFallback(static_cast<ImWchar>(cp)) : nullptr;
    if (!g)
        return 0.f;
    const float x = std::floor(cx - (g->X0 + g->X1) * 0.5f);
    y = std::floor(y);
    dl->AddText(f, f->FontSize, ImVec2(x + 1.f, y + 1.f), IM_COL32(0, 0, 0, (color >> IM_COL32_A_SHIFT) & 0xFF), icon);
    dl->AddText(f, f->FontSize, ImVec2(x, y), color, icon);
    return f->FontSize;
}

// ---- players (celerity's visuals_shared / player_esp) --------------------------------------------------------------------------------
void draw_corners(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImU32 c, ImU32 o, float corner) {
    const float x1 = mn.x, y1 = mn.y, x2 = mx.x, y2 = mx.y;
    const float t = std::clamp(corner, 0.005f, 0.5f);
    if (t >= 0.5f) {
        dl->AddRect(ImVec2(x1 - 1.f, y1 - 1.f), ImVec2(x2 + 1.f, y2 + 1.f), o);
        dl->AddRect(ImVec2(x1 + 1.f, y1 + 1.f), ImVec2(x2 - 1.f, y2 - 1.f), o);
        dl->AddRect(ImVec2(x1, y1), ImVec2(x2, y2), c);
        return;
    }
    const float len = std::min(std::max(1.f, x2 - x1), std::max(1.f, y2 - y1)) * t;
    const auto r = [&](float ax, float ay, float bx, float by, ImU32 k) { dl->AddRectFilled(ImVec2(ax, ay), ImVec2(bx, by), k); };
    r(x1 - 1.f, y1 - 1.f, x1 + 1.f + len, y1, o);
    r(x1 - 1.f, y1 - 1.f, x1, y1 + 1.f + len, o);
    r(x1 + 1.f, y1 + 1.f, x1 + 1.f + len, y1 + 2.f, o);
    r(x1 + 1.f, y1 + 1.f, x1 + 2.f, y1 + 1.f + len, o);
    r(x1, y1, x1 + 1.f + len, y1 + 1.f, c);
    r(x1, y1, x1 + 1.f, y1 + 1.f + len, c);
    r(x2 - len, y1 - 1.f, x2 + 2.f, y1, o);
    r(x2 + 1.f, y1 - 1.f, x2 + 2.f, y1 + 1.f + len, o);
    r(x2 - len, y1 + 1.f, x2, y1 + 2.f, o);
    r(x2 - 1.f, y1 + 1.f, x2, y1 + 1.f + len, o);
    r(x2 - len, y1, x2 + 1.f, y1 + 1.f, c);
    r(x2, y1, x2 + 1.f, y1 + 1.f + len, c);
    r(x1 - 1.f, y2 + 1.f, x1 + 1.f + len, y2 + 2.f, o);
    r(x1 - 1.f, y2 - len, x1, y2 + 2.f, o);
    r(x1 + 1.f, y2 - 1.f, x1 + 1.f + len, y2, o);
    r(x1 + 1.f, y2 - len, x1 + 2.f, y2, o);
    r(x1, y2, x1 + 1.f + len, y2 + 1.f, c);
    r(x1, y2 - len, x1 + 1.f, y2 + 1.f, c);
    r(x2 - len, y2 + 1.f, x2 + 2.f, y2 + 2.f, o);
    r(x2 + 1.f, y2 - len, x2 + 2.f, y2 + 2.f, o);
    r(x2 - len, y2 - 1.f, x2, y2, o);
    r(x2 - 1.f, y2 - len, x2, y2, o);
    r(x2 - len, y2, x2 + 1.f, y2 + 1.f, c);
    r(x2, y2 - len, x2 + 1.f, y2 + 1.f, c);
}

void draw_health(ImDrawList* dl, const cfg::EspPlayers& c, int health, float anim, ImVec2 mn, ImVec2 mx) {
    if (!c.health || health <= 0 || anim <= 0.f)
        return;
    const float frac = std::min(anim, 100.f) / 100.f;
    const float fill = (mx.y - mn.y) * frac;
    const float bx = mn.x - 5.f, by = mx.y - fill;
    const auto value = [&](float x, float y, bool centered) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%d", health);
        const ImVec2 ts = pixel_size(buf);
        pixel_text(dl, ImVec2(std::floor(centered ? x - ts.x * 0.5f + 1.f : x - ts.x - 2.f), std::floor(centered ? y - ts.y - 1.f : y)),
                   IM_COL32(255, 255, 255, 255), buf);
    };
    if (c.health_bar) {
        dl->AddRectFilled(ImVec2(bx - 1.f, mn.y - 1.f), ImVec2(bx + 3.f, mx.y + 1.f), IM_COL32(0, 0, 0, 180));
        if (c.health_gradient) {
            const ImU32 top = mix(c.health_low, c.health_high, frac), low = col(c.health_low);
            dl->AddRectFilledMultiColor(ImVec2(bx, by), ImVec2(bx + 2.f, mx.y), top, top, low, low);
        } else {
            dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + 2.f, mx.y), col(c.health_high));
        }
        if (c.health_text && health < 100)
            value(bx, by, true);
    } else if (c.health_text && health < 100) {
        value(mn.x - 5.f, mn.y - 2.f, false);
    }
}

struct Seg {
    int a, b;
};
constexpr Seg kSegs[] = {
    {bone::head, bone::neck},         {bone::neck, bone::chest},           {bone::chest, bone::spine_3},
    {bone::spine_3, bone::spine_2},   {bone::spine_2, bone::spine_1},      {bone::spine_1, bone::pelvis},
    {bone::chest, bone::left_shoulder}, {bone::left_shoulder, bone::left_elbow}, {bone::left_elbow, bone::left_hand},
    {bone::chest, bone::right_shoulder}, {bone::right_shoulder, bone::right_elbow}, {bone::right_elbow, bone::right_hand},
    {bone::pelvis, bone::left_hip},   {bone::left_hip, bone::left_knee},   {bone::left_knee, bone::left_foot},
    {bone::pelvis, bone::right_hip},  {bone::right_hip, bone::right_knee}, {bone::right_knee, bone::right_foot},
};

void draw_skeleton(ImDrawList* dl, const Frame& f, const cfg::EspPlayers& c, const Player& p) {
    if (!c.skeleton)
        return;
    const ImU32 k = col(c.skeleton_color);
    for (const Seg& s : kSegs) {
        if (!p.has_bone[s.a] || !p.has_bone[s.b])
            continue;
        ImVec2 a, b;
        if (project(f.m, p.bones[s.a], a) && project(f.m, p.bones[s.b], b))
            dl->AddLine(a, b, k, 1.f);
    }
}

float draw_weapon(ImDrawList* dl, const cfg::EspPlayers& c, const Player& p, ImVec2 mn, ImVec2 mx, float offset_y) {
    if (!c.weapon || !p.weapon[0])
        return 0.f;
    const ImU32 k = col(c.weapon_color);
    const float x = mn.x + (mx.x - mn.x) * 0.5f;
    float y = mx.y + offset_y, total = 0.f;
    if (c.weapon_icon) {
        if (const float h = icon_centered(dl, x, y, k, weapon_icon(p.weapon)); h > 0.f) {
            total += h;
            if (c.weapon_text) {
                y += h + 2.f;
                total += 2.f;
            }
        }
    }
    if (c.weapon_text) {
        pixel_centered(dl, x, y, k, lower(weapon_text(p.weapon)).c_str());
        total += kPixelH;
    }
    return total;
}

float draw_ammo(ImDrawList* dl, const cfg::EspPlayers& c, const Player& p, ImVec2 mn, ImVec2 mx, float offset_y) {
    if (!c.ammo || p.clip < 0 || p.max_clip <= 0)
        return 0.f;
    const float frac = std::clamp(static_cast<float>(p.clip) / static_cast<float>(p.max_clip), 0.f, 1.f);
    const float fill = (mx.x - mn.x) * frac, by = mx.y + offset_y;
    float total = 0.f;
    if (c.ammo_bar) {
        dl->AddRectFilled(ImVec2(mn.x - 1.f, by - 1.f), ImVec2(mx.x + 1.f, by + 3.f), IM_COL32(0, 0, 0, 180));
        if (c.ammo_gradient) {
            const ImU32 lo = col(c.ammo_low), right = mix(c.ammo_low, c.ammo_high, frac);
            dl->AddRectFilledMultiColor(ImVec2(mn.x, by), ImVec2(mn.x + fill, by + 2.f), lo, right, right, lo);
        } else {
            dl->AddRectFilled(ImVec2(mn.x, by), ImVec2(mn.x + fill, by + 2.f), col(c.ammo_high));
        }
        total += 4.f;
    }
    if (c.ammo_text) {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%d / %d", p.clip, p.max_clip);
        pixel_centered(dl, mn.x + (mx.x - mn.x) * 0.5f, c.ammo_bar ? by + 4.f : by, IM_COL32(255, 255, 255, 255), buf);
        total += kPixelH;
    }
    return total;
}

void draw_flags(ImDrawList* dl, const Frame& f, const cfg::EspPlayers& c, const Player& p, ImVec2 mn, ImVec2 mx) {
    if (!c.flags)
        return;
    const ImU32 k = col(c.flags_color);
    const float x = mx.x + 3.f;
    float y = mn.y;
    const auto line = [&](const char* s) {
        pixel_text(dl, ImVec2(x, y), k, s);
        y += kPixelH + 2.f;
    };
    char buf[32];
    if (c.flag_distance) {
        std::snprintf(buf, sizeof(buf), "%.0fm", (p.pos - f.me).length() * 0.0254f);
        line(buf);
    }
    if (c.flag_cash && p.money > 0) {
        std::snprintf(buf, sizeof(buf), "$%d", p.money);
        line(buf);
    }
    if (c.flag_armor && p.armor > 0)
        line(p.helmet ? "hk" : "k");
    if (c.flag_scoped && p.scoped)
        line("scoped");
    if (c.flag_bomb && p.has_c4)
        line("bomb");
}

float g_health_anim[65] = {};

void draw_player(ImDrawList* dl, const Frame& f, const Player& p) {
    const auto& S = cfg::get();
    const cfg::EspPlayers& c = p.enemy ? S.esp_enemy : S.esp_team;
    float& anim = g_health_anim[std::clamp(p.index, 0, 64)];
    const float target = static_cast<float>(p.health);
    if (anim <= 0.f || target > anim)
        anim = target;
    else
        anim += (target - anim) * 0.1f;

    ImVec2 top, bottom;
    if (!project(f.m, p.pos + Vec3{0.f, 0.f, p.height}, top) || !project(f.m, p.pos, bottom))
        return;
    const ImVec2 d = ImGui::GetIO().DisplaySize;
    const auto off = [&](ImVec2 v) { return v.x < -100.f || v.x > d.x + 100.f || v.y < -100.f || v.y > d.y + 100.f; };
    if (off(top) || off(bottom))
        return;
    const float bh = bottom.y - top.y, bw = bh * 0.5f;
    if (!(bh > 1.f))
        return;
    const ImVec2 mn(std::floor(top.x - bw * 0.5f), std::floor(top.y));
    const ImVec2 mx(std::floor(mn.x + bw), std::floor(mn.y + bh));

    if (c.box)
        draw_corners(dl, mn, mx, col(c.box_color), IM_COL32(0, 0, 0, 180), c.corner);
    draw_health(dl, c, p.health, anim, mn, mx);
    draw_skeleton(dl, f, c, p);
    if (c.name && p.name[0]) {
        const std::string n = lower(p.name);
        ImFont* font = ui::skin::fonts().regular;
        const ImVec2 ts = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.f, n.c_str());
        small_text(dl, ImVec2(std::floor(mn.x + (mx.x - mn.x - ts.x) * 0.5f), std::floor(mn.y - ts.y - 2.f)), col(c.name_color), n.c_str());
    }
    float offset_y = 2.f;
    if (p.enemy) {
        draw_flags(dl, f, c, p, mn, mx);
        if (const float h = draw_ammo(dl, c, p, mn, mx, offset_y); h > 0.f)
            offset_y += h + 2.f;
    }
    draw_weapon(dl, c, p, mn, mx, offset_y);
}

// ---- world -----------------------------------------------------------------------------------------------------------------------
// A small bar under an object: the time left of `total` (grenades, the bomb) or the clip of a dropped weapon.
float bar(ImDrawList* dl, float cx, float y, float frac, ImU32 k) {
    constexpr float w = 24.f;
    frac = std::clamp(frac, 0.f, 1.f);
    const float x = std::floor(cx - w * 0.5f);
    dl->AddRectFilled(ImVec2(x - 1.f, y - 1.f), ImVec2(x + w + 1.f, y + 3.f), IM_COL32(0, 0, 0, 180));
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w * frac, y + 2.f), k);
    return 4.f;
}

void draw_prop(ImDrawList* dl, const Frame& f, const Prop& pr) {
    const auto& S = cfg::get();
    ImVec2 at;
    if (!project(f.m, pr.pos, at))
        return;
    float y = at.y;
    char buf[48];
    if (pr.kind == PropKind::grenade) {
        if (!S.esp_grenades)
            return;
        const ImU32 k = col(S.esp_grenades_color);
        if (S.esp_grenades_icon)
            if (const float h = icon_centered(dl, at.x, y, k, weapon_icon(pr.key)); h > 0.f)
                y += h + 1.f;
        if (S.esp_grenades_text) {
            pixel_centered(dl, at.x, y, k, lower(weapon_text(pr.key)).c_str());
            y += kPixelH + 2.f;
        }
        if (S.esp_grenades_distance) {
            std::snprintf(buf, sizeof(buf), "%.0fm", pr.dist_m);
            pixel_centered(dl, at.x, y, k, buf);
            y += kPixelH + 2.f;
        }
        if (S.esp_grenades_timer && pr.time_left >= 0.f && pr.time_total > 0.f) {
            y += bar(dl, at.x, y, pr.time_left / pr.time_total, k);
            std::snprintf(buf, sizeof(buf), "%.1fs", pr.time_left);
            pixel_centered(dl, at.x, y, IM_COL32(255, 255, 255, 255), buf);
        }
        return;
    }
    if (pr.kind == PropKind::bomb) {
        if (!S.esp_bomb)
            return;
        const ImU32 k = col(S.esp_bomb_color);
        if (S.esp_bomb_icon)
            if (const float h = icon_centered(dl, at.x, y, k, weapon_icon("c4")); h > 0.f)
                y += h + 1.f;
        if (S.esp_bomb_text) {
            if (pr.planted && pr.site)
                std::snprintf(buf, sizeof(buf), "bomb %c", pr.site + 32);
            else
                std::snprintf(buf, sizeof(buf), "bomb");
            pixel_centered(dl, at.x, y, k, buf);
            y += kPixelH + 2.f;
        }
        if (S.esp_bomb_time && pr.planted && pr.time_left >= 0.f) {
            y += bar(dl, at.x, y, pr.time_left / std::max(pr.time_total, 1.f), k);
            std::snprintf(buf, sizeof(buf), "%.1fs", pr.time_left);
            pixel_centered(dl, at.x, y, pr.time_left < 5.f ? IM_COL32(255, 70, 60, 255) : IM_COL32(255, 255, 255, 255), buf);
            y += kPixelH + 2.f;
        }
        if (S.esp_bomb_distance) {
            std::snprintf(buf, sizeof(buf), "%.0fm", pr.dist_m);
            pixel_centered(dl, at.x, y, k, buf);
        }
        return;
    }
    if (!S.esp_drops)
        return;
    const ImU32 k = col(S.esp_drops_color);
    if (S.esp_drops_icon)
        if (const float h = icon_centered(dl, at.x, y, k, weapon_icon(pr.key)); h > 0.f)
            y += h + 1.f;
    if (S.esp_drops_text) {
        pixel_centered(dl, at.x, y, k, lower(weapon_text(pr.key)).c_str());
        y += kPixelH + 2.f;
    }
    if (S.esp_drops_ammo && pr.clip >= 0 && pr.max_clip > 0) {
        y += bar(dl, at.x, y, static_cast<float>(pr.clip) / static_cast<float>(pr.max_clip), IM_COL32(89, 166, 255, 255));
        std::snprintf(buf, sizeof(buf), "%d / %d", pr.clip, pr.max_clip);
        pixel_centered(dl, at.x, y, IM_COL32(255, 255, 255, 255), buf);
        y += kPixelH + 2.f;
    }
    if (S.esp_drops_distance) {
        std::snprintf(buf, sizeof(buf), "%.0fm", pr.dist_m);
        pixel_centered(dl, at.x, y, k, buf);
    }
}

// The path each grenade flew: a point whenever it moved, faded out a second after it stopped (or as soon as it is gone).
struct Trail {
    std::vector<Vec3> pts;
    double last_move = 0.0, seen = 0.0;
};
std::unordered_map<uintptr_t, Trail> g_trails;

void update_trails(const Frame& f, double now) {
    for (const Prop& pr : f.props) {
        if (pr.kind != PropKind::grenade)
            continue;
        Trail& t = g_trails[pr.entity];
        t.seen = now;
        if (t.pts.empty() || (pr.pos - t.pts.back()).length() > 1.f) {
            if (t.pts.size() >= 512)
                t.pts.erase(t.pts.begin());
            t.pts.push_back(pr.pos);
            t.last_move = now;
        }
    }
    for (auto it = g_trails.begin(); it != g_trails.end();)
        it = (now - it->second.seen > 0.05 || now - it->second.last_move > 1.5) ? g_trails.erase(it) : std::next(it);
}

void draw_trails(ImDrawList* dl, const Frame& f, double now) {
    const auto& S = cfg::get();
    for (const auto& [e, t] : g_trails) {
        const float fade = std::clamp(1.5f - static_cast<float>(now - t.last_move), 0.f, 1.f);
        ImVec2 prev;
        bool have = false;
        for (const Vec3& p : t.pts) {
            ImVec2 s;
            if (!project(f.m, p, s)) {
                have = false;
                continue;
            }
            if (have)
                dl->AddLine(prev, s, col(S.esp_grenades_color, fade), 1.5f);
            prev = s;
            have = true;
        }
    }
}

// ---- the grenade in your hand: the game thread simulates, the render thread draws --------------------------------------------------
std::mutex g_traj_lock;
std::vector<Vec3> g_traj;
unsigned long long g_traj_at = 0;

void publish_trajectory(std::vector<Vec3>&& pts) {
    std::lock_guard<std::mutex> l(g_traj_lock);
    g_traj = std::move(pts);
    g_traj_at = GetTickCount64();
}

void draw_trajectory(ImDrawList* dl, const Frame& f) {
    const auto& S = cfg::get();
    std::vector<Vec3> pts;
    {
        std::lock_guard<std::mutex> l(g_traj_lock);
        if (GetTickCount64() - g_traj_at > 150)
            return;
        pts = g_traj;
    }
    if (pts.size() < 2)
        return;
    ImVec2 prev;
    bool have = false;
    for (size_t i = 0; i < pts.size(); ++i) {
        ImVec2 s;
        if (!project(f.m, pts[i], s)) {
            have = false;
            continue;
        }
        if (have)
            dl->AddLine(prev, s, mix(S.esp_trajectory_color, S.esp_trajectory_end_color, static_cast<float>(i) / static_cast<float>(pts.size() - 1)), 2.f);
        prev = s;
        have = true;
    }
    ImVec2 end;
    if (project(f.m, pts.back(), end)) {
        dl->AddCircleFilled(end, 4.f, IM_COL32(0, 0, 0, 160), 16);
        dl->AddCircleFilled(end, 3.f, col(S.esp_trajectory_end_color), 16);
    }
}

// ---- the path to the coming edge bug (features/edgebug.hpp): a thin line to where it happens, two rings round that spot with a dot in
// the middle, and a small dark label beside them ("eb lined up") --------------------------------------------------------------------------
void draw_edgebug_path(ImDrawList* dl) {
    static std::vector<Vec3> pts; // reused so it keeps its storage
    float m[16];
    if (!feat::edgebug_path(pts) || !view_matrix(m))
        return;
    const cfg::Rgba& pc = cfg::get().edgebug_path_color;
    const auto col = [&](float a) { return IM_COL32(pc.r, pc.g, pc.b, static_cast<int>(static_cast<float>(pc.a) * a)); };
    ImVec2 prev;
    bool have = false;
    for (const Vec3& p : pts) {
        ImVec2 s;
        if (!project(m, p, s)) {
            have = false;
            continue;
        }
        if (have)
            dl->AddLine(prev, s, col(1.f), 1.5f);
        prev = s;
        have = true;
    }
    // the spot: a ring 16 units round (the hull's width), a fainter one 40 units round, a dot in the middle
    const Vec3 at = pts.back();
    ImVec2 centre;
    if (!project(m, at, centre))
        return;
    float right = centre.x;
    for (const float r : {16.f, 40.f}) {
        ImVec2 ring[40];
        int n = 0;
        for (int i = 0; i < 40; ++i) {
            const float a = static_cast<float>(i) * (6.2831853f / 40.f);
            if (project(m, Vec3{at.x + r * std::cos(a), at.y + r * std::sin(a), at.z}, ring[n]))
                ++n;
        }
        if (n != 40)
            continue;
        dl->AddPolyline(ring, n, r < 20.f ? col(1.f) : col(0.55f), ImDrawFlags_Closed, r < 20.f ? 2.f : 1.f);
        for (int i = 0; i < n; ++i)
            right = std::max(right, ring[i].x);
    }
    dl->AddCircleFilled(centre, 2.5f, col(1.f), 12);

    // the label: "eb" bright, "lined up" grey, on the dark panel with round ends
    ImFont* f = ui::skin::fonts().regular;
    ImFont* sf = ui::skin::fonts().small;
    const char* tag = "eb";
    const char* what = "lined up";
    const float tw = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.f, tag).x, ww = sf->CalcTextSizeA(sf->FontSize, FLT_MAX, 0.f, what).x;
    const float h = 20.f, pad = 9.f, gap = 7.f;
    const ImVec2 p0(std::floor(right + 12.f), std::floor(centre.y - h * 0.5f));
    const ImVec2 p1(p0.x + pad + tw + gap + ww + pad, p0.y + h);
    dl->AddRectFilled(p0, p1, IM_COL32(18, 18, 18, 235), 6.f);
    dl->AddText(f, f->FontSize, ImVec2(p0.x + pad, std::floor(p0.y + (h - f->FontSize) * 0.5f) - 1.f), IM_COL32(240, 240, 240, 255), tag);
    dl->AddText(sf, sf->FontSize, ImVec2(p0.x + pad + tw + gap, std::floor(p0.y + (h - sf->FontSize) * 0.5f)), IM_COL32(165, 165, 165, 255), what);
}

// ---- the grenade helper (features/nades.hpp) ----------------------------------------------------------------------------------------
// Each lineup of the map within 1500 units (with "only the held grenade", those of the grenade in hand): a ring where the feet go, its name
// above it closer than 600. Standing in it (30 units): the point to aim at (a ring, green when the view is within half a degree of the
// lineup's), a line to it from the middle of the screen, the name, the hint and "jump throw"; where it lands, a small cross.
ImU32 nade_colour(int type, float alpha) {
    static const int c[4][3] = {{215, 215, 215}, {255, 226, 92}, {255, 128, 50}, {235, 72, 72}};
    const int t = type >= 0 && type < 4 ? type : 0;
    return IM_COL32(c[t][0], c[t][1], c[t][2], static_cast<int>(255.f * std::clamp(alpha, 0.f, 1.f)));
}

void draw_grenade_helper(ImDrawList* dl) {
    const auto& S = cfg::get();
    static std::vector<nades::Spot> spots;
    nades::current(spots);
    if (spots.empty())
        return;
    Vec3 feet, eye;
    int held = -1;
    float m[16];
    if (!nades::local(feet, eye, held) || !view_matrix(m))
        return;
    if (S.nade_held_only && held < 0)
        return;
    Vec3 view{};
    const bool have_view = game::view_angles(view);
    ImFont* f = ui::skin::fonts().regular;
    ImFont* sf = ui::skin::fonts().small;
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const ImVec2 middle(screen.x * 0.5f, screen.y * 0.5f);
    const auto text_at = [&](ImFont* font, ImVec2 p, ImU32 c, const char* s) {
        const ImVec2 sz = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.f, s);
        const ImVec2 at(std::floor(p.x - sz.x * 0.5f), std::floor(p.y));
        dl->AddText(font, font->FontSize, ImVec2(at.x + 1.f, at.y + 1.f), IM_COL32(0, 0, 0, (c >> IM_COL32_A_SHIFT) & 0xFF), s);
        dl->AddText(font, font->FontSize, at, c, s);
        return sz.y;
    };
    for (const nades::Spot& s : spots) {
        if (S.nade_held_only && s.type != held)
            continue;
        const float d = (s.stand - feet).length();
        if (d > 1500.f || std::fabs(s.stand.z - feet.z) > 300.f)
            continue;
        const float fade = std::clamp((1500.f - d) / 400.f, 0.f, 1.f);
        const bool here = d < 30.f;
        const bool exact = (Vec3{s.stand.x - feet.x, s.stand.y - feet.y, 0.f}).length() < 4.f;
        // the ring where the feet go
        ImVec2 ring[32];
        int n = 0;
        for (int i = 0; i < 32; ++i) {
            const float a = static_cast<float>(i) * (6.2831853f / 32.f);
            if (project(m, Vec3{s.stand.x + 12.f * std::cos(a), s.stand.y + 12.f * std::sin(a), s.stand.z + 1.f}, ring[n]))
                ++n;
        }
        const ImU32 rc = exact ? IM_COL32(110, 230, 120, static_cast<int>(255.f * fade)) : nade_colour(s.type, fade);
        if (n == 32) {
            dl->AddPolyline(ring, n, IM_COL32(0, 0, 0, static_cast<int>(150.f * fade)), ImDrawFlags_Closed, 3.5f);
            dl->AddPolyline(ring, n, rc, ImDrawFlags_Closed, 1.5f);
        }
        ImVec2 label;
        if (!here && d < 600.f && project(m, Vec3{s.stand.x, s.stand.y, s.stand.z + 18.f}, label)) {
            std::string first = s.title.substr(0, s.title.find('\n'));
            text_at(sf, label, nade_colour(s.type, fade), first.c_str());
        }
        if (!here)
            continue;
        // standing in it: where to aim
        ImVec2 aim;
        if (project(m, s.aim, aim)) {
            float off = 99.f;
            if (have_view) {
                const float dp = view.x - s.pitch, dy = sdk::normalize_yaw(view.y - s.yaw);
                off = std::sqrt(dp * dp + dy * dy);
            }
            const ImU32 ac = off < 0.5f ? IM_COL32(110, 230, 120, 255) : nade_colour(s.type, 1.f);
            dl->AddLine(middle, aim, IM_COL32(0, 0, 0, 120), 3.f);
            dl->AddLine(middle, aim, (ac & 0x00FFFFFF) | 0x90000000, 1.f);
            dl->AddCircle(aim, 7.f, IM_COL32(0, 0, 0, 170), 24, 3.5f);
            dl->AddCircle(aim, 7.f, ac, 24, 1.5f);
            dl->AddCircleFilled(aim, 1.5f, ac, 8);
            float y = aim.y + 12.f;
            std::string text = s.title;
            size_t at = 0;
            while (true) { // the name (it may hold several lines), the hint, the throw
                const size_t nl = text.find('\n', at);
                y += text_at(f, ImVec2(aim.x, y), IM_COL32(240, 240, 240, 255), text.substr(at, nl - at).c_str());
                if (nl == std::string::npos)
                    break;
                at = nl + 1;
            }
            text = s.desc;
            at = 0;
            while (!text.empty()) {
                const size_t nl = text.find('\n', at);
                y += text_at(sf, ImVec2(aim.x, y), IM_COL32(180, 180, 180, 255), text.substr(at, nl - at).c_str());
                if (nl == std::string::npos)
                    break;
                at = nl + 1;
            }
            if (s.jump)
                text_at(sf, ImVec2(aim.x, y), nade_colour(s.type, 1.f), "jump throw");
        }
        ImVec2 land;
        if (s.has_land && project(m, s.land, land)) {
            const ImU32 lc = nade_colour(s.type, 0.8f);
            dl->AddLine(ImVec2(land.x - 5.f, land.y - 5.f), ImVec2(land.x + 5.f, land.y + 5.f), lc, 1.5f);
            dl->AddLine(ImVec2(land.x - 5.f, land.y + 5.f), ImVec2(land.x + 5.f, land.y - 5.f), lc, 1.5f);
        }
    }
}

// ---- the blockbot's target (features/blockbot.hpp): blockbot.lua's circles ------------------------------------------------------------
// A filled circle under their feet (the colour fading out to its edge), a ring around it standing on their head, else a second ring
// going up and down their height and a line from the player's feet. Smoothed towards where they are (a fifth of the way a frame).
bool ring_points(const float m[16], const Vec3& c, float r, ImVec2* out, int n) {
    for (int i = 0; i < n; ++i) {
        const float a = static_cast<float>(i) * (6.2831853f / static_cast<float>(n));
        if (!project(m, Vec3{c.x + r * std::cos(a), c.y + r * std::sin(a), c.z}, out[i]))
            return false;
    }
    return true;
}

void draw_blockbot(ImDrawList* dl) {
    static bool have_last = false;
    static Vec3 last{};
    static float phase = 0.f;
    feat::BlockbotView v;
    float m[16];
    if (!feat::blockbot_view(v)) {
        have_last = false;
        return;
    }
    if (!view_matrix(m))
        return;
    const Vec3 p = have_last ? last + (v.target - last) * 0.2f : v.target;
    last = p;
    have_last = true;
    const auto& S = cfg::get();
    const cfg::Rgba base = v.on_head ? S.blockbot_head_color : S.blockbot_color;
    constexpr int kN = 32;
    ImVec2 center, pts[kN];
    if (!project(m, p, center))
        return;
    // the filled circle: its colour in the middle, fading to the edge
    if (ring_points(m, p, v.on_head ? 25.f : 20.f, pts, kN)) {
        const ImU32 inner = IM_COL32(base.r, base.g, base.b, base.a);
        const ImU32 outer = IM_COL32(base.r, base.g, base.b, v.on_head ? 100 : 50);
        const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
        dl->PrimReserve(kN * 3, kN + 1);
        const ImDrawIdx first = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
        dl->PrimWriteVtx(center, uv, inner);
        for (int i = 0; i < kN; ++i)
            dl->PrimWriteVtx(pts[i], uv, outer);
        for (int i = 0; i < kN; ++i) {
            dl->PrimWriteIdx(first);
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(first + 1 + i));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(first + 1 + (i + 1) % kN));
        }
    }
    const ImU32 line = IM_COL32(base.r, base.g, base.b, base.a);
    if (v.on_head) {
        if (ring_points(m, p, 35.f, pts, kN))
            dl->AddPolyline(pts, kN, line, ImDrawFlags_Closed, 1.5f);
        return;
    }
    phase += ImGui::GetIO().DeltaTime * 2.f;
    if (phase > 6.2831853f)
        phase -= 6.2831853f;
    const float up = (std::sin(phase) * 0.5f + 0.5f) * 72.f;
    if (ring_points(m, Vec3{p.x, p.y, p.z + up}, 30.f, pts, kN))
        dl->AddPolyline(pts, kN, line, ImDrawFlags_Closed, 1.5f);
    ImVec2 me;
    if (project(m, v.local, me))
        dl->AddLine(me, center, IM_COL32(base.r, base.g, base.b, 100), 2.f);
}

// ---- smokes by team: the projectile's colour, written until it goes off -------------------------------------------------------------
std::unordered_map<uintptr_t, bool> g_smoke_scale; // per smoke: the game's colour is 0 ... 255 (else 0 ... 1)

void smoke_colors(const Frame& f) {
    const auto& S = cfg::get();
    if (!S.esp_smoke_color) {
        g_smoke_scale.clear();
        return;
    }
    const uintptr_t es = ents::entity_system();
    if (!es)
        return;
    std::unordered_map<uintptr_t, bool> seen;
    for (const Prop& pr : f.props) {
        if (pr.kind != PropKind::grenade || std::strcmp(pr.key, "smokegrenade") != 0)
            continue;
        const uintptr_t at = pr.entity + off::C_SmokeGrenadeProjectile_m_vSmokeColor;
        bool big;
        if (const auto it = g_smoke_scale.find(pr.entity); it != g_smoke_scale.end()) {
            big = it->second;
        } else {
            const Vec3 cur = mem::read_or<Vec3>(at);
            big = std::max(cur.x, std::max(cur.y, cur.z)) > 1.5f;
        }
        seen[pr.entity] = big;
        const uintptr_t thrower = ents::entity_from_handle(es, mem::read_or<uint32_t>(pr.entity + off::C_BaseGrenade_m_hThrower));
        const int team = thrower ? mem::read_or<int>(thrower + off::C_BaseEntity_m_iTeamNum, 0) : 0;
        if (team != 2 && team != 3)
            continue;
        const cfg::Rgba& c = team == 2 ? S.esp_smoke_t : S.esp_smoke_ct;
        const float k = big ? 1.f : 1.f / 255.f;
        const Vec3 v{c.r * k, c.g * k, c.b * k};
        mem::write_raw(at, &v, sizeof(v));
    }
    g_smoke_scale.swap(seen);
}

} // namespace

// celerity's preview overlay: the model's box at its calibrated place in the square picture, everything else drawn as on a player.
void draw_preview(ImDrawList* dl, float img_x, float img_y, float side, const cfg::EspPlayers& c, bool enemy) {
    if (!dl || side < 40.f)
        return;
    const ImVec2 img(img_x, img_y);
    const float bx = std::floor(img.x + side * 0.24f), by = std::floor(img.y + side * 0.08f);
    const float bw = std::floor(side * 0.52f), bh = std::floor(side * 0.84f);
    const float cx = bx + bw * 0.5f;
    const ImVec2 mn(bx, by), mx(bx + bw, by + bh);

    if (c.skeleton) { // a drawn figure: the preview has no bones to read
        const ImU32 k = col(c.skeleton_color);
        const auto at = [&](float fx, float fy) { return ImVec2(cx + bw * fx, by + bh * fy); };
        const ImVec2 head = at(0.f, 0.13f), neck = at(0.f, 0.22f), pelvis = at(0.f, 0.52f);
        const ImVec2 pts[][2] = {{head, neck},
                                 {neck, pelvis},
                                 {neck, at(-0.22f, 0.26f)},
                                 {at(-0.22f, 0.26f), at(-0.35f, 0.38f)},
                                 {at(-0.35f, 0.38f), at(-0.28f, 0.48f)},
                                 {neck, at(0.22f, 0.26f)},
                                 {at(0.22f, 0.26f), at(0.32f, 0.38f)},
                                 {at(0.32f, 0.38f), at(0.20f, 0.46f)},
                                 {pelvis, at(-0.16f, 0.55f)},
                                 {at(-0.16f, 0.55f), at(-0.20f, 0.72f)},
                                 {at(-0.20f, 0.72f), at(-0.25f, 0.96f)},
                                 {pelvis, at(0.16f, 0.55f)},
                                 {at(0.16f, 0.55f), at(0.22f, 0.72f)},
                                 {at(0.22f, 0.72f), at(0.28f, 0.96f)}};
        dl->AddCircle(head, 6.f, k, 12, 1.f);
        for (const auto& s : pts)
            dl->AddLine(s[0], s[1], k, 1.f);
    }
    if (c.box)
        draw_corners(dl, mn, mx, col(c.box_color), IM_COL32(0, 0, 0, 180), c.corner);
    draw_health(dl, c, 100, 100.f, mn, mx);
    if (c.name) {
        ImFont* font = ui::skin::fonts().regular;
        const char* n = enemy ? "enemy" : "teammate";
        const ImVec2 ts = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.f, n);
        small_text(dl, ImVec2(std::floor(cx - ts.x * 0.5f), std::floor(by - ts.y - 2.f)), col(c.name_color), n);
    }
    Player p;
    p.enemy = enemy;
    p.health = 100;
    p.armor = 100;
    p.helmet = true;
    p.money = 16000;
    p.scoped = true;
    p.has_c4 = true;
    p.clip = 10;
    p.max_clip = 10;
    std::snprintf(p.weapon, sizeof(p.weapon), "ssg08");
    float offset_y = 2.f;
    if (enemy) {
        if (c.flags) { // the flags with sample values (the distance is made up: the preview has no place in the world)
            const ImU32 k = col(c.flags_color);
            float y = by;
            const auto line = [&](const char* s) {
                pixel_text(dl, ImVec2(bx + bw + 3.f, y), k, s);
                y += kPixelH + 2.f;
            };
            if (c.flag_distance)
                line("14m");
            if (c.flag_cash)
                line("$16000");
            if (c.flag_armor)
                line("hk");
            if (c.flag_scoped)
                line("scoped");
            if (c.flag_bomb)
                line("bomb");
        }
        if (const float h = draw_ammo(dl, c, p, mn, mx, offset_y); h > 0.f)
            offset_y += h + 2.f;
    }
    draw_weapon(dl, c, p, mn, mx, offset_y);
}

void preview_message(ImDrawList* dl, float x0, float y0, float x1, float y1, const char* text) {
    pixel_centered(dl, (x0 + x1) * 0.5f, std::floor((y0 + y1 - kPixelH) * 0.5f), IM_COL32(160, 160, 175, 200), text);
}

void draw_frame(ImDrawList* dl, const Frame& f) {
    if (!f.match || !f.have_matrix || !dl)
        return;
    const auto& S = cfg::get();
    for (const Player& p : f.players) {
        const cfg::EspPlayers& c = p.enemy ? S.esp_enemy : S.esp_team;
        if (c.box || c.name || c.weapon || c.health || c.skeleton || (p.enemy && (c.ammo || c.flags)))
            draw_player(dl, f, p);
    }
    const double now = ImGui::GetTime();
    if (S.esp_grenade_trails) {
        update_trails(f, now);
        draw_trails(dl, f, now);
    } else {
        g_trails.clear();
    }
    for (const Prop& pr : f.props)
        draw_prop(dl, f, pr);
    if (S.esp_grenade_trajectory)
        draw_trajectory(dl, f);
}

// ---- the pixel finder's spots (features/pixelfinder.hpp): a short line along the face where the hull rides, a dot on it; grey while the
// spot is above the player's feet (no falling onto it from there) ------------------------------------------------------------------------
void draw_pixel_spots(ImDrawList* dl) {
    static std::vector<feat::PixelSpot> spots;
    float m[16];
    feat::pixelfinder_spots(spots);
    if (spots.empty() || !view_matrix(m))
        return;
    const cfg::Rgba& pc = cfg::get().pixelsurf_finder_color;
    Vec3 feet{};
    const bool have_feet = feat::pixelfinder_player(feet);
    for (const feat::PixelSpot& s : spots) {
        const bool above = have_feet && s.at.z > feet.z + 1.f;
        const ImU32 col = above ? IM_COL32(140, 140, 140, pc.a / 2) : IM_COL32(pc.r, pc.g, pc.b, pc.a);
        const Vec3 a{s.at.x - s.ny * 12.f, s.at.y + s.nx * 12.f, s.at.z}, b{s.at.x + s.ny * 12.f, s.at.y - s.nx * 12.f, s.at.z};
        ImVec2 pa, pb, pm;
        if (project(m, a, pa) && project(m, b, pb))
            dl->AddLine(pa, pb, col, 2.f);
        if (project(m, s.at, pm)) {
            dl->AddCircleFilled(pm, 3.f, col);
            ImVec2 top;
            if (project(m, Vec3{s.at.x, s.at.y, s.at.z + 24.f}, top))
                dl->AddLine(pm, top, (col & 0x00FFFFFF) | (static_cast<ImU32>(pc.a / 3) << 24), 1.f);
        }
    }
}

void draw() {
    const auto& S = cfg::get();
    const auto any = [](const cfg::EspPlayers& c, bool enemy) {
        return c.box || c.name || c.weapon || c.health || c.skeleton || (enemy && (c.ammo || c.flags));
    };
    const bool players = any(S.esp_enemy, true) || any(S.esp_team, false);
    const bool world = S.esp_grenades || S.esp_grenade_trails || S.esp_grenade_trajectory || S.esp_bomb || S.esp_drops || S.esp_smoke_color;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (dl && S.edgebug_draw_path)
        draw_edgebug_path(dl);
    if (dl && S.pixelsurf_finder)
        draw_pixel_spots(dl);
    if (dl && S.blockbot_draw)
        draw_blockbot(dl);
    if (dl && S.nade_helper)
        draw_grenade_helper(dl);
    if ((!players && !world) || !dl)
        return;
    static Frame frame; // reused so the vectors keep their storage
    collect(frame);
    smoke_colors(frame);
    draw_frame(dl, frame);
}

// ---- trajectory (game thread) --------------------------------------------------------------------------------------------------------
// The throw as the game makes it: the pitch bent up by (90 - |pitch|) * 10 / 90, the start 12 units lower at no strength, pushed 22
// units ahead (and back off whatever it hits), 750 * 0.9 units/s scaled by 0.3 + 0.7 * strength plus 1.25 x your velocity; then 64
// ticks a second under 0.4 x sv_gravity, bouncing off what it hits (the velocity reflected, 0.45 kept). An HE / flash goes off after
// 1.5 s, a molotov on the first floor it touches (or after 2 s), a smoke / decoy where it comes to rest.
void trajectory_tick(uintptr_t pawn) {
    const auto& S = cfg::get();
    if (!S.esp_grenade_trajectory || !pawn || !game::trace_available())
        return;
    const uintptr_t es = ents::entity_system();
    const uintptr_t ws = es ? mem::read_or<uintptr_t>(pawn + off::C_BasePlayerPawn_m_pWeaponServices) : 0;
    const uintptr_t weapon = ws ? ents::entity_from_handle(es, mem::read_or<uint32_t>(ws + off::CPlayer_WeaponServices_m_hActiveWeapon)) : 0;
    char dn[48];
    if (!weapon || !ents::designer_name(weapon, dn, sizeof(dn)))
        return;
    enum { he, flash, smoke, molotov, decoy } kind;
    if (!std::strcmp(dn, "weapon_hegrenade"))
        kind = he;
    else if (!std::strcmp(dn, "weapon_flashbang"))
        kind = flash;
    else if (!std::strcmp(dn, "weapon_smokegrenade"))
        kind = smoke;
    else if (!std::strcmp(dn, "weapon_molotov") || !std::strcmp(dn, "weapon_incgrenade"))
        kind = molotov;
    else if (!std::strcmp(dn, "weapon_decoy"))
        kind = decoy;
    else
        return;
    if (!mem::read_or<uint8_t>(weapon + off::C_BaseCSGrenade_m_bPinPulled))
        return;
    const uintptr_t ms = mem::read_or<uintptr_t>(pawn + off::C_BasePlayerPawn_m_pMovementServices);
    Vec3 ang{};
    if (!ms || !game::view_angles(ang))
        return;

    const float strength = std::clamp(mem::read_or<float>(weapon + off::C_BaseCSGrenade_m_flThrowStrength, 1.f), 0.f, 1.f);
    float pitch = ang.x;
    if (pitch > 90.f)
        pitch -= 360.f;
    else if (pitch < -90.f)
        pitch += 360.f;
    pitch -= (90.f - std::fabs(pitch)) * 10.f / 90.f;
    const float sp = std::sin(pitch * sdk::kDeg2Rad), cp = std::cos(pitch * sdk::kDeg2Rad);
    const float sy = std::sin(ang.y * sdk::kDeg2Rad), cy = std::cos(ang.y * sdk::kDeg2Rad);
    const Vec3 fwd{cp * cy, cp * sy, -sp};

    const uintptr_t node = mem::read_or<uintptr_t>(pawn + off::C_BaseEntity_m_pGameSceneNode);
    const Vec3 origin = node ? mem::read_or<Vec3>(node + off::CGameSceneNode_m_vecAbsOrigin) : Vec3{};
    const Vec3 view = mem::read_or<Vec3>(pawn + off::C_BaseModelEntity_m_vecViewOffset, Vec3{0.f, 0.f, 64.f});
    const Vec3 vel = mem::read_or<Vec3>(pawn + off::C_BaseEntity_m_vecAbsVelocity);
    if (!origin.finite() || !view.finite() || !vel.finite())
        return;
    const Vec3 mins{-2.f, -2.f, -2.f}, maxs{2.f, 2.f, 2.f};
    Vec3 pos = origin + view + Vec3{0.f, 0.f, strength * 12.f - 12.f};
    game::TraceOut t;
    if (game::trace_hull(pawn, ms, pos, pos + fwd * 22.f, mins, maxs, t))
        pos = pos + fwd * (22.f * std::clamp(t.fraction, 0.f, 1.f)) - fwd * 6.f;
    Vec3 v = fwd * (std::clamp(750.f * 0.9f, 15.f, 750.f) * (strength * 0.7f + 0.3f)) + vel * 1.25f;
    const float gravity = cvars::get_float("sv_gravity", 800.f) * 0.4f;

    std::vector<Vec3> pts;
    pts.reserve(256);
    pts.push_back(pos);
    constexpr float dt = sdk::kTickInterval;
    for (int tick = 1; tick <= 64 * 20; ++tick) {
        const float time = tick * dt;
        Vec3 nv = v;
        nv.z -= gravity * dt;
        const Vec3 move = (v + nv) * (0.5f * dt);
        game::TraceOut h;
        if (!game::trace_hull(pawn, ms, pos, pos + move, mins, maxs, h))
            break;
        bool rest = false, landed = false;
        if (h.fraction < 1.f && !h.all_solid) {
            pos = pos + move * std::clamp(h.fraction, 0.f, 1.f);
            const Vec3 n = h.normal;
            const float back = nv.dot(n) * 2.f;
            v = (nv - n * back) * 0.45f;
            landed = n.z > 0.7f;
            if (landed && v.dot(v) < 400.f)
                rest = true;
        } else if (h.all_solid) {
            break;
        } else {
            pos = pos + move;
            v = nv;
        }
        if (tick % 2 == 0 || h.fraction < 1.f)
            pts.push_back(pos);
        if ((kind == he || kind == flash) && time >= 1.5f)
            break;
        if (kind == molotov && (landed || time >= 2.f))
            break;
        if ((kind == smoke || kind == decoy) && rest)
            break;
        if (rest)
            v = Vec3{};
    }
    if (pts.back().x != pos.x || pts.back().y != pos.y || pts.back().z != pos.z)
        pts.push_back(pos);
    publish_trajectory(std::move(pts));
}

} // namespace esp
