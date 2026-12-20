// Inventory changer - the item list, equip bookkeeping and the game-thread tick.
//
// The shape follows Lootline's Unboxer (item list + request queues + a tick on the game's main thread), trimmed to what an
// inventory changer needs: no cases, keys, upgrader, charms or pets. The game-facing work (GameInv, SkinChanger, the schema
// reader) is Lootline's own code in src/inventory/ll; this file only decides WHAT to put where.
//
// Lootline headers define a `schema(...)` macro and short global names, so this file must not include anything of the
// project's own sdk/ (it includes core/log.hpp only).
#include "inventory.hpp"
#include "inventory_internal.hpp"
#include "inventory_test.hpp"

#include "../core/log.hpp"
#include "../core/watchdog.hpp"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string_view>
#include <thread>
#include <unordered_map>

#include <json.hpp>

#include "ll/chadware2/config/config.h"
#include "ll/chadware2/config/configmanager.h"
#include "ll/chadware2/features/skinchanger/econ_item_attribute_manager.h"
#include "ll/chadware2/features/skinchanger/glove_changer.h"
#include "ll/chadware2/features/skinchanger/item_schema.h"
#include "ll/chadware2/features/skinchanger/skinchanger.h"
#include "ll/chadware2/features/skinchanger/stattrak_tracker.h"
#include "ll/chadware2/features/unboxer/game_inventory.h"
#include "ll/chadware2/interfaces/interfaces.h"
#include "ll/chadware2/utils/schema/schema.h"

