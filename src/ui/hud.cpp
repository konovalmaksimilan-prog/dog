#include <Windows.h> // GetTickCount64 (first: skin.hpp undoes what it defines)

#include "../config.hpp"
#include "../core/memory.hpp"
#include "../esp/esp.hpp"
#include "../sdk/offsets.hpp"
#include "../sdk/entities.hpp"
#include "../features/aim.hpp"
#include "../vesta/vesta_bridge.hpp"
#include "../features/graph.hpp"
#include "../features/movement.hpp"
#include "../input.hpp"
#include "../sdk/usercmd.hpp"
#include "discord.hpp"
#include "hitlog.hpp"
#include "icons.hpp"
#include "intel.hpp"
#include "media.hpp"
#include "spectators.hpp"
#include "indicators.hpp"
#include "menu.hpp"
#include "skin.hpp"
#include "watermark.hpp"

#include <imgui.h>
#include <imgui_internal.h> // ImDrawListSharedData (white-pixel UV for the per-vertex-colour quads)

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace ui {
namespace {

using skin::accent;
using skin::grey;

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

ImU32 col(float r, float g, float b, float a = 1.f) { return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a)); }

void text_shadow(ImDrawList* dl, ImFont* font, ImVec2 pos, ImU32 color, const char* text) {
    dl->AddText(font, font->FontSize, ImVec2(pos.x + 1.f, pos.y + 1.f), IM_COL32(0, 0, 0, 220), text);
    dl->AddText(font, font->FontSize, pos, color, text);
}

float text_width(ImFont* f, const char* s) { return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.f, s).x; }

// Text with a dark outline all round (the speed readout and the feature tags).
void outlined(ImDrawList* dl, ImFont* f, ImVec2 pos, ImU32 color, const char* text) {
    const ImU32 edge = IM_COL32(0, 0, 0, 230);
    for (int dx = -1; dx <= 1; ++dx)
        for (int dy = -1; dy <= 1; ++dy)
            if (dx || dy)
                dl->AddText(f, f->FontSize, ImVec2(pos.x + static_cast<float>(dx), pos.y + static_cast<float>(dy)), edge, text);
    dl->AddText(f, f->FontSize, pos, color, text);
}

// ---- movable boxes -----------------------------------------------------------------------------------------------------------
// While the menu is open (cursor free) a box can be dragged with the mouse; the position is written back into the config.
// With "snap" on, the box sticks to guides while it is dragged: the screen centre (both axes), the screen edges and the
// edges / centres of the other movable boxes. Hold alt to move freely.
struct DragState {
    int owner = 0; // which box is being dragged (0 = none)
    ImVec2 grab{};
} g_drag;

struct BoxRect {
    bool valid = false; // drawn last frame
    ImVec2 mn{}, mx{};
} g_boxes[10]; // 1 graph, 2 keys, 3 media, 4 watermark, 5 bomb panel, 6 radar, 7 velocity, 8 indicators, 9 keybinds

struct Guide {
    bool vertical; // a vertical line at x = `at`, otherwise a horizontal line at y = `at`
    float at;
    bool snapped;  // the box is locked to it (drawn bright) rather than just offered (drawn faint)
    bool centre;   // the screen centre guide
};
std::vector<Guide> g_guides;

struct Candidate {
    float pos;  // top-left coordinate the box would take
    float line; // where the guide is drawn
    bool centre;
};

constexpr float kSnapMargin = 16.f;   // distance kept from the screen edges when snapped to them
constexpr float kSnapReach = 10.f;    // how close (px) the box has to come before it locks

bool nearest_candidate(float want, const std::vector<Candidate>& cands, Candidate* out) {
    float best = kSnapReach + 0.001f;
    bool found = false;
    for (const Candidate& c : cands) {
        const float d = std::fabs(c.pos - want);
        if (d < best) {
            best = d;
            *out = c;
            found = true;
        }
    }
    return found;
}

// Where a box sits before this frame's dragging: its saved spot (or `def`), kept on the screen.
ImVec2 box_spot(float cfg_x, float cfg_y, ImVec2 def, ImVec2 size) {
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImVec2 pos(cfg_x, cfg_y);
    if (pos.x < 0.f || pos.y < 0.f)
        pos = def;
    return ImVec2(clampf(pos.x, 0.f, std::fmax(screen.x - size.x, 0.f)), clampf(pos.y, 0.f, std::fmax(screen.y - size.y, 0.f)));
}

// A box's zoom: the mouse wheel over it while the menu is open, 10 % a notch, 0.5 ... 3.
constexpr float kZoomMin = 0.5f, kZoomMax = 3.f;
float zoom_of(float z) { return clampf(std::isfinite(z) ? z : 1.f, kZoomMin, kZoomMax); }

// Everything drawn on `dl` since vertex `vtx0` scaled by `s` around `o` (the box's top-left): a box is drawn at its normal size,
// then zoomed.
void zoom_since(ImDrawList* dl, int vtx0, ImVec2 o, float s) {
    if (s == 1.f)
        return;
    for (int i = vtx0; i < dl->VtxBuffer.Size; ++i) {
        ImDrawVert& v = dl->VtxBuffer[i];
        v.pos.x = o.x + (v.pos.x - o.x) * s;
        v.pos.y = o.y + (v.pos.y - o.y) * s;
    }
}

// The mouse in a zoomed box's own (unzoomed) coordinates.
ImVec2 unzoom(ImVec2 m, ImVec2 o, float s) { return ImVec2(o.x + (m.x - o.x) / s, o.y + (m.y - o.y) / s); }

