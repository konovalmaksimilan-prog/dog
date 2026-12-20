#include "visuals_page.hpp"

#include "../config.hpp"
#include "../esp/esp.hpp"
#include "../preview/preview.hpp"
#include "../visuals/model_changer.hpp"
#include "layout.hpp"
#include "skin.hpp"
#include "world_page.hpp"
#include "../features/nades.hpp"
#include "../sdk/game.hpp"

#include <imgui.h>

#include <cstdio>
#include <vector>

namespace ui {
namespace {

using namespace skin;
using namespace layout;

constexpr float kPreviewW = 240.f; // the preview window keeps this column on the right
constexpr float kLeftW = kFullW - kPreviewW - kGroupGap;
constexpr float kColW = (kLeftW - kGroupGap) / 2.f;
constexpr float kColX1 = kMargin, kColX2 = kColX1 + kColW + kGroupGap;
constexpr float kRightX = kMargin + kLeftW + kGroupGap;

int g_sub = 0;

// One side's players (celerity's enemy / friendly boxes). Enemies also get the ammo and the flags.
void players_page(cfg::EspPlayers& c, bool enemy, float top) {
    group_begin(enemy ? "enemy esp" : "friendly esp", kColX1, top, kColW);
    checkbox_color("Box", &c.box, &c.box_color);
    {
        Dim d(!c.box);
        slider_float("corner length", &c.corner, 0.05f, 0.5f, "%.2f", 0.01f);
    }
    checkbox_color("Name", &c.name, &c.name_color);
    checkbox_color("Weapon", &c.weapon, &c.weapon_color);
    {
        Dim d(!c.weapon);
        static const char* types[] = {"text", "icon"};
        bool* v[] = {&c.weapon_text, &c.weapon_icon};
        multi_combo("weapon type", types, v, 2);
    }
    checkbox_color("Skeleton", &c.skeleton, &c.skeleton_color);
    group_end();

    group_begin("health", kColX2, top, kColW);
    checkbox("Health", &c.health);
    {
        Dim d(!c.health);
        static const char* types[] = {"text", "bar", "gradient"};
        bool* v[] = {&c.health_text, &c.health_bar, &c.health_gradient};
        multi_combo("health type", types, v, 3);
        {
            Dim g(!c.health_gradient);
            color_row("low", &c.health_low);
        }
        color_row(c.health_gradient ? "high" : "bar", &c.health_high);
    }
    const float y = group_end() + kGroupGap;
    if (!enemy)
        return;

    group_begin("ammo and flags", kColX2, y, kColW);
    checkbox("Ammo", &c.ammo);
    {
        Dim d(!c.ammo);
        static const char* types[] = {"text", "bar", "gradient"};
        bool* v[] = {&c.ammo_text, &c.ammo_bar, &c.ammo_gradient};
        multi_combo("ammo type", types, v, 3);
        {
            Dim g(!c.ammo_gradient);
            color_row("low", &c.ammo_low);
        }
        color_row(c.ammo_gradient ? "high" : "bar", &c.ammo_high);
    }
    checkbox_color("Flags", &c.flags, &c.flags_color);
    {
        Dim d(!c.flags);
        static const char* types[] = {"distance", "cash", "armor", "scoped", "bomb"};
        bool* v[] = {&c.flag_distance, &c.flag_cash, &c.flag_armor, &c.flag_scoped, &c.flag_bomb};
        multi_combo("flags", types, v, 5);
    }
    group_end();
}

} // namespace

// The "world" page: grenades and smokes, the bomb (with its timer and site) and the radar, the weapons on the ground and the external
// radar.
void world_esp_page(float top) {
    auto& S = cfg::get();
    group_begin("grenades", kThirdX1, top, kThirdW);
    checkbox_color("Grenades", &S.esp_grenades, &S.esp_grenades_color);
    {
        Dim d(!S.esp_grenades);
        static const char* types[] = {"icon", "text", "distance", "timer"};
        bool* v[] = {&S.esp_grenades_icon, &S.esp_grenades_text, &S.esp_grenades_distance, &S.esp_grenades_timer};
        multi_combo("grenade type", types, v, 4);
    }
    checkbox("Grenade trails", &S.esp_grenade_trails);
    checkbox("Grenade trajectory", &S.esp_grenade_trajectory);
    {
        Dim d(!S.esp_grenade_trajectory);
        color_row("path", &S.esp_trajectory_color);
        color_row("landing", &S.esp_trajectory_end_color);
    }
    const float y = group_end() + kGroupGap;

    group_begin("smokes", kThirdX1, y, kThirdW);
    checkbox("Smoke color", &S.esp_smoke_color);
    {
        Dim d(!S.esp_smoke_color);
        color_row("t", &S.esp_smoke_t, false);
        color_row("ct", &S.esp_smoke_ct, false);
    }
    group_end();

    group_begin("bomb", kThirdX2, top, kThirdW);
    checkbox_color("Bomb", &S.esp_bomb, &S.esp_bomb_color);
    {
        Dim d(!S.esp_bomb);
        static const char* types[] = {"icon", "text", "time", "distance", "glow"};
        bool* v[] = {&S.esp_bomb_icon, &S.esp_bomb_text, &S.esp_bomb_time, &S.esp_bomb_distance, &S.esp_bomb_glow};
        multi_combo("bomb type", types, v, 5);
    }
    checkbox("Bomb timer", &S.bomb_timer);
    checkbox("Bomb site", &S.bomb_site);
    const float y2 = group_end() + kGroupGap;

    group_begin("radar", kThirdX2, y2, kThirdW);
    checkbox("Reveal on radar", &S.radar_reveal);
    const float yx = group_end() + kGroupGap;

    group_begin("crosshair", kThirdX2, yx, kThirdW);
    checkbox("Force crosshair", &S.force_crosshair);
    const float yn = group_end() + kGroupGap;

    group_begin("grenade helper", kThirdX2, yn, kThirdW);
    checkbox("Grenade helper", &S.nade_helper);
    {
        Dim opts(!S.nade_helper);
        checkbox("Only the held grenade", &S.nade_held_only);
        checkbox("Jump throw", &S.nade_save_jump);
        static std::string said;
        static const char* actions[] = {"Save lineup here", "Remove mine"};
        const int pick = button_row(actions, 2);
        if (pick >= 0) {
            sdk::Vec3 feet, eye;
            int held = -1;
            if (!nades::local(feet, eye, held)) {
                said = "not in a match";
            } else if (pick == 0) {
                sdk::Vec3 view{};
                game::view_angles(view);
                nades::save(feet, eye, view.x, view.y, held, S.nade_save_jump, said);
            } else {
                nades::remove_near(feet, said);
            }
        }
        if (!said.empty())
            text_colored(IM_COL32(165, 165, 165, 255), "%s", said.c_str());
    }
    group_end();

    group_begin("weapon drops", kThirdX3, top, kThirdW);
    checkbox_color("Weapon drops", &S.esp_drops, &S.esp_drops_color);
    {
        Dim d(!S.esp_drops);
        static const char* types[] = {"icon", "text", "ammo", "distance", "glow"};
        bool* v[] = {&S.esp_drops_icon, &S.esp_drops_text, &S.esp_drops_ammo, &S.esp_drops_distance, &S.esp_drops_glow};
        multi_combo("drop type", types, v, 5);
    }
    const float y3 = group_end() + kGroupGap;

    group_begin("external radar", kThirdX3, y3, kThirdW);
    {
        checkbox("Radar", &S.radar);
        Dim opts(!S.radar);
        color_row("enemies", &S.radar_enemy);
        checkbox_color("Teammates", &S.radar_team, &S.radar_teammate, false);
        checkbox("Bomb on radar", &S.radar_bomb);
        slider_int("size", &S.radar_size, 120, 400, "%d px");
        slider_int("range", &S.radar_range, 500, 6000, "%d");
        slider_int("background", &S.radar_alpha, 0, 100, "%d%%");
    }
    group_end();
}

namespace {

void chams_rows(cfg::ChamsLayer& c, bool occluded) {
    checkbox_color("Visible", &c.visible, &c.visible_color);
    {
        Dim d(!c.visible);
        ImGui::PushID("vis");
        combo("material", &c.visible_material, esp::kChamsMaterials, esp::kChamsMaterialCount);
        ImGui::PopID();
    }
    if (!occluded)
        return;
    checkbox_color("Occluded", &c.occluded, &c.occluded_color);
    {
        Dim d(!c.occluded);
        ImGui::PushID("occ");
        combo("material", &c.occluded_material, esp::kChamsMaterials, esp::kChamsMaterialCount);
        ImGui::PopID();
    }
}

void chams_page(float top) {
    auto& S = cfg::get();
    group_begin("enemy chams", kColX1, top, kColW);
    ImGui::PushID("enemy");
    chams_rows(S.chams_enemy, true);
    ImGui::PopID();
    const float y = group_end() + kGroupGap;

    group_begin("teammate chams", kColX1, y, kColW);
    ImGui::PushID("team");
    chams_rows(S.chams_team, true);
    ImGui::PopID();
    group_end();

    group_begin("viewmodel", kColX2, top, kColW);
    ImGui::PushID("weapon");
    checkbox_color("Weapon", &S.chams_weapon.visible, &S.chams_weapon.visible_color);
    {
        Dim d(!S.chams_weapon.visible);
        combo("material", &S.chams_weapon.visible_material, esp::kChamsMaterials, esp::kChamsMaterialCount);
    }
    ImGui::PopID();
    ImGui::PushID("arms");
    checkbox_color("Arms", &S.chams_arms.visible, &S.chams_arms.visible_color);
    {
        Dim d(!S.chams_arms.visible);
        combo("material", &S.chams_arms.visible_material, esp::kChamsMaterials, esp::kChamsMaterialCount);
    }
    ImGui::PopID();
    const float y2 = group_end() + kGroupGap;

    group_begin("glow", kColX2, y2, kColW);
    checkbox_color("Glow", &S.glow, &S.glow_color);
    const float y3 = group_end() + kGroupGap;

    group_begin("model", kColX2, y3, kColW);
    checkbox("Custom model", &S.custom_model);
    {
        Dim d(!S.custom_model);
        const std::vector<models::Model>& list = models::list();
        static std::vector<const char*> names;
        static int sel = 0; // static: the dropdown is told apart by this value's address
        names.assign(1, "none");
        sel = 0;
        for (size_t i = 0; i < list.size(); ++i) {
            names.push_back(list[i].name.c_str());
            if (list[i].path == S.custom_model_path)
                sel = static_cast<int>(i) + 1;
        }
        if (combo("model", &sel, names.data(), static_cast<int>(names.size())))
            std::snprintf(S.custom_model_path, sizeof(S.custom_model_path), "%s", sel > 0 ? list[static_cast<size_t>(sel - 1)].path.c_str() : "");
    }
    group_end();
}

bool any(const cfg::EspPlayers& c, bool enemy) {
    return c.box || c.name || c.weapon || c.health || c.skeleton || (enemy && (c.ammo || c.flags));
}

} // namespace

const char* const kVisualsPages[kVisualsPageCount] = {"enemy", "friendly", "chams", "world", "scene", "weather", "camera", "removals"};

void preview_select_visuals_page(int page) { g_sub = page; }

int& visuals_sub() { return g_sub; }

void visuals_page(int sub, float top) {
    auto& S = cfg::get();
    switch (sub) {
    case 0: players_page(S.esp_enemy, true, top); break;
    case 1: players_page(S.esp_team, false, top); break;
    case 2: chams_page(top); break;
    case 3: world_esp_page(top); break;
    case 4: scene_page(top); break;
    case 5: weather_page(top); break;
    case 6: camera_page(top); break;
    default: removals_page(top); break;
    }
}

void page_visuals() {
    auto& S = cfg::get();
    const auto on = [](const cfg::ChamsLayer& c) { return c.visible || c.occluded; };
    const bool lit[kVisualsPageCount] = {
        any(S.esp_enemy, true),
        any(S.esp_team, false),
        on(S.chams_enemy) || on(S.chams_team) || on(S.chams_weapon) || on(S.chams_arms) || S.glow || S.custom_model,
        S.esp_grenades || S.esp_grenade_trails || S.esp_grenade_trajectory || S.esp_bomb || S.esp_drops || S.esp_smoke_color || S.bomb_timer || S.bomb_site ||
            S.radar_reveal || S.radar || S.force_crosshair || S.nade_helper,
        S.vis_sky || S.vis_sky_color || S.vis_world || S.vis_lighting || S.vis_bloom || S.vis_gamma || S.vis_dof,
        S.vis_weather || S.vis_wind || S.vis_fog || S.vis_wetness,
        S.cam_fov || S.cam_aspect || S.thirdperson.enabled || S.cam_vm || S.spec_unlock || S.scope_overlay,
        S.rem_3dsky || S.rem_decals || S.rem_particles || S.rem_postprocess || S.rem_smoke || S.rem_shadows || S.rem_skyfog || S.rem_crosshair || S.rem_scope ||
            S.rem_hud || S.rem_viewmodel || S.rem_legs || S.rem_viewpunch || S.rem_flash || S.rem_overhead};
    g_sub = g_sub < 0 || g_sub >= kVisualsPageCount ? 0 : g_sub;
    sub_tabs(kVisualsPages, kVisualsPageCount, &g_sub, kMargin, content_top() - 2.f, kFullW, lit);
    const float top = content_top() + 26.f; // below the strip
    visuals_page(g_sub, top);

    // the players' pages: the live agent-model preview on the right
    if (g_sub <= 2) {
        group_begin("preview", kRightX, top, kPreviewW);
        const ImRect r = reserve_row(content_bottom() - top - 36.f);
        const bool team = g_sub == 1;
        preview::draw(r.Min, r.Max, team ? S.esp_team : S.esp_enemy, !team);
        group_end();
    }
}

} // namespace ui
