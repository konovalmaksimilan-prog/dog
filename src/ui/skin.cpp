#include "skin.hpp"

#include "../esp/weapon_icon_font.hpp"
#include "../input.hpp"
#include "layout.hpp"

#include <Windows.h>
#include <imgui_internal.h>

#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <string>

namespace ui::skin {
namespace {

constexpr float kPad = 10.f;      // group inner padding
constexpr float kRow = 16.f;      // checkbox / text row height
constexpr float kGap = 2.f;       // vertical gap between widgets
constexpr float kTitleH = 30.f;   // the group's title row and its rule
constexpr float kTabH = 30.f;
constexpr float kHeadH = 40.f;    // window title area

// The look: flat near-black panels with rounded corners, light grey text (bright when on, grey when off), thin dark rules under
// titles, a monospaced font, labels in lower case.
constexpr int kWinBg = 13;     // the window
constexpr int kPanelBg = 18;   // groups, HUD panels (#121212)
constexpr int kRuleC = 32;     // the rule under a title
constexpr int kField = 24;     // combo / field / button
constexpr int kFieldHov = 31;
constexpr int kEdgeC = 36;     // their outline
constexpr int kTextC = 212;    // text
constexpr int kTextHi = 234;   // bright (on, selected, values)
constexpr int kTextMid = 150;  // secondary (labels of sliders and lists)
constexpr int kTextDim = 122;  // off
constexpr float kRound = 4.f;
constexpr float kRoundSmall = 3.f;

struct Layout {
    ImVec2 origin{};
    ImVec2 size{};
    float frame_l = 0.f, frame_t = 0.f, frame_w = 0.f;
    float gx = 0.f, gw = 0.f, gy = 0.f;
    const char* title = nullptr;
} g;

Fonts g_fonts; // at their size (the HUD)
Fonts g_menu;  // the menu's: loaded at its scaled size, drawn at px() (the same fonts at 100 %)
float g_font_scale = 1.f; // what g_menu was loaded for

// menu size: this frame's scale and the window it is applied to, and what the last frame's was (the mouse is mapped with that)
float g_scale = 1.f;
ImGuiWindow* g_menu_window = nullptr;
ImVec2 g_last_origin{};
float g_last_scale = 1.f;
int g_regions_frame = -10;
ImVector<ImRect> g_regions; // the scaled menu and its popups on screen, last frame
bool g_mouse_remapped = false;
ImVec2 g_real_mouse{}; // where the mouse really is on screen, when it was mapped

float wanted_scale() {
    const int v = cfg::get().menu_scale;
    return static_cast<float>(v < 100 ? 100 : (v > 200 ? 200 : v)) / 100.f;
}

ImVec2 to_screen(ImVec2 p, ImVec2 o, float k) { return ImVec2(o.x + (p.x - o.x) * k, o.y + (p.y - o.y) * k); }

bool owned_by_menu(const ImGuiWindow* w) {
    for (const ImGuiWindow* p = w; p; p = p->ParentWindow)
        if (p == g_menu_window)
            return true;
    return false;
}

// The screen in the menu's layout (what is on screen once the menu is scaled): where its popups may go.
ImRect screen_in_layout() {
    const ImVec2 s = ImGui::GetIO().DisplaySize, o = g.origin;
    const float k = g_scale;
    return ImRect(ImVec2(o.x - o.x / k, o.y - o.y / k), ImVec2(o.x + (s.x - o.x) / k, o.y + (s.y - o.y) / k));
}
int g_accent[3] = {205, 205, 205};
int* g_capturing = nullptr;

// dim_begin / dim_end: where each open dim scope started (window screen y) and whether it dims
constexpr int kMaxDim = 6;
struct DimMark {
    float y0 = 0.f;
    bool on = false;
};
DimMark g_dims[kMaxDim];
int g_dim_depth = 0;

// ---- search (skin.hpp) ---------------------------------------------------------------------------------------------------------
char g_query[64] = "";
char g_last_query[64] = "";
bool g_search = false;           // the results are being drawn (between search_begin and search_end)
char g_words[8][32] = {};        // the query's words, lowercased
int g_nwords = 0;
const char* g_area = "";         // the page being drawn
int g_area_nav = -1;
float g_cols[3] = {};            // the bottom of each results column (window-relative, before the scroll)
int g_col = 0;
float g_scroll = 0.f;
bool g_group_all = false;        // the box's own name (with its page's) matches: every row of it shows
int g_group_rows = 0;            // rows of the box shown
char g_group_hay[128] = "";      // the page and box names, lowercased
char g_group_title[128] = "";    // "page / box"
int g_nav_clicked = -1;
bool g_any_shown = false;
bool g_wheel_used = false;       // a list took the wheel this frame
int g_follow = -1;               // a row matched at this dim depth: the rows nested deeper (its options) show with it

// A label in lower case, in one of a few rotating buffers (drawing only: ids keep the label as given).
const char* lc(const char* s) {
    static char bufs[8][160];
    static int at = 0;
    char* b = bufs[at++ & 7];
    size_t i = 0;
    for (; s && s[i] && i + 1 < sizeof(bufs[0]); ++i)
        b[i] = static_cast<char>(s[i] >= 'A' && s[i] <= 'Z' ? s[i] - 'A' + 'a' : s[i]);
    b[i] = 0;
    return b;
}

// ---- motion: short eases kept per widget in the window's state storage (nothing moves on the first frame a widget is drawn) --------
float sat(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }
float ease_out(float p) {
    p = 1.f - sat(p);
    return 1.f - p * p * p;
}

ImGuiID anim_id(ImGuiID id, int salt) { return ImHashData(&salt, sizeof(salt), id); }

// A value easing towards `target` (most of the way in about 1 / `speed` seconds).
float anim(ImGuiID id, float target, float speed = 16.f) {
    float* v = ImGui::GetStateStorage()->GetFloatRef(id, target);
    const float dt = std::fmin(ImGui::GetIO().DeltaTime, 0.1f);
    *v += (target - *v) * (1.f - std::exp(-speed * dt));
    if (std::fabs(target - *v) < 0.002f)
        *v = target;
    return *v;
}

ImU32 lerp_col(ImU32 a, ImU32 b, float t) {
    const auto ch = [&](int s) {
        const float x = static_cast<float>((a >> s) & 0xFF), y = static_cast<float>((b >> s) & 0xFF);
        return static_cast<ImU32>(x + (y - x) * t + 0.5f) << s;
    };
    return ch(0) | ch(8) | ch(16) | ch(24);
}

// Vertices `v0` ... the end of the window's draw list: their alpha times `alpha`, moved down by `dy`.
void fade_vertices(ImDrawList* dl, int v0, float alpha, float dy) {
    for (int i = v0; i < dl->VtxBuffer.Size; ++i) {
        ImDrawVert& v = dl->VtxBuffer[i];
        v.pos.y += dy;
        const ImU32 a = static_cast<ImU32>(static_cast<float>(v.col >> IM_COL32_A_SHIFT) * alpha + 0.5f);
        v.col = (v.col & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
    }
}

// The page's content: where it starts in the window's draw list and when the page last changed (it fades in after a change).
int g_content_v0 = 0;
double g_page_at = -10.0;

void lower_into(char* out, size_t n, const char* s) {
    size_t i = 0;
    for (; s && s[i] && i + 1 < n; ++i)
        out[i] = static_cast<char>(s[i] >= 'A' && s[i] <= 'Z' ? s[i] - 'A' + 'a' : s[i]);
    out[i] = 0;
}

bool all_words_in(const char* hay) {
    for (int i = 0; i < g_nwords; ++i)
        if (!std::strstr(hay, g_words[i]))
            return false;
    return true;
}

// A row with a name of its own: always outside a search; in one, when its box shows whole or its words (with the page's and the box's
// names) have all of the query's.
bool show(const char* label) {
    if (!g_search)
        return true;
    bool on = g_group_all;
    if (g_follow >= 0 && g_dim_depth <= g_follow)
        g_follow = -1; // out of the options of the row that matched
    if (!on && g_follow >= 0)
        on = true;
    if (!on && label && *label) {
        char row[96], hay[256];
        lower_into(row, sizeof(row), label);
        snprintf(hay, sizeof(hay), "%s %s", g_group_hay, row);
        on = all_words_in(hay);
        if (on)
            g_follow = g_dim_depth; // its options (greyed under it) come with it
    }
    if (on)
        ++g_group_rows;
    return on;
}

// A row without a name (a text, a gap): in a box that shows whole, or among the options of a row that matched.
bool show_plain() {
    if (!g_search)
        return true;
    if (g_follow >= 0 && g_dim_depth <= g_follow)
        g_follow = -1;
    const bool on = g_group_all || g_follow >= 0;
    if (on)
        ++g_group_rows;
    return on;
}

const struct {
    const char* name;
    int r, gr, b;
} kAccents[] = {
    {"classic", 205, 205, 205}, {"red", 215, 55, 55},   {"orange", 235, 140, 40}, {"yellow", 225, 200, 60}, {"green", 110, 200, 70},
    {"cyan", 60, 190, 200},     {"blue", 70, 130, 235}, {"purple", 160, 95, 225}, {"pink", 230, 90, 170},
};

bool font_exists(const char* file) {
    char path[MAX_PATH] = {};
    GetWindowsDirectoryA(path, MAX_PATH);
    strcat_s(path, "\\Fonts\\");
    strcat_s(path, file);
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

// The look's font: Cascadia Mono (Windows 11 / Windows Terminal), else Consolas, else Tahoma.
const char* mono_file() {
    static const char* const files[] = {"CascadiaMono.ttf", "consola.ttf"};
    for (const char* f : files)
        if (font_exists(f))
            return f;
    return "tahoma.ttf";
}

ImFont* load_font(ImGuiIO& io, const char* file, float size, int oversample) {
    char path[MAX_PATH] = {};
    GetWindowsDirectoryA(path, MAX_PATH);
    strcat_s(path, "\\Fonts\\");
    strcat_s(path, file);

    ImFontConfig cfg;
    cfg.OversampleH = oversample;
    cfg.OversampleV = 1;
    cfg.PixelSnapH = true;
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
        if (ImFont* f = io.Fonts->AddFontFromFileTTF(path, size, &cfg))
            return f;
    }
    ImFontConfig fb;
    fb.SizePixels = size;
    return io.Fonts->AddFontDefault(&fb);
}

float font_px(const ImFont* f) { return f->FontSize * f->Scale; } // a menu font is loaded big and drawn at its 100 % size

float text_w(ImFont* f, const char* s) { return f->CalcTextSizeA(font_px(f), FLT_MAX, 0.f, s).x; }

void draw_text(ImDrawList* dl, ImFont* f, ImVec2 pos, ImU32 col, const char* s) { dl->AddText(f, font_px(f), pos, col, s); }

// The look has no shadows: flat text on the flat panels.
void draw_text_shadow(ImDrawList* dl, ImFont* f, ImVec2 pos, ImU32 col, const char* s) { dl->AddText(f, font_px(f), pos, col, s); }

// Reserves a full-width row in the current group.
ImRect take(float h) {
    const ImRect bb(ImVec2(g.gx, g.gy), ImVec2(g.gx + g.gw, g.gy + h));
    ImGui::SetCursorScreenPos(bb.Min);
    ImGui::ItemSize(bb.GetSize());
    g.gy += h + kGap;
    return bb;
}

// `on` / `hov`: 0 ... 1, eased.
void draw_box(ImDrawList* dl, ImVec2 p, float on, float hov) {
    const ImVec2 q(p.x + 10.f, p.y + 10.f);
    dl->AddRectFilled(p, q, grey(32 + static_cast<int>(12.f * hov)), 2.5f);
    if (on > 0.01f) {
        const float h = 5.f * (0.5f + 0.5f * on);
        const ImVec2 c(p.x + 5.f, p.y + 5.f);
        dl->AddRectFilled(ImVec2(c.x - h, c.y - h), ImVec2(c.x + h, c.y + h), accent(sat(on * 1.4f)), 2.5f);
    }
}

// A checkbox row: the box and the label, the label `off_col` when off (brighter under the mouse) and `on_col` when on, eased between.
void draw_check_row(ImDrawList* dl, const ImRect& bb, ImGuiID id, bool on, bool hov, const char* label, ImU32 on_col, ImU32 off_col) {
    const float t = anim(anim_id(id, 1), on ? 1.f : 0.f, 18.f);
    const float h = anim(anim_id(id, 2), hov ? 1.f : 0.f, 20.f);
    draw_box(dl, ImVec2(bb.Min.x + 1.f, bb.Min.y + (kRow - 10.f) * 0.5f), t, h);
    ImFont* f = g_menu.regular;
    const ImU32 col = lerp_col(lerp_col(off_col, grey(168), h), on_col, t);
    draw_text(dl, f, ImVec2(bb.Min.x + 18.f, bb.Min.y + (kRow - font_px(f)) * 0.5f - 1.f), col, lc(label));
}

const char* mode_name(int m) {
    switch (m) {
    case 1: return "hold";
    case 2: return "toggle";
    default: return "always";
    }
}

// Right-aligned key tag; returns true when it was clicked this frame (left or right button).
bool key_tag(const ImRect& bb, int* key, const char* tag, bool* right_click) {
    const ImGuiID id = ImGui::GetID(key);
    bool pressed = false;
    *right_click = false;
    if (ImGui::ItemAdd(bb, id)) {
        bool hov = false, held = false;
        pressed = ImGui::ButtonBehavior(bb, id, &hov, &held, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        if (pressed && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
            *right_click = true;

        const bool capturing = g_capturing == key;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImFont* f = g_menu.small;
        const float y = bb.Min.y + (kRow - font_px(f)) * 0.5f;
        const char* close = std::strchr(tag, ']');
        if (capturing || *key == 0 || !close || !close[1]) {
            draw_text(dl, f, ImVec2(bb.Max.x - text_w(f, tag), y), capturing ? accent() : grey(hov ? 190 : 92), tag);
        } else {
            // "[hold]" dim, then the key
            const std::string mode(tag, close + 1);
            const float w = text_w(f, tag);
            draw_text(dl, f, ImVec2(bb.Max.x - w, y), grey(hov ? 170 : kTextDim), mode.c_str());
            draw_text(dl, f, ImVec2(bb.Max.x - w + text_w(f, mode.c_str()), y), grey(hov ? 245 : 200), close + 1);
        }
    }
    return pressed;
}

// `toggled` < 0: not a toggle-able bind; otherwise the current on/off state, shown for toggle mode so it is never a mystery.
// "[hold] mouse4": the mode in brackets, then the key (in lower case).
void format_tag(char* out, size_t n, int key, const int* mode, bool capturing, int toggled = -1) {
    if (capturing)
        snprintf(out, n, "[press a key]");
    else if (key == 0)
        snprintf(out, n, "[none]");
    else if (mode && *mode == 2 && toggled >= 0)
        snprintf(out, n, "[toggle %s] %s", toggled ? "on" : "off", lc(input::key_name(key)));
    else if (mode)
        snprintf(out, n, "[%s] %s", mode_name(*mode), lc(input::key_name(key)));
    else
        snprintf(out, n, "[key] %s", lc(input::key_name(key)));
}

// Starts/finishes a key capture for `key`. Returns true when the key changed.
bool handle_capture(int* key, bool started) {
    if (started) {
        g_capturing = key;
        input::capture_begin();
        return false;
    }
    if (g_capturing != key)
        return false;
    const int k = input::capture_poll();
    if (k == 0)
        return false;
    *key = (k == -1) ? 0 : k;
    g_capturing = nullptr;
    return true;
}

bool slider_core(const char* label, void* v, bool is_int, float lo, float hi, const char* fmt, float step) {
    if (!show(label))
        return false;
    const ImRect bb = take(30.f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cur = is_int ? static_cast<float>(*static_cast<int*>(v)) : *static_cast<float*>(v);
    float val = cur;

    // label (left) and value (right)
    ImFont* rf = g_menu.regular;
    draw_text(dl, rf, ImVec2(bb.Min.x, bb.Min.y - 1.f), grey(kTextMid), lc(label));
    char buf[48];
    if (is_int)
        snprintf(buf, sizeof(buf), fmt, static_cast<int>(std::lround(cur)));
    else
        snprintf(buf, sizeof(buf), fmt, cur);
    draw_text(dl, g_menu.bold, ImVec2(bb.Max.x - text_w(g_menu.bold, buf), bb.Min.y - 1.f), grey(kTextC), buf);

    // [-] bar [+]: the bar a thin line, the part up to the value lit
    const float by0 = bb.Min.y + 18.f, by1 = by0 + 6.f;
    const ImRect minus(ImVec2(bb.Min.x, by0 - 3.f), ImVec2(bb.Min.x + 12.f, by1 + 3.f));
    const ImRect plus(ImVec2(bb.Max.x - 12.f, by0 - 3.f), ImVec2(bb.Max.x, by1 + 3.f));
    const ImRect bar(ImVec2(bb.Min.x + 15.f, by0), ImVec2(bb.Max.x - 15.f, by1));
    const float unit = step > 0.f ? step : (is_int ? 1.f : (hi - lo) / 100.f);

    ImGui::PushID(v);
    const ImGuiID id_bar = ImGui::GetID("bar"), id_m = ImGui::GetID("minus"), id_p = ImGui::GetID("plus");
    ImGui::PopID();

    bool hov_m = false, hov_p = false, hov_b = false, held_b = false, held = false;
    if (ImGui::ItemAdd(minus, id_m) && ImGui::ButtonBehavior(minus, id_m, &hov_m, &held, ImGuiButtonFlags_PressedOnClick | ImGuiButtonFlags_Repeat))
        val -= unit;
    if (ImGui::ItemAdd(plus, id_p) && ImGui::ButtonBehavior(plus, id_p, &hov_p, &held, ImGuiButtonFlags_PressedOnClick | ImGuiButtonFlags_Repeat))
        val += unit;
    const ImRect bar_hit(ImVec2(bar.Min.x, bar.Min.y - 3.f), ImVec2(bar.Max.x, bar.Max.y + 3.f));
    if (ImGui::ItemAdd(bar_hit, id_bar)) {
        ImGui::ButtonBehavior(bar_hit, id_bar, &hov_b, &held_b, ImGuiButtonFlags_PressedOnClick);
        if (held_b) {
            const float t = std::fmin(std::fmax((ImGui::GetIO().MousePos.x - bar.Min.x) / bar.GetWidth(), 0.f), 1.f);
            val = lo + t * (hi - lo);
            if (is_int)
                val = std::round(val);
            else if (step > 0.f)
                val = lo + std::round((val - lo) / step) * step;
        }
    }
    val = std::fmin(std::fmax(val, lo), hi);

    // draw (the fill eases to the value, it follows the mouse at once while dragged)
    const float target = (hi > lo) ? (val - lo) / (hi - lo) : 0.f;
    const ImGuiID fill_id = anim_id(id_bar, 3);
    if (held_b)
        ImGui::GetStateStorage()->SetFloat(fill_id, target);
    const float t = anim(fill_id, target, 20.f);
    const float knob = anim(anim_id(id_bar, 4), (hov_b || held_b) ? 1.f : 0.f, 22.f);
    const float ly0 = by0 + 1.5f, ly1 = by1 - 1.5f;
    dl->AddRectFilled(ImVec2(bar.Min.x, ly0), ImVec2(bar.Max.x, ly1), grey(36), 1.5f);
    if (t > 0.f)
        dl->AddRectFilled(ImVec2(bar.Min.x, ly0), ImVec2(bar.Min.x + bar.GetWidth() * t, ly1), accent(), 1.5f);
    if (knob > 0.05f)
        dl->AddCircleFilled(ImVec2(bar.Min.x + bar.GetWidth() * t, (ly0 + ly1) * 0.5f), 4.f * knob, grey(kTextHi, static_cast<int>(255.f * knob)), 16);
    const float gy = by0 + 3.f - font_px(g_menu.regular) * 0.5f - 1.f;
    draw_text(dl, g_menu.regular, ImVec2(minus.Min.x + 2.f, gy), grey(hov_m ? 235 : 92), "-");
    draw_text(dl, g_menu.regular, ImVec2(plus.Min.x + 2.f, gy), grey(hov_p ? 235 : 92), "+");

    const bool changed = val != cur;
    if (changed) {
        if (is_int)
            *static_cast<int*>(v) = static_cast<int>(std::lround(val));
        else
            *static_cast<float*>(v) = val;
    }
    return changed;
}

} // namespace

Fonts& fonts() { return g_fonts; }
Fonts& menu_fonts() { return g_menu; }

ImU32 grey(int v, int alpha) { return IM_COL32(v, v, v, alpha); }

void draw_panel(ImDrawList* dl, ImVec2 p0, ImVec2 p1, int bg_alpha) { dl->AddRectFilled(p0, p1, grey(kPanelBg, bg_alpha), kRound); }

void draw_rule(ImDrawList* dl, float x0, float x1, float y) { dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + 1.f), grey(kRuleC)); }

void text_shadow(ImDrawList* dl, ImFont* f, ImVec2 pos, ImU32 color, const char* text) { draw_text_shadow(dl, f, pos, color, text); }

const char* const kAccentNames[] = {"classic", "red", "orange", "yellow", "green", "cyan", "blue", "purple", "pink"};
const int kAccentCount = static_cast<int>(sizeof(kAccentNames) / sizeof(kAccentNames[0]));

bool g_accent_override = false;
int g_accent_custom[3] = {255, 255, 255};

void set_accent_override(bool on, int r, int g, int b) {
    g_accent_override = on;
    g_accent_custom[0] = std::clamp(r, 0, 255);
    g_accent_custom[1] = std::clamp(g, 0, 255);
    g_accent_custom[2] = std::clamp(b, 0, 255);
}

void set_accent(int index) {
    if (g_accent_override) {
        g_accent[0] = g_accent_custom[0];
        g_accent[1] = g_accent_custom[1];
        g_accent[2] = g_accent_custom[2];
        return;
    }
    if (index < 0 || index >= kAccentCount)
        index = 0;
    g_accent[0] = kAccents[index].r;
    g_accent[1] = kAccents[index].gr;
    g_accent[2] = kAccents[index].b;
}

ImU32 accent(float alpha, float scale) {
    const auto c = [&](int v) { return static_cast<int>(std::fmin(255.f, static_cast<float>(v) * scale)); };
    return IM_COL32(c(g_accent[0]), c(g_accent[1]), c(g_accent[2]), static_cast<int>(255.f * alpha));
}

void init_fonts() {
    ImGuiIO& io = ImGui::GetIO();
    // the look's monospaced font; "bold" is the same font (on / off is told by brightness, not weight)
    const char* mono = mono_file();
    g_fonts.regular = load_font(io, mono, 13.f, 1); // first font loaded = ImGui's default font
    g_fonts.bold = g_fonts.regular;
    g_fonts.small = load_font(io, mono, 11.f, 1);
    g_fonts.big = load_font(io, "tahomabd.ttf", 26.f, 2);
    g_fonts.verdana = load_font(io, "verdana.ttf", 32.f, 2);
    g_fonts.verdana_bold = load_font(io, "verdanab.ttf", 32.f, 2);
    {
        // the ESP's weapon icons (celerity's icon font, kept in the DLL)
        ImFontConfig fc;
        fc.FontDataOwnedByAtlas = false;
        fc.OversampleH = fc.OversampleV = 1;
        fc.PixelSnapH = true;
        static const ImWchar ranges[] = {0xE000, 0xE204, 0};
        g_fonts.weapon_icons = io.Fonts->AddFontFromMemoryTTF(obs_icons::font_data, obs_icons::font_size, 14.f, &fc, ranges);
    }
    // The menu's fonts: the same at 100 %; bigger, loaded at the menu's size and drawn at their 100 % size (Scale), otherwise.
    g_font_scale = wanted_scale();
    g_menu = g_fonts;
    if (g_font_scale > 1.001f) {
        const float k = g_font_scale;
        g_menu.regular = load_font(io, mono, 13.f * k, 1);
        g_menu.bold = g_menu.regular;
        g_menu.small = load_font(io, mono, 11.f * k, 1);
        for (ImFont* f : {g_menu.regular, g_menu.small})
            f->Scale = 1.f / k;
    }
    // The bundled ImGui's titled-child code reads this table; keep it valid even though this skin never uses those paths.
    g_render.m_fonts[font_name_verdana_bd_11] = g_fonts.bold;
    g_render.m_fonts[font_name_icon_13] = g_fonts.regular;
}

bool fonts_dirty() { return std::fabs(wanted_scale() - g_font_scale) > 0.001f; }

void rebuild_fonts() {
    ImGui::GetIO().Fonts->Clear();
    g_fonts = {};
    g_menu = {};
    init_fonts();
}

float menu_scale() { return g_scale; }

float px(const ImFont* f) { return font_px(f); }

void remap_mouse_events() {
    ImGuiContext& gc = *GImGui;
    g_mouse_remapped = false;
    if (gc.FrameCount - g_regions_frame > 1 || g_last_scale == 1.f) // the menu was not drawn last frame, or not scaled
        return;
    const float k = g_last_scale;
    // Dragging the menu: ImGui puts the window at the mouse minus the point it was grabbed by (in the layout), so the mouse goes
    // where that keeps the grabbed point under the real one, wherever the mouse is (a quick drag leaves the menu behind).
    const bool moving = gc.MovingWindow && owned_by_menu(gc.MovingWindow);
    const auto map = [&](float& x, float& y) {
        if (x <= -FLT_MAX || y <= -FLT_MAX) // no mouse
            return false;
        const ImVec2 p(x, y);
        bool inside = moving;
        for (const ImRect& r : g_regions)
            inside |= r.Contains(p);
        g_mouse_remapped = inside;
        if (!inside)
            return false;
        g_real_mouse = p;
        if (moving) {
            x = p.x - gc.ActiveIdClickOffset.x * (k - 1.f);
            y = p.y - gc.ActiveIdClickOffset.y * (k - 1.f);
        } else {
            x = g_last_origin.x + (p.x - g_last_origin.x) / k;
            y = g_last_origin.y + (p.y - g_last_origin.y) / k;
        }
        return true;
    };
    // The game's way: this build's Win32 backend writes the mouse position straight into io.MousePos, every frame (in its NewFrame,
    // just before this), and queues no event for it.
    map(gc.IO.MousePos.x, gc.IO.MousePos.y);
    // Queued positions (newer backends, the preview). AddedByTestEngine is never read in this ImGui build: it marks an event already
    // mapped, which stays queued when ImGui spreads a frame's events over the next frames.
    for (ImGuiInputEvent& e : gc.InputEventsQueue)
        if (e.Type == ImGuiInputEventType_MousePos && !e.AddedByTestEngine && map(e.MousePos.PosX, e.MousePos.PosY))
            e.AddedByTestEngine = true;
}

ImVec2 screen_mouse() { return g_mouse_remapped ? g_real_mouse : ImGui::GetIO().MousePos; }

void apply_style() {
    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    s.WindowRounding = s.PopupRounding = s.ChildRounding = kRound;
    s.FrameRounding = s.GrabRounding = s.ScrollbarRounding = s.TabRounding = kRoundSmall;
    s.WindowBorderSize = 1.f;
    s.PopupBorderSize = 1.f;
    const auto g8 = [](int v, float a = 1.f) { return ImVec4(static_cast<float>(v) / 255.f, static_cast<float>(v) / 255.f, static_cast<float>(v) / 255.f, a); };
    s.Colors[ImGuiCol_Text] = g8(kTextC);
    s.Colors[ImGuiCol_PopupBg] = g8(16, 0.99f);
    s.Colors[ImGuiCol_Border] = g8(kEdgeC);
    s.Colors[ImGuiCol_WindowBg] = g8(kWinBg, 0.98f);
    s.Colors[ImGuiCol_FrameBg] = g8(kField);
    s.Colors[ImGuiCol_FrameBgHovered] = g8(kFieldHov);
    s.Colors[ImGuiCol_FrameBgActive] = g8(kFieldHov);
    s.Colors[ImGuiCol_TextSelectedBg] = ImVec4(1.f, 1.f, 1.f, 0.18f);
    s.Colors[ImGuiCol_Accent] = ImVec4(0.8f, 0.8f, 0.8f, 1.f);
}

bool input_box(const ImRect& box, char* buf, size_t capacity, const char* id_name);

// ---- window --------------------------------------------------------------------------------------------------------------
bool begin_window(const char* id, const char* title, ImVec2 size, bool* open) {
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2(80.f, 40.f), ImGuiCond_FirstUseEver);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.f, 0.f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground;
    if (!ImGui::Begin(id, nullptr, flags))
        return false;

    g.origin = ImGui::GetWindowPos();
    g.size = ImGui::GetWindowSize();
    g_dim_depth = 0;
    g_scale = wanted_scale();
    g_menu_window = ImGui::GetCurrentWindow();
    ImGui::GetWindowDrawList()->_FringeScale = 1.f / g_scale; // anti-aliased edges stay 1 px wide once scaled
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = g.origin, p1(g.origin.x + g.size.x, g.origin.y + g.size.y);

    dl->AddRectFilled(p0, p1, grey(kWinBg, 250), 6.f);
    dl->AddRect(p0, p1, grey(26), 6.f);

    // the title (left) and the rule under the header
    ImFont* b = g_menu.bold;
    draw_text(dl, b, ImVec2(p0.x + 14.f, p0.y + 12.f), grey(kTextC), lc(title));
    draw_rule(dl, p0.x + 10.f, p1.x - 10.f, p0.y + 34.f);

    // the search field (left, after the title: the buddy walks the right half of the title bar), with a cross that empties it
    {
        const float sx = std::floor(p0.x + 14.f + text_w(b, lc(title)) + 18.f);
        const ImRect sb(ImVec2(sx, p0.y + 8.f), ImVec2(sx + 180.f, p0.y + 26.f));
        ImGui::PushID("##search");
        input_box(sb, g_query, sizeof(g_query), "##q");
        const bool active = ImGui::GetActiveID() == ImGui::GetID("##q");
        if (active && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            g_query[0] = 0;
        if (!g_query[0] && !active)
            draw_text(dl, g_menu.regular, ImVec2(sb.Min.x + 7.f, sb.Min.y + 2.f), grey(92), "search");
        if (g_query[0]) {
            const ImRect xb(ImVec2(sb.Max.x + 3.f, sb.Min.y + 1.f), ImVec2(sb.Max.x + 18.f, sb.Max.y - 1.f));
            const ImGuiID xid = ImGui::GetID("clear");
            ImGui::SetCursorScreenPos(xb.Min);
            ImGui::ItemSize(xb.GetSize());
            if (ImGui::ItemAdd(xb, xid)) {
                bool hov = false, held = false;
                if (ImGui::ButtonBehavior(xb, xid, &hov, &held))
                    g_query[0] = 0;
                const ImU32 c = grey(hov ? 240 : 120);
                dl->AddLine(ImVec2(xb.Min.x + 4.f, xb.Min.y + 4.f), ImVec2(xb.Max.x - 4.f, xb.Max.y - 4.f), c);
                dl->AddLine(ImVec2(xb.Max.x - 4.f, xb.Min.y + 4.f), ImVec2(xb.Min.x + 4.f, xb.Max.y - 4.f), c);
            }
        }
        ImGui::PopID();
    }

    // close box
    if (open) {
        const ImRect xb(ImVec2(p1.x - 26.f, p0.y + 10.f), ImVec2(p1.x - 12.f, p0.y + 24.f));
        const ImGuiID id_x = ImGui::GetID("##close");
        ImGui::SetCursorScreenPos(xb.Min);
        ImGui::ItemSize(xb.GetSize());
        if (ImGui::ItemAdd(xb, id_x)) {
            bool hov = false, held = false;
            if (ImGui::ButtonBehavior(xb, id_x, &hov, &held))
                *open = false;
            const ImU32 c = grey(hov ? 240 : 100);
            dl->AddLine(ImVec2(xb.Min.x + 3.f, xb.Min.y + 3.f), ImVec2(xb.Max.x - 3.f, xb.Max.y - 3.f), c, 1.2f);
            dl->AddLine(ImVec2(xb.Max.x - 3.f, xb.Min.y + 3.f), ImVec2(xb.Min.x + 3.f, xb.Max.y - 3.f), c, 1.2f);
        }
    }
    g_content_v0 = dl->VtxBuffer.Size;
    return true;
}

namespace {

// The menu size: every vertex and clip rectangle the menu window and its popups drew this frame, scaled about the window's corner.
void scale_menu() {
    ImGuiContext& gc = *GImGui;
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 o = g.origin;
    const float k = g_scale;
    // the software cursor at the mouse's real place (and as big as the menu): ImGui would draw it where the mapped position is
    if (k != 1.f && io.MouseDrawCursor && gc.MouseCursor != ImGuiMouseCursor_None && ImGui::IsMousePosValid()) {
        ImGui::RenderMouseCursor(screen_mouse(), gc.Style.MouseCursorScale * k, gc.MouseCursor, IM_COL32_WHITE, IM_COL32_BLACK, IM_COL32(0, 0, 0, 48));
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    }
    g_regions.resize(0);
    ImGuiStorage* opened = &g_menu_window->StateStorage; // the menu window's: when each of its windows appeared
    const float now = static_cast<float>(ImGui::GetTime());
    for (ImGuiWindow* w : gc.Windows) {
        if (!w->Active || !owned_by_menu(w))
            continue;
        {
            const ImGuiID key = anim_id(w->ID, 9);
            if (w->Appearing)
                opened->SetFloat(key, now);
            const bool menu = w == g_menu_window;
            const float p = (now - opened->GetFloat(key, -10.f)) / (menu ? 0.2f : 0.12f);
            if (p < 1.f) {
                const float e = ease_out(p);
                fade_vertices(w->DrawList, 0, e, (1.f - e) * (menu ? 10.f : -4.f));
            }
        }
        if (k != 1.f) {
            ImDrawList* dl = w->DrawList;
            for (ImDrawVert& v : dl->VtxBuffer)
                v.pos = to_screen(v.pos, o, k);
            for (ImDrawCmd& c : dl->CmdBuffer) {
                const ImVec2 a = to_screen(ImVec2(c.ClipRect.x, c.ClipRect.y), o, k), b = to_screen(ImVec2(c.ClipRect.z, c.ClipRect.w), o, k);
                c.ClipRect = ImVec4(a.x, a.y, b.x, b.y);
            }
        }
        g_regions.push_back(ImRect(to_screen(w->Pos, o, k), to_screen(ImVec2(w->Pos.x + w->Size.x, w->Pos.y + w->Size.y), o, k)));
    }
    g_regions_frame = gc.FrameCount;
    g_last_origin = o;
    g_last_scale = k;
}

} // namespace

void end_window() {
    ImGui::End();
    ImGui::PopStyleVar(4);
    scale_menu();
}

float content_top() { return kHeadH; }
float content_bottom() { return g.size.y - kTabH - 8.f; }

bool tab_bar(const char* const* names, int count, int* current, bool* clicked) {
    if (clicked)
        *clicked = false;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float y0 = g.origin.y + g.size.y - kTabH;
    const float x0 = g.origin.x + 10.f, x1 = g.origin.x + g.size.x - 10.f;
    draw_rule(dl, x0, x1, y0);

    const float tw = (x1 - x0) / static_cast<float>(count);
    bool changed = false;
    float line_x0 = 0.f, line_x1 = 0.f, line_y = 0.f;
    bool line = false;
    for (int i = 0; i < count; ++i) {
        const ImRect bb(ImVec2(x0 + tw * static_cast<float>(i), y0 + 1.f), ImVec2(x0 + tw * static_cast<float>(i + 1), g.origin.y + g.size.y - 2.f));
        const ImGuiID id = ImGui::GetID(names[i]);
        ImGui::SetCursorScreenPos(bb.Min);
        ImGui::ItemSize(bb.GetSize());
        if (!ImGui::ItemAdd(bb, id))
            continue;
        bool hov = false, held = false;
        if (ImGui::ButtonBehavior(bb, id, &hov, &held)) {
            if (clicked)
                *clicked = true;
            if (*current != i) {
                *current = i;
                changed = true;
            }
        }
        const bool active = *current == i && !g_query[0];
        ImFont* f = g_menu.regular;
        const char* name = lc(names[i]);
        const float w = text_w(f, name);
        const float tx = bb.Min.x + (tw - w) * 0.5f, ty = bb.Min.y + (bb.GetHeight() - font_px(f)) * 0.5f - 1.f;
        const float lit = anim(anim_id(id, 6), active ? 1.f : (hov ? 0.45f : 0.f), 18.f);
        draw_text(dl, f, ImVec2(tx, ty), lerp_col(grey(kTextDim), grey(kTextHi), lit), name);
        if (active) {
            line = true;
            line_x0 = tx - g.origin.x;
            line_x1 = tx + w - g.origin.x;
            line_y = ty + font_px(f) + 3.f;
        }
    }
    if (line) { // window-relative, so moving the window does not drag it behind
        const ImGuiID lid = ImGui::GetID("##tab_line");
        const float a = anim(anim_id(lid, 0), line_x0, 14.f), b = anim(anim_id(lid, 1), line_x1, 14.f);
        dl->AddRectFilled(ImVec2(g.origin.x + a, line_y), ImVec2(g.origin.x + b, line_y + 2.f), accent(), 1.f);
    }
    return changed;
}

// ---- groups --------------------------------------------------------------------------------------------------------------
void group_begin(const char* title, float x, float y, float w) {
    if (g_search) {
        // the results: the box goes at the bottom of the shortest column, under "page / box"
        g_group_rows = 0;
        g_follow = -1;
        if (std::strcmp(g_area, title) == 0)
            snprintf(g_group_title, sizeof(g_group_title), "%s", title);
        else
            snprintf(g_group_title, sizeof(g_group_title), "%s / %s", g_area, title);
        lower_into(g_group_hay, sizeof(g_group_hay), g_group_title);
        g_group_all = all_words_in(g_group_hay);
        g_col = 0;
        for (int c = 1; c < 3; ++c)
            if (g_cols[c] < g_cols[g_col] - 0.5f)
                g_col = c;
        x = layout::kThirdX1 + static_cast<float>(g_col) * (layout::kThirdW + layout::kGroupGap);
        y = g_cols[g_col] - g_scroll;
        w = layout::kThirdW;
        title = g_group_title;
    }
    g.frame_l = g.origin.x + x;
    g.frame_t = g.origin.y + y;
    g.frame_w = w;
    g.gx = g.frame_l + kPad;
    g.gw = w - 2.f * kPad;
    g.gy = g.frame_t + kTitleH;
    g.title = title;
    // the rows go on the upper channel: the panel (its height known at group_end) is drawn under them
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
}

float group_end() {
    while (g_dim_depth > 0) // a dim scope left open would grey the next group's rows
        dim_end();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (g_search && g_group_rows == 0) { // nothing of this box matches: it is not shown
        dl->ChannelsMerge();
        return g.frame_t - g.origin.y;
    }
    const float bottom = g.gy + kPad - kGap;
    const float l = g.frame_l, r = g.frame_l + g.frame_w;

    ImFont* f = g_menu.bold;
    const char* title = lc(g.title);
    const float tw = text_w(f, title);
    const float tx = l + 10.f, ty = g.frame_t + 7.f;
    ImU32 title_col = grey(kTextC);
    if (g_search) {
        // a click on the title opens the box's page
        const ImRect tb(ImVec2(tx - 4.f, ty - 3.f), ImVec2(tx + tw + 4.f, ty + font_px(f) + 3.f));
        const ImGuiID tid = ImGui::GetID(g.title);
        ImGui::SetCursorScreenPos(tb.Min);
        ImGui::ItemSize(tb.GetSize());
        if (ImGui::ItemAdd(tb, tid)) {
            bool hov = false, held = false;
            if (ImGui::ButtonBehavior(tb, tid, &hov, &held))
                g_nav_clicked = g_area_nav;
            title_col = hov ? accent() : grey(kTextC);
        }
        g_cols[g_col] = bottom - g.origin.y + g_scroll + layout::kGroupGap;
        g_any_shown = true;
    }

    dl->ChannelsSetCurrent(0);
    dl->AddRectFilled(ImVec2(l, g.frame_t), ImVec2(r, bottom), grey(kPanelBg), kRound);
    draw_text(dl, f, ImVec2(tx, ty), title_col, title);
    draw_rule(dl, l + 8.f, r - 8.f, g.frame_t + 24.f);
    dl->ChannelsMerge();
    return bottom - g.origin.y;
}

// ---- widgets -------------------------------------------------------------------------------------------------------------
bool checkbox(const char* label, bool* v) {
    if (!show(label))
        return false;
    const ImRect bb = take(kRow);
    const ImGuiID id = ImGui::GetID(v);
    bool changed = false;
    if (ImGui::ItemAdd(bb, id)) {
        bool hov = false, held = false;
        if (ImGui::ButtonBehavior(bb, id, &hov, &held)) {
            *v = !*v;
            changed = true;
        }
        draw_check_row(ImGui::GetWindowDrawList(), bb, id, *v, hov, label, grey(kTextHi), grey(kTextDim));
    }
    return changed;
}

bool feature(const char* label, cfg::Feature& f) {
    if (!show(label))
        return false;
    char tag[48];
    format_tag(tag, sizeof(tag), f.bind.key, &f.bind.mode, g_capturing == &f.bind.key, f.bind.toggled ? 1 : 0);
    const float tw = text_w(g_menu.small, tag);

    const ImRect row = take(kRow);
    const ImRect left(row.Min, ImVec2(row.Max.x - tw - 12.f, row.Max.y));
    const ImRect tagbb(ImVec2(row.Max.x - tw - 6.f, row.Min.y), row.Max);

    bool changed = false;
    const ImGuiID id = ImGui::GetID(&f.enabled);
    if (ImGui::ItemAdd(left, id)) {
        bool hov = false, held = false;
        if (ImGui::ButtonBehavior(left, id, &hov, &held)) {
            f.enabled = !f.enabled;
            changed = true;
        }
        const ImU32 on_col = f.live ? grey(kTextHi) : IM_COL32(214, 172, 86, 255); // amber = enabled but waiting for its key
        draw_check_row(ImGui::GetWindowDrawList(), left, id, f.enabled, hov, label, on_col, grey(kTextDim));
    }

    bool right = false;
    const bool clicked = key_tag(tagbb, &f.bind.key, tag, &right);
    if (clicked && right) {
        f.bind.mode = (f.bind.mode + 1) % 3;
        f.bind.toggled = false;
    } else if (clicked) {
        handle_capture(&f.bind.key, true);
    } else if (handle_capture(&f.bind.key, false) && f.bind.key != 0 && f.bind.mode == 0) {
        // "always" ignores the key, so binding one to an always-on feature would do nothing: make it a hold bind
        f.bind.mode = 1;
    }
    return changed;
}

void key_field(const char* label, int* key) {
    if (!show(label))
        return;
    char tag[48];
    format_tag(tag, sizeof(tag), *key, nullptr, g_capturing == key);
    const float tw = text_w(g_menu.small, tag);
    const ImRect row = take(kRow);
    draw_text(ImGui::GetWindowDrawList(), g_menu.regular, ImVec2(row.Min.x + 1.f, row.Min.y - 1.f), grey(kTextMid), lc(label));
    const ImRect tagbb(ImVec2(row.Max.x - tw - 6.f, row.Min.y), row.Max);
    bool right = false;
    if (key_tag(tagbb, key, tag, &right) && !right)
        handle_capture(key, true);
    else
        handle_capture(key, false);
}

bool slider_float(const char* label, float* value, float lo, float hi, const char* fmt, float step) { return slider_core(label, value, false, lo, hi, fmt, step); }
bool slider_int(const char* label, int* value, int lo, int hi, const char* fmt) { return slider_core(label, value, true, static_cast<float>(lo), static_cast<float>(hi), fmt, 1.f); }

namespace {
constexpr int kComboRows = 14;
ImGuiID g_combo_scroll_id = 0; // the open long list and its first row shown
int g_combo_first = 0;
} // namespace

bool combo(const char* label, int* current, const char* const* items, int count) {
    if (!show(label))
        return false;
    const ImRect bb = take(34.f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    draw_text(dl, g_menu.regular, ImVec2(bb.Min.x, bb.Min.y - 1.f), grey(kTextMid), lc(label));

    const ImRect box(ImVec2(bb.Min.x, bb.Min.y + 15.f), ImVec2(bb.Max.x, bb.Min.y + 33.f));
    if (*current < 0 || *current >= count)
        *current = 0;

    ImGui::PushID(current);
    const ImGuiID id = ImGui::GetID("box");
    const ImGuiID popup_id = ImGui::GetID("popup");
    ImGui::PopID();

    // Press toggles: with the list open, the same press is a click outside it and ImGui closes it at the end of the frame.
    bool changed = false, hov = false, held = false;
    const int rows = std::min(count, kComboRows);
    if (ImGui::ItemAdd(box, id) && ImGui::ButtonBehavior(box, id, &hov, &held, ImGuiButtonFlags_PressedOnClick) && !ImGui::IsPopupOpen(popup_id, ImGuiPopupFlags_None)) {
        ImGui::OpenPopupEx(popup_id);
        g_combo_scroll_id = popup_id;
        g_combo_first = std::clamp(*current - rows / 2, 0, std::max(count - rows, 0));
    }

    {
        const float h = anim(anim_id(id, 5), hov || ImGui::IsPopupOpen(popup_id, ImGuiPopupFlags_None) ? 1.f : 0.f, 20.f);
        dl->AddRectFilled(box.Min, box.Max, lerp_col(grey(kField), grey(kFieldHov), h), kRoundSmall);
        dl->AddRect(box.Min, box.Max, lerp_col(grey(kEdgeC), grey(52), h), kRoundSmall);
    }
    dl->PushClipRect(box.Min, ImVec2(box.Max.x - 20.f, box.Max.y), true);
    draw_text(dl, g_menu.regular, ImVec2(box.Min.x + 7.f, box.Min.y + 2.f), grey(kTextC), items[*current]);
    dl->PopClipRect();
    // chevron
    const float cx = box.Max.x - 12.f, cy = box.Min.y + 8.f;
    dl->AddLine(ImVec2(cx - 3.f, cy - 1.f), ImVec2(cx, cy + 2.f), grey(140));
    dl->AddLine(ImVec2(cx, cy + 2.f), ImVec2(cx + 3.f, cy - 1.f), grey(140));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.f);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(16.f / 255.f, 16.f / 255.f, 16.f / 255.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(36.f / 255.f, 36.f / 255.f, 36.f / 255.f, 1.f));
    // below the box, or above it when the list would go past the bottom of the screen (a big menu near the bottom)
    const float list_h = static_cast<float>(rows) * 18.f + 2.f;
    const ImRect scr = screen_in_layout();
    const bool above = box.Max.y + list_h > scr.Max.y && box.Min.y - list_h >= scr.Min.y;
    ImGui::SetNextWindowPos(ImVec2(box.Min.x, above ? box.Min.y - list_h : box.Max.y));
    ImGui::SetNextWindowSize(ImVec2(box.GetWidth(), list_h));
    if (ImGui::BeginPopupEx(popup_id, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar |
                                          ImGuiWindowFlags_NoSavedSettings)) {
        ImDrawList* pdl = ImGui::GetWindowDrawList();
        pdl->_FringeScale = 1.f / g_scale;
        const ImVec2 base = ImGui::GetWindowPos();
        // a long list: the wheel over it moves the rows shown, a thin bar on the right shows where they are
        if (g_combo_scroll_id != popup_id) {
            g_combo_scroll_id = popup_id;
            g_combo_first = std::clamp(*current - rows / 2, 0, std::max(count - rows, 0));
        }
        if (count > rows) {
            if (ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel != 0.f)
                g_combo_first -= static_cast<int>(ImGui::GetIO().MouseWheel * 3.f);
            g_combo_first = std::clamp(g_combo_first, 0, count - rows);
            const float track = list_h - 2.f;
            const float knob = std::max(track * static_cast<float>(rows) / static_cast<float>(count), 12.f);
            const float ky = base.y + 1.f + (track - knob) * static_cast<float>(g_combo_first) / static_cast<float>(count - rows);
            pdl->AddRectFilled(ImVec2(base.x + box.GetWidth() - 4.f, ky), ImVec2(base.x + box.GetWidth() - 1.f, ky + knob), accent(0.8f));
        } else {
            g_combo_first = 0;
        }
        for (int row = 0; row < rows; ++row) {
            const int i = g_combo_first + row;
            const ImRect rb(ImVec2(base.x + 1.f, base.y + 1.f + 18.f * static_cast<float>(row)), ImVec2(base.x + box.GetWidth() - 5.f, base.y + 1.f + 18.f * static_cast<float>(row + 1)));
            ImGui::SetCursorScreenPos(rb.Min);
            ImGui::ItemSize(rb.GetSize());
            ImGui::PushID(i);
            const ImGuiID rid = ImGui::GetID("row");
            ImGui::PopID();
            if (!ImGui::ItemAdd(rb, rid))
                continue;
            bool rh = false, rheld = false;
            if (ImGui::ButtonBehavior(rb, rid, &rh, &rheld)) {
                *current = i;
                changed = true;
                ImGui::CloseCurrentPopup();
            }
            if (rh)
                pdl->AddRectFilled(rb.Min, rb.Max, grey(28), kRoundSmall);
            draw_text(pdl, g_menu.regular, ImVec2(rb.Min.x + 6.f, rb.Min.y + 2.f), i == *current ? grey(kTextHi) : grey(rh ? 225 : kTextMid), items[i]);
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    return changed;
}

bool multi_combo(const char* label, const char* const* items, bool* const* values, int count) {
    if (!show(label))
        return false;
    const ImRect bb = take(34.f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    draw_text(dl, g_menu.regular, ImVec2(bb.Min.x, bb.Min.y - 1.f), grey(kTextMid), lc(label));
    const ImRect box(ImVec2(bb.Min.x, bb.Min.y + 15.f), ImVec2(bb.Max.x, bb.Min.y + 33.f));

    ImGui::PushID(count > 0 ? static_cast<const void*>(values[0]) : static_cast<const void*>(values));
    const ImGuiID id = ImGui::GetID("box");
    const ImGuiID popup_id = ImGui::GetID("popup");
    ImGui::PopID();

    bool changed = false, hov = false, held = false;
    if (ImGui::ItemAdd(box, id) && ImGui::ButtonBehavior(box, id, &hov, &held, ImGuiButtonFlags_PressedOnClick) && !ImGui::IsPopupOpen(popup_id, ImGuiPopupFlags_None))
        ImGui::OpenPopupEx(popup_id);

    // the box: the ticked ones, cut to fit
    std::string shown;
    int on = 0;
    for (int i = 0; i < count; ++i)
        if (*values[i]) {
            shown += (on++ ? ", " : "") + std::string(items[i]);
        }
    if (on == 0)
        shown = "none";
    else if (on == count)
        shown = "all";
    const float room = box.GetWidth() - 28.f;
    if (g_menu.regular->CalcTextSizeA(g_menu.regular->FontSize, FLT_MAX, 0.f, shown.c_str()).x > room) {
        while (!shown.empty() && g_menu.regular->CalcTextSizeA(g_menu.regular->FontSize, FLT_MAX, 0.f, (shown + "...").c_str()).x > room)
            shown.pop_back();
        shown += "...";
    }
    {
        const float h = anim(anim_id(id, 5), hov || ImGui::IsPopupOpen(popup_id, ImGuiPopupFlags_None) ? 1.f : 0.f, 20.f);
        dl->AddRectFilled(box.Min, box.Max, lerp_col(grey(kField), grey(kFieldHov), h), kRoundSmall);
        dl->AddRect(box.Min, box.Max, lerp_col(grey(kEdgeC), grey(52), h), kRoundSmall);
    }
    draw_text(dl, g_menu.regular, ImVec2(box.Min.x + 7.f, box.Min.y + 2.f), grey(kTextC), shown.c_str());
    const float cx = box.Max.x - 12.f, cy = box.Min.y + 8.f;
    dl->AddLine(ImVec2(cx - 3.f, cy - 1.f), ImVec2(cx, cy + 2.f), grey(140));
    dl->AddLine(ImVec2(cx, cy + 2.f), ImVec2(cx + 3.f, cy - 1.f), grey(140));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.f);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(16.f / 255.f, 16.f / 255.f, 16.f / 255.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(36.f / 255.f, 36.f / 255.f, 36.f / 255.f, 1.f));
    const float list_h = static_cast<float>(count) * 18.f + 2.f;
    const ImRect scr = screen_in_layout();
    const bool above = box.Max.y + list_h > scr.Max.y && box.Min.y - list_h >= scr.Min.y;
    ImGui::SetNextWindowPos(ImVec2(box.Min.x, above ? box.Min.y - list_h : box.Max.y));
    ImGui::SetNextWindowSize(ImVec2(box.GetWidth(), list_h));
    if (ImGui::BeginPopupEx(popup_id, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar |
                                          ImGuiWindowFlags_NoSavedSettings)) {
        ImDrawList* pdl = ImGui::GetWindowDrawList();
        pdl->_FringeScale = 1.f / g_scale;
        const ImVec2 base = ImGui::GetWindowPos();
        for (int i = 0; i < count; ++i) {
            const ImRect rb(ImVec2(base.x + 1.f, base.y + 1.f + 18.f * static_cast<float>(i)), ImVec2(base.x + box.GetWidth() - 1.f, base.y + 1.f + 18.f * static_cast<float>(i + 1)));
            ImGui::SetCursorScreenPos(rb.Min);
            ImGui::ItemSize(rb.GetSize());
            const ImGuiID rid = ImGui::GetID(items[i]);
            if (!ImGui::ItemAdd(rb, rid))
                continue;
            bool rh = false, rheld = false;
            if (ImGui::ButtonBehavior(rb, rid, &rh, &rheld)) {
                *values[i] = !*values[i];
                changed = true;
            }
            if (rh)
                pdl->AddRectFilled(rb.Min, rb.Max, grey(28), kRoundSmall);
            // a small square like the checkboxes, filled when ticked
            const ImVec2 sq(rb.Min.x + 6.f, rb.Min.y + 5.f);
            pdl->AddRectFilled(sq, ImVec2(sq.x + 8.f, sq.y + 8.f), *values[i] ? accent() : grey(36), 2.f);
            draw_text(pdl, g_menu.regular, ImVec2(rb.Min.x + 20.f, rb.Min.y + 2.f), *values[i] ? grey(kTextHi) : grey(rh ? 215 : kTextMid), items[i]);
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    return changed;
}

bool button(const char* label, float width) {
    if (!show(label))
        return false;
    const ImRect row = take(20.f);
    const ImRect bb(row.Min, ImVec2(width > 0.f ? row.Min.x + width : row.Max.x, row.Max.y));
    const ImGuiID id = ImGui::GetID(label);
    bool pressed = false;
    if (ImGui::ItemAdd(bb, id)) {
        bool hov = false, held = false;
        pressed = ImGui::ButtonBehavior(bb, id, &hov, &held);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float h = anim(anim_id(id, 5), hov ? 1.f : 0.f, 20.f);
        dl->AddRectFilled(bb.Min, bb.Max, held ? grey(20) : lerp_col(grey(kField), grey(kFieldHov), h), kRoundSmall);
        dl->AddRect(bb.Min, bb.Max, lerp_col(grey(kEdgeC), grey(52), h), kRoundSmall);
        ImFont* f = g_menu.regular;
        const char* text = lc(label);
        draw_text(dl, f, ImVec2(bb.Min.x + (bb.GetWidth() - text_w(f, text)) * 0.5f, bb.Min.y + (bb.GetHeight() - font_px(f)) * 0.5f - 1.f),
                  lerp_col(grey(kTextC), grey(245), h), text);
    }
    return pressed;
}

bool icon_button(const char* label, IconFn icon, float width) {
    if (!show(label))
        return false;
    const ImRect row = take(20.f);
    const ImRect bb(row.Min, ImVec2(width > 0.f ? row.Min.x + width : row.Max.x, row.Max.y));
    const ImGuiID id = ImGui::GetID(label);
    bool pressed = false;
    if (ImGui::ItemAdd(bb, id)) {
        bool hov = false, held = false;
        pressed = ImGui::ButtonBehavior(bb, id, &hov, &held);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float h = anim(anim_id(id, 5), hov ? 1.f : 0.f, 20.f);
        const ImU32 fill = held ? grey(20) : lerp_col(grey(kField), grey(kFieldHov), h);
        dl->AddRectFilled(bb.Min, bb.Max, fill, kRoundSmall);
        dl->AddRect(bb.Min, bb.Max, lerp_col(grey(kEdgeC), grey(52), h), kRoundSmall);
        // the picture and the label, centred together
        ImFont* f = g_menu.regular;
        const char* text = lc(label);
        const float icon_w = 16.f, icon_h = 12.f, gap = 5.f;
        const float x = bb.Min.x + (bb.GetWidth() - (icon_w + gap + text_w(f, text))) * 0.5f;
        const float cy = bb.Min.y + bb.GetHeight() * 0.5f;
        if (icon)
            icon(dl, ImRect(ImVec2(x, cy - icon_h * 0.5f), ImVec2(x + icon_w, cy + icon_h * 0.5f)), fill);
        draw_text(dl, f, ImVec2(x + icon_w + gap, bb.Min.y + (bb.GetHeight() - font_px(f)) * 0.5f - 1.f), grey(hov ? 245 : kTextC), text);
    }
    return pressed;
}

int button_row(const char* const* labels, int count) {
    if (g_search) {
        // the row shows when any of its buttons' names matches (or the whole box shows)
        if (g_follow >= 0 && g_dim_depth <= g_follow)
            g_follow = -1;
        bool any = g_group_all || g_follow >= 0;
        for (int i = 0; i < count && !any; ++i) {
            char row[96], hay[256];
            lower_into(row, sizeof(row), labels[i]);
            snprintf(hay, sizeof(hay), "%s %s", g_group_hay, row);
            any = all_words_in(hay);
        }
        if (!any)
            return -1;
        ++g_group_rows;
    }
    const ImRect row = take(20.f);
    const float gap = 4.f;
    const float w = (row.GetWidth() - gap * static_cast<float>(count - 1)) / static_cast<float>(count);
    int clicked = -1;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < count; ++i) {
        const float x = row.Min.x + (w + gap) * static_cast<float>(i);
        const ImRect bb(ImVec2(x, row.Min.y), ImVec2(x + w, row.Max.y));
        const ImGuiID id = ImGui::GetID(labels[i]);
        ImGui::SetCursorScreenPos(bb.Min);
        ImGui::ItemSize(bb.GetSize());
        if (!ImGui::ItemAdd(bb, id))
            continue;
        bool hov = false, held = false;
        if (ImGui::ButtonBehavior(bb, id, &hov, &held))
            clicked = i;
        const float h = anim(anim_id(id, 5), hov ? 1.f : 0.f, 20.f);
        dl->AddRectFilled(bb.Min, bb.Max, held ? grey(20) : lerp_col(grey(kField), grey(kFieldHov), h), kRoundSmall);
        dl->AddRect(bb.Min, bb.Max, lerp_col(grey(kEdgeC), grey(52), h), kRoundSmall);
        ImFont* f = g_menu.regular;
        const char* text = lc(labels[i]);
        draw_text(dl, f, ImVec2(bb.Min.x + (w - text_w(f, text)) * 0.5f, bb.Min.y + (bb.GetHeight() - font_px(f)) * 0.5f - 1.f),
                  lerp_col(grey(kTextC), grey(245), h), text);
    }
    return clicked;
}

void text(const char* fmt, ...) {
    char buf[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (!show_plain())
        return;
    const ImRect bb = take(kRow - 1.f);
    draw_text(ImGui::GetWindowDrawList(), g_menu.regular, ImVec2(bb.Min.x, bb.Min.y - 1.f), grey(200), buf);
}

void text_colored(ImU32 color, const char* fmt, ...) {
    char buf[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (!show_plain())
        return;
    const ImRect bb = take(kRow - 1.f);
    draw_text(ImGui::GetWindowDrawList(), g_menu.regular, ImVec2(bb.Min.x, bb.Min.y - 1.f), color, buf);
}

void note(const char* t) {
    if (!show_plain())
        return;
    ImFont* f = g_menu.small;
    const float h = f->CalcTextSizeA(font_px(f), FLT_MAX, g.gw, t).y;
    const ImRect bb = take(h + 2.f);
    ImGui::GetWindowDrawList()->AddText(f, font_px(f), bb.Min, grey(105), t, nullptr, g.gw);
}

void space(float pixels) {
    if (g_search && !g_group_all && g_follow < 0)
        return;
    g.gy += pixels;
}

void dim_begin(bool when) {
    if (g_dim_depth < kMaxDim)
        g_dims[g_dim_depth] = {g.gy, when};
    ++g_dim_depth;
}

void dim_end() {
    if (g_dim_depth <= 0)
        return;
    --g_dim_depth;
    if (g_dim_depth >= kMaxDim)
        return;
    const DimMark m = g_dims[g_dim_depth];
    const float y1 = g.gy - kGap;
    if (!m.on || y1 <= m.y0)
        return;
    // the window's own background colour, translucent, over the rows: text and swatches fade towards it
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(g.gx - 6.f, m.y0 - 1.f), ImVec2(g.gx + g.gw + 6.f, y1 + 1.f), grey(kPanelBg, 160));
}

float remaining_height() { return std::fmax(content_bottom() - (g.gy - g.origin.y) - kPad + kGap, 0.f); }

// A one-line text field filling `box` (the combo's dark frame). `id_name` is the field's id under the current id stack.
// This ImGui build lays its own text fields out in a fixed column and draws their frame itself. The "merged item" mode (what its slider
// text boxes use) takes the rectangle we give it instead; the frame it draws is the same dark box as the combo's.
bool input_box(const ImRect& box, char* buf, size_t capacity, const char* id_name) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImGuiID id = ImGui::GetID(id_name);
    ImGui::PushFont(g_menu.regular);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.f, 0.f)); // the build adds (5, 2) itself: text lands 7 px in, like the combo's
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.83f, 0.83f, 0.83f, 1.f));
    ImGui::SetCursorScreenPos(box.Min);
    ImGui::SetNextItemWidth(box.GetWidth());
    ImGui::KeepAliveID(id); // merged mode skips ItemAdd, which is what normally keeps the focused field alive from frame to frame
    const bool changed = ImGui::InputTextEx(id_name, nullptr, buf, static_cast<int>(capacity), box.GetSize(), ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_MergedItem);
    const bool active = ImGui::GetActiveID() == id;
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::PopFont();
    dl->AddRect(box.Min, box.Max, active ? accent(0.85f) : grey(kEdgeC), kRoundSmall);
    return changed;
}

bool text_input(const char* label, char* buf, size_t capacity) {
    if (!show(label))
        return false;
    const ImRect bb = take(34.f);
    draw_text(ImGui::GetWindowDrawList(), g_menu.regular, ImVec2(bb.Min.x, bb.Min.y - 1.f), grey(kTextMid), lc(label));
    const ImRect box(ImVec2(bb.Min.x, bb.Min.y + 15.f), ImVec2(bb.Max.x, bb.Min.y + 33.f));
    // The ID comes from the buffer's ADDRESS: PushID(char*) would hash its text, and two empty fields would share one ID.
    ImGui::PushID(static_cast<const void*>(buf));
    const bool changed = input_box(box, buf, capacity, "##field");
    ImGui::PopID();
    return changed;
}

void picture(ImDrawList* dl, const ImRect& box, ImTextureID tex, int w, int h, ImU32 tint) {
    if (!tex) { // still loading (or none): a dim frame where it will be
        dl->AddRectFilled(box.Min, box.Max, grey(22));
        dl->AddRect(box.Min, box.Max, grey(34));
        return;
    }
    const float aspect = (w > 0 && h > 0) ? static_cast<float>(w) / static_cast<float>(h) : 4.f / 3.f;
    float iw = box.GetWidth(), ih = iw / aspect;
    if (ih > box.GetHeight()) {
        ih = box.GetHeight();
        iw = ih * aspect;
    }
    const ImVec2 p0(std::floor(box.Min.x + (box.GetWidth() - iw) * 0.5f), std::floor(box.Min.y + (box.GetHeight() - ih) * 0.5f));
    dl->AddImage(tex, p0, ImVec2(p0.x + iw, p0.y + ih), ImVec2(0.f, 0.f), ImVec2(1.f, 1.f), tint);
}

bool list(const char* id, float height, int count, int* selected, ListFill fill, void* user, bool* double_clicked, float row_h) {
    const float kRowH = std::fmax(row_h, 16.f);
    constexpr float kBar = 8.f;
    if (double_clicked)
        *double_clicked = false;
    if (!show(id))
        return false;
    const ImRect bb = take(height);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImGuiID sid = ImGui::GetID(id);
    ImGuiStorage* store = ImGui::GetStateStorage();

    const float view = bb.GetHeight() - 2.f;
    const float content = static_cast<float>(count) * kRowH;
    const float max_scroll = std::fmax(content - view, 0.f);
    float scroll = store->GetFloat(sid, 0.f);

    ImGui::PushID(sid);
    const bool inside = ImGui::IsMouseHoveringRect(bb.Min, bb.Max);
    if (inside && ImGui::GetIO().MouseWheel != 0.f) {
        scroll -= ImGui::GetIO().MouseWheel * kRowH * 3.f;
        g_wheel_used = true;
    }

    // scroll bar: a thin track on the right with a draggable thumb
    const bool bar_needed = max_scroll > 0.f;
    const ImRect track(ImVec2(bb.Max.x - kBar - 1.f, bb.Min.y + 1.f), ImVec2(bb.Max.x - 1.f, bb.Max.y - 1.f));
    if (bar_needed) {
        const float thumb_h = std::fmax(track.GetHeight() * view / content, 16.f);
        const float travel = track.GetHeight() - thumb_h;
        const ImGuiID tid = ImGui::GetID("thumb");
        bool th = false, tdown = false;
        if (ImGui::ItemAdd(track, tid)) {
            ImGui::ButtonBehavior(track, tid, &th, &tdown, ImGuiButtonFlags_PressedOnClick);
            if (tdown && travel > 0.f) {
                const float t = std::fmin(std::fmax((ImGui::GetIO().MousePos.y - track.Min.y - thumb_h * 0.5f) / travel, 0.f), 1.f);
                scroll = t * max_scroll;
            }
        }
        scroll = std::fmin(std::fmax(scroll, 0.f), max_scroll);
        const float ty = track.Min.y + (max_scroll > 0.f ? travel * scroll / max_scroll : 0.f);
        dl->AddRectFilled(ImVec2(track.Min.x + 2.f, ty), ImVec2(track.Max.x - 2.f, ty + thumb_h), tdown ? accent(0.9f) : grey(th ? 96 : 62), 2.f);
    }
    scroll = std::fmin(std::fmax(scroll, 0.f), max_scroll);
    store->SetFloat(sid, scroll);

    dl->AddRectFilled(bb.Min, bb.Max, grey(14), kRoundSmall);
    dl->AddRect(bb.Min, bb.Max, grey(28), kRoundSmall);

    const ImVec2 clip_min(bb.Min.x + 1.f, bb.Min.y + 1.f);
    const ImVec2 clip_max(bb.Max.x - 1.f - (bar_needed ? kBar : 0.f), bb.Max.y - 1.f);
    ImGui::PushClipRect(clip_min, clip_max, true);
    bool clicked = false;
    const int first = static_cast<int>(scroll / kRowH);
    const int last = std::min(count, static_cast<int>((scroll + view) / kRowH) + 1);
    for (int i = first; i < last; ++i) {
        const float y = bb.Min.y + 1.f + static_cast<float>(i) * kRowH - scroll;
        const ImRect rb(ImVec2(clip_min.x, y), ImVec2(clip_max.x, y + kRowH));
        const ImGuiID rid = ImHashData(&i, sizeof(i), sid);
        bool hov = false, held = false;
        if (ImGui::ItemAdd(rb, rid) && ImGui::ButtonBehavior(rb, rid, &hov, &held)) {
            if (*selected != i) {
                *selected = i;
                clicked = true;
            }
            if (double_clicked && ImGui::IsMouseDoubleClicked(0))
                *double_clicked = true;
        }
        const bool sel = *selected == i;
        if (sel)
            dl->AddRectFilled(rb.Min, rb.Max, accent(0.2f), kRoundSmall);
        else if (hov)
            dl->AddRectFilled(rb.Min, rb.Max, grey(24), kRoundSmall);

        ListRow row;
        fill(i, user, row);
        ImU32 col = row.color ? row.color : grey(hov ? 235 : 185);
        if (sel)
            col = grey(245);
        float tx = rb.Min.x + 6.f;
        if (row.stripe)
            dl->AddRectFilled(ImVec2(rb.Min.x, rb.Min.y + 2.f), ImVec2(rb.Min.x + 2.f, rb.Max.y - 2.f), row.stripe);
        if (row.icon && kRowH > 16.f) { // the picture slot: 4:3, the row's height less a margin
            const float ih = kRowH - 6.f, iw = std::floor(ih * 4.f / 3.f);
            const ImRect box(ImVec2(rb.Min.x + 6.f, rb.Min.y + 3.f), ImVec2(rb.Min.x + 6.f + iw, rb.Min.y + 3.f + ih));
            if (!row.picture_none)
                picture(dl, box, row.picture, row.picture_w, row.picture_h);
            tx = box.Max.x + 8.f;
        }
        ImFont* tf = sel ? g_menu.bold : g_menu.regular;
        const bool two = row.sub && *row.sub && kRowH >= 28.f;
        const float ty = two ? rb.Min.y + kRowH * 0.5f - font_px(tf) : rb.Min.y + (kRowH - font_px(tf)) * 0.5f - 1.f;
        draw_text(dl, tf, ImVec2(tx, ty), col, row.text);
        if (two)
            draw_text(dl, g_menu.small, ImVec2(tx, rb.Min.y + kRowH * 0.5f + 1.f), sel ? grey(200) : grey(120), row.sub);
        if (row.tag && *row.tag) {
            const float tw = text_w(g_menu.small, row.tag);
            draw_text(dl, g_menu.small, ImVec2(rb.Max.x - tw - 6.f, rb.Min.y + (kRowH - font_px(g_menu.small)) * 0.5f), sel ? grey(220) : grey(115), row.tag);
        }
    }
    ImGui::PopClipRect();
    ImGui::PopID();
    return clicked;
}

// ---- colour picker ---------------------------------------------------------------------------------------------------------------
// A swatch that opens a picker: a saturation / value square with a hue bar (and an opacity bar where the colour has one), a hex field,
// the old colour next to the new one, a palette of ready colours and copy / paste (the system clipboard, as "#RRGGBB[AA]").
namespace {

struct PickerState {
    const void* owner = nullptr; // the colour the open picker edits
    float h = 0.f, s = 0.f, v = 1.f;
    cfg::Rgba original{};        // what it was when the picker opened
    char hex[16] = {};
} g_pick;

constexpr float kPickW = 216.f;

float clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }
int to8(float v) { return static_cast<int>(clamp01(v) * 255.f + 0.5f); }

void hsv_of(const cfg::Rgba& c, float& h, float& s, float& v) { ImGui::ColorConvertRGBtoHSV(static_cast<float>(c.r) / 255.f, static_cast<float>(c.g) / 255.f, static_cast<float>(c.b) / 255.f, h, s, v); }

void set_rgb(cfg::Rgba* c, float h, float s, float v) {
    float r, g2, b;
    ImGui::ColorConvertHSVtoRGB(h, s, v, r, g2, b);
    c->r = to8(r);
    c->g = to8(g2);
    c->b = to8(b);
}

void format_hex(const cfg::Rgba& c, bool with_alpha, char* out, size_t n) {
    if (with_alpha)
        snprintf(out, n, "%02X%02X%02X%02X", c.r, c.g, c.b, c.a);
    else
        snprintf(out, n, "%02X%02X%02X", c.r, c.g, c.b);
}

// "RRGGBB", "RRGGBBAA", "#...", "0x...": false when it is not a colour.
bool parse_hex(const char* s, cfg::Rgba& out, bool with_alpha) {
    while (*s == ' ' || *s == '#')
        ++s;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        s += 2;
    unsigned digits[8];
    int n = 0;
    for (; *s && *s != ' ' && *s != '\n' && *s != '\r'; ++s) {
        const char ch = *s;
        unsigned d;
        if (ch >= '0' && ch <= '9')
            d = static_cast<unsigned>(ch - '0');
        else if (ch >= 'a' && ch <= 'f')
            d = static_cast<unsigned>(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F')
            d = static_cast<unsigned>(ch - 'A' + 10);
        else
            return false;
        if (n >= 8)
            return false;
        digits[n++] = d;
    }
    if (n != 6 && n != 8)
        return false;
    out.r = static_cast<int>(digits[0] * 16 + digits[1]);
    out.g = static_cast<int>(digits[2] * 16 + digits[3]);
    out.b = static_cast<int>(digits[4] * 16 + digits[5]);
    if (n == 8 && with_alpha)
        out.a = static_cast<int>(digits[6] * 16 + digits[7]);
    return true;
}

// The grey / white checks a see-through colour is shown over.
void draw_checks(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float cell) {
    dl->PushClipRect(p0, p1, true);
    for (float y = p0.y, row = 0.f; y < p1.y; y += cell, row += 1.f)
        for (float x = p0.x, col = 0.f; x < p1.x; x += cell, col += 1.f)
            dl->AddRectFilled(ImVec2(x, y), ImVec2(x + cell, y + cell), grey(static_cast<int>(row + col) % 2 ? 62 : 30));
    dl->PopClipRect();
}

// Drag handling for one bar / square: the mouse position inside `bb` as 0..1, while it is held.
bool drag_area(const ImRect& bb, ImGuiID id, float& fx, float& fy) {
    bool hov = false, held = false;
    if (!ImGui::ItemAdd(bb, id))
        return false;
    ImGui::ButtonBehavior(bb, id, &hov, &held, ImGuiButtonFlags_PressedOnClick);
    if (!held)
        return false;
    const ImVec2 m = ImGui::GetIO().MousePos;
    fx = clamp01((m.x - bb.Min.x) / bb.GetWidth());
    fy = clamp01((m.y - bb.Min.y) / bb.GetHeight());
    return true;
}

const cfg::Rgba kPalette[16] = {{255, 255, 255, 255}, {205, 205, 205, 255}, {128, 128, 128, 255}, {0, 0, 0, 255},       {255, 64, 64, 255},   {255, 140, 40, 255},
                                {255, 220, 70, 255},  {110, 220, 90, 255},  {60, 210, 210, 255},  {70, 130, 255, 255},  {170, 100, 255, 255}, {255, 110, 190, 255},
                                {173, 192, 255, 255}, {255, 171, 234, 255}, {240, 230, 170, 255}, {0, 0, 0, 0}};

// The picker's contents; `base` is the popup's top-left corner. Returns true when the colour changed.
bool picker_body(cfg::Rgba* c, bool with_alpha, ImVec2 base) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    bool changed = false;
    constexpr float pad = 8.f, hue_w = 14.f;
    const float sv_w = kPickW - pad * 2.f - hue_w - 8.f, sv_h = 106.f;
    const ImRect sv(ImVec2(base.x + pad, base.y + pad), ImVec2(base.x + pad + sv_w, base.y + pad + sv_h));
    const ImRect hue(ImVec2(sv.Max.x + 8.f, sv.Min.y), ImVec2(sv.Max.x + 8.f + hue_w, sv.Max.y));

    ImGui::PushID(static_cast<const void*>(c));

    // saturation / value
    float fx, fy;
    if (drag_area(sv, ImGui::GetID("sv"), fx, fy)) {
        g_pick.s = fx;
        g_pick.v = 1.f - fy;
        changed = true;
    }
    float hr, hg, hb;
    ImGui::ColorConvertHSVtoRGB(g_pick.h, 1.f, 1.f, hr, hg, hb);
    const ImU32 hue_col = IM_COL32(to8(hr), to8(hg), to8(hb), 255);
    dl->AddRectFilledMultiColor(sv.Min, sv.Max, IM_COL32(255, 255, 255, 255), hue_col, hue_col, IM_COL32(255, 255, 255, 255));
    dl->AddRectFilledMultiColor(sv.Min, sv.Max, IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 255), IM_COL32(0, 0, 0, 255));
    dl->AddRect(sv.Min, sv.Max, IM_COL32(0, 0, 0, 255));
    const ImVec2 cur(sv.Min.x + g_pick.s * sv_w, sv.Min.y + (1.f - g_pick.v) * sv_h);
    dl->AddCircle(cur, 4.5f, IM_COL32(0, 0, 0, 255), 14, 1.f);
    dl->AddCircle(cur, 3.5f, IM_COL32(255, 255, 255, 255), 14, 1.f);

