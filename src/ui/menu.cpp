#include <Windows.h> // ShellExecuteA (first: skin.hpp undoes what it defines)
#include <shellapi.h>

#include "menu.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../core/watchdog.hpp"
#include "../features/aim.hpp"
#include "../features/hitfx.hpp"
#include "buddy.hpp"
#include "clipboard.hpp"
#include "discord.hpp"
#include "discord_logo.hpp"
#include "icons.hpp"
#include "indicators.hpp"
#include "inventory_page.hpp"
#include "visuals_page.hpp"
#include "clantag.hpp"
#include "namechanger.hpp"
#include "../lua/lua_api.hpp"
#include "radio.hpp"
#include "layout.hpp"
#include "skin.hpp"
#include "world_page.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace ui {
namespace {

using namespace skin;
using namespace layout;

int g_force_tab = -1;

// ---- movement ------------------------------------------------------------------------------------------------------------
// One switch for the whole page, then the features by what they do: speed, the ground and the ladder, the blockbot (left), the jumps (middle), the edge bug (right), each with all of its options. The options of a feature are
// greyed until the feature is on, and every feature until the master switch is.
const char* const kEdgebugMethods[] = {"assisted", "classic"};
const char* const kBlockbotModes[] = {"view angles", "front block"};

void page_movement() {
    auto& S = cfg::get();
    const float top = content_top();
    const bool off = !S.master;

    group_begin("general", kThirdX1, top, kThirdW);
    checkbox("Master switch", &S.master);
    float y = group_end() + kGroupGap;

    group_begin("bunnyhop & strafe", kThirdX1, y, kThirdW);
    {
        Dim all(off);
        feature("Subtick bhop", S.bhop);
        feature("Auto strafe", S.autostrafe);
    }
    y = group_end() + kGroupGap;

    group_begin("ground & ladder", kThirdX1, y, kThirdW);
    {
        Dim all(off);
        feature("Quick stop", S.quickstop);
        feature("Moonwalk", S.moonwalk);
        feature("Fast ladder", S.fastladder);
    }
    y = group_end() + kGroupGap;

    group_begin("blockbot", kThirdX1, y, kThirdW);
    ImGui::PushID("blockbot");
    {
        Dim all(off);
        Dim lock(!feat::aim_allowed());
        feature("Blockbot", S.blockbot);
        Dim opts(!S.blockbot.enabled);
        combo("mode", &S.blockbot_mode, kBlockbotModes, 2);
        checkbox("Auto jump", &S.blockbot_autojump);
        checkbox_color("Draw", &S.blockbot_draw, &S.blockbot_color);
        {
            Dim draw(!S.blockbot_draw);
            color_row("On head", &S.blockbot_head_color, true);
        }
    }
    ImGui::PopID();
    group_end();

    group_begin("jumps", kThirdX2, top, kThirdW);
    {
        Dim all(off);
        feature("Edge jump", S.edgejump);
        {
            Dim opts(!S.edgejump.enabled);
            checkbox("Safety", &S.edgejump_safety);
        }
        feature("Mini jump", S.minijump);
        feature("Long jump", S.longjump);
        {
            Dim opts(!S.longjump.enabled);
            checkbox("Adaptive", &S.longjump_adaptive);
            Dim adaptive(!S.longjump_adaptive);
            static const char* const stops[] = {"let go", "landed", "time"};
            bool* const values[] = {&S.longjump_stop_let_go, &S.longjump_stop_landed, &S.longjump_stop_time};
            ImGui::PushID("lj");
            multi_combo("stop", stops, values, 3);
            {
                Dim timed(!S.longjump_stop_time);
                slider_float("time", &S.longjump_adaptive_time, 0.02f, 1.f, "%.2f s");
            }
            ImGui::PopID();
        }
        feature("Crouch hop", S.crouchhop);
        feature("Jump bug", S.jumpbug);
    }
    const float y2 = group_end() + kGroupGap;

    group_begin("pixel surf", kThirdX2, y2, kThirdW);
    {
        Dim all(off);
        feature("Pixel surf", S.pixelsurf);
        ImGui::PushID("ps");
        {
            Dim opts(!S.pixelsurf.enabled);
            bool second = S.pixelsurf_method == 1;
            if (checkbox("Second method", &second))
                S.pixelsurf_method = second ? 1 : 0;
            if (S.pixelsurf_method == 0) { // the second has none of these
                slider_int("fov", &S.pixelsurf_fov, 1, 180, "%d");
                checkbox("Acceleration", &S.pixelsurf_accel);
                checkbox("Assist", &S.pixelsurf_assist);
            }
            checkbox("Silent", &S.pixelsurf_silent);
            checkbox("Fast fall", &S.pixelsurf_fast_fall);
            if (S.pixelsurf_method == 0)
                checkbox("Free yaw", &S.pixelsurf_free_yaw);
            checkbox("Chat log", &S.chat_pixelsurf);
        }
        ImGui::PopID();
    }
    group_end();

    group_begin("edge bug", kThirdX3, top, kThirdW);
    {
        Dim all(off);
        feature("Edge bug", S.edgebug);
        Dim opts(!S.edgebug.enabled);
        ImGui::PushID("eb_method");
        combo("method", &S.edgebug_method, kEdgebugMethods, 2);
        slider_int("ticks", &S.edgebug_ticks, 8, 128, "%d");
        ImGui::PopID();
        checkbox("Only by velocity", &S.edgebug_only_velocity);
        checkbox("Lock camera", &S.edgebug_lock_camera);
        checkbox_color("Draw path", &S.edgebug_draw_path, &S.edgebug_path_color);
        checkbox("Chat log", &S.chat_edgebug);
        checkbox("Sound", &S.ebsound);
        {
            Dim sound(!S.ebsound);
            ImGui::PushID("eb");
            combo("sound", &S.ebsound_type, hitfx::kSoundNames, hitfx::kSoundCount);
            slider_int("volume", &S.ebsound_volume, 0, 100, "%d%%");
            ImGui::PopID();
        }
    }
    const float y3 = group_end() + kGroupGap;

    group_begin("pixel finder", kThirdX3, y3, kThirdW);
    {
        Dim all(off);
        ImGui::PushID("ps");
        checkbox_color("Pixel finder", &S.pixelsurf_finder, &S.pixelsurf_finder_color);
        ImGui::PopID();
    }
    group_end();
}

// ---- aim ---------------------------------------------------------------------------------------------------------------------------
// doliprane's legitbot and triggerbot (features/aim.hpp), behind the lock (features/aim.hpp).
void page_aim() {
    auto& S = cfg::get();
    const float top = content_top();
    const bool locked = !feat::aim_allowed();
    S.legit_edit_group = std::clamp(S.legit_edit_group, 0, cfg::Settings::kLegitGroups - 1);
    cfg::Settings::LegitGroup& G = S.legit[S.legit_edit_group];

    group_begin("legitbot", kThirdX1, top, kThirdW);
    ImGui::PushID("legit");
    {
        Dim lock(locked);
        feature("Legitbot", S.legitbot);
        Dim opts(!S.legitbot.enabled);
        static const char* const groups[] = {"general", "pistol", "rifle", "sniper", "smg", "shotgun", "machine gun"};
        combo("weapon", &S.legit_edit_group, groups, cfg::Settings::kLegitGroups);
        if (S.legit_edit_group > 0) checkbox("Override general", &G.override_general);
        Dim own(S.legit_edit_group > 0 && !G.override_general);
        slider_float("fov", &G.fov, 0.f, 30.f, "%.1f");
        slider_float("smooth", &G.smooth, 1.f, 30.f, "%.1f");
        slider_float("max speed", &G.max_speed, 0.f, 15.f, "%.1f");
        slider_int("reaction", &G.reaction, 0, 500, "%d ms");
        slider_int("switch delay", &G.switch_delay, 0, 1000, "%d ms");
        static const char* const parts[] = {"head", "neck", "chest", "stomach", "pelvis", "legs"};
        bool* const values[] = {&G.head, &G.neck, &G.chest, &G.stomach, &G.pelvis, &G.legs};
        multi_combo("hitboxes", parts, values, 6);
        checkbox("Nearest hitbox", &G.nearest);
        checkbox("Mouse movement", &G.mouse_move);
        static const char* const humanize_names[] = {"off", "low", "medium", "high"};
        combo("humanize", &G.humanize, humanize_names, 4);
        slider_float("mouse sens", &G.mouse_sens, 0.1f, 5.0f, "%.2f");
    }
    ImGui::PopID();
    group_end();

    group_begin("recoil", kThirdX2, top, kThirdW);
    ImGui::PushID("recoil");
    {
        Dim lock(locked);
        Dim off(!S.legitbot.enabled || (S.legit_edit_group > 0 && !G.override_general));
        checkbox("Recoil control", &G.rcs);
        if (G.rcs) text_colored(IM_COL32(235, 110, 110, 255), "High VAC risk");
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
        Dim lock(locked);
        Dim off(!S.legitbot.enabled);
        static const char* const modes[] = {"crosshair", "distance", "health"};
        combo("target", &S.legit_target, modes, 3);
        checkbox("Only when shooting", &S.legit_on_shot);
        checkbox("Sticky target", &S.legit_sticky);
        checkbox("Smoke check", &S.legit_smoke);
        checkbox("Flash check", &S.legit_flash);
        checkbox("Jump check", &S.legit_jump);
        checkbox("Scope check", &S.legit_scope);
        checkbox_color("Draw fov", &S.legit_draw_fov, &S.legit_fov_color);
    }
    ImGui::PopID();
    group_end();

    group_begin("triggerbot", kThirdX3, top, kThirdW);
    ImGui::PushID("trigger");
    {
        Dim lock(locked);
        feature("Triggerbot", S.triggerbot);
        Dim opts(!S.triggerbot.enabled);
        checkbox("Seed", &S.trigger_seed);
        if (S.trigger_seed) text_colored(IM_COL32(235, 110, 110, 255), "High VAC risk");
        static const char* const parts[] = {"head", "chest", "stomach", "legs"};
        bool* const values[] = {&S.trigger_head, &S.trigger_chest, &S.trigger_stomach, &S.trigger_legs};
        multi_combo("hitboxes", parts, values, 4);
        slider_int("delay", &S.trigger_delay, 0, 500, "%d ms");
        checkbox("Smoke check", &S.trigger_smoke);
        checkbox("Flash check", &S.trigger_flash);
    }
    ImGui::PopID();
    group_end();
}

// ---- hud: radio ------------------------------------------------------------------------------------------------------------
// Left: the button in CS2's menu, what plays, the volume, the favourites. Middle: the search and the filters (country, genre).
// Right: the stations, most listened first (double click plays one). A search goes out half a second after the filters stopped changing.
int g_hud_sub = 0;  // the hud tab's page (0 screen, 1 velocity, 2 indicators)
int g_misc_sub = 0; // the misc tab's page (0 effects, 1 radio, 2 other)

std::string station_line(const radio::Station& s) {
    std::string out = s.country.empty() ? std::string("?") : s.country;
    if (!s.tags.empty()) {
        std::string tags = s.tags.substr(0, 40);
        for (size_t i = 0; i < tags.size(); ++i)
            if (tags[i] == ',')
                tags.replace(i, 1, ", "), ++i;
        out += "  -  " + tags;
    }
    if (s.bitrate > 0)
        out += "  -  " + std::to_string(s.bitrate) + " kbps";
    if (!s.codec.empty())
        out += " " + s.codec;
    return out;
}

void page_radio(float top) {
    auto& S = cfg::get();
    radio::request_lists();
    radio::set_volume(S.radio_volume);

    // what the helper threads have, copied again only when it changed (with the texts the rows show)
    static uint32_t seen = 0;
    static radio::Lists L;
    static radio::Results R;
    static radio::Player P;
    static std::vector<radio::Station> F;
    static std::vector<std::string> country_counts, genre_counts, result_lines, favorite_lines;
    if (radio::revision() != seen) {
        seen = radio::revision();
        L = radio::lists();
        R = radio::results();
        P = radio::player();
        F = radio::favorites();
        country_counts.clear();
        for (const radio::Choice& c : L.countries)
            country_counts.push_back(std::to_string(c.stations));
        genre_counts.clear();
        for (const radio::Choice& c : L.genres)
            genre_counts.push_back(std::to_string(c.stations));
        result_lines.clear();
        for (const radio::Station& s : R.stations)
            result_lines.push_back(station_line(s));
        favorite_lines.clear();
        for (const radio::Station& s : F)
            favorite_lines.push_back(station_line(s));
    }

    // the filters (0 = any)
    static char query[64] = "";
    static int country = 0, genre = 0;
    static std::string sent = "\x01";
    static double edited_at = -10.0;
    static int sel_result = -1, sel_favorite = -1;
    static const radio::Station* picked = nullptr; // the row last clicked (stations or favourites), for Play
    static radio::Station picked_copy;
    const double now = ImGui::GetTime();

    // ---- left: the radio, then the favourites
    group_begin("radio", kThirdX1, top, kThirdW);
    checkbox("Radio button in CS2's menu", &S.radio_button);
    slider_int("volume", &S.radio_volume, 0, 100, "%d%%");
    space(2.f);
    const bool has_station = !P.station.uuid.empty();
    text("%s", has_station ? P.station.name.c_str() : "No station");
    switch (P.status) {
    case radio::Status::Connecting: text_colored(IM_COL32(230, 200, 110, 255), "connecting..."); break;
    case radio::Status::Playing: text_colored(IM_COL32(110, 220, 110, 255), "%s", P.title.empty() ? "playing" : P.title.c_str()); break;
    case radio::Status::Failed: text_colored(IM_COL32(235, 110, 110, 255), "this station does not play"); break;
    default: text_colored(grey(120), "stopped"); break;
    }
    {
        const bool playing = P.status == radio::Status::Playing || P.status == radio::Status::Connecting;
        const radio::Station* target = playing ? &P.station : (picked ? &picked_copy : (has_station ? &P.station : nullptr));
        const bool fav = target && radio::is_favorite(target->uuid);
        const char* buttons[] = {playing ? "Stop" : "Play", fav ? "Unfavorite" : "Favorite"};
        switch (button_row(buttons, 2)) {
        case 0:
            if (playing)
                radio::stop();
            else if (target)
                radio::play(*target);
            break;
        case 1:
            if (target)
                radio::toggle_favorite(*target);
            break;
        default: break;
        }
    }
    const float yf = group_end() + kGroupGap;

    group_begin("favorites", kThirdX1, yf, kThirdW);
    {
        struct Rows {
            const std::vector<radio::Station>* v;
            const std::vector<std::string>* lines;
        } rows{&F, &favorite_lines};
        const auto fill = [](int i, void* user, ListRow& out) {
            const auto* r = static_cast<const Rows*>(user);
            out.text = (*r->v)[static_cast<size_t>(i)].name.c_str();
            out.sub = (*r->lines)[static_cast<size_t>(i)].c_str();
        };
        bool dbl = false;
        if (F.empty())
            text_colored(grey(110), "none yet");
        else if (list("favorites", std::fmax(remaining_height() - 4.f, 40.f), static_cast<int>(F.size()), &sel_favorite, fill, &rows, &dbl, 30.f) &&
                 sel_favorite >= 0 && sel_favorite < static_cast<int>(F.size())) {
            picked_copy = F[static_cast<size_t>(sel_favorite)];
            picked = &picked_copy;
            sel_result = -1;
        }
        if (dbl && sel_favorite >= 0 && sel_favorite < static_cast<int>(F.size()))
            radio::play(F[static_cast<size_t>(sel_favorite)]);
    }
    group_end();

    // ---- middle: the search and the filters
    group_begin("search", kThirdX2, top, kThirdW);
    if (text_input("name", query, sizeof(query)))
        edited_at = now;
    {
        struct Rows {
            const std::vector<radio::Choice>* v;
            const std::vector<std::string>* counts;
            const char* any;
        };
        const auto fill = [](int i, void* user, ListRow& out) {
            const auto* r = static_cast<const Rows*>(user);
            if (i == 0) {
                out.text = r->any;
                return;
            }
            out.text = (*r->v)[static_cast<size_t>(i - 1)].name.c_str();
            out.tag = (*r->counts)[static_cast<size_t>(i - 1)].c_str();
        };
        Rows countries{&L.countries, &country_counts, "any country"};
        Rows genres{&L.genres, &genre_counts, "any genre"};
        country = std::clamp(country, 0, static_cast<int>(L.countries.size()));
        genre = std::clamp(genre, 0, static_cast<int>(L.genres.size()));
        text_colored(grey(185), "country");
        ImGui::PushID("country");
        list("countries", 120.f, static_cast<int>(L.countries.size()) + 1, &country, fill, &countries);
        ImGui::PopID();
        space(2.f);
        text_colored(grey(185), "genre");
        ImGui::PushID("genre");
        list("genres", 120.f, static_cast<int>(L.genres.size()) + 1, &genre, fill, &genres);
        ImGui::PopID();
        if (L.loading)
            text_colored(grey(120), "loading the lists...");
        else if (L.failed)
            text_colored(IM_COL32(235, 110, 110, 255), "no answer from the directory");
    }
    group_end();

    // the search goes out once the filters rest
    const std::string code = country > 0 ? L.countries[static_cast<size_t>(country - 1)].key : std::string();
    const std::string tag = genre > 0 ? L.genres[static_cast<size_t>(genre - 1)].key : std::string();
    const std::string key = std::string(query) + '\x1f' + code + '\x1f' + tag;
    if (key != sent && now - edited_at > 0.5) {
        sent = key;
        sel_result = -1;
        radio::search(query, code, tag);
    }

    // ---- right: the stations
    group_begin("stations", kThirdX3, top, kThirdW);
    if (R.searching)
        text_colored(grey(120), "searching...");
    else if (R.failed)
        text_colored(IM_COL32(235, 110, 110, 255), "no answer from the directory");
    else
        text_colored(grey(120), "%d stations", static_cast<int>(R.stations.size()));
    {
        struct Rows {
            const std::vector<radio::Station>* v;
            const std::vector<std::string>* lines;
            const std::string* playing;
        } rows{&R.stations, &result_lines, &P.station.uuid};
        const auto fill = [](int i, void* user, ListRow& out) {
            const auto* r = static_cast<const Rows*>(user);
            const radio::Station& s = (*r->v)[static_cast<size_t>(i)];
            out.text = s.name.c_str();
            out.sub = (*r->lines)[static_cast<size_t>(i)].c_str();
            if (s.uuid == *r->playing)
                out.color = accent();
        };
        bool dbl = false;
        if (list("stations", std::fmax(remaining_height() - 4.f, 60.f), static_cast<int>(R.stations.size()), &sel_result, fill, &rows, &dbl, 30.f) &&
            sel_result >= 0 && sel_result < static_cast<int>(R.stations.size())) {
            picked_copy = R.stations[static_cast<size_t>(sel_result)];
            picked = &picked_copy;
            sel_favorite = -1;
        }
        if (dbl && sel_result >= 0 && sel_result < static_cast<int>(R.stations.size()))
            radio::play(R.stations[static_cast<size_t>(sel_result)]);
    }
    group_end();
}

// The radio's own settings, for the search (the page itself asks the directory for its lists).
void radio_settings(float top) {
    auto& S = cfg::get();
    group_begin("radio", kThirdX1, top, kThirdW);
    checkbox("Radio button in CS2's menu", &S.radio_button);
    if (slider_int("volume", &S.radio_volume, 0, 100, "%d%%"))
        radio::set_volume(S.radio_volume);
    group_end();
}

// ---- hud -----------------------------------------------------------------------------------------------------------------
// Three pages: "screen" (one box per thing on the screen: the readouts and the spectator list, the media player, the keystrokes, the
// watermark, the velocity graph), "velocity" and "indicators".
void page_hud_screen(float top);
void page_hud_velocity(float top);
void page_hud_indicators(float top);

void hud_page(int sub, float top) {
    if (sub == 1)
        page_hud_velocity(top);
    else if (sub == 2)
        page_hud_indicators(top);
    else
        page_hud_screen(top);
}

void page_hud() {
    auto& S = cfg::get();
    static const char* names[] = {"screen", "velocity", "indicators"};
    const bool lit[3] = {S.spectator_list || S.keybinds || S.hitlog || S.media || S.keys || S.wm || S.graph, S.hud_speed, S.hud_indicators};
    g_hud_sub = g_hud_sub < 0 || g_hud_sub > 2 ? 0 : g_hud_sub;
    sub_tabs(names, 3, &g_hud_sub, kMargin, content_top() - 2.f, kFullW, lit);
    hud_page(g_hud_sub, content_top() + 26.f); // below the strip
}

// The velocity under the crosshair (ui/indicators.cpp): its colours, its place and the text both it and the indicators use.
void page_hud_velocity(float top) {
    auto& S = cfg::get();

    group_begin("velocity", kThirdX1, top, kThirdW);
    checkbox_color("Velocity", &S.hud_speed, &S.velo_color, false);
    {
        Dim opts(!S.hud_speed);
        checkbox("Take-off speed", &S.velo_takeoff);
        checkbox("Fade with speed", &S.velo_fade);
        slider_int("speed threshold", &S.velo_threshold, 0, 500, "%d u/s");
        static const char* reset_velo[] = {"Reset position"};
        if (button_row(reset_velo, 1) == 0)
            S.velo_x = S.velo_y = -1.f;
    }
    group_end();

    group_begin("colors", kThirdX2, top, kThirdW);
    {
        Dim opts(!S.hud_speed);
        checkbox("3-color", &S.velo_3color);
        {
            Dim three(!S.velo_3color || S.velo_2color);
            ImGui::PushID("three");
            checkbox("Custom colors", &S.velo_3color_custom);
            {
                Dim custom(!S.velo_3color_custom);
                color_row("speeding up", &S.velo_up);
                color_row("slowing down", &S.velo_down);
                color_row("steady", &S.velo_stable);
            }
            ImGui::PopID();
        }
        checkbox("2-color", &S.velo_2color);
        {
            Dim two(!S.velo_2color);
            ImGui::PushID("two");
            checkbox("Custom colors", &S.velo_2color_custom);
            {
                Dim custom(!S.velo_2color_custom);
                color_row("low", &S.velo_low);
                color_row("high", &S.velo_high);
            }
            ImGui::PopID();
        }
    }
    group_end();

    group_begin("text", kThirdX3, top, kThirdW);
    slider_int("size", &S.vi_text_size, 12, 64, "%d px");
    checkbox("Shadow", &S.vi_shadow);
    checkbox("Outline", &S.vi_outline);
    checkbox("Bold", &S.vi_bold);
    group_end();
}

// The feature indicators (ui/indicators.cpp): which tags and their colours, the layout, the detected flash and its particles.
void page_hud_indicators(float top) {
    auto& S = cfg::get();
    const bool off = !S.hud_indicators;

    group_begin("indicators", kThirdX1, top, kThirdW);
    checkbox("Indicators", &S.hud_indicators);
    {
        Dim opts(off);
        for (int i = 0; i < indicators::kCount; ++i) {
            ImGui::PushID(i);
            checkbox_color(indicators::kLabels[i], &S.ind_on[i], &S.ind_color[i], false);
            ImGui::PopID();
        }
    }
    group_end();

    group_begin("layout", kThirdX2, top, kThirdW);
    {
        Dim opts(off);
        static const char* layouts[] = {"row", "stacked"};
        combo("layout", &S.ind_layout, layouts, 2);
        static const char* reset_ind[] = {"Reset position"};
        if (button_row(reset_ind, 1) == 0)
            S.ind_x = S.ind_y = -1.f;
        slider_int("spacing", &S.ind_spacing, 10, 80, "%d px");
        slider_int("fade", &S.ind_fade, 0, 40, "%d");
    }
    const float y = group_end() + kGroupGap;

    group_begin("detected", kThirdX2, y, kThirdW);
    {
        Dim opts(off);
        checkbox_color("Detected", &S.ind_detected, &S.ind_detected_color, false);
        Dim det(!S.ind_detected);
        slider_int("duration", &S.ind_detected_cs, 5, 120, "%d0 ms");
    }
    group_end();

    group_begin("particles", kThirdX3, top, kThirdW);
    {
        Dim opts(off || !S.ind_detected);
        checkbox("Particles", &S.ind_particles);
        Dim parts(!S.ind_particles);
        slider_int("amount", &S.ind_particle_amount, 1, 60, "%d");
        slider_int("spread", &S.ind_particle_spread, 2, 80, "%d px");
        slider_int("life", &S.ind_particle_life, 5, 200, "%d0 ms");
    }
    group_end();
}

// The screen page: one box per thing on the screen (all of a thing's options in one place, the ones that only matter with another option
// greyed until it is on).
void page_hud_screen(float top) {
    auto& S = cfg::get();

    group_begin("on screen", kThirdX1, top, kThirdW);
    checkbox("Spectator list", &S.spectator_list);
    checkbox("Keybinds", &S.keybinds);
    checkbox("Hit logs", &S.hitlog);
    checkbox("Hit logs in chat", &S.hitlog_chat);
    float y = group_end() + kGroupGap;

    group_begin("moving the boxes", kThirdX1, y, kThirdW);
    checkbox("Snap while dragging", &S.snap);
    y = group_end() + kGroupGap;

    group_begin("media player", kThirdX1, y, kThirdW);
    checkbox("Media player", &S.media);
    {
        Dim opts(!S.media);
        slider_int("background", &S.media_alpha, 10, 100, "%d%%");
        static const char* reset_media[] = {"Reset position"};
        if (button_row(reset_media, 1) == 0)
            S.media_x = S.media_y = -1.f;
    }
    group_end();

    group_begin("keystrokes", kThirdX2, top, kThirdW);
    checkbox("Show keystrokes", &S.keys);
    {
        Dim opts(!S.keys);
        slider_int("key size", &S.keys_size, 18, 64, "%d px");
        slider_int("released keys", &S.keys_alpha, 10, 100, "%d%%");
        static const char* reset_keys[] = {"Reset position"};
        if (button_row(reset_keys, 1) == 0)
            S.keys_x = S.keys_y = -1.f;
    }
    const float yw = group_end() + kGroupGap;

    group_begin("watermark", kThirdX2, yw, kThirdW);
    checkbox("Watermark", &S.wm);
    {
        Dim opts(!S.wm);
        checkbox("Username", &S.wm_name);
        checkbox("Ping", &S.wm_ping);
        checkbox("Velocity", &S.wm_velocity);
        checkbox("Server tick rate", &S.wm_tick);
        checkbox("Time", &S.wm_time);
        checkbox("Fps", &S.wm_fps);
        static const char* corners[] = {"top right", "top left"};
        if (combo("position", &S.wm_position, corners, 2))
            S.wm_x = S.wm_y = -1.f; // back to that corner
    }
    group_end();

    group_begin("velocity graph", kThirdX3, top, kThirdW);
    checkbox("Show velocity graph", &S.graph);
    {
        Dim opts(!S.graph);
        checkbox("Gradient under the line", &S.graph_fill);
        checkbox("Current speed", &S.graph_value);
        static const char* scales[] = {"auto", "fixed"};
        combo("scale", &S.graph_scale, scales, 2);
        {
            Dim fixed(S.graph_scale == 0);
            slider_int("fixed top speed", &S.graph_max, 200, 1500, "%d u/s");
        }
        slider_int("width", &S.graph_w, 160, 800, "%d px");
        slider_int("height", &S.graph_h, 60, 300, "%d px");
        slider_int("history", &S.graph_seconds, 1, 15, "%d s");
        slider_int("background", &S.graph_alpha, 10, 100, "%d%%");
        static const char* reset_graph[] = {"Reset position"};
        if (button_row(reset_graph, 1) == 0)
            S.graph_x = S.graph_y = -1.f;
    }
    const float yc = group_end() + kGroupGap;

    group_begin("csgo hud", kThirdX3, yc, kThirdW);
    checkbox("CS:GO hud", &S.csgo_hud);
    group_end();
}

// ---- settings ------------------------------------------------------------------------------------------------------------
// The configs box: the list (double click loads one), what to do with the one picked, a name field for Create / Rename, and Export /
// Import through the clipboard. The config in use is saved by itself a second after a change (cfg::autosave in the overlay).
void configs_box(float x, float y) {
    group_begin("configs", x, y, kThirdW);
    static std::vector<std::string> names;
    static double listed_at = -10.0;
    static int sel = -1;
    static char name_buf[33] = "";
    static std::string status;
    static double status_until = 0.0;
    static double delete_armed_until = 0.0;
    const double now = ImGui::GetTime();
    const auto say = [&](std::string text) {
        status = std::move(text);
        status_until = now + 4.0;
    };
    const auto relist = [&]() {
        names = cfg::configs();
        listed_at = now;
        sel = -1;
        for (size_t i = 0; i < names.size(); ++i)
            if (names[i] == cfg::current_config())
                sel = static_cast<int>(i);
    };
    if (now - listed_at > 2.0) // the folder is read again now and then (files copied in by hand show up)
        relist();
    sel = names.empty() ? -1 : std::clamp(sel, 0, static_cast<int>(names.size()) - 1);

    struct Rows {
        const std::vector<std::string>* names;
    } rows{&names};
    const auto fill = [](int i, void* user, ListRow& out) {
        const auto* r = static_cast<const Rows*>(user);
        const std::string& n = (*r->names)[static_cast<size_t>(i)];
        out.text = n.c_str();
        out.tag = n == cfg::current_config() ? "in use" : nullptr;
    };
    bool double_clicked = false;
    list("configs", 6.f * 16.f + 2.f, static_cast<int>(names.size()), &sel, fill, &rows, &double_clicked);
    const std::string picked = sel >= 0 && sel < static_cast<int>(names.size()) ? names[static_cast<size_t>(sel)] : std::string();

    const auto load = [&]() {
        if (picked.empty())
            say("No config selected.");
        else if (cfg::load_config(picked) == cfg::ConfigResult::Ok)
            say("Loaded \"" + picked + "\".");
        else
            say("Config not found.");
        relist();
    };
    if (double_clicked)
        load();

    const bool delete_armed = now < delete_armed_until;
    const char* actions[] = {"Load", "Save", delete_armed ? "Sure?" : "Delete"};
    switch (button_row(actions, 3)) {
    case 0: load(); break;
    case 1:
        if (picked.empty())
            say("No config selected.");
        else if (cfg::save_config(picked) == cfg::ConfigResult::Ok)
            say("Saved \"" + picked + "\".");
        else
            say("Saving failed.");
        relist();
        break;
    case 2:
        if (picked.empty()) {
            say("No config selected.");
        } else if (!delete_armed) {
            delete_armed_until = now + 3.0;
        } else {
            delete_armed_until = 0.0;
            say(cfg::delete_config(picked) == cfg::ConfigResult::Ok ? "Deleted \"" + picked + "\"." : std::string("Deleting failed."));
            relist();
        }
        break;
    default: break;
    }

    text_input("name", name_buf, sizeof(name_buf));
    static const char* naming[] = {"Create", "Rename"};
    switch (button_row(naming, 2)) {
    case 0:
        switch (cfg::create_config(name_buf)) {
        case cfg::ConfigResult::Ok: say("Created \"" + std::string(name_buf) + "\"."); name_buf[0] = 0; break;
        case cfg::ConfigResult::Exists: say("That name is taken."); break;
        case cfg::ConfigResult::BadName: say("Invalid name."); break;
        default: say("Saving failed."); break;
        }
        relist();
        break;
    case 1:
        if (picked.empty()) {
            say("No config selected.");
            break;
        }
        switch (cfg::rename_config(picked, name_buf)) {
        case cfg::ConfigResult::Ok: say("Renamed to \"" + std::string(name_buf) + "\"."); name_buf[0] = 0; break;
        case cfg::ConfigResult::Exists: say("That name is taken."); break;
        case cfg::ConfigResult::BadName: say("Invalid name."); break;
        default: say("Renaming failed."); break;
        }
        relist();
        break;
    default: break;
    }

    static const char* sharing[] = {"Export", "Import"};
    switch (button_row(sharing, 2)) {
    case 0:
        say(clipboard::set_text(cfg::export_code()) ? "Copied to the clipboard." : "The clipboard is busy, try again.");
        break;
    case 1: {
        const cfg::ImportResult r = cfg::import_as_config(clipboard::get_text());
        switch (r.status) {
        case cfg::ImportStatus::Ok: say("Imported as \"" + r.name + "\"."); break;
        case cfg::ImportStatus::Empty: say("The clipboard is empty."); break;
        case cfg::ImportStatus::NotACode: say("No config in the clipboard."); break;
        case cfg::ImportStatus::OldCode: say("Old code: export it again."); break;
        case cfg::ImportStatus::Damaged: say("That code is damaged."); break;
        case cfg::ImportStatus::SaveFailed: say("Saving failed."); break;
        }
        relist();
        break;
    }
    default: break;
    }
    if (now < status_until)
        note(status.c_str());
    group_end();
}

#ifndef DOLIPRANE_UC // the UC build has no discord invite
// The Discord logo in its blurple, fitted into `box`; the eyes in the button's colour.
void draw_discord_logo(ImDrawList* dl, const ImRect& box, ImU32 bg) {
    namespace L = discord_logo;
    float h = box.GetHeight(), w = h * L::kAspect;
    if (w > box.GetWidth()) {
        w = box.GetWidth();
        h = w / L::kAspect;
    }
    const ImVec2 o(box.Min.x + (box.GetWidth() - w) * 0.5f, box.Min.y + (box.GetHeight() - h) * 0.5f);
    const auto at = [&](const float* p) { return ImVec2(o.x + p[0] * w, o.y + p[1] * h); };
    const ImU32 blurple = IM_COL32(88, 101, 242, 255);
    // the fill without anti-aliasing (its fringe spikes on the thin triangles)
    const ImDrawListFlags flags = dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for (const auto& t : L::kTriangles)
        dl->AddTriangleFilled(at(L::kOutline[t[0]]), at(L::kOutline[t[1]]), at(L::kOutline[t[2]]), blurple);
    dl->Flags = flags;
    // the smooth edge, a line per side (one closed line spikes at the sharp corners)
    const size_t n = std::size(L::kOutline);
    for (size_t i = 0; i < n; ++i)
        dl->AddLine(at(L::kOutline[i]), at(L::kOutline[(i + 1) % n]), blurple, 1.f);
    for (const auto* eye : {&L::kEyeLeft, &L::kEyeRight}) {
        ImVec2 e[std::size(L::kEyeLeft)];
        for (size_t i = 0; i < std::size(e); ++i)
            e[i] = at((*eye)[i]);
        dl->AddConvexPolyFilled(e, static_cast<int>(std::size(e)), bg);
    }
}
#endif

bool page_settings() {
    auto& S = cfg::get();
    bool unload = false;
    const float top = content_top();

    // left: the menu itself
    group_begin("menu", kThirdX1, top, kThirdW);
    accent_picker("menu color", &S.menu_color);
    space(4.f);
    key_field("menu key", &S.menu_key);
    key_field("panic key", &S.unload_key);
    space(2.f);
    {
        static const char* sizes[] = {"100%", "125%", "150%", "175%", "200%"};
        static int size = 0; // static: the dropdown is told apart by this value's address
        size = (std::clamp(S.menu_scale, 100, 200) - 100 + 12) / 25;
        if (combo("menu size", &size, sizes, 5))
            S.menu_scale = 100 + size * 25;
    }
#ifdef DOLIPRANE_UC
    group_end();
#else
    const float yd = group_end() + kGroupGap;

    group_begin("discord", kThirdX1, yd, kThirdW);
    if (icon_button("Join the server", draw_discord_logo))
        ShellExecuteA(nullptr, "open", "https://discord.gg/gyvbjcqCcF", nullptr, nullptr, SW_SHOWNORMAL);
    group_end();
#endif

    // middle: the configs
    configs_box(kThirdX2, top);

    // right: leaving, resetting, safety
    group_begin("danger zone", kThirdX3, top, kThirdW);
    {
        static double reset_armed_until = 0.0;
        const double now = ImGui::GetTime();
        const bool reset_armed = now < reset_armed_until;
        const char* buttons[] = {reset_armed ? "Sure?" : "Reset all", "Unload DLL"};
        switch (button_row(buttons, 2)) {
        case 0:
            if (!reset_armed) {
                reset_armed_until = now + 3.0;
            } else {
                reset_armed_until = 0.0;
                cfg::reset_defaults();
            }
            break;
        case 1: unload = true; break;
        default: break;
        }
    }
    const float ys = group_end() + kGroupGap;

    group_begin("safety", kThirdX3, ys, kThirdW);
    checkbox("Pause 3s after a fault", &S.paranoid);
    group_end();

    return unload;
}

// ---- misc ----------------------------------------------------------------------------------------------------------------
// Three pages: "effects" (kill effects, hit sounds), "radio" and "other" (auto accept, the name changer, Discord, the buddy).
void page_misc_other(float top) {
    auto& S = cfg::get();
    group_begin("auto accept", kThirdX1, top, kThirdW);
    checkbox("Auto accept", &S.autoaccept);
    const float y = group_end() + kGroupGap;

    group_begin("name changer", kThirdX1, y, kThirdW);
    text_input("new name", S.namechanger_name, sizeof(S.namechanger_name));
    if (S.namechanger_on && S.namechanger_applied[0])
        text_colored(IM_COL32(110, 220, 110, 255), "%s", S.namechanger_applied);
    static const char* name_buttons[] = {"Set name", "Reset"};
    switch (button_row(name_buttons, 2)) {
    case 0: ui::namechanger::set_name(S.namechanger_name); break;
    case 1: ui::namechanger::reset_name(); break;
    default: break;
    }
    const float yc = group_end() + kGroupGap;

    group_begin("clan tag", kThirdX1, yc, kThirdW);
    checkbox("Clan tag", &S.clantag);
    {
        Dim opts(!S.clantag);
        text_input("text", S.clantag_text, sizeof(S.clantag_text));
        combo("animation", &S.clantag_anim, ui::clantag::kAnimations, ui::clantag::kAnimationCount);
        slider_int("speed", &S.clantag_speed, 150, 1000, "%d ms");
    }
    group_end();

    group_begin("discord", kThirdX2, top, kThirdW);
    checkbox("Rich presence", &S.discord);
    {
        Dim opts(!S.discord);
        text_input("first line", S.discord_details, sizeof(S.discord_details));
        text_input("second line", S.discord_state, sizeof(S.discord_state));
        if (S.discord) {
            const std::string st = discord::status();
            text_colored(st == "connected" ? IM_COL32(110, 220, 110, 255) : IM_COL32(230, 200, 110, 255), "%s", st.c_str());
        }
    }
    group_end();

    group_begin("buddy", kThirdX3, top, kThirdW);
    checkbox("Buddy", &S.buddy);
    {
        Dim opts(!S.buddy);
        combo("species", &S.buddy_species, buddy::kSpeciesNames, buddy::kSpeciesCount);
        text_input("name", S.buddy_name, sizeof(S.buddy_name));
    }
    group_end();
}

void misc_page(int sub, float top) {
    if (sub == 1)
        page_radio(top);
    else if (sub == 2)
        page_misc_other(top);
    else
        effects_page(top);
}

void page_misc() {
    auto& S = cfg::get();
    static const char* names[] = {"effects", "radio", "other"};
    const radio::Status st = radio::player().status;
    const bool lit[3] = {S.fx_victim || S.fx_local || S.hitsound, S.radio_button || st == radio::Status::Playing || st == radio::Status::Connecting,
                         S.autoaccept || S.discord || S.buddy || S.clantag};
    g_misc_sub = g_misc_sub < 0 || g_misc_sub > 2 ? 0 : g_misc_sub;
    sub_tabs(names, 3, &g_misc_sub, kMargin, content_top() - 2.f, kFullW, lit);
    misc_page(g_misc_sub, content_top() + 26.f); // below the strip
}

} // namespace