namespace inv {
namespace {

// Every id from here up is ours (Valve's are far below). The game's own code never produces one.
constexpr uint64_t kIdBase = 0x0000700000000000ull;
constexpr int kQualityUnique = 4;
constexpr int kQualityStrange = 9; // StatTrak
constexpr int kQualityUnusual = 3; // the star on knives and gloves
constexpr int kOriginFoundInCrate = 8;
constexpr int kCreatedPerTick = 50;       // items made per frame; big additions take a few frames
constexpr size_t kMaxItems = 1000;        // CS2's own inventory holds 1000
constexpr ULONGLONG kHandsRefreshMs = 300; // the gloves are redrawn this long after the skin changer got new ones
constexpr ULONGLONG kRetryMs = 2000;
constexpr ULONGLONG kSaveEveryMs = 1000;

enum class RequestType { Add, Remove, RemoveAll };
struct Request {
    RequestType type = RequestType::Add;
    Item item;       // Add
    int count = 0;   // Add
    uint8_t equip_sides = 0; // Add: the last copy is worn on these sides
    uint64_t id = 0; // Remove
};

// What CS2's loadout should show, done on the game's main thread: put an item in (slot "" = its default slot) or the
// default item back into a slot.
struct LoadoutRequest {
    uint64_t id = 0; // 0 = the default item
    uint8_t side = 0; // kEquipT, kEquipCT, or both = "noteam" (music kits)
    std::string slot;
};

struct GloveChoice {
    uint16_t definition = 0;
    int paint_kit = 0;
    int seed = 0;
    float wear = 0.f;
    bool operator==(const GloveChoice&) const = default;
};

// ---- state ---------------------------------------------------------------------------------------------------------------------
std::mutex g_mutex; // items, requests, ids
std::vector<Item> g_items;
std::vector<Request> g_requests;
std::vector<LoadoutRequest> g_loadout_requests;
uint64_t g_next_id = kIdBase;
bool g_dirty = false; // items changed since the last save
std::atomic<uint32_t> g_revision{1}; // bumps with every change the menu would show
ULONGLONG g_next_save = 0;

// g_mutex held (or no other thread around)
void mark_changed() {
    g_dirty = true;
    g_revision.fetch_add(1, std::memory_order_relaxed);
}

std::atomic<bool> g_loadout_dirty{false};
std::atomic<bool> g_enabled{false};
std::atomic<bool> g_starting{false};
std::atomic<bool> g_unloading{false}; // shutdown() began: no new start()
std::atomic<bool> g_closed{false};    // shutdown() is done: nothing runs any more
std::atomic<bool> g_brought_up{false};
std::atomic<bool> g_resolved{false};
std::atomic<bool> g_schema_ready{false};
std::atomic<bool> g_inventory_ready{false};
std::atomic<bool> g_hook_main{false};
std::atomic<bool> g_hook_skin{false};
std::atomic<bool> g_hook_loadout{false};
std::atomic<bool> g_restored{false};         // game thread: the saved items are in the game's inventory
std::atomic<bool> g_empty_published{true};   // render thread: the skin changer was told "nothing equipped" while off

std::mutex g_life; // start / stop / the worker
std::thread g_worker;

std::mutex g_info_mutex; // error / last
std::string g_error;
std::string g_last;

ULONGLONG g_next_schema_try = 0;
ULONGLONG g_next_hook_try = 0;
ULONGLONG g_hands_refresh_at = 0;
std::array<GloveChoice, 2> g_applied_gloves{};

// ---- the fake game (tests) -----------------------------------------------------------------------------------------------------
test::GameOps g_fake_ops;
bool g_fake = false;
std::vector<test::FakeDefinition> g_fake_defs;

const test::FakeDefinition* fake_def(uint16_t id) {
    for (const auto& d : g_fake_defs)
        if (d.id == id)
            return &d;
    return nullptr;
}

// ---- the game, behind the fake -------------------------------------------------------------------------------------------------
bool game_ready() { return g_fake ? g_fake_ops.ready() : GameInv::InventoryReady(); }

bool game_create(const GameInv::NewItem& n) {
    if (!g_fake)
        return GameInv::CreateItem(n);
    test::Created c;
    c.id = n.id;
    c.definition = n.definition;
    c.quality = n.quality;
    c.rarity = n.rarity;
    c.paint_kit = n.paintKit;
    c.music_kit = n.musicKit;
    c.seed = n.seed;
    c.wear = n.wear;
    c.stat_trak = n.statTrak;
    c.kills = n.statTrakKills;
    c.name = n.customName;
    for (int i = 0; i < kStickerSlots; ++i)
        c.sticker_kits[static_cast<size_t>(i)] = n.stickers[static_cast<size_t>(i)].kit;
    return g_fake_ops.create(c);
}

bool game_remove(uint64_t id) { return g_fake ? g_fake_ops.remove(id) : GameInv::RemoveItem(id); }
bool game_has(uint64_t id) { return g_fake ? g_fake_ops.has(id) : GameInv::HasItem(id); }

bool game_loadout(const char* team, uint64_t id, const char* slot) {
    return g_fake ? g_fake_ops.loadout(team, id, slot) : GameInv::LoadoutEquip(team, id, slot);
}

std::string game_default_slot(uint64_t id) {
    if (!g_fake)
        return GameInv::DefaultSlot(id);
    std::lock_guard<std::mutex> l(g_mutex);
    for (const Item& item : g_items)
        if (item.id == id)
            if (const auto* d = fake_def(item.definition))
                return d->slot;
    return {};
}

bool schema_ready() { return g_fake || g_schema_ready.load(std::memory_order_acquire); }

// ---- what an item is -----------------------------------------------------------------------------------------------------------
Kind classify(uint16_t def) {
    if (def == music_kit_definition())
        return Kind::MusicKit;
    if (g_fake) {
        const auto* f = fake_def(def);
        return f ? f->kind : Kind::Other;
    }
    const ItemDefinitionInfo* info = Skins::g_ItemSchema.GetItem(def);
    if (!info)
        return Kind::Other;
    if (info->isKnife)
        return Kind::Knife;
    if (info->isGlove)
        return Kind::Gloves;
    if (info->isAgent)
        return Kind::Agent;
    if (info->isWeapon)
        return Kind::Gun;
    return Kind::Other;
}

// The side an agent belongs to, 0 if it is not one.
uint8_t agent_side(uint16_t def) {
    if (g_fake) {
        const auto* f = fake_def(def);
        return f && f->kind == Kind::Agent ? f->sides : uint8_t{0};
    }
    const ItemDefinitionInfo* info = Skins::g_ItemSchema.GetItem(def);
    if (!info || !info->isAgent)
        return 0;
    return info->isCounterTerroristAgent ? kEquipCT : info->isTerroristAgent ? kEquipT : uint8_t{0};
}

// What an equipped item takes up on a side: a gun its own definition, the knife, the gloves, the agent, the music kit.
// 0 = cannot be equipped.
int equip_slot(uint16_t def) {
    switch (classify(def)) {
    case Kind::Gun: return def;
    case Kind::Knife: return -1;
    case Kind::Gloves: return -2;
    case Kind::MusicKit: return -3;
    case Kind::Agent: return -4;
    default: return 0;
    }
}

bool no_team(int slot) { return slot == -3; } // a music kit is one for both sides ("noteam" in CS2's loadout)

std::string def_name(uint16_t def) {
    if (g_fake) {
        const auto* f = fake_def(def);
        return f ? f->name : "Item " + std::to_string(def);
    }
    const ItemDefinitionInfo* info = Skins::g_ItemSchema.GetItem(def);
    if (!info)
        return "Item " + std::to_string(def);
    return info->displayName.empty() ? info->itemName : info->displayName;
}

std::string finish_name(int kit) {
    if (g_fake)
        return "Finish " + std::to_string(kit);
    const PaintKitInfo* pk = Skins::g_ItemSchema.GetPaintKit(kit);
    if (!pk)
        return "#" + std::to_string(kit);
    return pk->displayName.empty() ? pk->name : pk->displayName;
}

std::string music_kit_name(int id) {
    if (g_fake)
        return "Kit " + std::to_string(id);
    const MusicKitInfo* kit = Skins::g_ItemSchema.GetMusicKit(id);
    return kit ? kit->displayName : "#" + std::to_string(id);
}

// ---- pictures (named the way ui::icons reads them) -----------------------------------------------------------------------------
// The plain item: its own image_inventory (knives, agents), or for a gun the base weapon art its prefab names. Gloves have none.
std::string base_icon(const ItemDefinitionInfo& info) {
    if (!info.imageInventory.empty())
        return info.imageInventory;
    if (info.itemName.rfind("weapon_", 0) == 0)
        return "econ/weapons/base_weapons/" + info.itemName;
    return {};
}

// A finish on an item: the art the game generated for that pair (the same file the finish list is built from).
std::string finish_icon(const ItemDefinitionInfo& info, const PaintKitInfo& kit) {
    if (kit.id == 0 || kit.name.empty())
        return base_icon(info);
    return "econ/default_generated/" + info.itemName + "_" + kit.name + "_light";
}

// The rarity the game shows for this item (items_game numbers: 1 consumer ... 6 covert).
int rarity_of(const Item& item, Kind kind) {
    switch (kind) {
    case Kind::Knife:
    case Kind::Gloves: return 6;
    case Kind::Agent: return 4; // agents carry no rarity in the schema we read; the middle of the range
    case Kind::MusicKit: return 3; // all music kits are "High Grade"
    case Kind::Gun:
        if (item.paintKit <= 0)
            return 0;
        if (g_fake)
            return 3;
        if (const PaintKitInfo* pk = Skins::g_ItemSchema.GetPaintKit(item.paintKit))
            if (const ItemDefinitionInfo* info = Skins::g_ItemSchema.GetItem(item.definition))
                return std::clamp(Skins::g_ItemSchema.GetSkinRarity(info->itemName, *pk), 1, 7);
        return 3;
    default: return 0;
    }
}

// Fills in what depends on the kind of item and drops what does not apply to it.
void finalize(Item& item) {
    const Kind kind = classify(item.definition);
    item.id = 0;
    item.equipped = 0;
    item.slot_t.clear();
    item.slot_ct.clear();
    item.seed = std::clamp(item.seed, 0, 1000);
    item.wear = std::clamp(item.wear, 0.f, 1.f);
    item.kills = std::max(item.kills, -1);
    if (item.custom_name.size() > 40)
        item.custom_name.resize(40);
    if (kind == Kind::Gloves || kind == Kind::Agent)
        item.stat_trak = false;
    if (kind != Kind::Gun)
        item.stickers = {};
    if (kind == Kind::Agent || kind == Kind::MusicKit) {
        item.seed = 0;
        item.wear = 0.f;
        item.custom_name.clear();
    }
    if (kind == Kind::Agent)
        item.paintKit = 0;
    for (Sticker& s : item.stickers) {
        if (s.kit <= 0)
            s = {};
        s.wear = std::clamp(s.wear, 0.f, 1.f);
    }
    const bool star = kind == Kind::Knife || kind == Kind::Gloves;
    item.quality = star ? kQualityUnusual : (item.stat_trak ? kQualityStrange : kQualityUnique);
    item.rarity = rarity_of(item, kind);
}

GameInv::NewItem to_new_item(const Item& item) {
    GameInv::NewItem out;
    out.id = item.id;
    out.definition = item.definition;
    out.quality = item.quality;
    out.rarity = item.rarity;
    out.origin = kOriginFoundInCrate;
    out.paintKit = item.paintKit;
    out.seed = item.seed;
    out.wear = item.wear;
    out.statTrak = item.stat_trak;
    out.statTrakKills = std::max(item.kills, 0);
    out.customName = item.custom_name;
    for (size_t i = 0; i < static_cast<size_t>(kStickerSlots); ++i) {
        const Sticker& s = item.stickers[i];
        out.stickers[i] = {s.kit, s.wear, s.rotation, s.x, s.y, s.schema};
    }
    if (classify(item.definition) == Kind::MusicKit) {
        out.musicKit = item.paintKit; // a music kit keeps its kit in "music id", not the paint kit
        out.paintKit = 0;
        out.statTrakType = 1; // StatTrak music kits count MVPs
    }
    return out;
}

// ---- files ---------------------------------------------------------------------------------------------------------------------
std::filesystem::path data_folder() { return internal_config::g_root / L"inventory"; }
std::filesystem::path items_path() { return data_folder() / L"items.json"; }

// g_mutex held
void save_locked() {
    using json = nlohmann::json;
    json list = json::array();
    for (const Item& item : g_items) {
        json entry = {
            {"id", item.id},
            {"def", item.definition},
            {"paint", item.paintKit},
            {"seed", item.seed},
            {"wear", item.wear},
            {"stattrak", item.stat_trak},
            {"rarity", item.rarity},
            {"quality", item.quality},
            {"equip", item.equipped},
            {"slot_t", item.slot_t},
            {"slot_ct", item.slot_ct},
        };
        json stickers = json::array();
        for (int slot = 0; slot < kStickerSlots; ++slot) {
            const Sticker& s = item.stickers[static_cast<size_t>(slot)];
            if (s.kit > 0)
                stickers.push_back({{"slot", slot}, {"kit", s.kit}, {"wear", s.wear}, {"rotation", s.rotation}, {"x", s.x}, {"y", s.y},
                                    {"schema", s.schema}});
        }
        if (!stickers.empty())
            entry["stickers"] = std::move(stickers);
        if (item.kills >= 0)
            entry["kills"] = item.kills;
        if (!item.custom_name.empty())
            entry["name"] = item.custom_name;
        list.push_back(std::move(entry));
    }
    const json root = {{"version", 1}, {"items", list}};

    std::error_code ec;
    std::filesystem::create_directories(data_folder(), ec);
    const std::filesystem::path path = items_path();
    const std::filesystem::path temp = path.wstring() + L".tmp";
    {
        std::ofstream file(temp, std::ios::trunc);
        if (!file)
            return; // stays dirty: tried again
        file << root.dump(2, ' ', false, json::error_handler_t::replace);
        if (!file)
            return;
    }
    std::filesystem::rename(temp, path, ec);
    if (!ec)
        g_dirty = false;
}

// g_mutex held
void load_locked() {
    using json = nlohmann::json;
    g_items.clear();
    g_next_id = kIdBase;
    std::ifstream file(items_path());
    if (!file)
        return;
    try {
        const json root = json::parse(file);
        for (const json& entry : root.value("items", json::array())) {
            if (g_items.size() >= kMaxItems)
                break;
            Item item;
            item.id = entry.value("id", 0ull);
            item.definition = entry.value("def", static_cast<uint16_t>(0));
            item.paintKit = entry.value("paint", 0);
            item.seed = std::clamp(entry.value("seed", 0), 0, 1000);
            item.wear = std::clamp(entry.value("wear", 0.f), 0.f, 1.f);
            item.stat_trak = entry.value("stattrak", false);
            item.rarity = entry.value("rarity", 0);
            item.quality = entry.value("quality", kQualityUnique);
            item.equipped = static_cast<uint8_t>(entry.value("equip", 0) & kEquipBoth);
            item.slot_t = entry.value("slot_t", std::string());
            item.slot_ct = entry.value("slot_ct", std::string());
            item.kills = entry.value("kills", -1);
            item.custom_name = entry.value("name", std::string());
            if (const auto it = entry.find("stickers"); it != entry.end() && it->is_array()) {
                for (const json& s : *it) {
                    if (!s.is_object())
                        continue;
                    const int slot = s.value("slot", -1);
                    if (slot < 0 || slot >= kStickerSlots)
                        continue;
                    item.stickers[static_cast<size_t>(slot)] = {s.value("kit", 0), s.value("wear", 0.f), s.value("rotation", 0.f),
                                                                s.value("x", 0.f), s.value("y", 0.f), s.value("schema", -1)};
                }
            }
            if (item.id < kIdBase || item.definition == 0)
                continue;
            g_items.push_back(std::move(item));
            g_next_id = std::max(g_next_id, g_items.back().id + 1);
        }
    } catch (...) {
        LOGW("inv: items.json could not be read - starting empty");
        g_items.clear();
    }
}

// ---- lookups -------------------------------------------------------------------------------------------------------------------
Item* find_locked(uint64_t id) {
    for (Item& item : g_items)
        if (item.id == id)
            return &item;
    return nullptr;
}

std::string& slot_for(Item& item, uint8_t side) { return side == kEquipCT ? item.slot_ct : item.slot_t; }

void info_line(const char* fmt, ...) {
    char line[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    detail::note(line);
}

// ---- equip bookkeeping (g_mutex held) ------------------------------------------------------------------------------------------
// The slot a no-team item goes in: the one it was in; "" = CS2's default slot for it.
std::string no_team_slot(const Item& item) { return item.slot_t; }

// Sets `item`'s sides. Another item of the same kind loses those sides (and its CS2 slot gets the default item back).
// queue_own: also put `item` in / take it out of CS2's loadout.
void set_equipped_locked(Item& item, uint8_t sides, bool queue_own) {
    const int slot = equip_slot(item.definition);
    const bool both_at_once = no_team(slot);

    for (Item& other : g_items) {
        if (other.id == item.id || !(other.equipped & sides) || equip_slot(other.definition) != slot)
            continue;
        for (const uint8_t side : {kEquipT, kEquipCT}) {
            if (!(sides & side) || !(other.equipped & side))
                continue;
            other.equipped = static_cast<uint8_t>(other.equipped & ~side);
            std::string& other_slot = slot_for(other, side);
            if (!other_slot.empty() && !both_at_once)
                g_loadout_requests.push_back({0, side, other_slot});
            other_slot.clear();
        }
    }

    if (queue_own) {
        if (both_at_once) {
            if (sides && !item.equipped)
                g_loadout_requests.push_back({item.id, kEquipBoth, no_team_slot(item)});
            else if (!sides && item.equipped && !no_team_slot(item).empty())
                g_loadout_requests.push_back({0, kEquipBoth, no_team_slot(item)});
        } else {
            for (const uint8_t side : {kEquipT, kEquipCT}) {
                const bool had = item.equipped & side;
                const bool wants = sides & side;
                std::string& item_slot = slot_for(item, side);
                if (wants && !had)
                    g_loadout_requests.push_back({item.id, side, std::string()});
                else if (!wants && had && !item_slot.empty())
                    g_loadout_requests.push_back({0, side, item_slot});
                if (!wants)
                    item_slot.clear();
            }
        }
    }

    item.equipped = sides;
    if (both_at_once && !sides)
        item.slot_t.clear();
    mark_changed();
    g_loadout_dirty = true;
}

// An equipped item back into CS2's loadout on its sides: after it was made again.
void requeue_loadout_locked(const Item& item) {
    if (!item.equipped)
        return;
    if (no_team(equip_slot(item.definition))) {
        g_loadout_requests.push_back({item.id, kEquipBoth, no_team_slot(item)});
        return;
    }
    for (const uint8_t side : {kEquipT, kEquipCT})
        if (item.equipped & side)
            g_loadout_requests.push_back({item.id, side, side == kEquipCT ? item.slot_ct : item.slot_t});
}

// Wears `item` on `sides` (g_mutex held): the rules of equip(), also used right after an item was added.
void equip_locked(Item& item, uint8_t sides) {
    if (equip_slot(item.definition) == 0)
        return;
    sides &= kEquipBoth;
    const int slot = equip_slot(item.definition);
    if (no_team(slot) && sides != 0)
        sides = kEquipBoth; // a music kit is yours on both sides
    if (slot == -4 && sides != 0)
        sides = agent_side(item.definition); // an agent plays on its own side only
    if (slot == -4 && sides == 0 && item.equipped == 0)
        return;
    set_equipped_locked(item, sides, true);
}

// ---- game thread work ----------------------------------------------------------------------------------------------------------
void restore_saved() {
    std::vector<Item> items;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        items = g_items;
    }
    int added = 0, present = 0, failed = 0;
    for (const Item& item : items) {
        if (game_has(item.id))
            ++present;
        else if (game_create(to_new_item(item)))
            ++added;
        else
            ++failed;
    }
    info_line("inventory ready: %d saved items put back, %d already there, %d failed", added, present, failed);
    std::lock_guard<std::mutex> l(g_mutex);
    for (const Item& item : g_items)
        requeue_loadout_locked(item); // CS2 starts with your real loadout: equipped items go back in
}

// Makes `n` copies of `proto`; returns how many the game accepted. equip_sides: the last copy is worn on those sides.
int create_many(const Item& proto, int n, uint8_t equip_sides) {
    int made = 0;
    for (; made < n; ++made) {
        Item item = proto;
        {
            std::lock_guard<std::mutex> l(g_mutex);
            if (g_items.size() >= kMaxItems)
                break;
            item.id = g_next_id++;
        }
        // Not under the lock: the game announces the new item to its UI, which can call back into the loadout hook.
        if (!game_create(to_new_item(item))) {
            info_line("the game refused to make %s", display_name(proto).c_str());
            break;
        }
        std::lock_guard<std::mutex> l(g_mutex);
        g_items.push_back(std::move(item));
        mark_changed();
        if (equip_sides && made == n - 1)
            equip_locked(g_items.back(), equip_sides);
    }
    return made;
}

void process_requests() {
    std::vector<Request> requests;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        requests.swap(g_requests);
    }