    // hue
    if (drag_area(hue, ImGui::GetID("hue"), fx, fy)) {
        g_pick.h = fy;
        changed = true;
    }
    for (int i = 0; i < 6; ++i) {
        float r0, g0, b0, r1, g1, b1;
        ImGui::ColorConvertHSVtoRGB(static_cast<float>(i) / 6.f, 1.f, 1.f, r0, g0, b0);
        ImGui::ColorConvertHSVtoRGB(static_cast<float>(i + 1) / 6.f, 1.f, 1.f, r1, g1, b1);
        const float y0 = hue.Min.y + hue.GetHeight() * static_cast<float>(i) / 6.f, y1 = hue.Min.y + hue.GetHeight() * static_cast<float>(i + 1) / 6.f;
        const ImU32 a = IM_COL32(to8(r0), to8(g0), to8(b0), 255), b = IM_COL32(to8(r1), to8(g1), to8(b1), 255);
        dl->AddRectFilledMultiColor(ImVec2(hue.Min.x, y0), ImVec2(hue.Max.x, y1), a, a, b, b);
    }
    dl->AddRect(hue.Min, hue.Max, IM_COL32(0, 0, 0, 255));
    {
        const float my = hue.Min.y + g_pick.h * hue.GetHeight();
        dl->AddRect(ImVec2(hue.Min.x - 2.f, my - 2.5f), ImVec2(hue.Max.x + 2.f, my + 2.5f), IM_COL32(0, 0, 0, 255));
        dl->AddRect(ImVec2(hue.Min.x - 1.f, my - 1.5f), ImVec2(hue.Max.x + 1.f, my + 1.5f), IM_COL32(255, 255, 255, 255));
    }