// `grab_ok` false: a click there is for something in the box (a button), not the start of a drag. `zoom`: changed by the mouse wheel
// over the box (the box's size passed in is already zoomed).
ImVec2 place_box(int id, float* cfg_x, float* cfg_y, ImVec2 def, ImVec2 size, bool menu_open, bool* hot, bool grab_ok = true, float* zoom = nullptr) {
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const auto fit = [&](ImVec2 p) { return ImVec2(clampf(p.x, 0.f, std::fmax(screen.x - size.x, 0.f)), clampf(p.y, 0.f, std::fmax(screen.y - size.y, 0.f))); };
    ImVec2 pos = box_spot(*cfg_x, *cfg_y, def, size);

    *hot = false;
    // No valid cursor (it left the window, or the backend has none this frame): leave the box where it is, never treat the
    // "no position" marker as a real coordinate.
    if (menu_open && ImGui::IsMousePosValid()) {
        const ImVec2 m = skin::screen_mouse(); // on screen even while it passes over a scaled menu
        const bool hovered = m.x >= pos.x && m.x <= pos.x + size.x && m.y >= pos.y && m.y <= pos.y + size.y && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
        const float wheel = ImGui::GetIO().MouseWheel;
        if (zoom && hovered && g_drag.owner == 0 && wheel != 0.f)
            *zoom = zoom_of(zoom_of(*zoom) * (wheel > 0.f ? 1.1f : 1.f / 1.1f));
        if (g_drag.owner == 0 && hovered && grab_ok && ImGui::IsMouseClicked(0)) {
            g_drag.owner = id;
            g_drag.grab = ImVec2(m.x - pos.x, m.y - pos.y);
        }
        if (g_drag.owner == id) {
            if (ImGui::IsMouseDown(0)) {
                ImVec2 want(m.x - g_drag.grab.x, m.y - g_drag.grab.y);

                if (cfg::get().snap && !ImGui::GetIO().KeyAlt) {
                    const float cx = screen.x * 0.5f, cy = screen.y * 0.5f;
                    std::vector<Candidate> xs = {{cx - size.x * 0.5f, cx, true}, {kSnapMargin, kSnapMargin, false}, {screen.x - size.x - kSnapMargin, screen.x - kSnapMargin, false}};
                    std::vector<Candidate> ys = {{cy - size.y * 0.5f, cy, true}, {kSnapMargin, kSnapMargin, false}, {screen.y - size.y - kSnapMargin, screen.y - kSnapMargin, false}};
                    for (int o = 1; o < 10; ++o) {
                        if (o == id || !g_boxes[o].valid)
                            continue;
                        const BoxRect& r = g_boxes[o];
                        const float ox = (r.mn.x + r.mx.x) * 0.5f, oy = (r.mn.y + r.mx.y) * 0.5f;
                        xs.push_back({r.mn.x, r.mn.x, false});
                        xs.push_back({r.mx.x - size.x, r.mx.x, false});
                        xs.push_back({ox - size.x * 0.5f, ox, false});
                        ys.push_back({r.mn.y, r.mn.y, false});
                        ys.push_back({r.mx.y - size.y, r.mx.y, false});
                        ys.push_back({oy - size.y * 0.5f, oy, false});
                    }
                    Candidate c{};
                    bool locked_x = false, locked_y = false;
                    if (nearest_candidate(want.x, xs, &c)) {
                        want.x = c.pos;
                        locked_x = true;
                        g_guides.push_back({true, c.line, true, c.centre});
                    }
                    if (nearest_candidate(want.y, ys, &c)) {
                        want.y = c.pos;
                        locked_y = true;
                        g_guides.push_back({false, c.line, true, c.centre});
                    }
                    // faint centre lines while nothing is locked on that axis, so there is something to aim for
                    if (!locked_x)
                        g_guides.push_back({true, cx, false, true});
                    if (!locked_y)
                        g_guides.push_back({false, cy, false, true});
                }

                pos = fit(want);
                *cfg_x = pos.x;
                *cfg_y = pos.y;
            } else {
                g_drag.owner = 0;
            }
        }
        *hot = hovered || g_drag.owner == id;
    } else if (g_drag.owner == id && !menu_open) {
        g_drag.owner = 0;
    }

    g_boxes[id] = {true, pos, ImVec2(pos.x + size.x, pos.y + size.y)};
    return pos;
}

// Guide lines go on the foreground list so a menu window sitting on top of them does not hide them.
void draw_guides() {
    if (g_guides.empty())
        return;
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImFont* small = skin::fonts().small;
    for (const Guide& g : g_guides) {
        const ImU32 c = g.snapped ? accent(g.centre ? 1.f : 0.8f) : accent(0.28f);
        const float at = std::floor(g.at) + 0.5f;
        if (g.vertical)
            fg->AddLine(ImVec2(at, 0.f), ImVec2(at, screen.y), c);
        else
            fg->AddLine(ImVec2(0.f, at), ImVec2(screen.x, at), c);
        if (g.snapped && g.centre) {
            const char* label = "center";
            if (g.vertical)
                fg->AddText(small, small->FontSize, ImVec2(at + 5.f, 4.f), c, label);
            else
                fg->AddText(small, small->FontSize, ImVec2(5.f, at - small->FontSize - 2.f), c, label);
        }
    }
}

// One quad with a colour per corner (the draw list's own helpers only do axis-aligned gradients).
void gradient_quad(ImDrawList* dl, ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d, ImU32 ca, ImU32 cb, ImU32 cc, ImU32 cd) {
    const ImVec2 uv = dl->_Data->TexUvWhitePixel;
    dl->PrimReserve(6, 4);
    const ImDrawIdx i = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
    dl->PrimWriteIdx(i);
    dl->PrimWriteIdx(static_cast<ImDrawIdx>(i + 1));
    dl->PrimWriteIdx(static_cast<ImDrawIdx>(i + 2));
    dl->PrimWriteIdx(i);
    dl->PrimWriteIdx(static_cast<ImDrawIdx>(i + 2));
    dl->PrimWriteIdx(static_cast<ImDrawIdx>(i + 3));
    dl->PrimWriteVtx(a, uv, ca);
    dl->PrimWriteVtx(b, uv, cb);
    dl->PrimWriteVtx(c, uv, cc);
    dl->PrimWriteVtx(d, uv, cd);
}

// ---- velocity graph ----------------------------------------------------------------------------------------------------------
// Deliberately plain: a dark box, the speed line (with an optional soft gradient under it), a dot at the newest point and the
// current speed in the corner. No axes, no grid, no labels.
float grid_step(float span) {
    static const float steps[] = {10.f, 20.f, 25.f, 50.f, 100.f, 200.f, 250.f, 500.f, 1000.f};
    for (float s : steps)
        if (span / s <= 5.f)
            return s;
    return 1000.f;
}

struct Range {
    bool init = false;
    float lo = 0.f, hi = 300.f;
} g_range; // the eased vertical range in auto mode

