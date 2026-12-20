#include "indicators.hpp"

#include "../config.hpp"
#include "../features/movement.hpp"
#include "skin.hpp"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace ui::indicators {
namespace {

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
float lerpf(float a, float b, float t) { return a + (b - a) * t; }
float frand() { return static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX); }

struct Particle {
    float x, y, vx, vy, life, max_life, size;
};

struct Tag {
    float alpha = 0.f; // 0 ... 255
    float x = 0.f, y = 0.f;
    bool placed = false;
    double detected_until = 0.0;
    bool burst = false;
    std::vector<Particle> particles;
    bool anchored = false;
    float ax = 0.f, ay = 0.f; // where its particles come from (its last place, kept after it fades)
};

Tag g_tags[kCount];

// velocity
float g_last_speed = 0.f, g_takeoff_speed = 0.f, g_time_on_ground = 0.f;
bool g_was_on_ground = true;
float g_color_clock = 0.f, g_color_prev_speed = 0.f;
cfg::Rgba g_velo3{255, 255, 255, 255};
float g_velo_alpha = 255.f;

// what each tag's feature did last (detection)
unsigned long long g_seen_t[kCount] = {};
unsigned g_seen_edgebugs = 0;
bool g_seen_init = false;

ImFont* font() {
    const auto& S = cfg::get();
    ImFont* f = S.vi_bold ? skin::fonts().verdana_bold : skin::fonts().verdana;
    return f ? f : skin::fonts().big;
}

float text_size() { return clampf(static_cast<float>(cfg::get().vi_text_size), 12.f, 64.f); }

ImVec2 measure(const char* s) {
    ImFont* f = font();
    return f->CalcTextSizeA(text_size(), FLT_MAX, 0.f, s);
}

ImU32 col(const cfg::Rgba& c, float alpha255) {
    return IM_COL32(std::clamp(c.r, 0, 255), std::clamp(c.g, 0, 255), std::clamp(c.b, 0, 255), static_cast<int>(clampf(alpha255, 0.f, 255.f)));
}

// The script's DrawDepthText: centred on x, outline (four diagonal copies) or shadow (one, down right), then the text.
void depth_text(ImDrawList* dl, const char* s, float cx, float y, const cfg::Rgba& c, float alpha255) {
    const auto& S = cfg::get();
    ImFont* f = font();
    const float size = text_size();
    const ImVec2 ts = f->CalcTextSizeA(size, FLT_MAX, 0.f, s);
    const float x = std::floor(cx - ts.x * 0.5f);
    y = std::floor(y);
    const ImU32 black = IM_COL32(0, 0, 0, static_cast<int>(clampf(alpha255, 0.f, 255.f)));
    if (S.vi_outline) {
        dl->AddText(f, size, ImVec2(x + 1.f, y + 1.f), black, s);
        dl->AddText(f, size, ImVec2(x - 1.f, y - 1.f), black, s);
        dl->AddText(f, size, ImVec2(x + 1.f, y - 1.f), black, s);
        dl->AddText(f, size, ImVec2(x - 1.f, y + 1.f), black, s);
    } else if (S.vi_shadow) {
        dl->AddText(f, size, ImVec2(x + 1.f, y + 1.f), black, s);
    }
    dl->AddText(f, size, ImVec2(x, y), col(c, alpha255), s);
}

// ---- velocity colours ---------------------------------------------------------------------------------------------------------------
cfg::Rgba three_color(float speed, float dt) {
    const auto& S = cfg::get();
    const cfg::Rgba up = S.velo_3color_custom ? S.velo_up : cfg::Rgba{28, 190, 84, 255};
    const cfg::Rgba down = S.velo_3color_custom ? S.velo_down : cfg::Rgba{210, 103, 112, 255};
    const cfg::Rgba stable = S.velo_3color_custom ? S.velo_stable : cfg::Rgba{209, 170, 80, 255};
    g_color_clock += dt;
    if (g_color_clock >= 1.f / 32.f) {
        const float diff = speed - g_color_prev_speed;
        g_velo3 = diff > 0.25f ? up : (diff < -0.25f ? down : stable);
        g_color_prev_speed = speed;
        g_color_clock = std::fmod(g_color_clock, 1.f / 32.f);
    }
    return g_velo3;
}

