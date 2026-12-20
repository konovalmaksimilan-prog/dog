#include "hitlog.hpp"

#include "../config.hpp"
#include "chat.hpp"
#include "skin.hpp"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <deque>
#include <mutex>

namespace ui::hitlog {
namespace {

constexpr double kLifetime = 5.0;
constexpr size_t kMax = 8;

struct Entry {
    std::string victim, hitgroup;
    int damage = 0, health = 0;
    double at = -1.0; // ImGui time, set by the render thread when it first sees the entry
};

std::mutex g_lock;
std::deque<Entry> g_pending; // from the game thread
std::deque<Entry> g_logs;    // render thread

// Panorama markup: `text` in the colour.
std::string colored(unsigned r, unsigned g, unsigned b, const std::string& text) {
    char head[32];
    std::snprintf(head, sizeof(head), "<font color=\"#%02X%02X%02X\">", r & 0xFF, g & 0xFF, b & 0xFF);
    return std::string(head) + text + "</font>";
}

} // namespace

void add(const std::string& victim, int damage, const char* hitgroup, int health_left) {
    const auto& S = cfg::get();
    std::string name;
    for (const char c : victim)
        if (c != '<' && c != '>' && c != '&' && c != '\n' && c != '\r')
            name += c;
    if (name.empty())
        name = "enemy";
    Entry e{name, hitgroup ? hitgroup : "body", damage, std::max(health_left, 0)};
    if (S.hitlog_chat) {
        char text[256];
        std::snprintf(text, sizeof(text), "hit %s for %d in %s (%d remaining)", e.victim.c_str(), e.damage, e.hitgroup.c_str(), e.health);
        chat::print(chat::prefixed(text));
    }
    if (S.hitlog) {
        std::lock_guard<std::mutex> l(g_lock);
        g_pending.push_back(std::move(e));
        while (g_pending.size() > kMax)
            g_pending.pop_front();
    }
}

void draw(ImDrawList* dl) {
    const auto& S = cfg::get();
    const double now = ImGui::GetTime();
    {
        std::lock_guard<std::mutex> l(g_lock);
        for (Entry& e : g_pending) {
            e.at = now;
            g_logs.push_front(std::move(e));
        }
        g_pending.clear();
    }
    while (g_logs.size() > kMax)
        g_logs.pop_back();
    while (!g_logs.empty() && now - g_logs.back().at > kLifetime)
        g_logs.pop_back();
    if (!S.hitlog) {
        g_logs.clear();
        return;
    }
    if (!dl || g_logs.empty())
        return;

    ImFont* f = skin::fonts().regular;
    const float row_h = f->FontSize + 12.f, gap = 4.f, pad = 8.f;
    float y = 20.f;
    for (const Entry& e : g_logs) {
        const double age = now - e.at;
        const float in = std::clamp(static_cast<float>(age / 0.15), 0.f, 1.f);
        const float out = std::clamp(static_cast<float>((kLifetime - age) / 0.5), 0.f, 1.f);
        const float alpha = in * out;
        if (alpha <= 0.005f)
            continue;
        char dmg[16], hp[16];
        std::snprintf(dmg, sizeof(dmg), "%d", e.damage);
        std::snprintf(hp, sizeof(hp), "%d", e.health);
        const struct {
            const char* s;
            bool bright;
        } parts[] = {{"hit ", false}, {e.victim.c_str(), true}, {" for ", false}, {dmg, true}, {" in ", false},
                     {e.hitgroup.c_str(), true}, {" (", false}, {hp, true}, {" remaining)", false}};
        float w = 0.f;
        for (const auto& p : parts)
            w += f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.f, p.s).x;
        const float x = 20.f + (1.f - in) * -15.f;
        skin::draw_panel(dl, ImVec2(x, y), ImVec2(x + w + pad * 2.f, y + row_h), static_cast<int>(248.f * alpha));
        float tx = x + pad;
        const float ty = y + (row_h - f->FontSize) * 0.5f;
        for (const auto& p : parts) {
            const ImU32 c = p.bright ? IM_COL32(236, 236, 236, static_cast<int>(255.f * alpha)) : IM_COL32(150, 150, 150, static_cast<int>(255.f * alpha));
            skin::text_shadow(dl, f, ImVec2(tx, ty), c, p.s);
            tx += f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.f, p.s).x;
        }
        y += row_h + gap;
    }
}

} // namespace ui::hitlog