    int budget = kCreatedPerTick;
    size_t next = 0;
    while (next < requests.size()) {
        Request& r = requests[next];
        switch (r.type) {
        case RequestType::Add: {
            if (budget <= 0)
                goto out; // the rest waits for the next frame
            const int chunk = std::clamp(budget, 1, r.count);
            const int made = create_many(r.item, chunk, chunk == r.count ? r.equip_sides : uint8_t{0});
            budget -= made;
            r.count -= chunk;
            if (made < chunk)
                r.count = 0; // the game (or the cap) said no: do not keep asking
            if (r.count > 0)
                continue; // more of the same, next frame
            info_line("added %s", display_name(r.item).c_str());
            break;
        }
        case RequestType::Remove: {
            game_remove(r.id);
            std::lock_guard<std::mutex> l(g_mutex);
            g_items.erase(std::remove_if(g_items.begin(), g_items.end(), [&](const Item& i) { return i.id == r.id; }), g_items.end());
            mark_changed();
            g_loadout_dirty = true;
            break;
        }
        case RequestType::RemoveAll: {
            std::vector<Item> items;
            {
                std::lock_guard<std::mutex> l(g_mutex);
                items.swap(g_items);
                mark_changed();
                g_loadout_dirty = true;
            }
            for (const Item& item : items)
                game_remove(item.id);
            info_line("removed all (%zu items)", items.size());
            break;
        }
        }
        ++next;
    }
out:
    if (next < requests.size()) {
        std::lock_guard<std::mutex> l(g_mutex);
        g_requests.insert(g_requests.begin(), std::make_move_iterator(requests.begin() + static_cast<std::ptrdiff_t>(next)),
                          std::make_move_iterator(requests.end()));
    }
}

// What the menu asked of CS2's loadout. Goes through the EquipItemInSlot hook, which records the slot an item ended up in.
void process_loadout_requests() {
    std::vector<LoadoutRequest> requests;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        requests.swap(g_loadout_requests);
    }
    for (const LoadoutRequest& r : requests) {
        const char* team = r.side == kEquipT ? "t" : r.side == kEquipCT ? "ct" : "noteam";
        const std::string slot = r.slot.empty() ? game_default_slot(r.id) : r.slot;
        if (slot.empty())
            continue;
        const bool ok = game_loadout(team, r.id, slot.c_str());
        LOGI("inv: loadout %s %s %llu in %s: %s", r.id ? "equip" : "default", team, static_cast<unsigned long long>(r.id), slot.c_str(),
             ok ? "ok" : "refused by CS2");
    }
}