    float y = sv.Max.y + 8.f;
    // opacity
    if (with_alpha) {
        const ImRect ab(ImVec2(base.x + pad, y), ImVec2(base.x + kPickW - pad, y + 12.f));
        if (drag_area(ab, ImGui::GetID("alpha"), fx, fy)) {
            c->a = to8(fx);
            changed = true;
        }
        draw_checks(dl, ab.Min, ab.Max, 6.f);
        const ImU32 clear = IM_COL32(c->r, c->g, c->b, 0), solid = IM_COL32(c->r, c->g, c->b, 255);
        dl->AddRectFilledMultiColor(ab.Min, ab.Max, clear, solid, solid, clear);
        dl->AddRect(ab.Min, ab.Max, IM_COL32(0, 0, 0, 255));
        const float mx = ab.Min.x + static_cast<float>(c->a) / 255.f * ab.GetWidth();
        dl->AddRect(ImVec2(mx - 2.5f, ab.Min.y - 2.f), ImVec2(mx + 2.5f, ab.Max.y + 2.f), IM_COL32(0, 0, 0, 255));
        dl->AddRect(ImVec2(mx - 1.5f, ab.Min.y - 1.f), ImVec2(mx + 1.5f, ab.Max.y + 1.f), IM_COL32(255, 255, 255, 255));
        y = ab.Max.y + 8.f;
    }
    if (changed)
        set_rgb(c, g_pick.h, g_pick.s, g_pick.v);

