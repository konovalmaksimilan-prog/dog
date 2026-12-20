#include "menu.hpp"

#include "../config.hpp"
#include "../core/watchdog.hpp"
#include "clipboard.hpp"
#include "icons.hpp"
#include "inventory_page.hpp"
#include "layout.hpp"
#include "skin.hpp"

#include <imgui.h>

#include <algorithm>
#include <string>
#include <vector>

namespace ui {

const char* const kTabNames[kTabCount] = {"movement", "inventory", "settings"};

namespace {

using namespace skin;
using namespace layout;

void page_movement() {
    auto& S = cfg::get();
    const float top = content_top();
    group_begin("bunnyhop", kThirdX1, top, kThirdW);
    checkbox("Master switch", &S.master);
    {
        Dim off(!S.master);
        feature("Subtick bhop", S.bhop);
    }
    space(4.f);
    note("Hold jump. On the ground the press is at the start of the tick; in the air it is placed just after the predicted landing.");
    group_end();
}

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
    if (now - listed_at > 2.0)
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

bool page_settings() {
    auto& S = cfg::get();
    bool unload = false;
    const float top = content_top();

    group_begin("menu", kThirdX1, top, kThirdW);
    accent_picker("menu color", &S.menu_color);
    space(4.f);
    key_field("menu key", &S.menu_key);
    key_field("panic key", &S.unload_key);
    space(2.f);
    {
        static const char* sizes[] = {"100%", "125%", "150%", "175%", "200%"};
        static int size = 0;
        size = (std::clamp(S.menu_scale, 100, 200) - 100 + 12) / 25;
        if (combo("menu size", &size, sizes, 5))
            S.menu_scale = 100 + size * 25;
    }
    group_end();

    configs_box(kThirdX2, top);

    group_begin("danger zone", kThirdX3, top, kThirdW);
    {
        static double reset_armed_until = 0.0;
        const double now = ImGui::GetTime();
        const bool reset_armed = now < reset_armed_until;
        const char* buttons[] = {reset_armed ? "Sure?" : "Reset all", "Unload DLL"};
        switch (button_row(buttons, 2)) {
        case 0:
            if (!reset_armed)
                reset_armed_until = now + 3.0;
            else {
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

constexpr int kNav = 16;

bool draw_search(int& tab) {
    const float top = content_top();
    (void)top;
    search_begin();
    search_area("movement", kTabMovement * kNav);
    page_movement();
    search_area("inventory", kTabInventory * kNav);
    page_inventory();
    search_area("settings", kTabSettings * kNav);
    const bool unload = page_settings();
    const int nav = search_end();
    if (nav >= 0) {
        tab = nav / kNav;
        search_clear();
    }
    return unload;
}

} // namespace

void init_fonts() { skin::init_fonts(); }
void apply_style() { skin::apply_style(); }

bool draw_menu(bool& open) {
    bool unload = false;
    static int tab = kTabMovement;
    tab = tab < 0 || tab >= kTabCount ? kTabMovement : tab;
    skin::set_accent(cfg::get().menu_color);
    icons::pump();

    static int shown_tab = -1;
    if (tab != shown_tab) {
        shown_tab = tab;
        skin::page_changed();
    }
    if (skin::begin_window("##cs2movement", "doliprane", ImVec2(layout::kWinW, layout::kWinH), &open)) {
        static const char* const kStages[kTabCount] = {"menu: movement", "menu: inventory", "menu: settings"};
        if (skin::search_text()[0]) {
            watchdog::stage(watchdog::kRender, "menu: search");
            unload = draw_search(tab);
        } else {
            watchdog::stage(watchdog::kRender, kStages[tab]);
            switch (tab) {
            case kTabMovement: page_movement(); break;
            case kTabInventory: page_inventory(); break;
            default: unload = page_settings(); break;
            }
        }
        skin::content_end();
        bool tab_clicked = false;
        skin::tab_bar(kTabNames, kTabCount, &tab, &tab_clicked);
        if (tab_clicked)
            skin::search_clear();
    }
    skin::end_window();
    return unload;
}

} // namespace ui