void draw_graph(ImDrawList* dl, const feat::Hud& h, bool menu_open) {
    auto& S = cfg::get();
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const float w = clampf(static_cast<float>(S.graph_w), 120.f, 1000.f);
    const float ht = clampf(static_cast<float>(S.graph_h), 50.f, 500.f);

    bool hot = false;
    const ImVec2 pos = place_box(1, &S.graph_x, &S.graph_y, ImVec2(std::floor(screen.x * 0.5f - w * 0.5f), std::floor(screen.y * 0.78f - ht)), ImVec2(w, ht), menu_open, &hot);
    const ImVec2 p0 = pos, p1(pos.x + w, pos.y + ht);
    const int a8 = static_cast<int>(255.f * clampf(static_cast<float>(S.graph_alpha) / 100.f, 0.1f, 1.f));
    ImFont* bold = skin::fonts().bold;

    // frame: same black + grey double border as the menu
    dl->AddRectFilled(p0, p1, IM_COL32(9, 9, 9, a8));
    dl->AddRect(p0, p1, IM_COL32(0, 0, 0, 255));
    dl->AddRect(ImVec2(p0.x + 1.f, p0.y + 1.f), ImVec2(p1.x - 1.f, p1.y - 1.f), hot ? accent() : grey(50));

    // plot area: even margins; a little more room on top when the speed number is shown
    const ImVec2 q0(p0.x + 9.f, p0.y + (S.graph_value ? 22.f : 9.f)), q1(p1.x - 9.f, p1.y - 9.f);
    const float pw = q1.x - q0.x, ph = q1.y - q0.y;
    if (pw < 20.f || ph < 20.f)
        return;

    const int want = static_cast<int>(clampf(static_cast<float>(S.graph_seconds), 1.f, 30.f)) * 64;
    static std::vector<feat::GraphSample> samples;
    feat::graph_copy(samples, want);
    const int n = static_cast<int>(samples.size());

    // Vertical range. Auto follows the data (jumping only moves between roughly 250 and 400, so a range that always
    // starts at 0 would be a flat strip); fixed is 0 .. graph_max.
    float mn = 0.f, mx = 300.f;
    if (n > 0) {
        mn = FLT_MAX;
        mx = 0.f;
        for (const auto& s : samples) {
            mn = std::fmin(mn, s.speed);
            mx = std::fmax(mx, s.speed);
        }
    }
    float lo, hi;
    if (S.graph_scale == 1) {
        lo = 0.f;
        hi = clampf(static_cast<float>(S.graph_max), 100.f, 4000.f);
        g_range.init = false;
    } else {
        const float pad = std::fmax((mx - mn) * 0.15f, 15.f);
        float tlo = std::fmax(mn - pad, 0.f), thi = mx + pad;
        if (thi - tlo < 140.f)
            thi = tlo + 140.f;
        const float step = grid_step(thi - tlo); // snap the range to round numbers so it does not twitch every tick
        thi = std::ceil(thi / step) * step;
        tlo = std::floor(tlo / step) * step;
        if (!g_range.init) {
            g_range.lo = tlo;
            g_range.hi = thi;
            g_range.init = true;
        }
        // grow at once (nothing may leave the box), settle back slowly
        const float k = 1.f - std::exp(-ImGui::GetIO().DeltaTime * 3.5f);
        g_range.hi = thi > g_range.hi ? thi : g_range.hi + (thi - g_range.hi) * k;
        g_range.lo = tlo < g_range.lo ? tlo : g_range.lo + (tlo - g_range.lo) * k;
        lo = g_range.lo;
        hi = g_range.hi;
    }
    const float span = std::fmax(hi - lo, 1.f);
    const auto ypos = [&](float v) { return q1.y - clampf((v - lo) / span, 0.f, 1.f) * ph; };

    if (n >= 2) {
        dl->PushClipRect(ImVec2(p0.x + 2.f, p0.y + 2.f), ImVec2(p1.x - 2.f, p1.y - 2.f), true);
        const float dx = pw / static_cast<float>(want - 1);
        const auto xpos = [&](int j) { return q1.x - static_cast<float>(n - 1 - j) * dx; };
        const auto at = [&](int j) -> const feat::GraphSample& { return samples[static_cast<size_t>(j)]; };

        if (S.graph_fill) {
            const ImU32 top = accent(0.26f), bottom = accent(0.f);
            for (int j = 1; j < n; ++j) {
                const float xa = xpos(j - 1), xb = xpos(j);
                gradient_quad(dl, ImVec2(xa, ypos(at(j - 1).speed)), ImVec2(xb, ypos(at(j).speed)), ImVec2(xb, q1.y), ImVec2(xa, q1.y), top, top, bottom, bottom);
            }
        }

        // the line: dim on the ground, bright in the air
        for (int j = 1; j < n; ++j) {
            const feat::GraphSample& s = at(j);
            const ImU32 c = s.ground ? grey(130) : grey(232);
            dl->AddLine(ImVec2(xpos(j - 1), ypos(at(j - 1).speed)), ImVec2(xpos(j), ypos(s.speed)), c, 1.6f);
        }
        dl->AddCircleFilled(ImVec2(xpos(n - 1), ypos(at(n - 1).speed)), 2.4f, accent(), 12);
        dl->PopClipRect();
    }

    // current speed, top right
    if (S.graph_value) {
        char val[16];
        snprintf(val, sizeof(val), "%d", static_cast<int>(h.speed + 0.5f));
        text_shadow(dl, bold, ImVec2(p1.x - 10.f - text_width(bold, val), p0.y + 5.f), h.on_ground ? grey(235) : accent(), val);
    }
}

// ---- keystrokes ----------------------------------------------------------------------------------------------------------------
// The movement scripts' look (bankroll, maycry): only letters, no boxes. W / A S D / C (duck) J (jump); a held key is bright white,
// a released one dim, both with a thin black outline.
float g_lit[6] = {}; // eased brightness per key, so a one-tick tap is still visible for a few frames