    // hex field, the new colour and the old one (a click on the old one puts it back)
    {
        const ImRect hex_box(ImVec2(base.x + pad, y), ImVec2(base.x + pad + 100.f, y + 18.f));
        const ImRect now_sw(ImVec2(hex_box.Max.x + 8.f, y), ImVec2(hex_box.Max.x + 8.f + 44.f, y + 18.f));
        const ImRect old_sw(ImVec2(now_sw.Max.x + 4.f, y), ImVec2(base.x + kPickW - pad, y + 18.f));
        if (ImGui::GetActiveID() != ImGui::GetID("##hex") || changed) {
            // not being typed into (or just changed by the square): show the colour as it is
            format_hex(*c, with_alpha, g_pick.hex, sizeof(g_pick.hex));
        }
        if (input_box(hex_box, g_pick.hex, sizeof(g_pick.hex), "##hex")) {
            cfg::Rgba parsed = *c;
            if (parse_hex(g_pick.hex, parsed, with_alpha)) {
                *c = parsed;
                hsv_of(*c, g_pick.h, g_pick.s, g_pick.v);
                changed = true;
            }
        }
        for (int k = 0; k < 2; ++k) {
            const ImRect& r = k == 0 ? now_sw : old_sw;
            const cfg::Rgba& col = k == 0 ? *c : g_pick.original;
            if (with_alpha)
                draw_checks(dl, r.Min, r.Max, 6.f);
            dl->AddRectFilled(r.Min, r.Max, IM_COL32(col.r, col.g, col.b, with_alpha ? col.a : 255));
            dl->AddRect(r.Min, r.Max, IM_COL32(0, 0, 0, 255));
        }
        bool hov = false, held = false;
        if (ImGui::ItemAdd(old_sw, ImGui::GetID("old")) && ImGui::ButtonBehavior(old_sw, ImGui::GetID("old"), &hov, &held)) {
            *c = g_pick.original;
            hsv_of(*c, g_pick.h, g_pick.s, g_pick.v);
            changed = true;
        }
        if (hov)
            dl->AddRect(ImVec2(old_sw.Min.x + 1.f, old_sw.Min.y + 1.f), ImVec2(old_sw.Max.x - 1.f, old_sw.Max.y - 1.f), grey(200));
        y += 18.f + 8.f;
    }