cfg::Rgba two_color(float speed) {
    const auto& S = cfg::get();
    cfg::Rgba low, high;
    if (S.velo_2color_custom) {
        low = S.velo_low;
        high = S.velo_high;
    } else {
        const cfg::Rgba b = S.velo_color;
        low = {static_cast<int>(b.r * 0.35f), static_cast<int>(b.g * 0.35f), static_cast<int>(b.b * 0.35f), 255};
        high = {b.r, b.g, b.b, 255};
    }
    const float thr = static_cast<float>(S.velo_threshold);
    const float t = thr > 0.f ? clampf(speed / thr, 0.f, 1.f) : 1.f;
    return {static_cast<int>(lerpf(static_cast<float>(low.r), static_cast<float>(high.r), t)),
            static_cast<int>(lerpf(static_cast<float>(low.g), static_cast<float>(high.g), t)),
            static_cast<int>(lerpf(static_cast<float>(low.b), static_cast<float>(high.b), t)), 255};
}

// ---- detection ----------------------------------------------------------------------------------------------------------------------
bool live(int i) {
    const auto& S = cfg::get();
    if (!S.ind_on[i])
        return false;
    switch (i) {
    case 0: return S.jumpbug.live;
    case 1: return S.longjump.live;
    case 2: return S.edgebug.live;
    case 3: return S.minijump.live;
    case 4: return S.edgejump.live;
    case 5: return S.bhop.live;
    case 6: return S.autostrafe.live;
    case 7: return S.crouchhop.live;
    case 8: return S.quickstop.live;
    case 9: return S.fastladder.live;
    case 10: return S.moonwalk.live;
    case 11: return S.pixelsurf.live;
    default: return false;
    }
}

// The time the tag's feature last acted (0: never / not tracked this way).
unsigned long long acted_at(int i, const feat::Hud& h) {
    switch (i) {
    case 0: return h.t_jumpbug;
    case 4: return h.t_edgejump;
    case 5: return h.t_bhop;
    case 8: return h.t_quickstop;
    case 9: return h.t_fastladder;
    case 10: return h.t_moonwalk;
    case 11: return h.t_pixelsurf;
    default: return 0; // lj, mj, ch: their take-off; eb: its hit count; as: it acts every tick, no flash
    }
}

void trigger(int i, double now) {
    const auto& S = cfg::get();
    if (!S.ind_detected)
        return;
    g_tags[i].detected_until = now + static_cast<double>(S.ind_detected_cs) / 100.0;
    if (S.ind_particles)
        g_tags[i].burst = true;
}

void detect(const feat::Hud& h, bool takeoff, double now) {
    if (!g_seen_init) {
        g_seen_init = true;
        for (int i = 0; i < kCount; ++i)
            g_seen_t[i] = acted_at(i, h);
        g_seen_edgebugs = h.edgebug_count;
        return;
    }
    for (int i = 0; i < kCount; ++i) {
        const unsigned long long t = acted_at(i, h);
        if (t != 0 && t != g_seen_t[i] && live(i))
            trigger(i, now);
        g_seen_t[i] = t;
    }
    if (h.edgebug_count != g_seen_edgebugs) {
        g_seen_edgebugs = h.edgebug_count;
        if (live(2))
            trigger(2, now);
    }
    if (takeoff) { // the script's take-off flash for the long jump and the mini jump (and doliprane's crouch hop)
        for (int i : {1, 3, 7})
            if (live(i))
                trigger(i, now);
    }
}

// ---- particles ----------------------------------------------------------------------------------------------------------------------
void spawn_burst(Tag& t, float x, float y) {
    const auto& S = cfg::get();
    const int amount = std::clamp(S.ind_particle_amount, 1, 60);
    const float spread = static_cast<float>(std::clamp(S.ind_particle_spread, 2, 80));
    const float life = static_cast<float>(std::clamp(S.ind_particle_life, 5, 200)) / 100.f;
    if (t.particles.size() > 260)
        t.particles.erase(t.particles.begin(), t.particles.begin() + static_cast<long>(t.particles.size() - 260));
    for (int k = 0; k < amount; ++k) {
        Particle p;
        p.x = x + (frand() * 2.f - 1.f) * spread * 0.30f;
        p.y = y + 1.f + (frand() * 2.f - 1.f) * spread * 0.22f;
        p.vx = (frand() * 2.f - 1.f) * spread * 5.f;
        p.vy = (frand() * 2.f - 1.f) * spread * 4.f - spread * 1.5f;
        p.life = p.max_life = life;
        p.size = 1.f + static_cast<float>(std::rand() % 3);
        t.particles.push_back(p);
    }
}