// Module switched off: our items leave the game's inventory (they stay in the list and on disk).
void retire_items() {
    if (!game_ready())
        return;
    std::vector<uint64_t> ids;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        for (const Item& item : g_items)
            ids.push_back(item.id);
        g_requests.clear();
        g_loadout_requests.clear();
    }
    for (const uint64_t id : ids)
        game_remove(id);
    g_restored = false;
    info_line("switched off: %zu items taken out of the game's inventory", ids.size());
}

// ---- the menu's names ----------------------------------------------------------------------------------------------------------
struct Catalog {
    std::vector<Definition> guns, knives, gloves, agents;
    std::vector<Finish> music, stickers;
    std::unordered_map<uint16_t, std::vector<Finish>> finishes;
    bool built = false;
};
Catalog g_catalog;
std::mutex g_catalog_mutex;
const std::vector<Definition> g_no_definitions;
const std::vector<Finish> g_no_finishes;

std::string lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void sort_definitions(std::vector<Definition>& list) {
    std::sort(list.begin(), list.end(), [](const Definition& a, const Definition& b) { return lower(a.name) < lower(b.name); });
}

// g_catalog_mutex held
void build_catalog_locked() {
    if (g_catalog.built || !schema_ready())
        return;
    if (g_fake) {
        for (const auto& d : g_fake_defs) {
            const Definition def{d.id, d.name, d.kind == Kind::Agent ? d.sides : kEquipBoth};
            switch (d.kind) {
            case Kind::Gun: g_catalog.guns.push_back(def); break;
            case Kind::Knife: g_catalog.knives.push_back(def); break;
            case Kind::Gloves: g_catalog.gloves.push_back(def); break;
            case Kind::Agent: g_catalog.agents.push_back(def); break;
            default: break;
            }
        }
    } else {
        for (const ItemDefinitionInfo& info : Skins::g_ItemSchema.GetItems()) {
            const std::string name = info.displayName.empty() ? info.itemName : info.displayName;
            if (name.empty())
                continue;
            const std::string icon = base_icon(info);
            if (info.isKnife)
                g_catalog.knives.push_back({info.definitionIndex, name, kEquipBoth, icon});
            else if (info.isGlove)
                g_catalog.gloves.push_back({info.definitionIndex, name, kEquipBoth, icon});
            else if (info.isAgent) {
                const uint8_t side = info.isCounterTerroristAgent ? kEquipCT : info.isTerroristAgent ? kEquipT : uint8_t{0};
                if (side && info.hasUsableAgentModel)
                    g_catalog.agents.push_back({info.definitionIndex, name, side, icon});
            } else if (info.isWeapon)
                g_catalog.guns.push_back({info.definitionIndex, name, kEquipBoth, icon});
        }
        for (const MusicKitInfo& kit : Skins::g_ItemSchema.GetMusicKits())
            if (!kit.displayName.empty())
                g_catalog.music.push_back({kit.id, kit.displayName, 3, kit.image});
        for (const StickerKitInfo& kit : Skins::g_ItemSchema.GetStickerKits()) {
            const std::string& name = kit.displayName.empty() ? kit.itemName : kit.displayName;
            if (kit.id > 0 && !name.empty())
                g_catalog.stickers.push_back({kit.id, name, kit.rarity, kit.material.empty() ? std::string() : "econ/stickers/" + kit.material});
        }
    }
    sort_definitions(g_catalog.guns);
    sort_definitions(g_catalog.knives);
    sort_definitions(g_catalog.gloves);
    sort_definitions(g_catalog.agents);
    const auto by_name = [](const Finish& a, const Finish& b) { return lower(a.name) < lower(b.name); };
    std::sort(g_catalog.music.begin(), g_catalog.music.end(), by_name);
    std::sort(g_catalog.stickers.begin(), g_catalog.stickers.end(), by_name);
    g_catalog.built = true;
}