    // palette
    {
        const float gap = 4.f, cw = (kPickW - pad * 2.f - gap * 7.f) / 8.f, ch = 14.f;
        const cfg::Rgba menu_accent = {static_cast<int>((accent() >> IM_COL32_R_SHIFT) & 0xFF), static_cast<int>((accent() >> IM_COL32_G_SHIFT) & 0xFF),
                                       static_cast<int>((accent() >> IM_COL32_B_SHIFT) & 0xFF), 255};
        for (int i = 0; i < 16; ++i) {
            const int col = i % 8, row = i / 8;
            const ImRect r(ImVec2(base.x + pad + static_cast<float>(col) * (cw + gap), y + static_cast<float>(row) * (ch + gap)),
                           ImVec2(base.x + pad + static_cast<float>(col) * (cw + gap) + cw, y + static_cast<float>(row) * (ch + gap) + ch));
            const cfg::Rgba p = i == 15 ? menu_accent : kPalette[i]; // the last one is the menu's own colour
            const ImGuiID pid = ImGui::GetID(static_cast<const void*>(&kPalette[i]));
            bool hov = false, held = false;
            if (ImGui::ItemAdd(r, pid) && ImGui::ButtonBehavior(r, pid, &hov, &held)) {
                c->r = p.r;
                c->g = p.g;
                c->b = p.b;
                hsv_of(*c, g_pick.h, g_pick.s, g_pick.v);
                changed = true;
            }
            dl->AddRectFilled(r.Min, r.Max, IM_COL32(p.r, p.g, p.b, 255));
            dl->AddRect(r.Min, r.Max, IM_COL32(0, 0, 0, 255));
            if (c->r == p.r && c->g == p.g && c->b == p.b)
                dl->AddRect(ImVec2(r.Min.x + 1.f, r.Min.y + 1.f), ImVec2(r.Max.x - 1.f, r.Max.y - 1.f), IM_COL32(255, 255, 255, 255));
            else if (hov)
                dl->AddRect(ImVec2(r.Min.x + 1.f, r.Min.y + 1.f), ImVec2(r.Max.x - 1.f, r.Max.y - 1.f), grey(190));
        }
        y += 2.f * (ch + gap) + 2.f;
    }