void draw_keys(ImDrawList* dl, const feat::Hud& h, bool menu_open) {
    using sdk::Buttons;
    auto& S = cfg::get();
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const float k = std::floor(clampf(static_cast<float>(S.keys_size), 18.f, 64.f)); // one letter's cell
    const float cell = std::floor(k * 0.8f);
    const float w = 3.f * cell, total = 3.f * cell;

    bool hot = false;
    float zoom = 1.f; // the wheel changes the size itself
    const ImVec2 pos = place_box(2, &S.keys_x, &S.keys_y, ImVec2(28.f, std::floor(screen.y - total - 44.f)), ImVec2(w, total), menu_open, &hot, true, &zoom);
    if (zoom != 1.f)
        S.keys_size = static_cast<int>(clampf(std::round(static_cast<float>(S.keys_size) * zoom), 18.f, 64.f));
    const float released = clampf(static_cast<float>(S.keys_alpha) / 100.f, 0.1f, 1.f) * 0.55f;

    struct Key {
        const char* label;
        uint64_t bit;
        float col, row;
    };
    const Key keys[6] = {{"W", Buttons::forward, 1, 0},  {"A", Buttons::moveleft, 0, 1}, {"S", Buttons::back, 1, 1},
                         {"D", Buttons::moveright, 2, 1}, {"C", Buttons::duck, 0, 2},    {"J", Buttons::jump, 2, 2}};

    ImFont* f = skin::fonts().big; // drawn at the cell's size: crisp from the 26 px font
    const float size = std::floor(k * 0.72f);
    const float dt = ImGui::GetIO().DeltaTime;
    for (int i = 0; i < 6; ++i) {
        const Key& key = keys[i];
        const bool down = (h.user_buttons & key.bit) != 0;
        g_lit[i] = down ? 1.f : std::fmax(0.f, g_lit[i] - dt * 8.f);
        const float a = released + (1.f - released) * g_lit[i];
        const ImVec2 ts = f->CalcTextSizeA(size, FLT_MAX, 0.f, key.label);
        const ImVec2 tp(std::floor(pos.x + (key.col + 0.5f) * cell - ts.x * 0.5f), std::floor(pos.y + (key.row + 0.5f) * cell - ts.y * 0.5f));
        const ImU32 outline = IM_COL32(0, 0, 0, static_cast<int>(200.f * a));
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                if (dx || dy)
                    dl->AddText(f, size, ImVec2(tp.x + dx, tp.y + dy), outline, key.label);
        dl->AddText(f, size, tp, IM_COL32(255, 255, 255, static_cast<int>(255.f * a)), key.label);
    }

    if (hot)
        dl->AddRect(ImVec2(pos.x - 4.f, pos.y - 4.f), ImVec2(pos.x + w + 4.f, pos.y + total + 4.f), accent(0.7f));
}

// ---- media player ----------------------------------------------------------------------------------------------------------------
// What Windows says plays: the cover, the title and the artist, the controls (shuffle, previous, play / pause, next, repeat) and the
// time with its bar. The buttons and the bar answer the mouse while the menu is open (the cursor is free then); a drag anywhere else
// moves the box. With nothing playing it only shows (empty) while the menu is open, to be put somewhere.
constexpr float kMediaW = 300.f, kMediaH = 112.f, kCover = 48.f;

// `text` cut to `max_w` with "..." (never inside a UTF-8 letter)
std::string fit_text(ImFont* f, const std::string& text, float max_w) {
    if (text_width(f, text.c_str()) <= max_w)
        return text;
    std::string s = text;
    while (!s.empty()) {
        s.pop_back();
        while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80)
            s.pop_back();
        if (!s.empty() && static_cast<unsigned char>(s.back()) >= 0xC0)
            s.pop_back();
        if (text_width(f, (s + "...").c_str()) <= max_w)
            return s + "...";
    }
    return "...";
}

enum class Glyph { Shuffle, Previous, Play, Pause, Next, Repeat, RepeatOne };

void draw_glyph(ImDrawList* dl, Glyph g, ImVec2 c, ImU32 col) {
    const float x = std::floor(c.x) + 0.5f, y = std::floor(c.y) + 0.5f;
    switch (g) {
    case Glyph::Play: dl->AddTriangleFilled(ImVec2(x - 3.5f, y - 5.f), ImVec2(x - 3.5f, y + 5.f), ImVec2(x + 5.f, y), col); break;
    case Glyph::Pause:
        dl->AddRectFilled(ImVec2(x - 4.5f, y - 5.f), ImVec2(x - 1.5f, y + 5.f), col);
        dl->AddRectFilled(ImVec2(x + 1.5f, y - 5.f), ImVec2(x + 4.5f, y + 5.f), col);
        break;
    case Glyph::Previous:
        dl->AddRectFilled(ImVec2(x - 5.f, y - 4.5f), ImVec2(x - 3.f, y + 4.5f), col);
        dl->AddTriangleFilled(ImVec2(x + 4.5f, y - 4.5f), ImVec2(x + 4.5f, y + 4.5f), ImVec2(x - 3.f, y), col);
        break;
    case Glyph::Next:
        dl->AddRectFilled(ImVec2(x + 3.f, y - 4.5f), ImVec2(x + 5.f, y + 4.5f), col);
        dl->AddTriangleFilled(ImVec2(x - 4.5f, y - 4.5f), ImVec2(x - 4.5f, y + 4.5f), ImVec2(x + 3.f, y), col);
        break;
    case Glyph::Shuffle: // two crossing arrows
        dl->AddLine(ImVec2(x - 6.f, y + 3.5f), ImVec2(x + 3.f, y - 3.5f), col, 1.5f);
        dl->AddLine(ImVec2(x - 6.f, y - 3.5f), ImVec2(x + 3.f, y + 3.5f), col, 1.5f);
        dl->AddTriangleFilled(ImVec2(x + 2.f, y - 6.5f), ImVec2(x + 6.f, y - 3.5f), ImVec2(x + 2.f, y - 0.5f), col);
        dl->AddTriangleFilled(ImVec2(x + 2.f, y + 0.5f), ImVec2(x + 6.f, y + 3.5f), ImVec2(x + 2.f, y + 6.5f), col);
        break;
    case Glyph::Repeat:
    case Glyph::RepeatOne: // a loop with an arrow on its top side
        dl->AddRect(ImVec2(x - 6.f, y - 4.f), ImVec2(x + 6.f, y + 4.f), col, 3.f, 0, 1.5f);
        dl->AddTriangleFilled(ImVec2(x - 1.f, y - 7.f), ImVec2(x + 3.f, y - 4.f), ImVec2(x - 1.f, y - 1.f), col);
        if (g == Glyph::RepeatOne) {
            ImFont* f = skin::fonts().small;
            dl->AddText(f, f->FontSize, ImVec2(x - text_width(f, "1") * 0.5f, y - f->FontSize * 0.5f), col, "1");
        }
        break;
    }
}