void particles(ImDrawList* dl, Tag& t, const cfg::Rgba& c, float dt) {
    if (!cfg::get().ind_particles) {
        t.particles.clear();
        t.burst = false;
        return;
    }
    if (t.burst && t.anchored) {
        t.burst = false;
        spawn_burst(t, t.ax, t.ay + text_size() * 0.5f);
    }
    for (size_t k = t.particles.size(); k-- > 0;) {
        Particle& p = t.particles[k];
        p.life -= dt;
        if (p.life <= 0.f) {
            t.particles.erase(t.particles.begin() + static_cast<long>(k));
            continue;
        }
        p.x += p.vx * dt;
        p.y += p.vy * dt;
        p.vx *= 1.f - clampf(dt * 2.5f, 0.f, 0.85f);
        p.vy += 55.f * dt;
        const float s = std::fmax(1.f, std::floor(p.size));
        const ImVec2 a(std::floor(p.x - s), std::floor(p.y - s)), b(std::floor(p.x + s), std::floor(p.y + s));
        dl->AddRectFilled(a, b, col(c, 255.f * (p.life / p.max_life)));
    }
}

} // namespace

// The width the velocity's box is laid out for (wide enough for "888 (888)", so the box does not jump as the number changes).
ImVec2 velocity_size() {
    const ImVec2 t = measure("888 (888)");
    return ImVec2(std::ceil(t.x), std::ceil(t.y));
}

ImVec2 indicators_size() {
    const auto& S = cfg::get();
    const float spacing = static_cast<float>(std::clamp(S.ind_spacing, 10, 80));
    const float h = std::ceil(text_size());
    float span = 0.f, first = 0.f, prev = -1.f, widest = 0.f;
    int count = 0;
    for (int i = 0; i < kCount; ++i) {
        if (!S.ind_on[i])
            continue;
        const float tw = measure(kNames[i]).x;
        widest = std::fmax(widest, tw);
        if (prev < 0.f)
            first = tw;
        else
            span += std::fmax(spacing, (prev + tw) * 0.5f + 6.f); // the same steps the row is drawn with
        prev = tw;
        ++count;
    }
    const float w = first * 0.5f + span + (prev < 0.f ? 0.f : prev * 0.5f);
    if (count == 0)
        return ImVec2(std::ceil(measure("jb").x), h);
    if (S.ind_layout == 1)
        return ImVec2(std::ceil(widest), std::ceil(static_cast<float>(count) * std::fmax(spacing, text_size())));
    return ImVec2(std::ceil(w), h);
}