template <typename Member>
const auto& catalog_list(Member Catalog::*member, const auto& empty) {
    std::lock_guard<std::mutex> l(g_catalog_mutex);
    build_catalog_locked();
    return g_catalog.built ? g_catalog.*member : empty;
}

// What the schema code found odd (see ItemSchema::Diagnostics), logged once each.
void log_schema_diagnostics() {
    static size_t logged = 0;
    const auto& lines = Skins::g_ItemSchema.Diagnostics();
    for (; logged < lines.size(); ++logged)
        LOGW("inv: schema: %s", lines[logged].c_str());
}

// ---- schema retry --------------------------------------------------------------------------------------------------------------
void try_schema() {
    if (g_schema_ready.load())
        return;
    if (!Skins::g_ItemSchema.IsInitialized())
        Skins::g_ItemSchema.Initialize();
    if (Skins::g_ItemSchema.IsInitialized()) {
        g_schema_ready = true;
        g_revision.fetch_add(1, std::memory_order_relaxed); // item names read differently now
        info_line("item list ready: %zu definitions, %zu finishes", Skins::g_ItemSchema.GetItems().size(),
                  Skins::g_ItemSchema.GetPaintKits().size());
        log_schema_diagnostics();
    }
}

// ---- bring-up (helper thread) ------------------------------------------------------------------------------------------------
void set_error(const std::string& text) {
    std::lock_guard<std::mutex> l(g_info_mutex);
    g_error = text;
}

bool bring_up() {
    set_error({});
    {
        I::Interfaces interfaces;
        if (!interfaces.init()) {
            set_error("the game's interfaces were not found");
            LOGE("inv: interfaces.init failed");
            return false;
        }
    }
    {
        Schema schema_reader;
        if (!schema_reader.init("client.dll", 0)) {
            set_error("client.dll's schema is not readable");
            LOGE("inv: schema.init failed");
            return false;
        }
    }
    EconItemAttributeManager::SetStickerSchemaFromSlot(true);
    try_schema(); // may need the game to be further along: tick_render retries

    const bool resolved = GameInv::Initialize();
    g_resolved = resolved;
    if (!resolved) {
        set_error(GameInv::LastError());
        LOGE("inv: GameInv::Initialize failed: %s", GameInv::LastError());
        return false;
    }

    StatTrakTracker::Load();
    {
        std::lock_guard<std::mutex> l(g_mutex);
        load_locked();
        LOGI("inv: %zu saved items", g_items.size());
        g_loadout_dirty = true; // the render thread may already have handed over the empty list from before this
    }

    if (!detail::install_hooks()) {
        set_error("the skin changer hook could not be installed");
        return false;
    }
    g_brought_up = true;
    return true;
}

bool run_guarded(bool (*fn)()) {
    __try {
        return fn();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void worker_main() {
    bool ok = false;
    try {
        ok = run_guarded(&bring_up);
    } catch (...) {
        ok = false;
    }
    if (!ok) {
        std::lock_guard<std::mutex> l(g_info_mutex);
        if (g_error.empty())
            g_error = "start-up failed (see log.txt)";
        LOGE("inv: start-up failed: %s", g_error.c_str());
        g_enabled = false;
    } else
        LOGI("inv: started");
    g_starting = false;
}

} // namespace

// ---- detail (hooks) -----------------------------------------------------------------------------------------------------------
namespace detail {

bool enabled() { return g_enabled.load(std::memory_order_acquire); }

void note(const char* line) {
    LOGI("inv: %s", line);
    std::lock_guard<std::mutex> l(g_info_mutex);
    g_last = line;
}

void set_hooks_state(bool main_thread_hook, bool skin_hook, bool loadout_hook) {
    g_hook_main = main_thread_hook;
    g_hook_skin = skin_hook;
    g_hook_loadout = loadout_hook;
}

void game_tick() {
    if (!g_fake && !g_resolved.load(std::memory_order_acquire))
        return;
    if (!schema_ready())
        return; // classifying items needs the item list; it is read soon after start-up

    if (!g_enabled.load(std::memory_order_acquire)) {
        if (g_restored.exchange(false))
            retire_items();
        return;
    }

    const bool ready = game_ready();
    g_inventory_ready = ready;
    if (!ready) {
        g_restored = false; // lost the game's item service: everything goes back once it is there again
        return;
    }
    if (!g_restored.exchange(true)) {
        watchdog::stage(watchdog::kMain, "inventory: putting the saved items back");
        restore_saved();
        g_loadout_dirty = true;
    }

    watchdog::stage(watchdog::kMain, "inventory: equipping");
    process_loadout_requests();
    watchdog::stage(watchdog::kMain, "inventory: adding / removing items");
    process_requests();
}

// The loadout screen equipped something (main thread). CS2 equipped it locally either way; our items are then also equipped for
// the skin changer, and one of ours pushed out of its slot comes off.
void on_loadout_equip(const char* team, const char* item_id, const char* slot) {
    if (!team || !item_id || !slot || !*slot)
        return;
    const uint8_t sides = std::strcmp(team, "t") == 0 ? kEquipT : std::strcmp(team, "ct") == 0 ? kEquipCT : kEquipBoth;
    const uint64_t id = _strtoui64(item_id, nullptr, 10);

    std::lock_guard<std::mutex> l(g_mutex);
    bool changed = false;

    // whatever of ours sat in this slot on these sides came out
    for (Item& item : g_items) {
        if (item.id == id)
            continue;
        for (const uint8_t side : {kEquipT, kEquipCT}) {
            std::string& item_slot = slot_for(item, side);
            if ((sides & side) && !item_slot.empty() && item_slot == slot) {
                item_slot.clear();
                item.equipped = static_cast<uint8_t>(item.equipped & ~side);
                changed = true;
            }
        }
    }

    // and one of ours went in: the skin changer puts it on your weapon on those sides
    if (Item* item = find_locked(id); item && equip_slot(item->definition) != 0) {
        LOGI("inv: loadout: %s equipped in %s (%s)", display_name(*item).c_str(), slot, team);
        for (const uint8_t side : {kEquipT, kEquipCT})
            if (sides & side)
                slot_for(*item, side) = slot;
        set_equipped_locked(*item, static_cast<uint8_t>(item->equipped | sides), false);
        changed = true;
    }

    if (changed) {
        mark_changed();
        g_loadout_dirty = true;
    }
}

bool force_loadout_equip(const char* team, const char* item_id, const char* slot) {
    if (!team || !item_id || !slot || !*slot)
        return false;
    const uint64_t id = _strtoui64(item_id, nullptr, 10);
    std::string name;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        const Item* item = find_locked(id);
        if (!item || equip_slot(item->definition) == 0)
            return false;

        // only the slot kind the item belongs in (the loadout screen asks CanEquipItemInSlot first, but be sure)
        const std::string_view slot_name(slot);
        const int kind = equip_slot(item->definition);
        const bool fits = kind == -1   ? slot_name == "melee"
                          : kind == -2 ? slot_name == "clothing_hands"
                          : kind == -3 ? slot_name == "musickit"
                          : kind == -4 ? slot_name == "customplayer"
                                       : slot_name.starts_with("secondary") || slot_name.starts_with("smg") ||
                                             slot_name.starts_with("rifle") || slot_name.starts_with("heavy");
        if (!fits)
            return false;
        name = display_name(*item);
    }
    on_loadout_equip(team, item_id, slot);
    LOGI("inv: loadout: %s forced into %s (%s) - CS2 locks the loadout in this match; the skin changer shows it", name.c_str(), slot, team);
    return true;
}

bool on_delete_item(const char* item_id) {
    const uint64_t id = item_id ? _strtoui64(item_id, nullptr, 10) : 0;
    if (id < kIdBase)
        return false; // the game's own item
    game_remove(id);
    std::lock_guard<std::mutex> l(g_mutex);
    g_items.erase(std::remove_if(g_items.begin(), g_items.end(), [&](const Item& i) { return i.id == id; }), g_items.end());
    mark_changed();
    g_loadout_dirty = true;
    return true;
}

} // namespace detail