    // copy / paste (the system clipboard)
    {
        const Layout saved = g;
        g.gx = base.x + pad;
        g.gw = kPickW - pad * 2.f;
        g.gy = y;
        static const char* actions[] = {"copy", "paste"};
        switch (button_row(actions, 2)) {
        case 0: {
            char text[16];
            format_hex(*c, with_alpha, text, sizeof(text));
            char out[20];
            snprintf(out, sizeof(out), "#%s", text);
            ImGui::SetClipboardText(out);
            break;
        }
        case 1: {
            cfg::Rgba parsed = *c;
            if (const char* clip = ImGui::GetClipboardText(); clip && parse_hex(clip, parsed, with_alpha)) {
                *c = parsed;
                hsv_of(*c, g_pick.h, g_pick.s, g_pick.v);
                changed = true;
            }
            break;
        }
        default: break;
        }
        g = saved;
    }
    ImGui::PopID();
    return changed;
}

float picker_height(bool with_alpha) { return 8.f + 106.f + 8.f + (with_alpha ? 12.f + 8.f : 0.f) + 18.f + 8.f + 2.f * 18.f + 2.f + 20.f + 8.f; }

// The swatch drawn in `sw` and the picker it opens. The swatch is checked when the colour is see-through (and the colour has opacity).
bool swatch_with_picker(const ImRect& sw, cfg::Rgba* c, bool with_alpha) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto clamp8 = [](int v) { return std::min(std::max(v, 0), 255); };
    c->r = clamp8(c->r);
    c->g = clamp8(c->g);
    c->b = clamp8(c->b);
    c->a = clamp8(c->a);

