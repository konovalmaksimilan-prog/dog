// A stand-in for src/inventory/inventory.cpp in the UI preview: the same API with sample data and no game behind it, so the real
// "inventory" page can be drawn and driven by scripted clicks. Not used by the DLL.
#include "config.hpp"
#include "inventory/inventory.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace inv {
namespace {

std::vector<Item> g_items;
std::vector<Definition> g_guns, g_knives, g_gloves, g_agents;
std::vector<Finish> g_kits, g_stickers, g_none;
std::vector<Finish> g_finishes_a, g_finishes_k;
std::map<uint16_t, std::vector<Finish>> g_finishes_of; // per weapon, with that weapon's pictures

// The game's own names for the sample items, so the preview shows their real pictures (read from the installed game's files).
const char* item_name(uint16_t id) {
    static const std::map<uint16_t, const char*> names = {
        {7, "weapon_ak47"}, {9, "weapon_awp"}, {1, "weapon_deagle"}, {16, "weapon_m4a1"}, {60, "weapon_m4a1_silencer"}, {61, "weapon_usp_silencer"},
        {4, "weapon_glock"}, {40, "weapon_ssg08"}, {10, "weapon_famas"}, {13, "weapon_galilar"}, {17, "weapon_mac10"}, {19, "weapon_p90"},
        {24, "weapon_ump45"}, {25, "weapon_xm1014"}, {26, "weapon_bizon"}, {27, "weapon_mag7"}, {28, "weapon_negev"}, {29, "weapon_sawedoff"},
        {30, "weapon_tec9"}, {32, "weapon_hkp2000"}, {33, "weapon_mp7"}, {34, "weapon_mp9"}, {35, "weapon_nova"}, {36, "weapon_p250"},
        {38, "weapon_scar20"}, {500, "weapon_bayonet"}, {505, "weapon_knife_flip"}, {507, "weapon_knife_karambit"}, {508, "weapon_knife_m9_bayonet"},
        {515, "weapon_knife_butterfly"}, {512, "weapon_knife_falchion"}, {5027, "studded_bloodhound_gloves"}, {5030, "sporty_gloves"},
        {5031, "slick_gloves"}, {5032, "leather_handwraps"}, {5033, "motorcycle_gloves"}};
    const auto it = names.find(id);
    return it == names.end() ? "" : it->second;
}
// the sample finishes' art names (AK-47 ones for the guns, Karambit ones for the knives, two per glove)
const char* const kGunKits[18] = {"cu_ak47_cobra", "cu_ak47_asiimov", "cu_fireserpent_ak47_bravo", "cu_panther_ak47", "aq_oiled", "cu_ak47_rubber",
                                  "cu_ak47_anarchy", "gs_ak47_bloodsport", "gs_ak47_empress", "cu_ak47_nightwish", "am_ak47_sparkle_gold", "ak_porcelain",
                                  "cu_ak_jaguar", "cu_ak_xray", "cu_ak47_winter_sport", "cu_tribute_ak47", "cu_ak47_mastery", "aq_ak47_cartel"};
const char* const kKnifeKits[6] = {"aa_fade", "am_doppler_phase2", "am_marble_fade", "am_emerald_marbleized", "am_gamma_doppler_phase1", "am_blackpearl_marbleized"};
const std::map<uint16_t, std::vector<const char*>> kGloveKits = {
    {5027, {"bloodhound_black_silver", "bloodhound_guerrilla"}}, {5030, {"glove_sport_beadwork_diamonds_purple", "glove_sport_camo_winter"}},
    {5031, {"glove_driver_brocade_crane_red", "glove_driver_brocade_flower_red"}}, {5032, {"handwrap_camo_grey", "handwrap_fabric_houndstooth_orange"}},
    {5033, {"motorcycle_basic_black", "motorcycle_basic_green_orange"}}};
const char* const kMusic[5] = {"3kliksphilip_01", "adambeyer_01", "alrt_01", "altare_01", "amontobin_01"};
const char* const kStickerArt[2] = {"alyx/art_vort", "alyx/big_hugs_holo"};
uint64_t g_next = 0x0000700000000001ull;
uint32_t g_rev = 1;
bool g_on = false;
bool g_built = false;

void build() {
    if (g_built)
        return;
    g_built = true;
    g_guns = {{7, "AK-47", 3}, {9, "AWP", 3}, {1, "Desert Eagle", 3}, {16, "M4A4", 3}, {60, "M4A1-S", 3}, {61, "USP-S", 3},
              {4, "Glock-18", 3}, {40, "SSG 08", 3}, {10, "FAMAS", 3}, {13, "Galil AR", 3}, {17, "MAC-10", 3}, {19, "P90", 3},
              {24, "UMP-45", 3}, {25, "XM1014", 3}, {26, "PP-Bizon", 3}, {27, "MAG-7", 3}, {28, "Negev", 3}, {29, "Sawed-Off", 3},
              {30, "Tec-9", 3}, {32, "P2000", 3}, {33, "MP7", 3}, {34, "MP9", 3}, {35, "Nova", 3}, {36, "P250", 3}, {38, "SCAR-20", 3}};
    g_knives = {{500, "Bayonet", 3}, {505, "Flip Knife", 3}, {507, "Karambit", 3}, {508, "M9 Bayonet", 3}, {515, "Butterfly Knife", 3}, {512, "Falchion Knife", 3}};
    g_gloves = {{5027, "Bloodhound Gloves", 3}, {5030, "Sport Gloves", 3}, {5031, "Driver Gloves", 3}, {5032, "Hand Wraps", 3}, {5033, "Moto Gloves", 3}};
    g_agents = {{4619, "Dragomir | Sabre", inv::kEquipT}, {4680, "Sir Bloody Miami Darryl | The Professionals", inv::kEquipT},
                {4711, "Lt. Commander Ricksaw | NSWC SEAL", inv::kEquipCT}, {4727, "Special Agent Ava | FBI", inv::kEquipCT}};
    const char* names[] = {"Redline", "Asiimov", "Fire Serpent", "Dragon Lore", "Case Hardened", "Vulcan", "Neon Revolution", "Bloodsport", "Printstream",
                           "Hyper Beast", "Fade", "Doppler", "Tiger Tooth", "Slaughter", "Crimson Web", "Wasteland Rebel", "Elite Build", "Safari Mesh"};
    for (int i = 0; i < 18; ++i)
        g_finishes_a.push_back({100 + i, names[i], 1 + (i * 5) / 18 + (i % 2)});
    std::sort(g_finishes_a.begin(), g_finishes_a.end(), [](const Finish& a, const Finish& b) { return a.rarity > b.rarity; });
    g_finishes_a.insert(g_finishes_a.begin(), Finish{0, "No finish", 0});
    g_finishes_k.push_back({0, "Vanilla", 0});
    for (int i = 10; i < 16; ++i)
        g_finishes_k.push_back({200 + i, names[i], 6});
    for (int i = 1; i <= 24; ++i) {
        char n[48];
        std::snprintf(n, sizeof(n), "Sample music kit %d", i);
        g_kits.push_back({i, n, 3, std::string("econ/music_kits/") + kMusic[i % 5]});
    }
    for (int i = 1; i <= 400; ++i) {
        char n[48];
        std::snprintf(n, sizeof(n), "%s sticker %d", i % 3 == 0 ? "Holo" : (i % 3 == 1 ? "Foil" : "Paper"), i);
        g_stickers.push_back({1000 + i, n, 1 + i % 5, std::string("econ/stickers/") + kStickerArt[i % 2]});
    }
    // the plain pictures
    for (auto* list : {&g_guns, &g_knives})
        for (Definition& d : *list)
            d.icon = std::string("econ/weapons/base_weapons/") + item_name(d.id);
    const char* const agents[4] = {"customplayer_ctm_st6_variantb", "customplayer_ctm_st6_variante", "customplayer_ctm_fbi_variantf", "customplayer_ctm_fbi_variantb"};
    for (size_t i = 0; i < g_agents.size() && i < 4; ++i)
        g_agents[i].icon = std::string("econ/characters/") + agents[i];
}

// The finish's art name in the sample list (the n-th finish of that list).
std::string kit_art(uint16_t definition, size_t index) {
    if (definition >= 5000) {
        const auto it = kGloveKits.find(definition);
        return it == kGloveKits.end() ? std::string() : it->second[index % it->second.size()];
    }
    if (definition >= 500)
        return kKnifeKits[index % 6];
    return kGunKits[index % 18];
}

const Definition* def_of(uint16_t id) {
    for (const auto* list : {&g_guns, &g_knives, &g_gloves, &g_agents})
        for (const auto& d : *list)
            if (d.id == id)
                return &d;
    return nullptr;
}

} // namespace

