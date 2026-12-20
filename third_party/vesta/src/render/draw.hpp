#pragma once
// doliprane port: vesta's render/draw.hpp without its own overlay (DX11 backend, FreeType fonts, ImGui 1.92 text API). The aimbot draws its
// FOV ring and penetration crosshair through this, into doliprane's ImGui (1.89) draw list; the parts below are vesta's own, unchanged.
#include <foundation/color.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace render::draw
{

using rgba = foundation::rgba;

enum class font_raster_profile : std::uint8_t
{
    smooth,
    esp_text,
    esp_icon
};

struct font
{
    ImFont* im_font{nullptr};
    ImFont* plain_im_font{nullptr};
    float font_size{12.0f};
    font_raster_profile raster_profile{font_raster_profile::smooth};
};

inline std::pair<int, int> get_display_size()
{
    const auto& io = ImGui::GetIO();
    return {static_cast<int>(io.DisplaySize.x), static_cast<int>(io.DisplaySize.y)};
}

class draw_list
{
public:
    ImDrawList* m_im_draw_list{nullptr};
    float m_alpha{1.0f};

    explicit draw_list(ImDrawList* list = nullptr, float alpha = 1.0f)
        : m_im_draw_list(list)
        , m_alpha(std::clamp(alpha, 0.0f, 1.0f))
    {
    }

    static ImU32 to_im_color(const rgba& c) { return IM_COL32(c.r, c.g, c.b, c.a); }

    [[nodiscard]] rgba scaled(rgba color) const
    {
        color.a = static_cast<std::uint8_t>(std::round(static_cast<float>(color.a) * m_alpha));
        return color;
    }

    void add_line(float x0, float y0, float x1, float y1, rgba color, float thickness = 1.0f)
    {
        if (!m_im_draw_list)
            return;
        m_im_draw_list->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), to_im_color(scaled(color)), thickness);
    }

    void add_circle(float x, float y, float radius, rgba color, int segments = 32, float thickness = 1.0f)
    {
        if (!m_im_draw_list)
            return;
        m_im_draw_list->AddCircle(ImVec2(x, y), radius, to_im_color(scaled(color)), segments, thickness);
    }
};

// Seconds since the previous ImGui frame.
inline float get_delta_time()
{
    return ImGui::GetIO().DeltaTime;
}

} // namespace render::draw