    ImGui::PushID(static_cast<const void*>(c));
    const ImGuiID id = ImGui::GetID("swatch");
    const ImGuiID popup_id = ImGui::GetID("popup");
    ImGui::PopID();

    bool hov = false, held = false;
    const bool open_now = ImGui::IsPopupOpen(popup_id, ImGuiPopupFlags_None);
    if (ImGui::ItemAdd(sw, id) && ImGui::ButtonBehavior(sw, id, &hov, &held, ImGuiButtonFlags_PressedOnClick) && !open_now) {
        g_pick.owner = c;
        g_pick.original = *c;
        hsv_of(*c, g_pick.h, g_pick.s, g_pick.v);
        format_hex(*c, with_alpha, g_pick.hex, sizeof(g_pick.hex));
        ImGui::OpenPopupEx(popup_id);
    }

    if (with_alpha && c->a < 255)
        draw_checks(dl, ImVec2(sw.Min.x + 1.f, sw.Min.y + 1.f), ImVec2(sw.Max.x - 1.f, sw.Max.y - 1.f), 5.f);
    dl->AddRectFilled(sw.Min, sw.Max, IM_COL32(c->r, c->g, c->b, with_alpha ? c->a : 255), 2.5f);
    dl->AddRect(sw.Min, sw.Max, grey(open_now ? 200 : (hov ? 110 : 44)), 2.5f);