void draw(ImDrawList* dl, const feat::Hud& h, bool menu_open, ImVec2 velo_at, ImVec2 ind_at) {
    const auto& S = cfg::get();
    if (!dl || (!S.hud_speed && !S.hud_indicators))
        return;
    const ImGuiIO& io = ImGui::GetIO();
    const float dt = clampf(io.DeltaTime, 0.f, 0.1f);
    const double now = ImGui::GetTime();
    const float speed = h.in_game ? h.speed : 0.f;
    const bool on_ground = h.on_ground;

    // take-off: the speed of the last frame on the ground
    const bool takeoff = g_was_on_ground && !on_ground;
    if (takeoff) {
        g_takeoff_speed = g_last_speed;
        g_time_on_ground = 0.f;
    }
    g_time_on_ground = on_ground ? g_time_on_ground + dt : 0.f;
    g_was_on_ground = on_ground;
    g_last_speed = speed;
    detect(h, takeoff, now);
    const float smooth = clampf(dt * 10.f, 0.f, 1.f);

    // ---- velocity --------------------------------------------------------------------------------------------------------------------
    if (S.hud_speed) {
        char text[48];
        if (S.velo_takeoff && g_time_on_ground <= 1.f && speed > 10.f && g_takeoff_speed >= 1.f)
            snprintf(text, sizeof(text), "%d (%d)", static_cast<int>(std::lround(speed)), static_cast<int>(std::lround(g_takeoff_speed)));
        else
            snprintf(text, sizeof(text), "%d", static_cast<int>(std::lround(speed)));
        cfg::Rgba c = S.velo_2color ? two_color(speed) : (S.velo_3color ? three_color(speed, dt) : cfg::Rgba{S.velo_color.r, S.velo_color.g, S.velo_color.b, 255});
        float alpha = 255.f;
        if (S.velo_fade) {
            const float thr = static_cast<float>(std::max(S.velo_threshold, 1));
            g_velo_alpha = lerpf(g_velo_alpha, clampf(speed / thr, 0.f, 1.f) * 255.f, smooth);
            alpha = g_velo_alpha;
        } else {
            g_velo_alpha = 255.f;
        }
        if (menu_open)
            alpha = std::fmax(alpha, 160.f); // visible to be placed
        depth_text(dl, text, velo_at.x + velocity_size().x * 0.5f, velo_at.y, c, alpha);
    }

    // ---- indicators ------------------------------------------------------------------------------------------------------------------
    if (!S.hud_indicators)
        return;
    const int raw = std::clamp(S.ind_fade, 0, 40);
    const float fade_speed = raw >= 40 ? 999.f : 0.85f + static_cast<float>(raw) * 0.22f;
    const float step = dt * fade_speed * 255.f;
    for (int i = 0; i < kCount; ++i) {
        const bool show = live(i) && h.in_game;
        g_tags[i].alpha = show ? std::fmin(255.f, g_tags[i].alpha + step) : std::fmax(0.f, g_tags[i].alpha - step);
    }
    // with the menu open every switched-on tag shows (faint when its feature is not live), so the box can be placed
    const auto shown_alpha = [&](int i) { return menu_open && S.ind_on[i] ? std::fmax(g_tags[i].alpha, 110.f) : g_tags[i].alpha; };

    int list[kCount];
    int n = 0;
    for (int i = 0; i < kCount; ++i)
        if (shown_alpha(i) > 1.f)
            list[n++] = i;

    const ImVec2 box = indicators_size();
    const float cx = ind_at.x + box.x * 0.5f;
    const float spacing = static_cast<float>(std::clamp(S.ind_spacing, 10, 80));
    if (S.ind_layout == 0) {
        // a row centred in the box: the script's spacing between centres, wider where two tags would touch
        float centers[kCount];
        float total = 0.f;
        for (int k = 0; k < n; ++k) {
            if (k == 0) {
                centers[k] = 0.f;
            } else {
                const float need = (measure(kNames[list[k - 1]]).x + measure(kNames[list[k]]).x) * 0.5f + 6.f;
                centers[k] = centers[k - 1] + std::fmax(spacing, need);
            }
            total = centers[k];
        }
        for (int k = 0; k < n; ++k) {
            Tag& t = g_tags[list[k]];
            const float tx = cx - total * 0.5f + centers[k];
            if (!t.placed) {
                t.placed = true;
                t.x = tx;
                t.y = ind_at.y;
            }
            t.x = lerpf(t.x, tx, smooth);
            t.y = lerpf(t.y, ind_at.y, smooth);
        }
    } else {
        // stacked: the highest-priority tag on top, the others below it
        const float row = std::fmax(spacing, text_size());
        for (int k = 0; k < n; ++k) {
            Tag& t = g_tags[list[k]];
            const float ty = ind_at.y + static_cast<float>(k) * row;
            if (!t.placed) {
                t.placed = true;
                t.x = cx;
                t.y = ty;
            }
            t.x = lerpf(t.x, cx, smooth);
            t.y = lerpf(t.y, ty, smooth);
        }
    }
    for (int k = 0; k < n; ++k) {
        Tag& t = g_tags[list[k]];
        t.anchored = true;
        t.ax = t.x;
        t.ay = t.y;
    }

    // particles keep going at the last place even after the tag faded
    for (int i = 0; i < kCount; ++i) {
        Tag& t = g_tags[i];
        if (!t.anchored)
            continue;
        const bool detected = S.ind_detected && now < t.detected_until;
        particles(dl, t, detected ? S.ind_detected_color : S.ind_color[i], dt);
    }
    for (int k = 0; k < n; ++k) {
        const int i = list[k];
        Tag& t = g_tags[i];
        const bool detected = S.ind_detected && now < t.detected_until;
        depth_text(dl, kNames[i], t.x, t.y, detected ? S.ind_detected_color : S.ind_color[i], shown_alpha(i));
    }
    for (int i = 0; i < kCount; ++i)
        if (shown_alpha(i) <= 1.f)
            g_tags[i].placed = false; // a tag that comes back slides in from its new place
}

} // namespace ui::indicators