void set_folder(const wchar_t*) {}
void start() { g_on = true; build(); }
void stop() { g_on = false; }
bool running() { return g_on; }
void shutdown() {}
void tick_render() {}

Status status() {
    Status s;
    s.enabled = g_on;
    s.schema_ready = g_built;
    s.resolved = true;
    s.inventory_ready = true;
    s.hooks_ok = true;
    s.items = static_cast<int>(g_items.size());
    for (const auto& i : g_items)
        s.equipped += i.equipped ? 1 : 0;
    s.last = "added StatTrak(TM) AK-47 | Redline (Field-Tested)";
    return s;
}

std::vector<Item> items() { return g_items; }
uint32_t revision() { return g_rev; }

void add(const Item& item, int count, uint8_t equip_sides) {
    for (int i = 0; i < count; ++i) {
        Item it = item;
        it.id = g_next++;
        it.rarity = 3;
        it.quality = 4;
        g_items.push_back(it);
        if (equip_sides && i == count - 1)
            g_items.back().equipped = equip_sides;
    }
    ++g_rev;
}
void remove(uint64_t id) {
    g_items.erase(std::remove_if(g_items.begin(), g_items.end(), [&](const Item& i) { return i.id == id; }), g_items.end());
    ++g_rev;
}
void remove_all() {
    g_items.clear();
    ++g_rev;
}
void equip(uint64_t id, uint8_t sides) {
    for (auto& i : g_items)
        if (i.id == id)
            i.equipped = sides;
    ++g_rev;
}
bool can_equip(const Item&) { return true; }
void reapply() {}
std::string player_model(uintptr_t) { return {}; }
bool set_player_model(uintptr_t, const char*) { return false; }
void custom_model_active(bool) {}
std::string custom_knife(uintptr_t, uint16_t, const std::string&) { return {}; }
std::string first_person_model(uintptr_t) { return {}; }
bool set_first_person_model(uintptr_t, const char*) { return false; }

