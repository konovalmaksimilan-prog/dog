// The aim tab (vesta_bridge.hpp: page): doliprane's legitbot and triggerbot (features/legitbot.cpp, features/aim.cpp)
// in doliprane's config system - the same settings, labels and ranges, global or per weapon group.
#include "vesta_bridge.hpp"

#include "../config.hpp"

#include "../ui/layout.hpp"
#include "../ui/skin.hpp"

namespace feat {
bool aim_allowed();
}

namespace vesta_port {
void settings_changed();

namespace {

using namespace ui::skin;
using namespace ui::layout;

constexpr const char* kPages[] = {"legitbot", "recoil", "targets", "triggerbot"};
constexpr const char* kGroups[] = {"general", "pistol", "rifle", "sniper", "smg", "shotgun", "machine gun"};
constexpr const char* kModes[] = {"crosshair", "distance", "health"};
int g_page = 0;
int g_group = 0; // 0 general, 1 ... 6 per weapon group

struct Group {
    cfg::Settings::LegitGroup& global = cfg::get().legit[0];
    cfg::Settings::LegitGroup* group = nullptr; // null: the global page
};

void legitbot_page(Group& g, float top) {
    auto& G = g.global;
    if (!g.group) {
        group_begin("legitbot", kThirdX1, top, kThirdW);
        ImGui::PushID("legit");
        {
            feature("Legitbot", cfg::get().legitbot);
            Dim opts(!cfg::get().legitbot.enabled);
            static const char* const groups[] = {"general", "pistol", "rifle", "sniper", "smg", "shotgun", "machine gun"};
            combo("weapon", &cfg::get().legit_edit_group, groups, cfg::Settings::kLegitGroups);
            if (cfg::get().legit_edit_group > 0)
                checkbox("Override general", &G.override_general);
            Dim own(cfg::get().legit_edit_group > 0 && !G.override_general);
            slider_float("fov", &G.fov, 0.f, 30.f, "%.1f");
            slider_float("smooth", &G.smooth, 1.f, 30.f, "%.1f");
            slider_float("max speed", &G.max_speed, 0.f, 15.f, "%.1f");
            slider_int("reaction", &G.reaction, 0, 500, "%d ms");
            slider_int("switch delay", &G.switch_delay, 0, 1000, "%d ms");
            static const char* const parts[] = {"head", "neck", "chest", "stomach", "pelvis", "legs"};
            bool* const values[] = {&G.head, &G.neck, &G.chest, &G.stomach, &G.pelvis, &G.legs};
            multi_combo("hitboxes", parts, values, 6);
            checkbox("Nearest hitbox", &G.nearest);
        }
        ImGui::PopID();
        group_end();

        group_begin("recoil", kThirdX2, top, kThirdW);
        ImGui::PushID("recoil");
        {
            Dim off(!cfg::get().legitbot.enabled || (cfg::get().legit_edit_group > 0 && !G.override_general));
            checkbox("Recoil control", &G.rcs);
            if (G.rcs) {
                text_colored(IM_COL32(235, 110, 110, 255), "High VAC risk");
            }
            Dim opts(!G.rcs);
            slider_int("pitch", &G.rcs_x, 0, 100, "%d%%");
            slider_int("yaw", &G.rcs_y, 0, 100, "%d%%");
            slider_int("from bullet", &G.rcs_start, 0, 10, "%d");
            checkbox("Without a target", &G.rcs_standalone);
        }
        ImGui::PopID();
        const float y2 = group_end() + kGroupGap;

        group_begin("targets", kThirdX2, y2, kThirdW);
        ImGui::PushID("targets");
        {
            Dim off(!cfg::get().legitbot.enabled);
            static const char* const modes[] = {"crosshair", "distance", "health"};
            combo("target", &cfg::get().legit_target, modes, 3);
            checkbox("Only when shooting", &cfg::get().legit_on_shot);
            checkbox("Sticky target", &cfg::get().legit_sticky);
            checkbox("Smoke check", &cfg::get().legit_smoke);
            checkbox("Flash check", &cfg::get().legit_flash);
            checkbox("Jump check", &cfg::get().legit_jump);
            checkbox("Scope check", &cfg::get().legit_scope);
            checkbox_color("Draw fov", &cfg::get().legit_draw_fov, &cfg::get().legit_fov_color);
        }
        ImGui::PopID();
        group_end();

        group_begin("triggerbot", kThirdX3, top, kThirdW);
        ImGui::PushID("trigger");
        {
            feature("Triggerbot", cfg::get().triggerbot);
            Dim opts(!cfg::get().triggerbot.enabled);
            checkbox("Seed", &cfg::get().trigger_seed);
            if (cfg::get().trigger_seed) {
                text_colored(IM_COL32(235, 110, 110, 255), "High VAC risk");
            }
            static const char* const parts[] = {"head", "chest", "stomach", "legs"};
            bool* const values[] = {&cfg::get().trigger_head, &cfg::get().trigger_chest, &cfg::get().trigger_stomach, &cfg::get().trigger_legs};
            multi_combo("hitboxes", parts, values, 4);
            slider_int("delay", &cfg::get().trigger_delay, 0, 500, "%d ms");
            checkbox("Smoke check", &cfg::get().trigger_smoke);
            checkbox("Flash check", &cfg::get().trigger_flash);
        }
        ImGui::PopID();
        group_end();
        return;
    }
    auto& O = *g.group;
    group_begin("legitbot", kThirdX1, top, kThirdW);
    ImGui::PushID("legit");
    {
        checkbox("Inherit global", &O.override_general);
        {
            Dim off(O.override_general || !cfg::get().legitbot.enabled);
            slider_float("fov", &O.fov, 0.f, 30.f, "%.1f");
            slider_float("smooth", &O.smooth, 1.f, 30.f, "%.1f");
            slider_float("max speed", &O.max_speed, 0.f, 15.f, "%.1f");
            slider_int("reaction", &O.reaction, 0, 500, "%d ms");
            slider_int("switch delay", &O.switch_delay, 0, 1000, "%d ms");
            static const char* const parts[] = {"head", "neck", "chest", "stomach", "pelvis", "legs"};
            bool* const values[] = {&O.head, &O.neck, &O.chest, &O.stomach, &O.pelvis, &O.legs};
            multi_combo("hitboxes", parts, values, 6);
            checkbox("Nearest hitbox", &O.nearest);
        }
        ImGui::PopID();
        group_end();
    }
}

void recoil_page(Group& g, float top) {
    group_begin("recoil", kThirdX2, top, kThirdW);
    ImGui::PushID("recoil");
    {
        if (g.group)
            checkbox("Inherit global", &g.group->override_general);
        {
            Dim off(g.group && g.group->override_general);
            checkbox("Recoil control", g.group ? &g.group->rcs : &g.global.rcs);
            if (g.group ? g.group->rcs : g.global.rcs) {
                text_colored(IM_COL32(235, 110, 110, 255), "High VAC risk");
            }
            Dim opts(!(g.group ? g.group->rcs : g.global.rcs));
            slider_int("pitch", g.group ? &g.group->rcs_x : &g.global.rcs_x, 0, 100, "%d%%");
            slider_int("yaw", g.group ? &g.group->rcs_y : &g.global.rcs_y, 0, 100, "%d%%");
            slider_int("from bullet", g.group ? &g.group->rcs_start : &g.global.rcs_start, 0, 10, "%d");
            checkbox("Without a target", g.group ? &g.group->rcs_standalone : &g.global.rcs_standalone);
        }
        ImGui::PopID();
        group_end();
    }
}

void targets_page(Group& g, float top) {
    group_begin("targets", kThirdX2, top, kThirdW);
    ImGui::PushID("targets");
    {
        Dim off(!cfg::get().legitbot.enabled);
        static const char* const modes[] = {"crosshair", "distance", "health"};
        combo("target", &cfg::get().legit_target, modes, 3);
        checkbox("Only when shooting", &cfg::get().legit_on_shot);
        checkbox("Sticky target", &cfg::get().legit_sticky);
        checkbox("Smoke check", &cfg::get().legit_smoke);
        checkbox("Flash check", &cfg::get().legit_flash);
        checkbox("Jump check", &cfg::get().legit_jump);
        checkbox("Scope check", &cfg::get().legit_scope);
        checkbox_color("Draw fov", &cfg::get().legit_draw_fov, &cfg::get().legit_fov_color);
    }
    ImGui::PopID();
    group_end();
}

void trigger_page(Group& g, float top) {
    group_begin("triggerbot", kThirdX3, top, kThirdW);
    ImGui::PushID("trigger");
    {
        feature("Triggerbot", cfg::get().triggerbot);
        Dim opts(!cfg::get().triggerbot.enabled);
        checkbox("Seed", &cfg::get().trigger_seed);
        if (cfg::get().trigger_seed) {
            text_colored(IM_COL32(235, 110, 110, 255), "High VAC risk");
        }
        static const char* const parts[] = {"head", "chest", "stomach", "legs"};
        bool* const values[] = {&cfg::get().trigger_head, &cfg::get().trigger_chest, &cfg::get().trigger_stomach, &cfg::get().trigger_legs};
        multi_combo("hitboxes", parts, values, 4);
        slider_int("delay", &cfg::get().trigger_delay, 0, 500, "%d ms");
        checkbox("Smoke check", &cfg::get().trigger_smoke);
        checkbox("Flash check", &cfg::get().trigger_flash);
    }
    ImGui::PopID();
    group_end();
}

} // namespace

void page() {
    const auto& S = cfg::get();
    Dim lock(!feat::aim_allowed());
    g_page = std::clamp(g_page, 0, 3);
    g_group = std::clamp(g_group, 0, 6);
    sub_tabs(kPages, 4, &g_page, kMargin, content_top() - 2.f, kFullW);
    sub_tabs(kGroups, 7, &g_group, kMargin, content_top() + 24.f, kFullW);
    const float top = content_top() + 52.f;
    Group g;
    g.group = g_group > 0 ? &cfg::get().legit[static_cast<size_t>(g_group - 1)] : nullptr;
    switch (g_page) {
    case 0: legitbot_page(g, top); break;
    case 1: recoil_page(g, top); break;
    case 2: targets_page(g, top); break;
    default: trigger_page(g, top); break;
    }
    if (!feat::aim_allowed()) return;
    settings_changed();
}

} // namespace vesta_port