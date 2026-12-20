#include "world_page.hpp"
#include "../features/hitfx.hpp"

#include "../config.hpp"
#include "../visuals/visuals.hpp"
#include "layout.hpp"
#include "skin.hpp"
#include "visuals_page.hpp"

#include <imgui.h>

#include <algorithm>

namespace ui {
namespace {

using namespace skin;
using namespace layout;

constexpr float kFull = kWinW - 2.f * kMargin;
constexpr float kGap = 10.f;

void fill_skybox(int i, void*, ListRow& out) { out.text = visuals::skyboxes()[static_cast<size_t>(i)].name.c_str(); }

} // namespace

// ---- scene ---------------------------------------------------------------------------------------------------------------------
void scene_page(float top) {
    auto& S = cfg::get();

    group_begin("sky", kThirdX1, top, kThirdW);
    checkbox("Skybox", &S.vis_sky);
    {
        Dim opts(!S.vis_sky);
        const auto& skies = visuals::skyboxes();
        S.vis_sky_index = std::clamp(S.vis_sky_index, 0, static_cast<int>(skies.size()) - 1);
        list("skies", 118.f, static_cast<int>(skies.size()), &S.vis_sky_index, fill_skybox, nullptr);
    }
    space(2.f);
    checkbox("Sky colors", &S.vis_sky_color);
    {
        Dim opts(!S.vis_sky_color);
        color_row("sky", &S.vis_sky_tint);
        color_row("clouds", &S.vis_cloud, true);
        color_row("sun", &S.vis_sun, true);
    }
    group_end();

    group_begin("world", kThirdX2, top, kThirdW);
    checkbox_color("World color", &S.vis_world, &S.vis_world_color, false);
    space(2.f);
    checkbox_color("Lighting", &S.vis_lighting, &S.vis_light_color, false);
    {
        Dim opts(!S.vis_lighting);
        slider_float("intensity", &S.vis_light_intensity, 0.f, 2.f, "%.2f", 0.01f);
    }
    space(2.f);
    checkbox("Bloom", &S.vis_bloom);
    {
        Dim opts(!S.vis_bloom);
        slider_float("amount", &S.vis_bloom_value, 0.f, 2.f, "%.2f", 0.01f);
    }
    checkbox("Gamma", &S.vis_gamma);
    {
        Dim opts(!S.vis_gamma);
        slider_float("value", &S.vis_gamma_value, 0.5f, 5.f, "%.1f", 0.1f);
    }
    group_end();

    group_begin("depth of field", kThirdX3, top, kThirdW);
    checkbox("Depth of field", &S.vis_dof);
    {
        Dim opts(!S.vis_dof);
        slider_float("near blurry", &S.vis_dof_near_blurry, 0.f, 50.f, "%.0f", 1.f);
        slider_float("near crisp", &S.vis_dof_near_crisp, 0.f, 100.f, "%.0f", 1.f);
        slider_float("far crisp", &S.vis_dof_far_crisp, 100.f, 2000.f, "%.0f", 10.f);
        slider_float("far blurry", &S.vis_dof_far_blurry, 200.f, 5000.f, "%.0f", 10.f);
    }
    group_end();
}

// ---- weather -------------------------------------------------------------------------------------------------------------------
void weather_page(float top) {
    auto& S = cfg::get();
    const float w = (kFull - kGap) * 0.5f;
    const float x1 = kMargin, x2 = x1 + w + kGap;

    group_begin("falling", x1, top, w);
    checkbox_color("Weather", &S.vis_weather, &S.vis_weather_color, false);
    static const char* types[] = {"snow", "rain", "stars"};
    S.vis_weather_type = std::clamp(S.vis_weather_type, 0, 2);
    {
        Dim opts(!S.vis_weather);
        combo("type", &S.vis_weather_type, types, 3);
    }
    const float yl = group_end() + kGap;

    group_begin("wind", x1, yl, w);
    checkbox("Wind", &S.vis_wind);
    {
        Dim opts(!S.vis_wind);
        slider_float("strength", &S.vis_wind_strength, 0.f, 5.f, "%.1f", 0.1f);
        slider_float("direction", &S.vis_wind_direction, 0.f, 360.f, "%.0f", 1.f);
        slider_float("turbulence", &S.vis_wind_turbulence, 0.f, 5.f, "%.1f", 0.1f);
    }
    group_end();

    group_begin("fog", x2, top, w);
    checkbox_color("Fog", &S.vis_fog, &S.vis_fog_color, false);
    {
        Dim opts(!S.vis_fog);
        slider_float("density", &S.vis_fog_density, 0.05f, 1.f, "%.2f", 0.01f);
        slider_float("falloff", &S.vis_fog_anisotropy, 0.f, 1.f, "%.2f", 0.01f);
        slider_float("distance", &S.vis_fog_distance, 500.f, 20000.f, "%.0f", 100.f);
    }
    const float yr = group_end() + kGap;

    group_begin("wetness", x2, yr, w);
    checkbox("Wetness", &S.vis_wetness);
    {
        Dim opts(!S.vis_wetness);
        slider_float("density", &S.vis_wet_density, 0.f, 5.f, "%.1f", 0.1f);
        slider_float("speed", &S.vis_wet_speed, 0.f, 3.f, "%.1f", 0.1f);
    }
    group_end();
}

// ---- removals: what is taken off the world, what is taken off the screen -----------------------------------------------------------
void removals_page(float top) {
    auto& S = cfg::get();
    group_begin("world", kThirdX1, top, kThirdW);
    checkbox("Remove 3d skybox", &S.rem_3dsky);
    checkbox("Remove decals", &S.rem_decals);
    checkbox("Remove particles", &S.rem_particles);
    checkbox("Remove post processing", &S.rem_postprocess);
    checkbox("Remove smoke", &S.rem_smoke);
    checkbox("Remove shadows", &S.rem_shadows);
    checkbox("Remove skybox fog", &S.rem_skyfog);
    group_end();

    group_begin("screen", kThirdX2, top, kThirdW);
    checkbox("Remove crosshair", &S.rem_crosshair);
    checkbox("Remove scope", &S.rem_scope);
    checkbox("Remove hud", &S.rem_hud);
    checkbox("Remove viewmodel", &S.rem_viewmodel);
    checkbox("Remove legs", &S.rem_legs);
    checkbox("Remove view punch", &S.rem_viewpunch);
    checkbox("Remove flash", &S.rem_flash);
    checkbox("Remove overhead", &S.rem_overhead);
    group_end();
}

// ---- camera ----------------------------------------------------------------------------------------------------------------------
// What you see from: the field of view, the aspect ratio, third person; the viewmodel and spectating; the scope overlay.
void camera_page(float top) {
    auto& S = cfg::get();

    group_begin("field of view", kThirdX1, top, kThirdW);
    checkbox("Field of view", &S.cam_fov);
    {
        Dim opts(!S.cam_fov);
        slider_float("fov", &S.cam_fov_value, 60.f, 140.f, "%.0f", 1.f);
    }
    float y = group_end() + kGap;

    group_begin("aspect ratio", kThirdX1, y, kThirdW);
    checkbox("Aspect ratio", &S.cam_aspect);
    {
        Dim opts(!S.cam_aspect);
        slider_float("ratio", &S.cam_aspect_value, 0.5f, 4.f, "%.2f", 0.01f);
    }
    y = group_end() + kGap;

    group_begin("third person", kThirdX1, y, kThirdW);
    feature("Third person", S.thirdperson);
    {
        Dim opts(!S.thirdperson.enabled);
        slider_float("distance", &S.thirdperson_distance, 35.f, 200.f, "%.0f", 1.f);
        slider_float("hull size", &S.thirdperson_hull, 0.f, 20.f, "%.0f", 1.f);
    }
    group_end();

    group_begin("viewmodel", kThirdX2, top, kThirdW);
    checkbox("Viewmodel", &S.cam_vm);
    {
        Dim opts(!S.cam_vm);
        slider_float("viewmodel fov", &S.cam_vm_fov, 40.f, 130.f, "%.0f", 1.f);
        slider_float("x", &S.cam_vm_x, -10.f, 10.f, "%.1f", 0.1f);
        slider_float("y", &S.cam_vm_y, -10.f, 10.f, "%.1f", 0.1f);
        slider_float("z", &S.cam_vm_z, -10.f, 10.f, "%.1f", 0.1f);
    }
    y = group_end() + kGap;

    group_begin("spectating", kThirdX2, y, kThirdW);
    checkbox("Unlock spectating", &S.spec_unlock);
    group_end();

    group_begin("scope overlay", kThirdX3, top, kThirdW);
    checkbox("Scope overlay", &S.scope_overlay);
    {
        Dim opts(!S.scope_overlay);
        static const char* styles[] = {"lines", "circle", "corners"};
        combo("style", &S.scope_style, styles, 3);
        color_row("color", &S.scope_color, true);
        slider_int("thickness", &S.scope_thickness, 1, 8, "%d px");
        slider_int("gap", &S.scope_gap, 0, 80, "%d px");
    }
    group_end();
}

// ---- effects (the misc tab) ------------------------------------------------------------------------------------------------------
void effects_page(float top) {
    auto& S = cfg::get();
    const float w = (kFull - kGap) * 0.5f;
    const float x1 = kMargin, x2 = x1 + w + kGap;

    group_begin("kill effects", x1, top, w);
    checkbox("Victim effect", &S.fx_victim);
    {
        Dim opts(!S.fx_victim);
        S.fx_victim_effect = std::clamp(S.fx_victim_effect, 0, hitfx::kEffectCount - 1);
        combo("effect", &S.fx_victim_effect, hitfx::kEffectNames, hitfx::kEffectCount);
    }
    checkbox("Local effect", &S.fx_local);
    group_end();

    group_begin("hit sounds", x2, top, w);
    checkbox("Hit sound", &S.hitsound);
    {
        Dim opts(!S.hitsound);
        ImGui::PushID("hit");
        combo("sound", &S.hitsound_type, hitfx::kSoundNames, hitfx::kSoundCount);
        slider_int("volume", &S.hitsound_volume, 0, 100, "%d%%");
        ImGui::PopID();
    }
    {
        Dim opts((!S.hitsound || S.hitsound_type != hitfx::kSoundCustom) && (!S.ebsound || S.ebsound_type != hitfx::kSoundCustom));
        text_input("custom sound", S.hitsound_custom, sizeof(S.hitsound_custom));
    }
    group_end();
}

} // namespace ui