struct SeekDrag {
    bool active = false;
    double to = 0.0;
} g_seek;

// the box while it answers the mouse (read by the window procedure: another thread)
std::atomic<int> g_media_box[4] = {0, 0, -1, -1};

void draw_media(ImDrawList* dl, bool menu_open, bool interact) {
    auto& S = cfg::get();
    media::request();
    const media::Info info = media::snapshot();
    if (!info.session && !menu_open) {
        g_media_box[2] = -1;
        g_boxes[3].valid = false;
        g_seek.active = false;
        return;
    }
    if (!menu_open)
        icons::pump(); // the cover's texture (the menu does this while it is open)
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const float zs = zoom_of(S.media_zoom);
    const ImVec2 size(kMediaW * zs, kMediaH * zs); // on screen; the box is drawn at its normal size and zoomed (zoom_since)
    const ImVec2 def(std::floor(screen.x - size.x - 16.f), std::floor(screen.y * 0.42f));
    const unsigned long long now = GetTickCount64();

    struct Btn {
        Glyph glyph;
        media::Command cmd;
        bool enabled, lit;
        float w;
    };
    const Btn btns[] = {
        {Glyph::Shuffle, media::Command::Shuffle, info.can_shuffle, info.shuffle, 24.f},
        {Glyph::Previous, media::Command::Previous, info.can_prev, false, 24.f},
        {info.playing ? Glyph::Pause : Glyph::Play, media::Command::TogglePlay, info.can_toggle, false, 24.f},
        {Glyph::Next, media::Command::Next, info.can_next, false, 24.f},
        {info.repeat == media::Repeat::Track ? Glyph::RepeatOne : Glyph::Repeat, media::Command::Repeat, info.can_repeat, info.repeat != media::Repeat::None, 24.f},
    };
    constexpr int kBtns = 5;
    const auto layout = [&](ImVec2 p, ImRect* rects, ImRect* bar) {
        float bx = p.x + 10.f + kCover + 6.f;
        for (int i = 0; i < kBtns; ++i) {
            rects[i] = ImRect(ImVec2(bx, p.y + 63.f), ImVec2(bx + btns[i].w - 4.f, p.y + 79.f));
            bx += btns[i].w - 2.f;
        }
        *bar = ImRect(ImVec2(p.x + 10.f, p.y + 82.f), ImVec2(p.x + kMediaW - 10.f, p.y + 92.f)); // the bar's hit area; the bar is its middle
    };
    // the controls where they sit before this frame's drag: a click on one is not the start of a drag
    ImRect rects[kBtns], bar;
    const bool free_mouse = interact && ImGui::IsMousePosValid() && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
    const ImVec2 spot = box_spot(S.media_x, S.media_y, def, size);
    ImVec2 m = unzoom(skin::screen_mouse(), spot, zs);
    bool over_control = false;
    layout(spot, rects, &bar);
    for (int i = 0; i < kBtns; ++i)
        over_control |= btns[i].enabled && rects[i].Contains(m);
    over_control |= info.can_seek && info.duration > 0.0 && bar.Contains(m);
    over_control &= free_mouse;

    bool hot = false;
    // moved only while our menu is open; with the game's own cursor out (its main menu, Escape) the buttons and the bar still answer
    const ImVec2 p0 = place_box(3, &S.media_x, &S.media_y, def, size, menu_open, &hot, !over_control && !g_seek.active, &S.media_zoom);
    const ImVec2 p1(p0.x + kMediaW, p0.y + kMediaH); // the box's own (unzoomed) corner
    m = unzoom(skin::screen_mouse(), p0, zs);
    layout(p0, rects, &bar);
    g_media_box[0] = static_cast<int>(p0.x);
    g_media_box[1] = static_cast<int>(p0.y);
    g_media_box[2] = interact ? static_cast<int>(p0.x + size.x) : -1;
    g_media_box[3] = static_cast<int>(p0.y + size.y);
    const int vtx0 = dl->VtxBuffer.Size;
    const bool dragging_box = g_drag.owner == 3;

    const int a8 = static_cast<int>(255.f * clampf(static_cast<float>(S.media_alpha) / 100.f, 0.1f, 1.f));
    skin::draw_panel(dl, p0, p1, a8);
    ImFont* regular = skin::fonts().regular;
    ImFont* small = skin::fonts().small;
    {
        const char* head = "now playing";
        skin::text_shadow(dl, regular, ImVec2(std::floor(p0.x + (kMediaW - text_width(regular, head)) * 0.5f), p0.y + 6.f), grey(220), head);
    }

    // the cover
    const ImRect cover(ImVec2(p0.x + 10.f, p0.y + 28.f), ImVec2(p0.x + 10.f + kCover, p0.y + 28.f + kCover));
    dl->AddRectFilled(cover.Min, cover.Max, grey(26), 3.f);
    if (!info.cover.empty())
        if (const icons::Icon* ic = icons::get(info.cover))
            skin::picture(dl, cover, ic->id, ic->w, ic->h);

    // the title and the artist
    const float tx = cover.Max.x + 10.f, tw = p1.x - 10.f - tx;
    if (info.session) {
        skin::text_shadow(dl, regular, ImVec2(tx, p0.y + 28.f), grey(234), fit_text(regular, info.title.empty() ? std::string("unknown title") : info.title, tw).c_str());
        if (!info.artist.empty())
            skin::text_shadow(dl, regular, ImVec2(tx, p0.y + 45.f), grey(143), fit_text(regular, info.artist, tw).c_str());
    } else {
        skin::text_shadow(dl, regular, ImVec2(tx, p0.y + 28.f), grey(143), "nothing playing");
    }

    // the buttons: flat glyphs (a soft square under the one the mouse is on); shuffle / repeat in the accent colour while they are on
    for (int i = 0; i < kBtns; ++i) {
        const Btn& b = btns[i];
        const ImRect& r = rects[i];
        const bool hov = free_mouse && b.enabled && !dragging_box && !g_seek.active && r.Contains(m);
        const bool held = hov && ImGui::IsMouseDown(0);
        if (hov && ImGui::IsMouseClicked(0))
            media::command(b.cmd);
        if (hov)
            dl->AddRectFilled(r.Min, r.Max, grey(held ? 22 : 30), 3.f);
        const ImU32 gc = !b.enabled ? grey(70) : (b.lit ? accent() : grey(hov ? 240 : 170));
        draw_glyph(dl, b.glyph, ImVec2((r.Min.x + r.Max.x) * 0.5f, (r.Min.y + r.Max.y) * 0.5f), gc);
    }

    // the bar across (a click or a drag on it goes there), the time played under its left end and the time left under its right
    const bool timed = info.session && info.duration > 0.0;
    double pos = media::position_now(info, now);
    if (timed && info.can_seek && free_mouse && !dragging_box) {
        const auto at = [&]() { return static_cast<double>(clampf((m.x - bar.Min.x) / std::fmax(bar.GetWidth(), 1.f), 0.f, 1.f)) * info.duration; };
        if (!g_seek.active && bar.Contains(m) && ImGui::IsMouseClicked(0))
            g_seek.active = true;
        if (g_seek.active) {
            g_seek.to = at();
            if (!ImGui::IsMouseDown(0)) {
                media::command(media::Command::Seek, g_seek.to);
                g_seek.active = false;
            }
        }
    } else {
        g_seek.active = false;
    }
    if (g_seek.active)
        pos = g_seek.to;
    const float by0 = bar.Min.y + 4.f, by1 = bar.Min.y + 6.f;
    const float frac = timed ? clampf(static_cast<float>(pos / info.duration), 0.f, 1.f) : 0.f;
    dl->AddRectFilled(ImVec2(bar.Min.x, by0), ImVec2(bar.Max.x, by1), grey(36));
    if (frac > 0.f)
        dl->AddRectFilled(ImVec2(bar.Min.x, by0), ImVec2(bar.Min.x + bar.GetWidth() * frac, by1), grey(210));
    if (timed && info.can_seek && free_mouse && !dragging_box && (g_seek.active || bar.Contains(m)))
        dl->AddCircleFilled(ImVec2(std::floor(bar.Min.x + bar.GetWidth() * frac), (by0 + by1) * 0.5f), 4.f, grey(235), 16);
    const std::string elapsed = timed ? media::clock_text(pos) : std::string("-:--");
    const std::string left = timed ? "-" + media::clock_text(std::max(info.duration - pos, 0.0)) : std::string("-:--");
    const float ty = bar.Max.y + 3.f;
    skin::text_shadow(dl, small, ImVec2(bar.Min.x, ty), grey(143), elapsed.c_str());
    skin::text_shadow(dl, small, ImVec2(bar.Max.x - text_width(small, left.c_str()), ty), grey(143), left.c_str());

    if (hot && !over_control && !g_seek.active) // the box can be dragged from here
        dl->AddRect(ImVec2(p0.x - 4.f, p0.y - 4.f), ImVec2(p1.x + 4.f, p1.y + 4.f), accent(0.7f));
    zoom_since(dl, vtx0, p0, zs);
}

} // namespace

