#pragma once
// Standard headers the customised ImGui code used to get indirectly from the old project's umbrella headers.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

// The bundled ImGui copy was customised for an earlier project and still references a few of that project's types.
// These stand-ins keep it compiling stand-alone. None of the widgets that need them (OptionPopup, Keybind, the titled
// child windows) are used by this project's menu, which sticks to stock ImGui widgets.
//
// Included from imgui.h at the point where it used to include the old project's key_bind_t.h (ImVec4/ImFont already exist).

struct key_bind_t {
    int m_key = 0;
    int m_key_style = 0;
    int m_mode = 0;
};

class c_color {
public:
    c_color() = default;
    c_color(float r, float g, float b, float a) : r_(r), g_(g), b_(b), a_(a) {}
    ImVec4 get_vec4() const { return ImVec4(r_, g_, b_, a_); }

private:
    float r_ = 1.f, g_ = 1.f, b_ = 1.f, a_ = 1.f;
};

enum e_font_names { font_name_verdana_bd_11 = 0, font_name_icon_13 = 1, font_name_count_ = 2 };

// Filled with the default font at overlay start-up so the old titled-child code paths would still have a valid font.
struct ImguiCompatRender {
    ImFont* m_fonts[font_name_count_] = {};
};
inline ImguiCompatRender g_render;