// ---- skin changer hand-over (render thread) ----------------------------------------------------------------------------------
namespace {

void sync_loadout_now() {
    if (g_hands_refresh_at != 0 && GetTickCount64() >= g_hands_refresh_at) {
        g_hands_refresh_at = 0;
        SkinChanger::RefreshPlayerModel(); // only acts in a match while you are alive
    }

    if (!g_enabled.load()) {
        if (!g_empty_published.exchange(true)) { // switched off: the skin changer is told once that nothing is equipped
            Config::skins = {};
            Config::PublishSkins(true);
            SkinChanger::ForceUpdate();
            GloveChanger::ForceUpdate();
        }
        return;
    }

    if (!g_loadout_dirty.exchange(false))
        return;
    g_empty_published = false;

    std::vector<Item> equipped;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        for (const Item& item : g_items)
            if (item.equipped)
                equipped.push_back(item);
    }

    Config::skins_t skins;
    for (const Item& item : equipped) {
        const Kind kind = classify(item.definition);
        if (kind == Kind::MusicKit) {
            skins.musicKit = item.paintKit;
            continue;
        }
        if (kind == Kind::Agent) {
            for (const int team : {Config::TEAM_T, Config::TEAM_CT})
                if (item.equipped & (team == Config::TEAM_T ? kEquipT : kEquipCT))
                    skins.loadouts[static_cast<size_t>(team)].agentDefinition = item.definition;
            continue;
        }
        if (kind != Kind::Gun && kind != Kind::Knife && kind != Kind::Gloves)
            continue;

        Config::item_skin_t skin;
        skin.enabled = true;
        skin.paintKit = item.paintKit;
        skin.seed = item.seed;
        skin.wear = std::max(item.wear, 0.0001f);
        skin.statTrakEnabled = item.stat_trak;
        skin.statTrakReal = item.kills < 0; // -1: counts your real kills (stattrak.json); else the number you set
        skin.statTrakKills = std::max(item.kills, 0);
        skin.customName = item.custom_name;
        for (size_t i = 0; i < skin.stickers.size() && i < item.stickers.size(); ++i) {
            const Sticker& s = item.stickers[i];
            Config::skin_sticker_t& out = skin.stickers[i];
            out.enabled = s.kit > 0;
            out.kit = s.kit;
            out.wear = s.wear;
            out.scale = 1.f;
            out.rotation = s.rotation;
            out.offsetX = s.x;
            out.offsetY = s.y;
            out.schema = s.schema;
        }

        for (const int team : {Config::TEAM_T, Config::TEAM_CT}) {
            if (!(item.equipped & (team == Config::TEAM_T ? kEquipT : kEquipCT)))
                continue;
            Config::skin_changer_t& loadout = skins.loadouts[static_cast<size_t>(team)];
            if (kind == Kind::Knife) {
                loadout.knifeDefinition = item.definition;
                loadout.knives[item.definition] = skin;
            } else if (kind == Kind::Gloves) {
                loadout.gloveDefinition = item.definition;
                loadout.gloves[item.definition] = skin;
            } else {
                loadout.weapons[item.definition] = skin;
            }
        }
    }
    skins.enabled = !equipped.empty();

    // gloves changed on the side you are playing: the hands are rebuilt too (no rejoin needed)
    std::array<GloveChoice, 2> gloves{};
    for (const int team : {Config::TEAM_T, Config::TEAM_CT}) {
        const Config::skin_changer_t& loadout = skins.loadouts[static_cast<size_t>(team)];
        GloveChoice& choice = gloves[static_cast<size_t>(team)];
        choice.definition = skins.enabled ? loadout.gloveDefinition : uint16_t{0};
        if (const auto it = loadout.gloves.find(choice.definition); choice.definition != 0 && it != loadout.gloves.end()) {
            choice.paint_kit = it->second.paintKit;
            choice.seed = it->second.seed;
            choice.wear = it->second.wear;
        }
    }
    const int live = Config::liveTeam.load(std::memory_order_relaxed) == Config::TEAM_CT ? Config::TEAM_CT : Config::TEAM_T;
    if (!(gloves[static_cast<size_t>(live)] == g_applied_gloves[static_cast<size_t>(live)]))
        g_hands_refresh_at = GetTickCount64() + kHandsRefreshMs;
    g_applied_gloves = gloves;

    Config::skins = std::move(skins);
    Config::PublishSkins(true);
    SkinChanger::ForceUpdate();
    GloveChanger::ForceUpdate();
}

} // namespace

// ---- public api ----------------------------------------------------------------------------------------------------------------
bool on_main_thread(void (*fn)(void* ui_engine)) { return detail::add_main_thread_callback(fn); }