    bool changed = false;
    const float ph = picker_height(with_alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.f);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(16.f / 255.f, 16.f / 255.f, 16.f / 255.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(36.f / 255.f, 36.f / 255.f, 36.f / 255.f, 1.f));
    const ImRect scr = screen_in_layout(); // on screen once the menu is scaled
    ImGui::SetNextWindowPos(ImVec2(std::fmax(scr.Min.x + 4.f, std::fmin(sw.Max.x - kPickW, scr.Max.x - kPickW - 4.f)),
                                   std::fmax(scr.Min.y + 4.f, std::fmin(sw.Max.y + 3.f, scr.Max.y - ph - 4.f))));
    ImGui::SetNextWindowSize(ImVec2(kPickW, ph));
    if (ImGui::BeginPopupEx(popup_id, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar |
                                          ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::GetWindowDrawList()->_FringeScale = 1.f / g_scale;
        if (g_pick.owner != c) { // opened by something else (a stray popup id): start from the colour
            g_pick.owner = c;
            g_pick.original = *c;
            hsv_of(*c, g_pick.h, g_pick.s, g_pick.v);
        }
        changed = picker_body(c, with_alpha, ImGui::GetWindowPos());
        ImGui::EndPopup();
    } else if (g_pick.owner == c) {
        g_pick.owner = nullptr;
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    return changed;
}

} // namespace

bool color_row(const char* label, cfg::Rgba* c, bool with_alpha) {
    if (!show(label))
        return false;
    const ImRect row = take(kRow);
    draw_text(ImGui::GetWindowDrawList(), g_menu.regular, ImVec2(row.Min.x + 1.f, row.Min.y - 1.f), grey(kTextMid), lc(label));
    const ImRect sw(ImVec2(row.Max.x - 40.f, row.Min.y + 2.f), ImVec2(row.Max.x, row.Max.y - 2.f));
    return swatch_with_picker(sw, c, with_alpha);
}

bool checkbox_color(const char* label, bool* v, cfg::Rgba* c, bool with_alpha) {
    if (!show(label))
        return false;
    const ImRect row = take(kRow);
    const ImRect left(row.Min, ImVec2(row.Max.x - 46.f, row.Max.y));
    const ImGuiID id = ImGui::GetID(v);
    bool changed = false;
    if (ImGui::ItemAdd(left, id)) {
        bool hov = false, held = false;
        if (ImGui::ButtonBehavior(left, id, &hov, &held)) {
            *v = !*v;
            changed = true;
        }
        draw_check_row(ImGui::GetWindowDrawList(), left, id, *v, hov, label, grey(kTextHi), grey(kTextDim));
    }
    const ImRect sw(ImVec2(row.Max.x - 40.f, row.Min.y + 2.f), ImVec2(row.Max.x, row.Max.y - 2.f));
    changed |= swatch_with_picker(sw, c, with_alpha);
    return changed;
}

// ---- accent presets ----------------------------------------------------------------------------------------------------------
ImRect reserve_row(float height) { return take(height); }

ImVec2 window_origin() { return g.origin; }

bool accent_picker(const char* label, int* index) {
    if (!show(label))
        return false;
    const ImRect head = take(kRow);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    draw_text(dl, g_menu.regular, ImVec2(head.Min.x + 1.f, head.Min.y - 1.f), grey(kTextMid), lc(label));
    const int cur = std::min(std::max(*index, 0), kAccentCount - 1);
    draw_text(dl, g_menu.regular, ImVec2(head.Max.x - text_w(g_menu.regular, kAccentNames[cur]), head.Min.y - 1.f), grey(125), kAccentNames[cur]);

    const ImRect row = take(18.f);
    const float gap = 4.f;
    const float cw = std::fmin(26.f, (row.GetWidth() - gap * static_cast<float>(kAccentCount - 1)) / static_cast<float>(kAccentCount));
    bool changed = false;
    for (int i = 0; i < kAccentCount; ++i) {
        const ImRect r(ImVec2(row.Min.x + static_cast<float>(i) * (cw + gap), row.Min.y + 1.f), ImVec2(row.Min.x + static_cast<float>(i) * (cw + gap) + cw, row.Max.y - 1.f));
        const ImGuiID id = ImGui::GetID(static_cast<const void*>(&kAccents[i]));
        bool hov = false, held = false;
        if (ImGui::ItemAdd(r, id) && ImGui::ButtonBehavior(r, id, &hov, &held) && *index != i) {
            *index = i;
            changed = true;
        }
        dl->AddRectFilled(r.Min, r.Max, IM_COL32(kAccents[i].r, kAccents[i].gr, kAccents[i].b, 255), 2.5f);
        if (*index == i)
            dl->AddRect(ImVec2(r.Min.x - 2.f, r.Min.y - 2.f), ImVec2(r.Max.x + 2.f, r.Max.y + 2.f), grey(225), 3.5f);
        else if (hov)
            dl->AddRect(ImVec2(r.Min.x - 2.f, r.Min.y - 2.f), ImVec2(r.Max.x + 2.f, r.Max.y + 2.f), grey(110), 3.5f);
    }
    return changed;
}

bool sub_tabs(const char* const* names, int count, int* current, float x, float y, float w, const bool* lit) {
    if (g_search)
        return false;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float gap = 4.f;
    const float bw = (w - gap * static_cast<float>(count - 1)) / static_cast<float>(count);
    bool changed = false;
    ImGui::PushID(static_cast<const void*>(names)); // two strips on one page may share a label ("enemies"): each strip has its own ids
    for (int i = 0; i < count; ++i) {
        const float bx = g.origin.x + x + (bw + gap) * static_cast<float>(i);
        const ImRect bb(ImVec2(bx, g.origin.y + y), ImVec2(bx + bw, g.origin.y + y + 20.f));
        const ImGuiID id = ImGui::GetID(names[i]);
        ImGui::SetCursorScreenPos(bb.Min);
        ImGui::ItemSize(bb.GetSize());
        if (!ImGui::ItemAdd(bb, id))
            continue;
        bool hov = false, held = false;
        if (ImGui::ButtonBehavior(bb, id, &hov, &held) && *current != i) {
            *current = i;
            changed = true;
        }
        const bool on = *current == i;
        const float t = anim(anim_id(id, 7), on ? 1.f : 0.f, 18.f), h = anim(anim_id(id, 8), hov ? 1.f : 0.f, 20.f);
        dl->AddRectFilled(bb.Min, bb.Max, held ? grey(20) : lerp_col(lerp_col(grey(kPanelBg), grey(26), h), grey(30), t), kRoundSmall);
        dl->AddRect(bb.Min, bb.Max, lerp_col(lerp_col(grey(30), grey(44), h), grey(30), t), kRoundSmall);
        ImFont* f = g_menu.regular;
        const char* name = lc(names[i]);
        const float tx = bb.Min.x + (bw - text_w(f, name)) * 0.5f;
        draw_text(dl, f, ImVec2(tx, bb.Min.y + (bb.GetHeight() - font_px(f)) * 0.5f - 1.f), lerp_col(lerp_col(grey(kTextDim), grey(200), h), grey(kTextHi), t), name);
        if (lit && lit[i]) { // "this part is on": the checkbox's small square, in the accent colour
            const float dx = tx - 11.f, dy = bb.Min.y + (bb.GetHeight() - 5.f) * 0.5f;
            dl->AddRectFilled(ImVec2(dx, dy), ImVec2(dx + 5.f, dy + 5.f), accent(), 1.5f);
        }
    }
    ImGui::PopID();
    if (changed)
        g_page_at = ImGui::GetTime();
    g_content_v0 = dl->VtxBuffer.Size; // what follows the strip is the page: it fades in after a change
    return changed;
}

void page_changed() { g_page_at = ImGui::GetTime(); }

void content_end() {
    const float p = static_cast<float>((ImGui::GetTime() - g_page_at) / 0.16);
    if (p >= 1.f)
        return;
    const float e = ease_out(p);
    fade_vertices(ImGui::GetWindowDrawList(), g_content_v0, e, (1.f - e) * 6.f);
}

// ---- search ----------------------------------------------------------------------------------------------------------------------
const char* search_text() { return g_query; }

void search_clear() { g_query[0] = 0; }

void search_set(const char* text) { snprintf(g_query, sizeof(g_query), "%s", text ? text : ""); }

void search_begin() {
    g_search = true;
    g_any_shown = false;
    g_nav_clicked = -1;
    g_wheel_used = false;
    for (float& c : g_cols)
        c = content_top() + 6.f;
    if (std::strcmp(g_query, g_last_query) != 0) {
        g_scroll = 0.f;
        snprintf(g_last_query, sizeof(g_last_query), "%s", g_query);
    }
    // the words, lowercased
    char q[64];
    lower_into(q, sizeof(q), g_query);
    g_nwords = 0;
    for (char* p = q; *p && g_nwords < 8;) {
        while (*p == ' ')
            ++p;
        if (!*p)
            break;
        int n = 0;
        while (*p && *p != ' ' && n < 31)
            g_words[g_nwords][n++] = *p++;
        while (*p && *p != ' ')
            ++p;
        g_words[g_nwords++][n] = 0;
    }
    ImGui::PushClipRect(ImVec2(g.origin.x + 2.f, g.origin.y + content_top()), ImVec2(g.origin.x + g.size.x - 2.f, g.origin.y + content_bottom() + 6.f), true);
}

void search_area(const char* name, int nav) {
    g_area = name;
    g_area_nav = nav;
}

int search_end() {
    ImGui::PopClipRect();
    g_search = false;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float view = content_bottom() - content_top();
    float bottom = content_top();
    for (const float c : g_cols)
        bottom = std::fmax(bottom, c);
    const float max_scroll = std::fmax(bottom - content_top() - view, 0.f);
    const ImVec2 m = ImGui::GetIO().MousePos;
    const bool over = m.x >= g.origin.x && m.x < g.origin.x + g.size.x && m.y >= g.origin.y + content_top() && m.y < g.origin.y + content_bottom() + 6.f;
    if (over && !g_wheel_used && ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel != 0.f)
        g_scroll -= ImGui::GetIO().MouseWheel * 48.f;
    g_scroll = std::fmin(std::fmax(g_scroll, 0.f), max_scroll);
    if (max_scroll > 0.f) { // where the view is in the results
        const float x = g.origin.x + g.size.x - 7.f, y0 = g.origin.y + content_top() + 2.f, h = view;
        const float knob = std::fmax(h * view / (view + max_scroll), 18.f);
        const float ky = y0 + (h - knob) * g_scroll / max_scroll;
        dl->AddRectFilled(ImVec2(x, ky), ImVec2(x + 3.f, ky + knob), grey(80), 1.5f);
    }
    if (!g_any_shown) {
        const char* none = "no results";
        ImFont* f = g_menu.bold;
        draw_text(dl, f, ImVec2(g.origin.x + (g.size.x - text_w(f, none)) * 0.5f, g.origin.y + content_top() + 40.f), grey(120), none);
    }
    return g_nav_clicked;
}

} // namespace ui::skin
