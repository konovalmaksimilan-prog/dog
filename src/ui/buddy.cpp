#include "buddy.hpp"

#include "../config.hpp"
#include "skin.hpp"

#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

namespace ui::buddy {

const char* const kSpeciesNames[] = {"cat", "duck", "ghost", "robot", "blob"};
const int kSpeciesCount = 5;

namespace {

constexpr int kW = 12, kH = 10;
constexpr float kPx = 2.f;      // one sprite pixel, in menu pixels: the buddy is 24 x 20, it fits the title bar
constexpr float kBarFloor = 27.f; // the title bar's rule, below the window's top: what it stands on

// o outline, b body, w eye white, p pupil, a accent (the menu colour), c cheek, y beak / feet
const char* const kSprites[5][kH] = {
    {".oo......oo.", ".obo....obo.", ".obboooobbo.", ".obbbbbbbbo.", ".obwpbbwpbo.", ".obcbbbbcbo.", ".obbbaabbbo.", "..obbbbbbo..", "..obo..obo..", "..ooo..ooo.."},
    {"....oooo....", "...obbbbo...", "..obwpbbbo..", "..obbbbyyyo.", "..obbbbbo...", ".obbbbbbbo..", "obbbbbbbbbo.", "obbbbbbbbbo.", ".obbbbbbbo..", "..oyo..oyo.."},
    {"...oooooo...", "..obbbbbbo..", ".obbbbbbbbo.", ".obwpbbwpbo.", ".obbbbbbbbo.", ".obbcbbcbbo.", ".obbbaabbbo.", ".obbbbbbbbo.", ".obbobbobbo.", ".oo.oo.oo.o."},
    {".....a......", ".....o......", "..oooooooo..", "..obbbbbbo..", "..owpbbwpo..", "..obbbbbbo..", "..obaaaabo..", "..oooooooo..", "...obbbbo...", "...oo..oo..."},
    {"............", "....oooo....", "...obbbbo...", "..obbbbbbo..", ".obwpbbwpbo.", ".obbbbbbbbo.", "obbcbaabcbbo", "obbbbbbbbbbo", ".obbbbbbbbo.", "..oooooooo.."},
};
const ImU32 kBody[5] = {IM_COL32(196, 176, 156, 255), IM_COL32(250, 214, 84, 255), IM_COL32(232, 234, 246, 255), IM_COL32(150, 160, 176, 255), 0};

enum class Act { Idle, Walk, Computer, Coffee, Read, Music, Game, Nap };

const char* const kLines[] = {"hi!", "hop hop", "zoom", "gg", "o7", "brrr", "let's go", "<3", "wheee", "nice"};
const char* const kComputer[] = {"git push", "ctrl+s", "one more fix", "compiling...", "it works!?"};
const char* const kCoffee[] = {"coffee time", "mmm", "*sip*"};
const char* const kRead[] = {"hmm...", "interesting", "plot twist"};
const char* const kMusic[] = {"la la la", "banger", "turn it up"};
const char* const kGame[] = {"one more run", "new record", "gg ez"};
template <size_t N>
const char* pick(const char* const (&lines)[N]) { return lines[std::rand() % N]; }

struct State {
    bool placed = false;
    float x = 0.f;      // left edge of the sprite, relative to the window's left edge
    float target = 0.f; // where a walk goes
    int facing = 1;     // +1 right, -1 left
    Act act = Act::Idle;
    Act next = Act::Idle; // what to do once the walk is over
    double act_until = 0.0;
    double last_frame = -1.0;
    std::string line;
    double line_until = 0.0;
    double next_blink = 2.0, blink_until = 0.0;
    double hearts_at = -10.0;
    unsigned seen = 0;
    bool primed = false;
} g;
double g_test_time = -1.0;
int g_forced = -1;

double now() { return g_test_time >= 0.0 ? g_test_time : ImGui::GetTime(); }
float frand(float a, float b) { return a + (b - a) * static_cast<float>(std::rand() % 1000) / 1000.f; }

void say(const std::string& text, double t) {
    g.line = text;
    g.line_until = t + 2.6;
}

unsigned features_on() {
    const auto& S = cfg::get();
    const bool f[] = {S.master, S.bhop.enabled, S.autostrafe.enabled, S.edgejump.enabled, S.jumpbug.enabled, S.edgebug.enabled,
                      S.quickstop.enabled, S.graph, S.keys, S.wm, S.media};
    unsigned bits = 0;
    for (size_t i = 0; i < sizeof(f) / sizeof(f[0]); ++i)
        bits |= f[i] ? (1u << i) : 0u;
    return bits;
}

// ---- drawing helpers (all in sprite pixels of kPx) -----------------------------------------------------------------------------------
struct Pen {
    ImDrawList* dl;
    ImVec2 o; // top-left of the pixel grid
    void px(float x, float y, ImU32 c, float w = 1.f, float h = 1.f) const {
        dl->AddRectFilled(ImVec2(o.x + x * kPx, o.y + y * kPx), ImVec2(o.x + (x + w) * kPx, o.y + (y + h) * kPx), c);
    }
};

// The creature itself. `look`: -1 left, +1 right (where the pupils go); `shut`: eyes closed.
void draw_sprite(ImDrawList* dl, ImVec2 o, int species, int look, bool shut) {
    const ImU32 outline = IM_COL32(18, 18, 20, 255), white = IM_COL32(246, 246, 246, 255), pupil = IM_COL32(16, 16, 18, 255);
    const ImU32 cheek = IM_COL32(242, 140, 164, 255), beak = IM_COL32(240, 150, 46, 255);
    const ImU32 body = kBody[species] ? kBody[species] : skin::accent(1.f, 0.9f);
    const ImU32 accent = species == 4 ? IM_COL32(255, 255, 255, 220) : skin::accent();
    const Pen p{dl, o};
    for (int y = 0; y < kH; ++y) {
        const char* row = kSprites[species][y];
        for (int x = 0; x < kW; ++x) {
            const char c = row[x];
            if (c == '.')
                continue;
            ImU32 col = outline;
            switch (c) {
            case 'b': col = body; break;
            case 'a': col = accent; break;
            case 'c': col = cheek; break;
            case 'y': col = beak; break;
            case 'w':
            case 'p': {
                if (shut) {
                    col = c == 'w' ? body : outline;
                    break;
                }
                const bool first = c == 'w' && x + 1 < kW && row[x + 1] == 'p';
                const bool second = c == 'p' && x > 0 && row[x - 1] == 'w';
                if (first)
                    col = look < 0 ? pupil : white;
                else if (second)
                    col = look < 0 ? white : pupil;
                else
                    col = c == 'w' ? white : pupil;
                break;
            }
            default: break;
            }
            p.px(static_cast<float>(x), static_cast<float>(y), col);
        }
    }
}

// The PC: a monitor with scrolling code and a keyboard, standing on the bar to the right of `o` (the buddy's grid).
void draw_pc(ImDrawList* dl, ImVec2 o, double t, bool typing) {
    const Pen p{dl, ImVec2(o.x + 13.f * kPx, o.y)};
    const ImU32 frame = IM_COL32(40, 42, 48, 255), stand = IM_COL32(70, 72, 80, 255), screen = IM_COL32(10, 14, 20, 255);
    p.px(0, 0, frame, 12, 8);
    p.px(1, 1, screen, 10, 6);
    // code lines: they scroll up while it types
    const int scroll = typing ? static_cast<int>(t * 3.0) : 0;
    for (int r = 0; r < 5; ++r) {
        const unsigned h = static_cast<unsigned>((r + scroll) * 2654435761u);
        const float indent = static_cast<float>(h % 3);
        const float len = 2.f + static_cast<float>((h >> 8) % 6);
        const ImU32 c = ((h >> 4) % 3 == 0) ? skin::accent(0.95f) : skin::grey((h >> 12) % 2 ? 150 : 90);
        p.px(2.f + indent, 1.5f + r * 1.1f, c, std::fmin(len, 8.f - indent), 0.6f);
    }
    if (typing && std::fmod(t, 0.5) < 0.25) // the cursor blinking
        p.px(9, 6, skin::grey(230), 1, 0.6f);
    p.px(5, 8, stand, 2, 1);
    p.px(3, 9, stand, 6, 1);
    // the keyboard in front, keys lighting up as they are hit
    const Pen k{dl, ImVec2(o.x + 7.f * kPx, o.y)};
    k.px(0, 8.6f, IM_COL32(56, 58, 64, 255), 7, 1.4f);
    if (typing) {
        const int key = static_cast<int>(t * 14.0) % 6;
        k.px(0.5f + key, 8.9f, skin::accent(), 1, 0.8f);
    }
}

void draw_hands_typing(ImDrawList* dl, ImVec2 o, ImU32 body, double t) {
    const Pen p{dl, o};
    const bool a = std::fmod(t, 0.16) < 0.08;
    p.px(8.f, a ? 7.4f : 7.9f, body, 1.4f, 1.f);
    p.px(10.f, a ? 7.9f : 7.4f, body, 1.4f, 1.f);
}

void draw_mug(ImDrawList* dl, ImVec2 o, double t) {
    const bool sip = std::fmod(t, 3.0) < 0.7; // up to the mouth now and then
    const Pen p{dl, ImVec2(o.x + (sip ? 7.5f : 9.5f) * kPx, o.y + (sip ? 4.f : 5.5f) * kPx)};
    p.px(0, 0, IM_COL32(236, 236, 236, 255), 3, 3);
    p.px(0.4f, 0.3f, IM_COL32(110, 64, 40, 255), 2.2f, 0.7f);
    p.px(3, 0.8f, IM_COL32(236, 236, 236, 255), 0.8f, 1.2f);
    if (!sip)
        for (int i = 0; i < 2; ++i) {
            const float ph = static_cast<float>(std::fmod(t * 0.8 + i * 0.5, 1.0));
            p.px(0.8f + i * 1.2f + std::sin(ph * 6.f) * 0.5f, -1.f - ph * 4.f, skin::grey(220, static_cast<int>(200.f * (1.f - ph))), 0.6f, 0.6f);
        }
}

void draw_book(ImDrawList* dl, ImVec2 o, double t) {
    const Pen p{dl, ImVec2(o.x + 2.f * kPx, o.y + 6.f * kPx)};
    p.px(0, 0, IM_COL32(150, 60, 60, 255), 8, 3.4f); // the cover
    p.px(0.4f, 0.2f, IM_COL32(244, 238, 222, 255), 3.4f, 2.8f);
    p.px(4.2f, 0.2f, IM_COL32(244, 238, 222, 255), 3.4f, 2.8f);
    for (int r = 0; r < 3; ++r) {
        p.px(0.8f, 0.6f + r * 0.8f, skin::grey(150), 2.6f, 0.3f);
        p.px(4.6f, 0.6f + r * 0.8f, skin::grey(150), 2.6f, 0.3f);
    }
    const float flip = static_cast<float>(std::fmod(t, 2.5));
    if (flip < 0.3f) { // a page turning over
        const float w = 3.4f * (1.f - flip / 0.15f);
        if (w > 0.f)
            p.px(4.2f, 0.f, IM_COL32(255, 252, 240, 255), w, 3.f);
        else
            p.px(4.f + w, 0.f, IM_COL32(255, 252, 240, 255), -w, 3.f);
    }
}

void draw_headphones(ImDrawList* dl, ImVec2 o, double t, ImFont* f, float fs) {
    const Pen p{dl, o};
    const ImU32 band = IM_COL32(40, 40, 46, 255);
    p.px(2, -0.6f, band, 8, 0.8f);
    p.px(1, 0, band, 1, 3);
    p.px(10, 0, band, 1, 3);
    p.px(0.4f, 2.6f, skin::accent(), 1.4f, 2.4f);
    p.px(10.2f, 2.6f, skin::accent(), 1.4f, 2.4f);
    for (int i = 0; i < 2; ++i) { // little notes drifting up
        const float ph = static_cast<float>(std::fmod(t * 0.5 + i * 0.5, 1.0));
        const ImVec2 at(o.x + (12.f + i * 2.f + std::sin(ph * 5.f)) * kPx, o.y + (2.f - ph * 7.f) * kPx);
        const ImU32 c = skin::accent(1.f - ph);
        dl->AddCircleFilled(at, 1.4f, c);
        dl->AddLine(ImVec2(at.x + 1.2f, at.y), ImVec2(at.x + 1.2f, at.y - 4.f), c);
    }
    (void)f;
    (void)fs;
}

void draw_handheld(ImDrawList* dl, ImVec2 o, double t) {
    const Pen p{dl, ImVec2(o.x + 3.f * kPx, o.y + 6.4f * kPx)};
    p.px(0, 0, IM_COL32(70, 74, 90, 255), 6, 3.4f);
    const bool flash = std::fmod(t, 0.4) < 0.2;
    p.px(1.6f, 0.5f, flash ? skin::accent() : skin::accent(0.6f, 0.7f), 2.8f, 1.8f);
    p.px(0.4f, 1.1f, skin::grey(30), 0.8f, 0.8f);
    p.px(4.8f, 1.1f, IM_COL32(220, 70, 70, 255), 0.7f, 0.7f);
}

} // namespace

void set_time_for_tests(double t) { g_test_time = t; }

void set_activity_for_tests(int activity) { g_forced = activity; }

const char* saying() { return now() < g.line_until ? g.line.c_str() : ""; }

void draw(ImDrawList* dl, ImVec2 win_min, ImVec2 win_max) {
    auto& S = cfg::get();
    if (!S.buddy)
        return;
    const int species = (S.buddy_species >= 0 && S.buddy_species < kSpeciesCount) ? S.buddy_species : 0;
    const double t = now();
    const double dt = g.last_frame < 0.0 ? 0.0 : std::fmin(t - g.last_frame, 0.1);
    g.last_frame = t;

    // its stretch of the title bar: from right of the title to left of the close box; the PC stands at the right end
    const float width = win_max.x - win_min.x;
    const float left = std::floor(width * 0.5f + 52.f), right = width - 30.f;
    const float sw = kW * kPx, sh = kH * kPx;
    const float pc_x = right - sw - 13.f * kPx; // where it stands to use the PC
    if (!g.placed) {
        g.placed = true;
        g.x = std::floor((left + pc_x) * 0.5f);
        g.act = Act::Idle;
        g.act_until = t + 3.0;
    }

    if (g_forced >= 0) {
        g.act = static_cast<Act>(g_forced);
        if (g.act == Act::Computer)
            g.x = pc_x;
        g.act_until = t + 1000.0;
        g.line_until = 0.0;
        g_forced = -1;
    }

    // the mouse (inside the window it is already in the menu's layout)
    const ImVec2 m = ImGui::GetIO().MousePos;
    const ImVec2 base(win_min.x + std::floor(g.x), win_min.y + kBarFloor - sh);
    const bool hovered = m.x >= base.x && m.x <= base.x + sw && m.y >= base.y && m.y <= base.y + sh;

    // what to do next
    if (g.act != Act::Walk && t >= g.act_until && !hovered) {
        static const Act kChoices[] = {Act::Computer, Act::Computer, Act::Coffee, Act::Read, Act::Music, Act::Game, Act::Nap, Act::Idle};
        g.next = kChoices[std::rand() % 8];
        g.target = g.next == Act::Computer ? pc_x : std::floor(frand(left, pc_x - sw * 0.5f));
        if (g.next == Act::Computer && std::fabs(g.x - pc_x) < 1.f) {
            g.act = Act::Computer;
            g.act_until = t + frand(8.f, 14.f);
        } else {
            g.act = Act::Walk;
        }
    }
    if (g.act == Act::Walk && !hovered) {
        const float step = static_cast<float>(dt) * 28.f; // menu pixels a second
        const float d = g.target - g.x;
        g.facing = d >= 0.f ? 1 : -1;
        if (std::fabs(d) <= step) {
            g.x = g.target;
            g.act = g.next == Act::Walk ? Act::Idle : g.next;
            g.act_until = t + (g.act == Act::Nap ? frand(10.f, 16.f) : frand(6.f, 12.f));
            switch (g.act) { // a word on starting something
            case Act::Computer: say(pick(kComputer), t); break;
            case Act::Coffee: say(pick(kCoffee), t); break;
            case Act::Read: say(pick(kRead), t); break;
            case Act::Music: say(pick(kMusic), t); break;
            case Act::Game: say(pick(kGame), t); break;
            default: break;
            }
        } else {
            g.x += d > 0.f ? step : -step;
        }
    }

    // things to say otherwise
    const unsigned on = features_on();
    if (g.primed && (on & ~g.seen) != 0 && g.act != Act::Nap)
        say(pick(kLines), t);
    g.seen = on;
    g.primed = true;
    if (hovered && ImGui::IsMouseClicked(0)) {
        if (g.act == Act::Nap) {
            g.act = Act::Idle; // woken up
            g.act_until = t + 4.0;
            say("huh?!", t);
        } else {
            say(std::rand() % 4 == 0 ? std::string(S.buddy_name[0] ? S.buddy_name : "buddy") + "!" : std::string(pick(kLines)), t);
        }
        g.hearts_at = t;
    }

    // blinking, looking, breathing / walking
    if (t >= g.next_blink) {
        g.blink_until = t + 0.13;
        g.next_blink = t + 2.5 + static_cast<double>(std::rand() % 300) / 100.0;
    }
    const bool shut = g.act == Act::Nap || t < g.blink_until;
    int look = g.facing;
    if (hovered || g.act == Act::Idle)
        look = m.x < base.x + sw * 0.5f ? -1 : 1;
    if (g.act == Act::Computer)
        look = 1;
    float dy = 0.f;
    if (g.act == Act::Walk)
        dy = std::fmod(t, 0.3) < 0.15 ? -1.f : 0.f;
    else if (g.act == Act::Music)
        dy = std::fmod(t, 0.5) < 0.25 ? -1.f : 0.f;
    else
        dy = std::sin(static_cast<float>(t) * (g.act == Act::Nap ? 1.4f : 2.4f)) > 0.f ? 0.f : 0.5f;
    if (hovered && g.act != Act::Nap)
        dy -= std::fabs(std::sin(static_cast<float>(t) * 9.f)) * 2.f;
    const ImVec2 o(base.x, std::floor(base.y + dy));
    const ImU32 body = kBody[species] ? kBody[species] : skin::accent(1.f, 0.9f);

    ImFont* f = skin::menu_fonts().small;
    const float fs = skin::px(f);
    dl->PushClipRectFullScreen();
    if (g.act == Act::Computer)
        draw_pc(dl, ImVec2(base.x, base.y), t, true);
    else
        draw_pc(dl, ImVec2(win_min.x + pc_x, base.y), t, false); // the PC waits for it at the end of the bar
    draw_sprite(dl, o, species, look, shut);
    switch (g.act) {
    case Act::Computer: draw_hands_typing(dl, o, body, t); break;
    case Act::Coffee: draw_mug(dl, o, t); break;
    case Act::Read: draw_book(dl, o, t); break;
    case Act::Music: draw_headphones(dl, o, t, f, fs); break;
    case Act::Game: draw_handheld(dl, o, t); break;
    default: break;
    }
    if (g.act == Act::Nap)
        for (int i = 0; i < 3; ++i) {
            const float phase = std::fmod(static_cast<float>(t) * 0.6f + i * 0.33f, 1.f);
            dl->AddText(f, fs, ImVec2(o.x + sw - 2.f + phase * 8.f, o.y - 2.f - phase * 12.f), skin::grey(220, static_cast<int>(255.f * (1.f - phase))), "z");
        }
    const double since = t - g.hearts_at;
    if (since >= 0.0 && since < 1.2) {
        const float a = 1.f - static_cast<float>(since / 1.2);
        for (int i = 0; i < 2; ++i) {
            const ImVec2 h(o.x + sw * (0.3f + 0.4f * i), o.y - 2.f - static_cast<float>(since) * 16.f - i * 3.f);
            const ImU32 hc = IM_COL32(242, 96, 128, static_cast<int>(255.f * a));
            dl->AddCircleFilled(ImVec2(h.x - 1.2f, h.y), 1.6f, hc);
            dl->AddCircleFilled(ImVec2(h.x + 1.2f, h.y), 1.6f, hc);
            dl->AddTriangleFilled(ImVec2(h.x - 2.8f, h.y + 0.5f), ImVec2(h.x + 2.8f, h.y + 0.5f), ImVec2(h.x, h.y + 3.4f), hc);
        }
    }
    // what it says: a bubble above the bar, its tail down to it
    if (t < g.line_until && !g.line.empty()) {
        const float tw = f->CalcTextSizeA(fs, FLT_MAX, 0.f, g.line.c_str()).x;
        const float fade = static_cast<float>(std::fmin(1.0, (g.line_until - t) / 0.3));
        const ImVec2 b1(std::fmin(o.x + sw * 0.5f + tw * 0.5f + 6.f, win_max.x - 4.f), o.y - 3.f);
        const ImVec2 b0(b1.x - tw - 12.f, b1.y - fs - 6.f);
        dl->AddRectFilled(b0, b1, skin::grey(16, static_cast<int>(235.f * fade)), 3.f);
        dl->AddRect(b0, b1, skin::accent(0.8f * fade), 3.f);
        const float tx = o.x + sw * 0.5f;
        dl->AddTriangleFilled(ImVec2(tx - 3.f, b1.y), ImVec2(tx + 3.f, b1.y), ImVec2(tx, b1.y + 3.f), skin::accent(0.8f * fade));
        dl->AddText(f, fs, ImVec2(b0.x + 6.f, b0.y + 3.f), skin::grey(236, static_cast<int>(255.f * fade)), g.line.c_str());
    }
    if (hovered && S.buddy_name[0] && t >= g.line_until) {
        const float tw = f->CalcTextSizeA(fs, FLT_MAX, 0.f, S.buddy_name).x;
        dl->AddText(f, fs, ImVec2(std::floor(o.x + (sw - tw) * 0.5f), o.y - fs - 2.f), skin::grey(230), S.buddy_name);
    }
    dl->PopClipRect();
}

} // namespace ui::buddy