constexpr const char* kDiscordAppId = "1559384569080193066"; // doliprane's own Discord application: fixed, not a setting

// The scope overlay: while you are scoped (alive, your own pawn), lines / a circle / corners in the chosen colour.
void draw_scope_overlay(ImDrawList* dl) {
    const auto& S = cfg::get();
    if (!S.scope_overlay)
        return;
    const uintptr_t es = ents::entity_system();
    const ents::Local loc = es ? ents::find_local(es) : ents::Local{};
    if (!loc.pawn || mem::read_or<uint8_t>(loc.pawn + off::C_CSPlayerPawn_m_bIsScoped) == 0)
        return;
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const float cx = std::floor(screen.x * 0.5f), cy = std::floor(screen.y * 0.5f);
    const float t = static_cast<float>(std::clamp(S.scope_thickness, 1, 8));
    const float gap = static_cast<float>(std::clamp(S.scope_gap, 0, 80));
    const ImU32 c = IM_COL32(S.scope_color.r, S.scope_color.g, S.scope_color.b, S.scope_color.a);
    const float h0 = std::floor(t * 0.5f), h1 = t - h0; // a line `t` thick, centred on the pixel row / column
    switch (S.scope_style) {
    case 1: { // a circle with short lines inside it
        const float r = std::floor(std::min(screen.x, screen.y) * 0.36f);
        dl->AddCircle(ImVec2(cx, cy), r, c, 96, t);
        const float in = std::max(gap, 4.f);
        dl->AddRectFilled(ImVec2(cx - r, cy - h0), ImVec2(cx - in, cy + h1), c);
        dl->AddRectFilled(ImVec2(cx + in, cy - h0), ImVec2(cx + r, cy + h1), c);
        dl->AddRectFilled(ImVec2(cx - h0, cy - r), ImVec2(cx + h1, cy - in), c);
        dl->AddRectFilled(ImVec2(cx - h0, cy + in), ImVec2(cx + h1, cy + r), c);
        break;
    }
    case 2: { // four corners around the middle
        const float d = gap + 24.f, len = 18.f;
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2) {
                const float x = cx + sx * d, y = cy + sy * d;
                dl->AddRectFilled(ImVec2(std::min(x, x - sx * len), y - h0), ImVec2(std::max(x, x - sx * len), y + h1), c);
                dl->AddRectFilled(ImVec2(x - h0, std::min(y, y - sy * len)), ImVec2(x + h1, std::max(y, y - sy * len)), c);
            }
        dl->AddRectFilled(ImVec2(cx - h0, cy - h0), ImVec2(cx + h1, cy + h1), c);
        break;
    }
    default: // lines across the whole screen, open in the middle
        dl->AddRectFilled(ImVec2(0.f, cy - h0), ImVec2(cx - gap, cy + h1), c);
        dl->AddRectFilled(ImVec2(cx + gap, cy - h0), ImVec2(screen.x, cy + h1), c);
        dl->AddRectFilled(ImVec2(cx - h0, 0.f), ImVec2(cx + h1, cy - gap), c);
        dl->AddRectFilled(ImVec2(cx - h0, cy + gap), ImVec2(cx + h1, screen.y), c);
        break;
    }
}

