#pragma once
// The menu's skin: flat near-black panels with rounded corners (#121212), a monospaced font (Cascadia Mono, else Consolas), light grey
// text that is bright when on and grey when off, thin dark rules under the titles, labels in lower case; small rounded checkboxes, thin
// line sliders with -/+ at their ends, rounded dropdowns and a tab strip along the bottom. Everything is drawn by hand on top of a few
// ImGui primitives (ItemSize / ItemAdd / ButtonBehavior) so it does not depend on the stock widgets or the old project's titled-child
// code.
#include "../config.hpp"

#include <imgui.h>

// <Windows.h> (rpcndr.h) defines `small` as `char`, and Fonts has a member of that name: whatever came first, it is a name here.
#ifdef small
#undef small
#endif
#include <imgui_internal.h> // ImRect

#include <cstddef>

namespace ui::skin {

struct Fonts {
    ImFont* regular = nullptr; // 13 px Cascadia Mono (else Consolas)
    ImFont* bold = nullptr;    // the same font (the look has no bold)
    ImFont* small = nullptr;   // 11 px
    ImFont* big = nullptr;     // 26 px Tahoma Bold (speed readout)
    ImFont* verdana = nullptr;      // 32 px Verdana, drawn at any size (the velocity and the indicators)
    ImFont* verdana_bold = nullptr; // 32 px Verdana Bold
    ImFont* weapon_icons = nullptr; // skin.cpp still loads the icon font; nothing in the menu draws it
};
Fonts& fonts(); // at their own size: the HUD (it never scales)

// ---- menu size (settings tab, "menu size": DPI scaling) -------------------------------------------------------------------------
// The menu is laid out at 100 % as always; at the end of the frame its window's draw lists (and its popups') are scaled about the
// window's top-left corner, and while the mouse is over them it is mapped back into that layout before ImGui sees it. Its fonts
// are loaded at the scaled size, so text stays sharp: draw them at px(font), their size at 100 %.
float menu_scale();    // this frame's (1 = 100 %)
Fonts& menu_fonts();   // the menu's own fonts (the same as fonts() at 100 %)
float px(const ImFont* f);
// The size changed in the settings: before the next frame, rebuild_fonts(), then the renderer makes its font texture again.
bool fonts_dirty();
void rebuild_fonts();
// After the platform backend's NewFrame and before ImGui::NewFrame: the mouse positions over the scaled menu, into its layout
// (io.MousePos, which this build's Win32 backend writes directly, and queued position events).
void remap_mouse_events();
// Where the mouse really is on screen (io.MousePos is in the menu's layout while it is over the scaled menu): for things on screen.
ImVec2 screen_mouse();

// Loads Tahoma from the Windows font folder (the built-in font is the fallback). Must run BEFORE the renderer backend
// builds the font atlas. Also fills the legacy font table the bundled ImGui's titled-child code reads.
void init_fonts();
// Needs an ImGui context.
void apply_style();

extern const char* const kAccentNames[];
extern const int kAccentCount;
void set_accent(int index);
// A colour that wins over the preset (Lua scripts' menu.set_accent); `on` false = the preset again.
void set_accent_override(bool on, int r, int g, int b);
ImU32 accent(float alpha = 1.f, float scale = 1.f);

// ---- window ----------------------------------------------------------------------------------------------------------
// Always pair with end_window(), like ImGui::Begin / End. `title` is drawn centred at the top, `open` gets the small [x].
bool begin_window(const char* id, const char* title, ImVec2 size, bool* open);
void end_window();
// Tab strip along the bottom edge. Returns true when the selection changed; `clicked` (optional) is set when any tab was clicked.
bool tab_bar(const char* const* names, int count, int* current, bool* clicked = nullptr);

// ---- search ----------------------------------------------------------------------------------------------------------------------
// The field at the top left of the window (begin_window draws it). While it has text, the pages are drawn one after the other between
// search_begin() and search_end() instead of the tab: each row whose words match (with its page and box names) is drawn in three
// flowing columns that scroll with the wheel, a whole box when its own name matches; the rest is skipped. A click on a box's title
// opens its page: search_end() returns the `nav` given with search_area() for that page (-1 otherwise).
const char* search_text();
void search_clear();
void search_set(const char* text); // the screenshot tool
void search_begin();
void search_area(const char* name, int nav);
int search_end();
// Content area (window-relative) between the title and the tab strip.
float content_top();
float content_bottom();

// ---- groups (titled boxes) -------------------------------------------------------------------------------------------
// x / y are window-relative. group_end() returns the window-relative bottom edge so the next group can be stacked.
void group_begin(const char* title, float x, float y, float w);
float group_end();

// ---- widgets (all draw into the current group) -------------------------------------------------------------------------
bool checkbox(const char* label, bool* value);
// Checkbox + key tag ("[SPACE hold]"): left click on the tag sets the key, right click cycles always / hold / toggle.
bool feature(const char* label, cfg::Feature& f);
// A bare key field ("menu key").
void key_field(const char* label, int* key);
bool slider_float(const char* label, float* value, float lo, float hi, const char* fmt, float step = 0.f);
bool slider_int(const char* label, int* value, int lo, int hi, const char* fmt);
bool combo(const char* label, int* current, const char* const* items, int count);
// The same box with a list of switches: a click ticks one and the list stays open. The box names the ticked ones.
bool multi_combo(const char* label, const char* const* items, bool* const* values, int count);
bool button(const char* label, float width = 0.f);
// The same button with a picture before its label: `icon` draws it in the box it is given (`bg` is the button's colour there).
using IconFn = void (*)(ImDrawList* dl, const ImRect& box, ImU32 bg);
bool icon_button(const char* label, IconFn icon, float width = 0.f);
// Equal-width buttons across the group; returns the index clicked this frame or -1.
int button_row(const char* const* labels, int count);
void text(const char* fmt, ...);                      // one regular line
void text_colored(ImU32 color, const char* fmt, ...); // one regular line, given colour
void note(const char* text);                          // wrapped, dim
void space(float pixels);

// Height still free in the current group down to the bottom of the content area (use it to size a list).
float remaining_height();
// One-line text field with its label above (like a combo).
bool text_input(const char* label, char* buf, size_t capacity);
// A scrolling single-choice list; only the rows in view are asked for. Wheel scrolls it, the thin bar on the right drags.
// Returns true when a row was clicked (selection changed). `double_clicked` (optional) is set when the row was double clicked.
struct ListRow {
    const char* text = "";
    ImU32 color = 0;           // 0 = the default text colour
    const char* tag = nullptr; // dim text at the right edge
    const char* sub = nullptr; // a second, dim line under the text (rows taller than one line)
    // A picture at the left of the row (lists made with `row_h` > 16): `icon` set means the row has the slot; `picture` is the texture
    // (null = not loaded yet: a grey placeholder), `picture_w / picture_h` its size (for the aspect).
    bool icon = false;
    ImTextureID picture = nullptr;
    int picture_w = 4, picture_h = 3;
    bool picture_none = false; // it has no picture (or it cannot be read): the slot stays empty
    ImU32 stripe = 0;          // a thin colour bar at the left edge (rarity), 0 = none
};
using ListFill = void (*)(int index, void* user, ListRow& out);
bool list(const char* id, float height, int count, int* selected, ListFill fill, void* user, bool* double_clicked = nullptr, float row_h = 16.f);
// A picture fitted (aspect kept) and centred in `box`, or the grey placeholder while `picture` is null. `tint` multiplies it.
void picture(ImDrawList* dl, const ImRect& box, ImTextureID picture, int w, int h, ImU32 tint = IM_COL32_WHITE);
// A strip of equal buttons, the current one lit. Absolute (window-relative) position; not part of a group. `lit` (optional, one flag
// per button) puts a small accent square before the label of the buttons whose part is switched on, so the strip shows at a glance
// what is in use.
bool sub_tabs(const char* const* names, int count, int* current, float x, float y, float w, const bool* lit = nullptr);
// The page changed (a tab picked): what is drawn of it from the window's top (or a page strip) to content_end() fades in.
void page_changed();
void content_end();

// Greys out the rows added between dim_begin(true) and dim_end(): the options of a switch that is off. They stay usable (nothing is
// disabled), they only read as "does nothing yet". Calls nest; close every one before group_end().
void dim_begin(bool when);
void dim_end();
struct Dim {
    explicit Dim(bool when) { dim_begin(when); }
    ~Dim() { dim_end(); }
    Dim(const Dim&) = delete;
    Dim& operator=(const Dim&) = delete;
};

// "label ......... [swatch]": the swatch opens the colour picker: a saturation / value square with a hue bar, an opacity bar (with
// `with_alpha`), a hex field, the old colour beside the new one (click it to put it back), a palette and copy / paste through the
// system clipboard ("#RRGGBB[AA]"). Returns true while the colour is being changed.
bool color_row(const char* label, cfg::Rgba* color, bool with_alpha = false);
// A checkbox with its colour on the same row: "[x] label ......... [swatch]". Returns true when either changed.
bool checkbox_color(const char* label, bool* value, cfg::Rgba* color, bool with_alpha = true);
// A row of the menu's accent presets as swatches (a click picks one). `label` is shown above it with the current name.
bool accent_picker(const char* label, int* index);

// Reserves a full-width row of `height` in the current group and returns it (window coordinates), for drawing something custom.
ImRect reserve_row(float height);

// The menu window's top-left corner on screen (for drawing in the window outside the widgets).
ImVec2 window_origin();

// Palette helpers shared with the HUD / graph drawing.
ImU32 grey(int v, int alpha = 255);

// The menu's own look for boxes drawn outside the menu window (the spectator list, the keybinds, the media player): the flat
// #121212 panel with rounded corners, the thin rule under a title, and flat text (the name is older than the look: no shadow).
void draw_panel(ImDrawList* dl, ImVec2 p0, ImVec2 p1, int bg_alpha = 248);
void draw_rule(ImDrawList* dl, float x0, float x1, float y);
void text_shadow(ImDrawList* dl, ImFont* f, ImVec2 pos, ImU32 color, const char* text);

} // namespace ui::skin