const char* const kTabNames[kTabCount] = {"movement", "aim", "visuals", "hud", "misc", "inventory", "lua", "settings"};

void init_fonts() { skin::init_fonts(); }

void apply_style() { skin::apply_style(); }

void preview_select_tab(int index) { g_force_tab = index; }
void preview_select_hud_page(int page) {
    if (page == 3 || page == 4) { // the radio (3) and the other page (4), now on the misc tab
        g_force_tab = kTabMisc;
        g_misc_sub = page == 3 ? 1 : 2;
    } else {
        g_hud_sub = page;
    }
}

void show_radio_page() {
    g_force_tab = kTabMisc;
    g_misc_sub = 1;
}

namespace {

constexpr int kNav = 16; // a search result's page: tab * kNav + the tab's page

// The search: every page of every tab (but the inventory and the scripts) one after the other, only what matches. A click on a result
// opens its page.
bool draw_search(int& tab) {
    const float top = content_top();
    skin::search_begin();
    skin::search_area("movement", kTabMovement * kNav);
    page_movement();
    skin::search_area("aim", kTabAim * kNav);
    page_aim();
    for (int i = 0; i < kVisualsPageCount; ++i) {
        skin::search_area(kVisualsPages[i], kTabVisuals * kNav + i);
        visuals_page(i, top);
    }
    static const char* const hud[] = {"screen", "velocity", "indicators"};
    for (int i = 0; i < 3; ++i) {
        skin::search_area(hud[i], kTabHud * kNav + i);
        hud_page(i, top);
    }
    skin::search_area("effects", kTabMisc * kNav);
    effects_page(top);
    skin::search_area("radio", kTabMisc * kNav + 1);
    radio_settings(top);
    skin::search_area("other", kTabMisc * kNav + 2);
    page_misc_other(top);
    skin::search_area("settings", kTabSettings * kNav);
    const bool unload = page_settings();
    const int nav = skin::search_end();
    if (nav >= 0) {
        tab = nav / kNav;
        const int sub = nav % kNav;
        if (tab == kTabVisuals)
            visuals_sub() = sub;
        else if (tab == kTabHud)
            g_hud_sub = sub;
        else if (tab == kTabMisc)
            g_misc_sub = sub;
        skin::search_clear();
    }
    return unload;
}

} // namespace