void set_folder(const wchar_t* folder) {
    if (folder && *folder)
        internal_config::g_root = folder;
}

void start() {
    if (g_unloading.load())
        return;
    std::lock_guard<std::mutex> l(g_life);
    g_enabled = true;
    g_empty_published = false;
    g_loadout_dirty = true;
    if (g_fake || g_brought_up.load() || g_starting.load())
        return;
    try {
        if (g_worker.joinable())
            g_worker.join(); // a finished earlier attempt
        set_error({});       // the reason an earlier attempt failed is shown until the next one begins
        g_starting = true;
        g_worker = std::thread(worker_main);
    } catch (...) {
        g_starting = false;
        g_enabled = false;
        set_error("could not start the helper thread");
    }
}

void stop() { g_enabled = false; }

bool running() { return g_enabled.load(); }

void shutdown() {
    if (g_unloading.exchange(true))
        return;
    {
        std::lock_guard<std::mutex> l(g_life);
        g_enabled = false;
        if (g_worker.joinable())
            g_worker.join();
    }
    // The main-thread hook is still in: it takes our items out of the game's inventory, and the render thread tells the skin
    // changer that nothing is equipped. Give them a moment (the overlay may not be running: then this just times out).
    if (g_brought_up.load()) {
        for (int i = 0; i < 100 && (g_restored.load() || !g_empty_published.load()); ++i)
            Sleep(20);
        StatTrakTracker::SaveIfDirty();
    }
    {
        std::lock_guard<std::mutex> l(g_mutex);
        if (g_dirty)
            save_locked();
    }
    g_closed = true;
}

void tick_render() {
    if (g_closed.load())
        return;
    const bool on = g_enabled.load();
    if (!on && !g_brought_up.load())
        return;
    const ULONGLONG now = GetTickCount64();

    if (on && g_brought_up.load()) {
        if (!g_schema_ready.load() && now >= g_next_schema_try) {
            g_next_schema_try = now + kRetryMs;
            try_schema();
        }
        if (!detail::ui_hook_installed() && now >= g_next_hook_try) {
            g_next_hook_try = now + kRetryMs;
            detail::try_install_ui_hook();
        }
    }

    sync_loadout_now();

    if (g_brought_up.load()) {
        StatTrakTracker::SaveIfDirty();
        if (now >= g_next_save) {
            g_next_save = now + kSaveEveryMs;
            std::lock_guard<std::mutex> l(g_mutex);
            if (g_dirty)
                save_locked();
        }
    }
}

Status status() {
    Status s;
    s.enabled = g_enabled.load();
    s.starting = g_starting.load();
    s.schema_ready = schema_ready();
    s.resolved = g_fake || g_resolved.load();
    s.inventory_ready = g_inventory_ready.load();
    s.hooks_ok = g_hook_main.load() && g_hook_skin.load() && g_hook_loadout.load();
    {
        std::lock_guard<std::mutex> l(g_mutex);
        s.items = static_cast<int>(g_items.size());
        for (const Item& item : g_items)
            if (item.equipped)
                ++s.equipped;
    }
    std::lock_guard<std::mutex> l(g_info_mutex);
    s.error = g_error;
    s.last = g_last;
    if (s.error.empty() && s.enabled && !s.starting && s.resolved && !g_hook_main.load())
        s.error = "waiting for the game's menu engine (the main-thread hook goes in once it exists)";
    return s;
}

std::vector<Item> items() {
    std::lock_guard<std::mutex> l(g_mutex);
    return g_items;
}

uint32_t revision() { return g_revision.load(std::memory_order_relaxed); }

void add(const Item& in, int count, uint8_t equip_sides) {
    if (!g_enabled.load() || classify(in.definition) == Kind::Other)
        return;
    Request r;
    r.type = RequestType::Add;
    r.item = in;
    finalize(r.item);
    r.count = std::clamp(count, 1, kMaxAddCount);
    r.equip_sides = equip_sides & kEquipBoth;
    std::lock_guard<std::mutex> l(g_mutex);
    g_requests.push_back(std::move(r));
}

void remove(uint64_t id) {
    Request r;
    r.type = RequestType::Remove;
    r.id = id;
    std::lock_guard<std::mutex> l(g_mutex);
    g_requests.push_back(std::move(r));
}

void remove_all() {
    Request r;
    r.type = RequestType::RemoveAll;
    std::lock_guard<std::mutex> l(g_mutex);
    g_requests.push_back(std::move(r));
}

bool can_equip(const Item& item) { return equip_slot(item.definition) != 0; }

void equip(uint64_t id, uint8_t sides) {
    std::lock_guard<std::mutex> l(g_mutex);
    if (Item* item = find_locked(id))
        equip_locked(*item, sides);
}

void reapply() {
    g_loadout_dirty = true; // rebuilt and handed over again
    SkinChanger::ForceUpdate();
    GloveChanger::ForceUpdate();
    g_hands_refresh_at = GetTickCount64() + kHandsRefreshMs;
    LOGI("inv: reapply asked from the menu");
}

std::string player_model(uintptr_t entity) {
    const char* name = entity ? SkinChanger::PlayerModelName(reinterpret_cast<void*>(entity)) : nullptr;
    return name ? std::string(name) : std::string();
}

bool set_player_model(uintptr_t entity, const char* path) { return entity && SkinChanger::SetPlayerModel(reinterpret_cast<void*>(entity), path); }

void custom_model_active(bool on) { SkinChanger::SetCustomModelActive(on); }

std::string custom_knife(uintptr_t weapon, uint16_t definition, const std::string& path) {
    const char* done = weapon ? SkinChanger::CustomKnife(reinterpret_cast<void*>(weapon), definition, path.c_str()) : nullptr;
    return done ? std::string(done) : std::string();
}

std::string first_person_model(uintptr_t weapon) {
    const char* name = weapon ? SkinChanger::FirstPersonModelName(reinterpret_cast<void*>(weapon)) : nullptr;
    return name ? std::string(name) : std::string();
}

bool set_first_person_model(uintptr_t weapon, const char* path) {
    return weapon && SkinChanger::SetFirstPersonModel(reinterpret_cast<void*>(weapon), path);
}

// ---- names ---------------------------------------------------------------------------------------------------------------------
Kind kind_of(uint16_t definition) { return classify(definition); }

const std::vector<Definition>& guns() { return catalog_list(&Catalog::guns, g_no_definitions); }
const std::vector<Definition>& knives() { return catalog_list(&Catalog::knives, g_no_definitions); }
const std::vector<Definition>& gloves() { return catalog_list(&Catalog::gloves, g_no_definitions); }
const std::vector<Definition>& agents() { return catalog_list(&Catalog::agents, g_no_definitions); }
const std::vector<Finish>& music_kits() { return catalog_list(&Catalog::music, g_no_finishes); }
const std::vector<Finish>& sticker_kits() { return catalog_list(&Catalog::stickers, g_no_finishes); }