void discord_tick() {
    static unsigned long long next = 0;
    const unsigned long long now = GetTickCount64();
    if (now < next)
        return;
    next = now + 1000;
    auto& S = cfg::get();
    // doliprane's Discord application (its name, "CS2", is the "Playing ..." title), the two lines of the settings under it, and the
    // doliprane logo (the application's art asset "logo").
    discord::Presence p;
    p.app_id = kDiscordAppId;
    if (S.discord) {
        const feat::Hud h = feat::hud_snapshot();
        const int speed = static_cast<int>(h.speed + 0.5f);
        const std::string name = current_steam_name();
        p.details = discord::expand(S.discord_details, h.in_game, speed, name);
        p.state = discord::expand(S.discord_state, h.in_game, speed, name);
    }
    p.large_image = "logo";
    p.large_text = "doliprane";
    discord::set(p, S.discord);
}

bool media_player_at(int x, int y) {
    return g_media_box[2] >= 0 && x >= g_media_box[0] && x < g_media_box[2] && y >= g_media_box[1] && y < g_media_box[3];
}

// ---- keybinds: every feature with a key (held or toggle), bright while it is on, grey while it is not; "[hold]" and the key -----------
struct BindRow {
    const char* name;
    const char* mode;
    std::string key;
    bool on = false;
};

std::vector<BindRow> active_binds(bool sample) {
    auto& S = cfg::get();
    const struct {
        const char* name;
        const cfg::Feature* f;
    } list[] = {{"bhop", &S.bhop},           {"auto strafe", &S.autostrafe}, {"edge jump", &S.edgejump},    {"jump bug", &S.jumpbug},
                {"edge bug", &S.edgebug},    {"pixel surf", &S.pixelsurf}, {"fast ladder", &S.fastladder},
                {"quick stop", &S.quickstop}, {"moonwalk", &S.moonwalk}, {"mini jump", &S.minijump},    {"long jump", &S.longjump},    {"crouch hop", &S.crouchhop},
                {"blockbot", &S.blockbot},   {"third person", &S.thirdperson}};
    const auto lower = [](const char* s) {
        std::string out(s ? s : "");
        for (char& c : out)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    std::vector<BindRow> out;
    for (const auto& e : list) {
        if (!e.f->enabled || e.f->bind.key == 0 || e.f->bind.mode == static_cast<int>(cfg::BindMode::Always))
            continue;
        out.push_back({e.name, e.f->bind.mode == static_cast<int>(cfg::BindMode::Toggle) ? "[toggle]" : "[hold]", lower(input::key_name(e.f->bind.key)),
                       e.f->live});
    }
    if (out.empty() && sample)
        out.push_back({"edge bug", "[hold]", "shift", true});
    return out;
}

constexpr float kKbPad = 10.f, kKbHead = 30.f, kKbRow = 18.f, kKbCol = 16.f;

float kb_w(const char* s) {
    ImFont* f = skin::fonts().regular;
    return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.f, s).x;
}

ImVec2 keybinds_size(const std::vector<BindRow>& rows) {
    float name_w = kb_w("keybinds"), mode_w = 0.f, key_w = 0.f;
    for (const BindRow& r : rows) {
        name_w = std::fmax(name_w, kb_w(r.name));
        mode_w = std::fmax(mode_w, kb_w(r.mode));
        key_w = std::fmax(key_w, kb_w(r.key.c_str()));
    }
    const float w = name_w + kKbCol + mode_w + kKbCol + key_w + kKbPad * 2.f;
    return ImVec2(std::floor(std::fmax(w, 140.f)), kKbHead + static_cast<float>(rows.size()) * kKbRow + 6.f);
}

void draw_keybinds(ImDrawList* dl, const std::vector<BindRow>& rows, ImVec2 p, ImVec2 size) {
    ImFont* f = skin::fonts().regular;
    const float x = std::floor(p.x), y = std::floor(p.y), w = size.x;
    skin::draw_panel(dl, ImVec2(x, y), ImVec2(x + w, y + size.y), 245);
    skin::text_shadow(dl, f, ImVec2(x + kKbPad, y + 7.f), skin::grey(212), "keybinds");
    skin::draw_rule(dl, x + 8.f, x + w - 8.f, y + 25.f);
    float name_w = 0.f;
    for (const BindRow& r : rows)
        name_w = std::fmax(name_w, kb_w(r.name));
    float ty = y + kKbHead + 1.f;
    for (const BindRow& r : rows) {
        skin::text_shadow(dl, f, ImVec2(x + kKbPad, ty), skin::grey(r.on ? 213 : 121), r.name);
        skin::text_shadow(dl, f, ImVec2(x + kKbPad + name_w + kKbCol, ty), skin::grey(122), r.mode);
        skin::text_shadow(dl, f, ImVec2(x + w - kKbPad - kb_w(r.key.c_str()), ty), skin::grey(r.on ? 205 : 165), r.key.c_str());
        ty += kKbRow;
    }
}