bool draw_menu(bool& open) {
    bool unload = false;
    static int tab = kTabMovement;
    if (g_force_tab >= 0) {
        tab = g_force_tab;
        g_force_tab = -1;
    }
    tab = tab < 0 || tab >= kTabCount ? kTabMovement : tab;
    skin::set_accent(cfg::get().menu_color);
    icons::pump(); // item pictures the helper thread finished become textures

    static int shown_tab = -1;
    if (tab != shown_tab) {
        shown_tab = tab;
        skin::page_changed();
    }
    if (skin::begin_window("##cs2movement", "doliprane", ImVec2(kWinW, kWinH), &open)) {
        static const char* const kStages[kTabCount] = {"menu: movement", "menu: aim",       "menu: visuals", "menu: hud",
                                                        "menu: misc",     "menu: inventory", "menu: lua",     "menu: settings"};
        if (skin::search_text()[0]) {
            watchdog::stage(watchdog::kRender, "menu: search");
            unload = draw_search(tab);
        } else {
            watchdog::stage(watchdog::kRender, kStages[tab]);
            switch (tab) {
            case kTabMovement: page_movement(); break;
            case kTabAim: page_aim(); break;
            case kTabVisuals: page_visuals(); break;
            case kTabHud: page_hud(); break;
            case kTabMisc: page_misc(); break;
            case kTabInventory: page_inventory(); break;
            case kTabLua: luaapi::draw_page(); break;
            default: unload = page_settings(); break;
            }
        }
        skin::content_end();
        bool tab_clicked = false;
        skin::tab_bar(kTabNames, kTabCount, &tab, &tab_clicked);
        if (tab_clicked)
            skin::search_clear(); // a tab clicked during a search: that tab
        const ImVec2 wp = ImGui::GetWindowPos();
        buddy::draw(ImGui::GetWindowDrawList(), wp, ImVec2(wp.x + kWinW, wp.y + kWinH));
    }
    skin::end_window();
    return unload;
}

} // namespace ui