const std::vector<Finish>& finishes(uint16_t definition) {
    if (!schema_ready() || g_fake)
        return g_no_finishes;
    std::lock_guard<std::mutex> l(g_catalog_mutex);
    if (const auto it = g_catalog.finishes.find(definition); it != g_catalog.finishes.end())
        return it->second;

    std::vector<Finish> list;
    const ItemDefinitionInfo* info = Skins::g_ItemSchema.GetItem(definition);
    if (info) {
        // The first call for a weapon asks the game's file system about every finish: a moment, once.
        const std::vector<PaintKitInfo>* kits = Skins::g_ItemSchema.GetPaintKitsForItem(definition);
        log_schema_diagnostics();
        if (kits) {
            for (const PaintKitInfo& kit : *kits) {
                Finish f;
                f.id = kit.id;
                f.name = kit.id == 0 ? (info->isKnife ? "Vanilla" : "No finish") : (kit.displayName.empty() ? kit.name : kit.displayName);
                f.rarity = kit.id == 0 ? 0 : std::clamp(Skins::g_ItemSchema.GetSkinRarity(info->itemName, kit), 0, 7);
                f.icon = finish_icon(*info, kit);
                list.push_back(std::move(f));
            }
            std::sort(list.begin(), list.end(), [](const Finish& a, const Finish& b) {
                if ((a.id == 0) != (b.id == 0))
                    return a.id == 0; // "no finish" stays on top
                if (a.rarity != b.rarity)
                    return a.rarity > b.rarity;
                return lower(a.name) < lower(b.name);
            });
        }
    }
    return g_catalog.finishes.emplace(definition, std::move(list)).first->second;
}

const char* wear_name(float wear) {
    if (wear < 0.07f) return "Factory New";
    if (wear < 0.15f) return "Minimal Wear";
    if (wear < 0.38f) return "Field-Tested";
    if (wear < 0.45f) return "Well-Worn";
    return "Battle-Scarred";
}

std::string sticker_name(int kit) {
    if (kit <= 0)
        return "(empty)";
    if (g_fake)
        return "Sticker " + std::to_string(kit);
    const StickerKitInfo* info = Skins::g_ItemSchema.GetStickerKit(kit);
    if (!info)
        return "#" + std::to_string(kit);
    return info->displayName.empty() ? info->itemName : info->displayName;
}

std::string icon_path(uint16_t definition, int paint_kit) {
    if (g_fake || !schema_ready())
        return {};
    if (definition == music_kit_definition()) {
        const MusicKitInfo* kit = Skins::g_ItemSchema.GetMusicKit(paint_kit);
        return kit ? kit->image : std::string();
    }
    const ItemDefinitionInfo* info = Skins::g_ItemSchema.GetItem(definition);
    if (!info)
        return {};
    if (paint_kit > 0 && !info->isAgent)
        if (const PaintKitInfo* kit = Skins::g_ItemSchema.GetPaintKit(paint_kit))
            return finish_icon(*info, *kit);
    return base_icon(*info);
}

bool resolve_pro_item(const ProItem& p, Item& out) {
    if (g_fake || !schema_ready() || !p.weapon || !p.kit)
        return false;
    // the item list by internal name, made once (the list does not change while the game runs)
    static std::unordered_map<std::string, uint16_t> defs;
    static std::unordered_map<std::string, int> kits;
    static std::mutex once;
    {
        std::lock_guard<std::mutex> l(once);
        if (defs.empty())
            for (const ItemDefinitionInfo& info : Skins::g_ItemSchema.GetItems())
                if (!info.itemName.empty())
                    defs.emplace(info.itemName, info.definitionIndex);
        if (kits.empty())
            for (const PaintKitInfo& kit : Skins::g_ItemSchema.GetPaintKits())
                if (!kit.name.empty())
                    kits.emplace(kit.name, kit.id);
    }
    const auto d = defs.find(p.weapon);
    const auto k = kits.find(p.kit);
    if (d == defs.end() || k == kits.end())
        return false;
    out = Item{};
    out.definition = d->second;
    out.paintKit = k->second;
    out.wear = p.wear;
    return true;
}

int add_pro_preset(size_t index, bool equip) {
    const std::vector<ProPreset>& all = pro_presets();
    if (index >= all.size())
        return 0;
    int added = 0;
    for (const ProItem& p : all[index].items) {
        Item item;
        if (!resolve_pro_item(p, item))
            continue;
        add(item, 1, equip ? p.sides : uint8_t{0});
        ++added;
    }
    info_line("added %s's inventory: %d of %zu items", all[index].name, added, all[index].items.size());
    return added;
}

std::string display_name(const Item& item) {
    const Kind kind = classify(item.definition);
    if (kind == Kind::MusicKit)
        return std::string(item.stat_trak ? "StatTrak(TM) " : "") + "Music Kit | " + music_kit_name(item.paintKit);

    std::string text;
    if (kind == Kind::Knife || kind == Kind::Gloves)
        text += "* ";
    if (item.stat_trak)
        text += "StatTrak(TM) ";
    text += def_name(item.definition);
    if ((kind == Kind::Gun || kind == Kind::Knife || kind == Kind::Gloves) && item.paintKit > 0) {
        text += " | " + finish_name(item.paintKit);
        text += " (";
        text += wear_name(item.wear);
        text += ")";
    }
    return text;
}

// ---- test seam -----------------------------------------------------------------------------------------------------------------
namespace test {

void install(const GameOps& ops, const std::vector<FakeDefinition>& definitions) {
    g_fake_ops = ops;
    g_fake_defs = definitions;
    g_fake = true;
    {
        std::lock_guard<std::mutex> l(g_catalog_mutex);
        g_catalog = Catalog{};
    }
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_items.clear();
        g_requests.clear();
        g_loadout_requests.clear();
        g_next_id = kIdBase;
        g_dirty = false;
    }
    g_unloading = false;
    g_closed = false;
    g_brought_up = true;
    g_restored = false;
    g_empty_published = true;
    g_applied_gloves = {};
    g_hands_refresh_at = 0;
    g_enabled = true;
    g_loadout_dirty = true;
}

void uninstall() {
    g_enabled = false;
    g_brought_up = false;
    g_fake = false;
    g_fake_defs.clear();
}

void game_tick() { detail::game_tick(); }
void sync_loadout() { sync_loadout_now(); }
void on_loadout_equip(const char* team, const char* item_id, const char* slot) { detail::on_loadout_equip(team, item_id, slot); }
bool force_loadout_equip(const char* team, const char* item_id, const char* slot) { return detail::force_loadout_equip(team, item_id, slot); }
bool on_delete_item(const char* item_id) { return detail::on_delete_item(item_id); }

void save_now() {
    std::lock_guard<std::mutex> l(g_mutex);
    save_locked();
}

void forget_items() {
    std::lock_guard<std::mutex> l(g_mutex);
    g_items.clear();
    g_requests.clear();
    g_loadout_requests.clear();
}

void load_now() {
    std::lock_guard<std::mutex> l(g_mutex);
    load_locked();
}

void new_session() { g_restored = false; }

} // namespace test

} // namespace inv
