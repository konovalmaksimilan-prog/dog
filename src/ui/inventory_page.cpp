#include "inventory_page.hpp"

#include "../config.hpp"
#include "../inventory/inventory.hpp"
#include "../visuals/weapon_models.hpp"
#include "icons.hpp"
#include "layout.hpp"
#include "skin.hpp"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace ui {
namespace {

using namespace skin;
using namespace layout;

constexpr float kTop = 62.f;                          // below the sub-tab strip
constexpr float kFull = kWinW - 2.f * kMargin;
constexpr float kColGap = 10.f;
constexpr float kPictureRow = 30.f;                   // list rows with a picture
constexpr float kItemRow = 42.f;                      // the "your items" rows (two lines, a bigger picture)

// ---- small helpers -------------------------------------------------------------------------------------------------------------
ImU32 rarity_color(int rarity) {
    switch (rarity) {
    case 1: return IM_COL32(176, 195, 217, 255); // consumer
    case 2: return IM_COL32(110, 165, 225, 255); // industrial
    case 3: return IM_COL32(105, 135, 255, 255); // mil-spec
    case 4: return IM_COL32(165, 105, 255, 255); // restricted
    case 5: return IM_COL32(225, 80, 242, 255);  // classified
    case 6: return IM_COL32(240, 100, 100, 255); // covert
    case 7: return IM_COL32(235, 185, 70, 255);  // contraband
    default: return 0;
    }
}

const char* rarity_name(int rarity) {
    switch (rarity) {
    case 1: return "consumer";
    case 2: return "industrial";
    case 3: return "mil-spec";
    case 4: return "restricted";
    case 5: return "classified";
    case 6: return "covert";
    case 7: return "contraband";
    default: return "";
    }
}

const ImU32 kGold = IM_COL32(240, 200, 85, 255);

std::string lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::vector<std::string> tokens_of(const char* text) {
    std::vector<std::string> out;
    std::string cur;
    for (const char* p = text; *p; ++p) {
        if (*p == ' ') {
            if (!cur.empty())
                out.push_back(lower(cur));
            cur.clear();
        } else {
            cur += *p;
        }
    }
    if (!cur.empty())
        out.push_back(lower(cur));
    return out;
}

// Rows of a catalog that contain every word typed in the search box; rebuilt only when the box, the catalog or its size changed.
struct Pick {
    std::vector<int> rows;
    std::string key;
};

template <typename List>
void refilter(Pick& pick, const List& list, const char* filter, int source_id, bool* rebuilt = nullptr) {
    const std::string key = std::string(filter) + "|" + std::to_string(source_id) + "|" + std::to_string(list.size());
    if (key == pick.key) {
        if (rebuilt)
            *rebuilt = false;
        return;
    }
    pick.key = key;
    pick.rows.clear();
    const std::vector<std::string> words = tokens_of(filter);
    for (size_t i = 0; i < list.size(); ++i) {
        if (!words.empty()) {
            const std::string name = lower(list[i].name);
            bool all = true;
            for (const std::string& w : words)
                if (name.find(w) == std::string::npos) {
                    all = false;
                    break;
                }
            if (!all)
                continue;
        }
        pick.rows.push_back(static_cast<int>(i));
    }
    if (rebuilt)
        *rebuilt = true;
}

// The picture slot of a list row: the item's picture once it is loaded, a grey placeholder meanwhile, nothing when it has none.
void set_picture(ListRow& out, const std::string& path) {
    out.icon = true;
    if (path.empty()) {
        out.picture_none = true;
        return;
    }
    if (const icons::Icon* ic = icons::get(path)) {
        out.picture = ic->id;
        out.picture_w = ic->w;
        out.picture_h = ic->h;
    } else if (icons::missing(path)) {
        out.picture_none = true;
    }
}

// Gloves have no plain picture: their first finish stands for them (found once per glove).
const std::string& glove_icon(uint16_t id) {
    static std::unordered_map<uint16_t, std::string> cache;
    const auto it = cache.find(id);
    if (it != cache.end())
        return it->second;
    std::string icon;
    for (const inv::Finish& f : inv::finishes(id))
        if (f.id != 0 && !f.icon.empty()) {
            icon = f.icon;
            break;
        }
    return cache.emplace(id, std::move(icon)).first->second;
}

const std::string& definition_icon(const inv::Definition& d) { return d.icon.empty() && inv::kind_of(d.id) == inv::Kind::Gloves ? glove_icon(d.id) : d.icon; }

// "Sir Bloody Miami Darryl | The Professionals" -> the part before " | " on the first line, the rest under it.
struct Split {
    std::string first, second;
};
Split split_name(const std::string& name) {
    const size_t bar = name.find(" | ");
    if (bar == std::string::npos)
        return {name, {}};
    return {name.substr(0, bar), name.substr(bar + 3)};
}

struct DefCtx {
    const std::vector<inv::Definition>* src;
    const std::vector<int>* rows;
    std::vector<Split>* split; // per row, kept alive for the frame
};
void fill_def(int i, void* user, ListRow& out) {
    auto* c = static_cast<DefCtx*>(user);
    const inv::Definition& d = (*c->src)[static_cast<size_t>((*c->rows)[static_cast<size_t>(i)])];
    Split& s = (*c->split)[static_cast<size_t>(i)];
    s = split_name(d.name);
    out.text = s.first.c_str();
    out.sub = s.second.empty() ? nullptr : s.second.c_str();
    if (d.sides == inv::kEquipT)
        out.tag = "T";
    else if (d.sides == inv::kEquipCT)
        out.tag = "CT";
    set_picture(out, definition_icon(d));
}

struct FinishCtx {
    const std::vector<inv::Finish>* src;
    const std::vector<int>* rows;
    bool show_rarity;
    bool pictures;
};
void fill_finish(int i, void* user, ListRow& out) {
    const auto* c = static_cast<const FinishCtx*>(user);
    const inv::Finish& f = (*c->src)[static_cast<size_t>((*c->rows)[static_cast<size_t>(i)])];
    out.text = f.name.c_str();
    if (c->show_rarity) {
        out.color = rarity_color(f.rarity);
        out.stripe = rarity_color(f.rarity);
        out.sub = f.id == 0 ? nullptr : rarity_name(f.rarity);
    }
    if (c->pictures)
        set_picture(out, f.icon);
}

// ---- status colours ------------------------------------------------------------------------------------------------------------
const ImU32 kGreen = IM_COL32(110, 220, 110, 255);
const ImU32 kAmber = IM_COL32(230, 200, 110, 255);
const ImU32 kRed = IM_COL32(255, 130, 80, 255);

// ---- sub pages -----------------------------------------------------------------------------------------------------------------
enum Sub { kSubItems = 0, kSubAdd, kSubPros, kSubStickers, kSubModels };

struct Draft {
    int kind = 0; // 0 gun, 1 knife, 2 gloves, 3 agent, 4 music kit
    char def_filter[48] = "";
    char finish_filter[48] = "";
    char sticker_filter[48] = "";
    char name[24] = "";
    int def_sel = 0;
    int finish_sel = 0;
    int last_def = -1;
    int last_kind = -1;
    inv::Item item; // wear, seed, stat_trak, stickers
    int kills = 0;  // 0 = your real kills count up
    int count = 1;
    int equip = 0; // 0 no, 1 T, 2 CT, 3 both
    int sticker_slot = 0;
    Pick defs, finishes, stickers;
} g_draft;

const std::vector<inv::Definition>& definitions_for(int kind) {
    switch (kind) {
    case 0: return inv::guns();
    case 1: return inv::knives();
    case 2: return inv::gloves();
    default: return inv::agents();
    }
}

// ---- items ---------------------------------------------------------------------------------------------------------------------
struct ItemRows {
    std::vector<inv::Item> items;
    std::vector<std::string> names;
    std::vector<std::string> details; // the dim second line
    std::vector<std::string> tags;
    std::vector<std::string> icons;
    uint32_t revision = 0;
    bool built = false;
} g_rows;

int g_item_sel = 0;
uint64_t g_item_sel_id = 0;

// "covert   Factory New 0.0100   seed 661" / "knife" / "agent, CT"...: what the item is beyond its name.
std::string item_details(const inv::Item& it) {
    const inv::Kind kind = inv::kind_of(it.definition);
    std::string s;
    char buf[64];
    switch (kind) {
    case inv::Kind::Agent: s = "agent"; break;
    case inv::Kind::MusicKit: s = "music kit"; break;
    case inv::Kind::Knife: s = it.paintKit > 0 ? "knife" : "knife, vanilla"; break;
    case inv::Kind::Gloves: s = "gloves"; break;
    default: s = it.paintKit > 0 ? rarity_name(it.rarity) : "no finish"; break;
    }
    if ((kind == inv::Kind::Gun || kind == inv::Kind::Knife || kind == inv::Kind::Gloves) && it.paintKit > 0) {
        std::snprintf(buf, sizeof(buf), "   %s %.4f   seed %d", inv::wear_name(it.wear), it.wear, it.seed);
        s += buf;
    }
    if (it.stat_trak) {
        if (it.kills >= 0)
            std::snprintf(buf, sizeof(buf), "   StatTrak %d", it.kills);
        else
            std::snprintf(buf, sizeof(buf), "   StatTrak");
        s += buf;
    }
    return s;
}

void refresh_rows() {
    const uint32_t rev = inv::revision();
    if (g_rows.built && rev == g_rows.revision)
        return;
    g_rows.items = inv::items();
    g_rows.names.clear();
    g_rows.details.clear();
    g_rows.tags.clear();
    g_rows.icons.clear();
    for (const inv::Item& it : g_rows.items) {
        g_rows.names.push_back(inv::display_name(it) + (it.custom_name.empty() ? "" : "  \"" + it.custom_name + "\""));
        g_rows.details.push_back(item_details(it));
        std::string tag;
        if (it.equipped & inv::kEquipT)
            tag += "T";
        if (it.equipped & inv::kEquipCT)
            tag += tag.empty() ? "CT" : " CT";
        g_rows.tags.push_back(tag);
        std::string icon = inv::icon_path(it.definition, it.paintKit);
        if (icon.empty() && inv::kind_of(it.definition) == inv::Kind::Gloves)
            icon = glove_icon(it.definition); // plain gloves have no picture of their own
        g_rows.icons.push_back(std::move(icon));
    }
    g_rows.revision = rev;
    g_rows.built = true;
    // keep the same item selected when the list changed under it
    int sel = -1;
    for (size_t i = 0; i < g_rows.items.size(); ++i)
        if (g_rows.items[i].id == g_item_sel_id)
            sel = static_cast<int>(i);
    g_item_sel = sel >= 0 ? sel : std::min(g_item_sel, std::max(static_cast<int>(g_rows.items.size()) - 1, 0));
}

void fill_item(int i, void*, ListRow& out) {
    const size_t k = static_cast<size_t>(i);
    out.text = g_rows.names[k].c_str();
    out.sub = g_rows.details[k].c_str();
    out.tag = g_rows.tags[k].c_str();
    const inv::Kind kind = inv::kind_of(g_rows.items[k].definition);
    out.color = (kind == inv::Kind::Knife || kind == inv::Kind::Gloves) ? kGold : rarity_color(g_rows.items[k].rarity);
    out.stripe = out.color;
    set_picture(out, g_rows.icons[k]);
}

void page_items(const inv::Status& st) {
    group_begin("your items", kMargin, kTop, kFull);
    if (!st.enabled) { // it starts by itself at injection: still finding the game's functions, or that failed (the reason)
        if (st.starting || st.error.empty())
            text_colored(kAmber, "starting: finding the game's functions...");
        else
            text_colored(kRed, "%s", st.error.c_str());
        group_end();
        return;
    }
    refresh_rows();
    const int n = static_cast<int>(g_rows.items.size());
    text_colored(grey(150), "%d item%s, %d equipped.", n, n == 1 ? "" : "s", st.equipped);
    if (!st.error.empty())
        text_colored(kAmber, "%s", st.error.c_str());
    const float btn_h = 24.f;
    const float h = std::fmax(remaining_height() - btn_h, 60.f);
    if (n == 0) {
        space(h);
    } else {
        bool dbl = false;
        if (list("items", h, n, &g_item_sel, fill_item, nullptr, &dbl, kItemRow) || dbl)
            g_item_sel_id = g_rows.items[static_cast<size_t>(g_item_sel)].id;
        if (dbl) {
            const inv::Item& it = g_rows.items[static_cast<size_t>(g_item_sel)];
            inv::equip(it.id, it.equipped ? uint8_t{0} : inv::kEquipBoth);
        }
    }
    // Remove all throws every item away: a second click within four seconds
    static double remove_all_armed_until = 0.0;
    const bool armed = ImGui::GetTime() < remove_all_armed_until;
    const char* labels[] = {"Equip T", "Equip CT", "Equip both", "Take off", "Remove", armed ? "Click again" : "Remove all", "Reapply"};
    const int pressed = button_row(labels, 7);
    if (pressed == 6) {
        inv::reapply(); // everything equipped, put on again in the match you are in
    } else if (pressed == 5) {
        if (armed && n > 0) {
            inv::remove_all();
            remove_all_armed_until = 0.0;
        } else if (n > 0) {
            remove_all_armed_until = ImGui::GetTime() + 4.0;
        }
    } else if (pressed >= 0 && n > 0 && g_item_sel >= 0 && g_item_sel < n) {
        const inv::Item& it = g_rows.items[static_cast<size_t>(g_item_sel)];
        switch (pressed) {
        case 0: inv::equip(it.id, static_cast<uint8_t>(it.equipped | inv::kEquipT)); break;
        case 1: inv::equip(it.id, static_cast<uint8_t>(it.equipped | inv::kEquipCT)); break;
        case 2: inv::equip(it.id, inv::kEquipBoth); break;
        case 3: inv::equip(it.id, 0); break;
        case 4: inv::remove(it.id); break;
        default: break;
        }
    }
    group_end();
}

// ---- add -----------------------------------------------------------------------------------------------------------------------
// The card at the top of the options: the picture of what is about to be added, big, with its name, finish and rarity.
void preview_card(const std::string& icon, const std::string& title, const std::string& finish, int rarity, bool gold, const char* line3, const char* line4) {
    const ImRect r = reserve_row(104.f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(r.Min, r.Max, grey(16));
    dl->AddRect(r.Min, r.Max, IM_COL32(0, 0, 0, 255));
    const ImRect pic(ImVec2(r.Min.x + 4.f, r.Min.y + 4.f), ImVec2(r.Min.x + 4.f + 128.f, r.Max.y - 6.f)); // 4:3
    const icons::Icon* ic = icon.empty() ? nullptr : icons::get(icon, icons::Size::Large);
    if (ic || (!icon.empty() && !icons::missing(icon, icons::Size::Large)))
        picture(dl, pic, ic ? ic->id : nullptr, ic ? ic->w : 4, ic ? ic->h : 3);
    const ImU32 col = gold ? kGold : (rarity_color(rarity) ? rarity_color(rarity) : grey(150));
    dl->AddRectFilled(ImVec2(pic.Min.x, r.Max.y - 4.f), ImVec2(pic.Max.x, r.Max.y - 2.f), col); // the rarity bar under the picture

    const float x = pic.Max.x + 10.f, wrap = r.Max.x - 6.f - x;
    float y = r.Min.y + 6.f;
    const auto line = [&](ImFont* f, ImU32 c, const char* text) {
        if (!text || !*text)
            return;
        const ImVec2 ts = f->CalcTextSizeA(px(f), FLT_MAX, wrap, text);
        if (y + ts.y > r.Max.y - 4.f)
            return;
        dl->AddText(f, px(f), ImVec2(x, y), c, text, nullptr, wrap);
        y += ts.y + 2.f;
    };
    line(menu_fonts().bold, grey(238), title.c_str());
    line(menu_fonts().regular, col, finish.c_str());
    line(menu_fonts().small, grey(150), line3);
    line(menu_fonts().small, grey(150), line4);
}

void page_add(const inv::Status& st) {
    Draft& d = g_draft;
    if (!st.enabled || !st.schema_ready) {
        group_begin("add an item", kMargin, kTop, kFull);
        text_colored(kAmber, st.enabled ? "Waiting for the game's item list..." : "The inventory changer is off.");
        group_end();
        return;
    }

    const bool music = d.kind == 4;
    const bool agent = d.kind == 3;
    const float wA = 196.f, wB = 210.f, wC = kFull - wA - wB - 2.f * kColGap;
    const float xA = kMargin, xB = xA + wA + kColGap, xC = xB + wB + kColGap;
    const float wC2 = (wC - kColGap) * 0.5f, xC2 = xC + wC2 + kColGap;

    // ---- A: what ------------------------------------------------------------------------------------------------------------
    if (d.kind != d.last_kind) {
        d.last_kind = d.kind;
        d.def_filter[0] = 0; // a search for a gun means nothing among the agents
        d.def_sel = 0;
        d.finish_sel = 0;
        d.last_def = -1;
        d.item.stat_trak = false;
    }
    group_begin(music ? "music kit" : "item", xA, kTop, wA);
    static const char* kinds[] = {"gun", "knife", "gloves", "agent", "music kit"};
    combo("type", &d.kind, kinds, 5);
    const std::vector<inv::Definition>& defs = definitions_for(d.kind);
    if (!music) {
        text_input("search", d.def_filter, sizeof(d.def_filter));
        bool rebuilt = false;
        refilter(d.defs, defs, d.def_filter, d.kind, &rebuilt);
        if (rebuilt)
            d.def_sel = 0;
        static std::vector<Split> split;
        split.resize(d.defs.rows.size());
        DefCtx ctx{&defs, &d.defs.rows, &split};
        const float h = std::fmax(remaining_height(), 40.f);
        list("defs", h, static_cast<int>(d.defs.rows.size()), &d.def_sel, fill_def, &ctx, nullptr, kPictureRow);
    }
    group_end();

    // ---- B: which finish ----------------------------------------------------------------------------------------------------
    const inv::Definition* def = nullptr;
    if (!music && d.def_sel >= 0 && d.def_sel < static_cast<int>(d.defs.rows.size()))
        def = &defs[static_cast<size_t>(d.defs.rows[static_cast<size_t>(d.def_sel)])];
    const int def_id = music ? -1 : (def ? def->id : -2);
    if (def_id != d.last_def) { // another weapon: the first real finish is the default
        d.last_def = def_id;
        d.finish_sel = 0;
        d.finish_filter[0] = 0;
        d.finishes.key.clear();
    }

    const inv::Finish* chosen = nullptr; // the paint kit / music kit that will be added
    if (!agent) // an agent has no finish: no column for it
        group_begin(music ? "kit" : "finish", xB, kTop, wB);
    if (!agent && (music || def)) {
        const std::vector<inv::Finish>& src = music ? inv::music_kits() : inv::finishes(def->id);
        text_input("search", d.finish_filter, sizeof(d.finish_filter));
        bool rebuilt = false;
        refilter(d.finishes, src, d.finish_filter, def_id, &rebuilt);
        if (rebuilt) {
            d.finish_sel = 0;
            if (!music && d.finish_filter[0] == 0 && !src.empty() && src[0].id == 0 && d.kind != 1 && d.finishes.rows.size() > 1)
                d.finish_sel = 1; // skip "no finish" for guns and gloves
        }
        const FinishCtx ctx{&src, &d.finishes.rows, !music, true};
        const float h = std::fmax(remaining_height(), 40.f);
        if (!src.empty())
            list("finishes", h, static_cast<int>(d.finishes.rows.size()), &d.finish_sel, fill_finish, const_cast<FinishCtx*>(&ctx), nullptr, kPictureRow);
        if (d.finish_sel >= 0 && d.finish_sel < static_cast<int>(d.finishes.rows.size()))
            chosen = &src[static_cast<size_t>(d.finishes.rows[static_cast<size_t>(d.finish_sel)])];
    }
    if (!agent)
        group_end();
    const int chosen_finish = chosen ? chosen->id : 0;

    // what is about to be made
    const bool gun_like = d.kind == 0 || d.kind == 1 || d.kind == 2;
    inv::Item built = d.item;
    built.definition = music ? inv::music_kit_definition() : (def ? def->id : uint16_t{0});
    built.paintKit = agent ? 0 : chosen_finish;
    built.kills = (d.item.stat_trak && d.kills > 0) ? d.kills : -1;
    built.custom_name = d.name;
    if (!gun_like) {
        built.wear = 0.f;
        built.seed = 0;
    }
    if (d.kind != 0)
        built.stickers = {};
    const bool can_add = built.definition != 0 && (agent || music || built.paintKit >= 0);

    // ---- C: the preview card, then how it looks and how it is added ------------------------------------------------------------
    group_begin("preview", xC, kTop, wC);
    {
        std::string icon, title, finish;
        int rarity = 0;
        if (music) {
            title = "Music Kit";
            if (chosen) {
                icon = chosen->icon;
                finish = chosen->name;
                rarity = chosen->rarity;
            }
        } else if (def) {
            const Split s = split_name(def->name);
            title = s.first;
            finish = s.second;
            icon = chosen && chosen->id != 0 ? chosen->icon : definition_icon(*def);
            if (chosen && chosen->id != 0) {
                finish = chosen->name;
                rarity = chosen->rarity;
            }
        }
        char l3[64] = "", l4[64] = "";
        if (gun_like && chosen && chosen->id != 0) {
            std::snprintf(l3, sizeof(l3), "%s%s", rarity_name(rarity), d.item.stat_trak && d.kind != 2 ? ", StatTrak" : "");
            std::snprintf(l4, sizeof(l4), "%s %.4f, seed %d", inv::wear_name(d.item.wear), d.item.wear, d.item.seed);
        } else if (agent && def) {
            std::snprintf(l3, sizeof(l3), "agent, plays on the %s side", def->sides == inv::kEquipT ? "T" : "CT");
        }
        preview_card(icon, title, finish, rarity, d.kind == 1 || d.kind == 2, l3, l4);
    }
    const float yo = group_end() + kColGap;

    if (gun_like || music) { // (nothing to set on an agent: no box)
        group_begin("look", xC, yo, wC2);
        if (gun_like) {
            slider_float("wear", &d.item.wear, 0.f, 1.f, "%.4f", 0.001f);
            slider_int("pattern seed", &d.item.seed, 0, 1000, "%d");
        }
        if (d.kind == 0 || d.kind == 1 || music) {
            checkbox("StatTrak", &d.item.stat_trak);
            if (d.item.stat_trak && !music)
                slider_int("kills shown", &d.kills, 0, 9999, "%d");
        }
        if (d.kind == 0 || d.kind == 1)
            text_input("name tag", d.name, sizeof(d.name));
        if (d.kind == 0) {
            int stickers = 0;
            for (const inv::Sticker& s : d.item.stickers)
                stickers += s.kit > 0 ? 1 : 0;
            text_colored(grey(110), "stickers: %d", stickers);
        }
        group_end();
    }

    group_begin("add", xC2, yo, wC2);
    static const char* equips[] = {"no", "T", "CT", "both"};
    combo("equip after adding", &d.equip, equips, 4);
    slider_int("copies", &d.count, 1, inv::kMaxAddCount, "%d");
    if (button("Add to inventory") && can_add)
        inv::add(built, d.count, static_cast<uint8_t>(d.equip));
    if (can_add) {
        const std::string name = inv::display_name(built);
        note(name.c_str());
    }
    group_end();
}

// ---- pros ----------------------------------------------------------------------------------------------------------------------
struct ProFace {
    const char* name;
    const unsigned char* data;
    size_t size;
};
#include "../inventory/pro_faces.inc"

// The pro's face (a crop of their Liquipedia photo, built into the DLL): its picture name, the bytes handed to the picture loader the
// first time; "" when there is none.
std::string pro_face(const char* name) {
    static std::vector<std::string> given;
    for (const ProFace& f : kProFaces) {
        if (std::strcmp(f.name, name) != 0)
            continue;
        std::string path = std::string("pros/") + name;
        if (std::find(given.begin(), given.end(), path) == given.end()) {
            icons::set_image(path, std::vector<uint8_t>(f.data, f.data + f.size));
            given.push_back(path);
        }
        return path;
    }
    return {};
}

constexpr float kFaceRow = 40.f; // the pros list: rows tall enough to tell the faces apart

// A pro's picture of an item: the art the game generated for that weapon and finish (the rule the item list uses).
std::string pro_icon(const inv::ProItem& p) { return std::string("econ/default_generated/") + p.weapon + "_" + p.kit + "_light"; }

bool pro_is_gold(const inv::ProItem& p) {
    const std::string w = p.weapon;
    return w.rfind("weapon_knife", 0) == 0 || w.rfind("weapon_bayonet", 0) == 0 || (w.size() > 7 && w.compare(w.size() - 7, 7, "_gloves") == 0);
}

const char* sides_tag(uint8_t sides) { return sides == inv::kEquipBoth ? "T  CT" : (sides == inv::kEquipT ? "T" : "CT"); }

struct ProRows {
    std::vector<std::string> icons;   // per preset: the pro's face (else its first knife's picture)
    std::vector<std::string> counts;
    bool built = false;
} g_pro_rows;

void fill_pro(int i, void*, ListRow& out) {
    const inv::ProPreset& pp = inv::pro_presets()[static_cast<size_t>(i)];
    out.text = pp.name;
    out.sub = pp.team;
    out.tag = g_pro_rows.counts[static_cast<size_t>(i)].c_str();
    set_picture(out, g_pro_rows.icons[static_cast<size_t>(i)]);
}

int g_pro_sel = 0;
std::vector<std::string> g_pro_item_icons;
int g_pro_items_for = -1;

void fill_pro_item(int i, void*, ListRow& out) {
    const inv::ProItem& p = inv::pro_presets()[static_cast<size_t>(g_pro_sel)].items[static_cast<size_t>(i)];
    out.text = p.label;
    out.tag = sides_tag(p.sides);
    if (pro_is_gold(p))
        out.color = out.stripe = kGold;
    set_picture(out, g_pro_item_icons[static_cast<size_t>(i)]);
}

void page_pros(const inv::Status& st) {
    const std::vector<inv::ProPreset>& all = inv::pro_presets();
    if (!g_pro_rows.built) {
        for (const inv::ProPreset& pp : all) {
            std::string icon = pro_face(pp.name);
            if (icon.empty())
                for (const inv::ProItem& p : pp.items)
                    if (pro_is_gold(p) && std::string(p.weapon).rfind("weapon_", 0) == 0) { // the knife
                        icon = pro_icon(p);
                        break;
                    }
            g_pro_rows.icons.push_back(icon);
            g_pro_rows.counts.push_back(std::to_string(pp.items.size()) + " items");
        }
        g_pro_rows.built = true;
    }
    const float wL = 210.f, wR = kFull - wL - kColGap;

    group_begin("pros", kMargin, kTop, wL);
    const float h = std::fmax(remaining_height(), 40.f);
    list("pros", h, static_cast<int>(all.size()), &g_pro_sel, fill_pro, nullptr, nullptr, kFaceRow);
    group_end();

    g_pro_sel = std::clamp(g_pro_sel, 0, static_cast<int>(all.size()) - 1);
    const inv::ProPreset& pp = all[static_cast<size_t>(g_pro_sel)];
    if (g_pro_items_for != g_pro_sel) {
        g_pro_item_icons.clear();
        for (const inv::ProItem& p : pp.items)
            g_pro_item_icons.push_back(pro_icon(p));
        g_pro_items_for = g_pro_sel;
    }
    static char title[48];
    std::snprintf(title, sizeof(title), "%s's inventory (%s)", pp.name, pp.team);
    group_begin(title, kMargin + wL + kColGap, kTop, wR);
    static std::string status;
    static double status_until = 0.0;
    const bool ready = st.enabled && st.schema_ready;
    const float lh = std::fmax(remaining_height() - 24.f - 18.f, 40.f);
    static int item_sel = -1; // (a row can be picked to look at it; nothing depends on it)
    list("pro items", lh, static_cast<int>(pp.items.size()), &item_sel, fill_pro_item, nullptr, nullptr, kPictureRow);
    if (!ready) {
        text_colored(kAmber, "%s", st.enabled ? "Waiting for the game's item list..." : "The inventory changer is off.");
    } else if (ImGui::GetTime() < status_until) {
        text_colored(kGreen, "%s", status.c_str());
    } else {
        int known = 0;
        for (const inv::ProItem& p : pp.items) {
            inv::Item it;
            known += inv::resolve_pro_item(p, it) ? 1 : 0;
        }
        if (known != static_cast<int>(pp.items.size()))
            text_colored(kAmber, "%d of %zu items are known to this game version.", known, pp.items.size());
    }
    const char* labels[] = {"Add and equip all", "Add without equipping"};
    const int pressed = button_row(labels, 2);
    if (pressed >= 0 && ready) {
        const int n = inv::add_pro_preset(static_cast<size_t>(g_pro_sel), pressed == 0);
        status = "Added " + std::to_string(n) + " items from " + pp.name + (pressed == 0 ? ", equipped on their sides." : ".");
        status_until = ImGui::GetTime() + 4.0;
    }
    group_end();
}

// ---- stickers ------------------------------------------------------------------------------------------------------------------
// A sticker kit's picture by id (the slot list only has the id).
const std::string& sticker_icon(int kit) {
    static std::unordered_map<int, std::string> by_id;
    static size_t built_from = 0;
    const std::vector<inv::Finish>& kits = inv::sticker_kits();
    if (built_from != kits.size()) {
        by_id.clear();
        for (const inv::Finish& f : kits)
            by_id.emplace(f.id, f.icon);
        built_from = kits.size();
    }
    static const std::string none;
    const auto it = by_id.find(kit);
    return it == by_id.end() ? none : it->second;
}

struct SlotCtx {
    std::string text[inv::kStickerSlots];
    int kit[inv::kStickerSlots] = {};
};
void fill_slot(int i, void* user, ListRow& out) {
    auto* c = static_cast<SlotCtx*>(user);
    out.text = c->text[i].c_str();
    set_picture(out, c->kit[i] > 0 ? sticker_icon(c->kit[i]) : std::string());
}

void page_stickers(const inv::Status& st) {
    Draft& d = g_draft;
    if (!st.enabled || !st.schema_ready) {
        group_begin("stickers", kMargin, kTop, kFull);
        text_colored(kAmber, st.enabled ? "Waiting for the game's item list..." : "The inventory changer is off.");
        group_end();
        return;
    }
    const float wL = 250.f, wR = kFull - wL - kColGap;

    group_begin("slots on the gun", kMargin, kTop, wL);
    SlotCtx ctx;
    for (int i = 0; i < inv::kStickerSlots; ++i) {
        const int kit = d.item.stickers[static_cast<size_t>(i)].kit;
        ctx.text[i] = std::to_string(i + 1) + "   " + inv::sticker_name(kit);
        ctx.kit[i] = kit;
    }
    list("slots", 6.f * 26.f + 2.f, inv::kStickerSlots, &d.sticker_slot, fill_slot, &ctx, nullptr, 26.f);
    space(4.f);
    inv::Sticker& slot = d.item.stickers[static_cast<size_t>(std::clamp(d.sticker_slot, 0, inv::kStickerSlots - 1))];
    slider_float("scratched", &slot.wear, 0.f, 1.f, "%.2f", 0.01f);
    const char* labels[] = {"Clear slot", "Clear all"};
    switch (button_row(labels, 2)) {
    case 0: slot = {}; break;
    case 1: d.item.stickers = {}; break;
    default: break;
    }
    group_end();

    group_begin("sticker", kMargin + wL + kColGap, kTop, wR);
    text_input("search", d.sticker_filter, sizeof(d.sticker_filter));
    const std::vector<inv::Finish>& kits = inv::sticker_kits();
    bool rebuilt = false;
    refilter(d.stickers, kits, d.sticker_filter, 0, &rebuilt);
    int sel = -1;
    for (size_t i = 0; i < d.stickers.rows.size(); ++i)
        if (kits[static_cast<size_t>(d.stickers.rows[i])].id == slot.kit)
            sel = static_cast<int>(i);
    const FinishCtx fctx{&kits, &d.stickers.rows, false, true};
    const float h = std::fmax(remaining_height(), 40.f);
    if (!kits.empty() && list("stickers", h, static_cast<int>(d.stickers.rows.size()), &sel, fill_finish, const_cast<FinishCtx*>(&fctx), nullptr, kPictureRow) && sel >= 0 &&
        sel < static_cast<int>(d.stickers.rows.size()))
        slot.kit = kits[static_cast<size_t>(d.stickers.rows[static_cast<size_t>(sel)])].id;
    group_end();
}

} // namespace

// ---- custom weapon models (visuals/weapon_models.hpp) ------------------------------------------------------------------------------
// Left: the switch, then the weapons that have models (the buy menu's order, with their picture), the one in hand marked, each with
// the model it wears. Right: that weapon's models, searchable, "default" first: a click puts one on (and switches the models on).
struct WeaponRows {
    std::vector<std::string> keys, labels, tags, current, icons;
} g_wm_rows;
std::vector<const weapon_models::Model*> g_wm_models;
std::vector<std::string> g_wm_subs; // the dim line under each model: its knife kind, its pack, view / world
std::string g_wm_on;                // the path kept for the weapon picked on the left

void fill_wm_weapon(int i, void*, ListRow& out) {
    const size_t k = static_cast<size_t>(i);
    out.text = g_wm_rows.labels[k].c_str();
    out.tag = g_wm_rows.tags[k].c_str();
    if (!g_wm_rows.current[k].empty()) {
        out.sub = g_wm_rows.current[k].c_str();
        out.color = kGreen;
    }
    set_picture(out, g_wm_rows.icons[k]);
}

void fill_wm_model(int i, void*, ListRow& out) {
    if (i == 0) {
        out.text = "default";
        if (g_wm_on.empty()) {
            out.color = kGreen;
            out.tag = "on";
        }
        return;
    }
    const size_t k = static_cast<size_t>(i - 1);
    const weapon_models::Model& m = *g_wm_models[k];
    out.text = m.skin.c_str();
    if (!g_wm_subs[k].empty())
        out.sub = g_wm_subs[k].c_str();
    if (m.path == g_wm_on) {
        out.color = kGreen;
        out.tag = "on";
    }
}

std::string wm_sub(const weapon_models::Model& m, bool gun) {
    std::string s = gun ? lower(m.gun) : std::string();
    for (const std::string* part : {&m.kind, &m.pack, &m.variant})
        if (!part->empty())
            s += (s.empty() ? "" : "   ") + lower(*part);
    return s;
}

void page_models() {
    auto& S = cfg::get();
    const std::vector<weapon_models::Model>& all = weapon_models::list();
    const std::vector<std::string> keys = weapon_models::weapons();
    const std::string held = weapon_models::held_key();

    // the rows, rebuilt each frame (a few dozen)
    g_wm_rows = WeaponRows{};
    for (const std::string& k : keys) {
        int n = 0;
        for (const weapon_models::Model& m : all)
            n += m.key == k ? 1 : 0;
        const std::string on = weapon_models::model_for(k);
        std::string skin;
        for (const weapon_models::Model& m : all)
            if (!on.empty() && m.path == on)
                skin = m.skin;
        g_wm_rows.keys.push_back(k);
        g_wm_rows.labels.push_back(weapon_models::label_of(k));
        g_wm_rows.tags.push_back(!k.empty() && k == held ? "in hand" : std::to_string(n));
        g_wm_rows.current.push_back(skin);
        g_wm_rows.icons.push_back(weapon_models::icon_of(k));
    }

    // the weapon picked, kept by its keyword (the rows move while the models are being read; "-" none yet: the first); it follows the
    // weapon in hand
    static std::string sel_key = "-";
    static std::string last_held = "-";
    if (held != last_held) {
        last_held = held;
        if (!held.empty() && std::find(keys.begin(), keys.end(), held) != keys.end())
            sel_key = held;
    }
    int sel = 0;
    for (size_t i = 0; i < keys.size(); ++i)
        if (keys[i] == sel_key)
            sel = static_cast<int>(i);
    const float wL = 250.f, wR = kFull - wL - kColGap;

    group_begin("weapons", kMargin, kTop, wL);
    if (checkbox("Weapon models", &S.weapon_models) && S.weapon_models)
        weapon_models::rescan();
    list("wm weapons", std::fmax(remaining_height(), 40.f), static_cast<int>(keys.size()), &sel, fill_wm_weapon, nullptr, nullptr, kPictureRow);
    const std::string key = keys.empty() ? std::string() : keys[static_cast<size_t>(std::clamp(sel, 0, static_cast<int>(keys.size()) - 1))];
    sel_key = key;
    group_end();

    static char title[64];
    std::snprintf(title, sizeof(title), "%s models", keys.empty() ? "weapon" : weapon_models::label_of(key).c_str());
    group_begin(title, kMargin + wL + kColGap, kTop, wR);
    {
        Dim off(!S.weapon_models);
        static char filter[48] = "";
        static std::string filter_for;
        if (filter_for != key) { // another weapon: its whole list
            filter_for = key;
            filter[0] = 0;
        }
        checkbox("All models", &S.weapon_models_all);
        text_input("search", filter, sizeof(filter));
        const std::vector<std::string> words = tokens_of(filter);
        g_wm_models.clear();
        g_wm_subs.clear();
        for (const weapon_models::Model& m : all) {
            if (m.key != key && !S.weapon_models_all)
                continue;
            const std::string hay = lower(m.skin + " " + m.name + " " + m.gun + " " + m.kind + " " + m.pack);
            bool every = true;
            for (const std::string& w : words)
                every = every && hay.find(w) != std::string::npos;
            if (!every)
                continue;
            g_wm_models.push_back(&m);
            g_wm_subs.push_back(wm_sub(m, m.key != key));
        }
        g_wm_on = weapon_models::model_for(key);
        int pick = g_wm_on.empty() ? 0 : -1;
        for (size_t i = 0; i < g_wm_models.size(); ++i)
            if (g_wm_models[i]->path == g_wm_on)
                pick = static_cast<int>(i) + 1;
        const int before = pick;
        const float lh = std::fmax(remaining_height() - 24.f, 40.f);
        list("wm models", lh, static_cast<int>(g_wm_models.size()) + 1, &pick, fill_wm_model, nullptr, nullptr, kPictureRow);
        if (pick != before && pick >= 0 && !keys.empty()) {
            const std::string path = pick > 0 ? g_wm_models[static_cast<size_t>(pick - 1)]->path : std::string();
            weapon_models::set_model_for(key, path);
            if (!path.empty())
                S.weapon_models = true;
        }
        static const char* rescan[] = {"Rescan the folders"};
        if (button_row(rescan, 1) == 0)
            weapon_models::rescan();
    }
    group_end();
}

int g_inv_sub = kSubItems; // the page shown

void preview_select_inventory_page(int page) { g_inv_sub = page; }

void page_inventory() {
    const inv::Status st = inv::status();
    int& sub = g_inv_sub;
    static const char* names[] = {"items", "add", "pros", "stickers", "models"};
    sub_tabs(names, 5, &sub, kMargin, content_top() - 2.f, kFull);

    switch (sub) {
    case kSubAdd: page_add(st); break;
    case kSubPros: page_pros(st); break;
    case kSubStickers: page_stickers(st); break;
    case kSubModels: page_models(); break;
    default: page_items(st); break;
    }
}

} // namespace ui