void draw_hud() {
    auto& S = cfg::get();
    skin::set_accent(S.menu_color);
    spectators::draw(ImGui::GetBackgroundDrawList()); // the spectator list (when it is on and somebody watches)
    draw_scope_overlay(ImGui::GetBackgroundDrawList());
    intel::update(); // bomb and radar: players, bomb, radar reveal
    esp::draw();       // the ESP (returns at once unless switched on)
    vesta_port::render(ImGui::GetBackgroundDrawList()); // the aimbot's FOV ring / penetration crosshair (vesta's; when on)
    esp::chams_tick(); // chams and glow: their hooks the first time one is on
    esp::glow_tick();
    hitlog::draw(ImGui::GetBackgroundDrawList());
    if (!S.media)
        g_media_box[2] = -1;
    const bool bomb_box = S.bomb_timer, radar_box = S.radar;
    if (!S.hud_speed && !S.hud_indicators && !S.graph && !S.keys && !S.media && !S.wm && !bomb_box && !radar_box && !S.keybinds) {
        for (BoxRect& b : g_boxes)
            b.valid = false;
        return;
    }
    const feat::Hud h = feat::hud_snapshot();
    const bool menu_open = input::menu_open();

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 screen = ImGui::GetIO().DisplaySize;

    g_guides.clear();
    g_boxes[4].valid = S.wm && g_boxes[4].valid;
    if (S.wm) { // the watermark: dragged anywhere, zoomed with the wheel; it starts in the corner chosen in the menu
        const float zs = zoom_of(S.wm_zoom);
        const ImVec2 base = watermark_size(h);
        const ImVec2 size(base.x * zs, base.y * zs);
        const ImVec2 def(std::floor(S.wm_position == 1 ? 10.f : screen.x - size.x - 10.f), 10.f);
        bool hot = false;
        const ImVec2 p0 = place_box(4, &S.wm_x, &S.wm_y, def, size, menu_open, &hot, true, &S.wm_zoom);
        const int vtx0 = dl->VtxBuffer.Size;
        draw_watermark(dl, h, p0);
        if (hot)
            dl->AddRect(ImVec2(p0.x - 4.f, p0.y - 4.f), ImVec2(p0.x + base.x + 4.f, p0.y + base.y + 4.f), accent(0.7f));
        zoom_since(dl, vtx0, p0, zs);
    }
    g_boxes[1].valid = S.graph && (h.in_game || menu_open) && g_boxes[1].valid;
    g_boxes[2].valid = S.keys && (h.in_game || menu_open) && g_boxes[2].valid;
    g_boxes[3].valid = S.media && g_boxes[3].valid;
    if (S.graph && (h.in_game || menu_open))
        draw_graph(dl, h, menu_open);
    if (S.keys && (h.in_game || menu_open))
        draw_keys(dl, h, menu_open);
    if (S.media) { // in a match and in the main menu alike; its buttons with our menu open or the game's own cursor out
        draw_media(dl, menu_open, menu_open || input::game_cursor());
    } else {
        g_seek.active = false;
        g_media_box[2] = -1;
    }
    // the planted bomb's panel (shown with the menu open so it can be placed) and the radar: dragged anywhere
    const bool show_bomb = bomb_box && (intel::bomb_planted() || menu_open);
    g_boxes[5].valid = show_bomb && g_boxes[5].valid;
    if (show_bomb) {
        const ImVec2 size = intel::bomb_panel_size();
        const ImVec2 def(std::floor(screen.x * 0.5f - size.x * 0.5f), std::floor(screen.y * 0.16f));
        bool hot = false;
        const ImVec2 p0 = place_box(5, &S.bomb_x, &S.bomb_y, def, size, menu_open, &hot);
        intel::draw_bomb_panel(dl, p0);
        if (hot)
            dl->AddRect(ImVec2(p0.x - 4.f, p0.y - 4.f), ImVec2(p0.x + size.x + 4.f, p0.y + size.y + 4.f), accent(0.7f));
    }
    const bool show_radar = radar_box && (intel::in_match() || menu_open);
    g_boxes[6].valid = show_radar && g_boxes[6].valid;
    if (show_radar) {
        const ImVec2 size = intel::radar_size();
        const ImVec2 def(10.f, std::floor(screen.y * 0.3f));
        bool hot = false;
        const ImVec2 p0 = place_box(6, &S.radar_x, &S.radar_y, def, size, menu_open, &hot);
        intel::draw_radar(dl, p0);
        if (hot)
            dl->AddRect(ImVec2(p0.x - 4.f, p0.y - 4.f), ImVec2(p0.x + size.x + 4.f, p0.y + size.y + 4.f), accent(0.7f));
    }
    // the keybinds: every feature with a key (with the menu open and none bound, a sample row, to be placed)
    const std::vector<BindRow> binds = S.keybinds ? active_binds(menu_open) : std::vector<BindRow>{};
    const bool show_binds = S.keybinds && !binds.empty() && (h.in_game || menu_open);
    g_boxes[9].valid = show_binds && g_boxes[9].valid;
    if (show_binds) {
        const ImVec2 size = keybinds_size(binds);
        const ImVec2 def(10.f, std::floor(screen.y * 0.5f - size.y * 0.5f));
        bool hot = false;
        const ImVec2 p0 = place_box(9, &S.keybinds_x, &S.keybinds_y, def, size, menu_open, &hot);
        draw_keybinds(dl, binds, p0, size);
        if (hot)
            dl->AddRect(ImVec2(p0.x - 4.f, p0.y - 4.f), ImVec2(p0.x + size.x + 4.f, p0.y + size.y + 4.f), accent(0.7f));
    }
    // the velocity and the feature indicators (ui/indicators.cpp): two boxes, dragged like the others; the wheel over one sizes their text
    const bool show_velo = S.hud_speed && (h.in_game || menu_open), show_ind = S.hud_indicators && (h.in_game || menu_open);
    g_boxes[7].valid = show_velo && g_boxes[7].valid;
    g_boxes[8].valid = show_ind && g_boxes[8].valid;
    if (show_velo || show_ind) {
        const auto text_zoom = [&](float zoom) {
            if (zoom != 1.f)
                S.vi_text_size = static_cast<int>(clampf(std::round(static_cast<float>(S.vi_text_size) * zoom), 12.f, 64.f));
        };
        ImVec2 velo_at(0.f, 0.f), ind_at(0.f, 0.f);
        const ImVec2 vs = indicators::velocity_size(), is = indicators::indicators_size();
        if (show_velo) {
            bool hot = false;
            float zoom = 1.f;
            const ImVec2 def(std::floor(screen.x * 0.5f - vs.x * 0.5f), std::floor(screen.y * 0.85f));
            velo_at = place_box(7, &S.velo_x, &S.velo_y, def, vs, menu_open, &hot, true, &zoom);
            text_zoom(zoom);
            if (hot)
                dl->AddRect(ImVec2(velo_at.x - 4.f, velo_at.y - 4.f), ImVec2(velo_at.x + vs.x + 4.f, velo_at.y + vs.y + 4.f), accent(0.7f));
        }
        if (show_ind) {
            bool hot = false;
            float zoom = 1.f;
            const ImVec2 def(std::floor(screen.x * 0.5f - is.x * 0.5f), std::floor(screen.y * 0.85f + vs.y + 4.f));
            ind_at = place_box(8, &S.ind_x, &S.ind_y, def, is, menu_open, &hot, true, &zoom);
            text_zoom(zoom);
            if (hot)
                dl->AddRect(ImVec2(ind_at.x - 4.f, ind_at.y - 4.f), ImVec2(ind_at.x + is.x + 4.f, ind_at.y + is.y + 4.f), accent(0.7f));
        }
        indicators::draw(dl, h, menu_open, velo_at, ind_at);
    }
    draw_guides();
}

} // namespace ui