const std::vector<Definition>& guns() { build(); return g_guns; }
const std::vector<Definition>& knives() { build(); return g_knives; }
const std::vector<Definition>& gloves() { build(); return g_gloves; }
const std::vector<Definition>& agents() { build(); return g_agents; }
const std::vector<Finish>& finishes(uint16_t definition) {
    build();
    auto it = g_finishes_of.find(definition);
    if (it != g_finishes_of.end())
        return it->second;
    std::vector<Finish> list;
    if (definition >= 5000) { // gloves: two each
        list.push_back({0, "No finish", 0});
        for (size_t i = 0; i < 2; ++i)
            list.push_back({300 + static_cast<int>(i), i == 0 ? "Pandora's Box" : "Vice", 6});
    } else {
        list = definition >= 500 ? g_finishes_k : g_finishes_a;
    }
    const std::string base = item_name(definition);
    size_t n = 0;
    for (Finish& f : list)
        f.icon = f.id == 0 ? (definition >= 5000 ? std::string() : "econ/weapons/base_weapons/" + base) : "econ/default_generated/" + base + "_" + kit_art(definition, n++) + "_light";
    return g_finishes_of.emplace(definition, std::move(list)).first->second;
}

std::string icon_path(uint16_t definition, int paint_kit) {
    build();
    if (definition == 1314)
        return std::string("econ/music_kits/") + kMusic[paint_kit % 5];
    for (const Definition& d : g_agents)
        if (d.id == definition)
            return d.icon;
    for (const Finish& f : finishes(definition))
        if (f.id == paint_kit && !f.icon.empty())
            return f.icon;
    if (definition >= 5000)
        return {}; // plain gloves: no picture of their own (the page uses their first finish's)
    return item_name(definition)[0] ? std::string("econ/weapons/base_weapons/") + item_name(definition) : std::string();
}
const std::vector<Finish>& music_kits() { build(); return g_kits; }
const std::vector<Finish>& sticker_kits() { build(); return g_stickers; }

Kind kind_of(uint16_t d) {
    if (d == 1314) return Kind::MusicKit;
    if (d >= 4600) return d >= 5000 ? Kind::Gloves : Kind::Agent;
    if (d >= 500) return Kind::Knife;
    return Kind::Gun;
}
const char* wear_name(float w) {
    if (w < 0.07f) return "Factory New";
    if (w < 0.15f) return "Minimal Wear";
    if (w < 0.38f) return "Field-Tested";
    if (w < 0.45f) return "Well-Worn";
    return "Battle-Scarred";
}
std::string sticker_name(int kit) {
    if (kit <= 0)
        return "(empty)";
    for (const auto& s : g_stickers)
        if (s.id == kit)
            return s.name;
    return "#" + std::to_string(kit);
}
// The pros' inventories: the real data (src/inventory/pro_presets.cpp); "resolved" to the sample definitions where there is one.
bool resolve_pro_item(const ProItem& p, Item& out) {
    build();
    out = Item{};
    out.definition = 7;
    for (uint16_t id : {7, 9, 1, 16, 60, 61, 4, 40, 10, 13, 17, 19, 24, 25, 26, 27, 28, 29, 30, 32, 33, 34, 35, 36, 38, 500, 505, 507, 508, 515, 512, 5027, 5030, 5031, 5032, 5033})
        if (std::string(item_name(id)) == p.weapon)
            out.definition = id;
    out.paintKit = 100;
    out.wear = p.wear;
    return true;
}

int add_pro_preset(size_t index, bool equip) {
    const std::vector<ProPreset>& all = pro_presets();
    if (index >= all.size())
        return 0;
    for (const ProItem& p : all[index].items) {
        Item it;
        (void)resolve_pro_item(p, it);
        add(it, 1, equip ? p.sides : uint8_t{0});
    }
    return static_cast<int>(all[index].items.size());
}

std::string display_name(const Item& item) {
    build();
    std::string t;
    const Kind k = kind_of(item.definition);
    if (k == Kind::MusicKit)
        return std::string(item.stat_trak ? "StatTrak(TM) " : "") + "Music Kit | Sample music kit " + std::to_string(item.paintKit);
    if (k == Kind::Knife || k == Kind::Gloves)
        t += "* ";
    if (item.stat_trak)
        t += "StatTrak(TM) ";
    const Definition* d = def_of(item.definition);
    t += d ? d->name : "Item";
    if (item.paintKit > 0) {
        std::string fin = "Finish " + std::to_string(item.paintKit);
        for (const auto* list : {&g_finishes_a, &g_finishes_k})
            for (const auto& f : *list)
                if (f.id == item.paintKit)
                    fin = f.name;
        t += " | " + fin + " (" + wear_name(item.wear) + ")";
    }
    return t;
}

} // namespace inv
