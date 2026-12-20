#pragma once
// Inventory changer: items you add show up in CS2's own inventory and loadout, and the equipped ones are put on your weapons,
// knife, gloves, agent and music kit in a match. Everything is local - Valve's servers never hear of these items.
//
// The game-facing parts (injecting items into the game's item cache, applying skins, the schema reader) are Lootline's code,
// copied into src/inventory/ll with the same layout. This header is the only thing the rest of the project includes: it does not
// pull in any of Lootline's headers (they define short global names such as `M`, `I`, `H` and a `schema` macro).
//
// Threads: the menu (render thread) only queues requests and reads snapshots. Inventory work runs on the game's main thread
// (panorama's per-frame hook); skins are applied from FrameStageNotify. Every function below is for the render thread unless
// it says otherwise.
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace inv {

constexpr uint8_t kEquipT = 1;
constexpr uint8_t kEquipCT = 2;
constexpr uint8_t kEquipBoth = kEquipT | kEquipCT;
constexpr int kStickerSlots = 6;
constexpr int kMaxAddCount = 100; // per "add"

enum class Kind { Gun, Knife, Gloves, Agent, MusicKit, Other };

// A sticker on a gun. kit 0 = empty slot.
struct Sticker {
    int kit = 0;
    float wear = 0.f; // 0 new ... 1 scraped off
    float rotation = 0.f;
    float x = 0.f;
    float y = 0.f;
    int schema = -1; // the gun's sticker position the offsets are relative to; -1 = its own slot
};

struct Item {
    uint64_t id = 0;
    uint16_t definition = 0;
    int paintKit = 0; // the finish; for a music kit the kit's id
    int seed = 0;
    float wear = 0.f;
    bool stat_trak = false;
    int kills = -1; // StatTrak: the kills shown; -1 = your real kills count up in a match
    int rarity = 0;
    int quality = 4;
    uint8_t equipped = 0; // kEquipT | kEquipCT
    std::string slot_t;   // CS2 loadout slot it sits in on each side ("rifle1", "melee"...)
    std::string slot_ct;
    std::string custom_name;
    std::array<Sticker, kStickerSlots> stickers{};
};

struct Status {
    bool enabled = false;         // the module has been switched on
    bool starting = false;        // the helper thread is still bringing it up
    bool schema_ready = false;    // the game's item list was read (weapon / finish names)
    bool resolved = false;        // every game function was found
    bool inventory_ready = false; // connected to the game's item service, inventory loaded
    bool hooks_ok = false;        // the main-thread hook, the skin changer hook and the loadout hook are in
    int items = 0;
    int equipped = 0;
    std::string error; // what is missing
    std::string last;  // the last thing that happened
};

// ---- module ------------------------------------------------------------------------------------------------------------------
// Switches the module on. Returns at once: the first start resolves the game's functions and installs the hooks on a helper
// thread (watch status()); later starts only put the saved items back. Saved items stay on disk either way.
void start();
// Switches it off: the items leave the game's inventory (next frames) and the skin changer stops. Hooks stay in until shutdown().
void stop();
bool running();
// Final cleanup before the DLL unloads: waits for the helper thread, saves, and takes the items out. Hooks are removed by
// hooks::shutdown(), which must run after this. Call once.
void shutdown();
// Every frame (any thread that draws): retries the schema, hands the skin changer its loadout when equipment changed, saves.
void tick_render();
// The game's main thread, once a frame: panorama's per-frame function (hooked once, for the inventory and anything else that needs
// the main thread). `fn` is called there every frame from now on, with the UI engine (CUIEngine*). Render thread; true when the hook
// is in (call again later otherwise: the UI engine may not exist yet). At most 8 callbacks.
bool on_main_thread(void (*fn)(void* ui_engine));
// Where items.json and the StatTrak counters live. Default C:\doliprane_cs2\inventory. Before start() only (tests).
void set_folder(const wchar_t* folder);

[[nodiscard]] Status status();
[[nodiscard]] std::vector<Item> items();
// Counts up whenever the item list (or the names behind it) changed: lets the menu rebuild its rows only then.
[[nodiscard]] uint32_t revision();

// ---- editing (the work happens on the game's main thread over the next frames) --------------------------------------------------
// id / rarity / quality are filled in; `count` copies. equip_sides: the last copy is worn on those sides right away (0 = none).
void add(const Item& item, int count, uint8_t equip_sides = 0);
void remove(uint64_t id);
void remove_all();
// Which sides an item is worn on (0 = take it off). Music kits are one for both sides, agents play on their own side only.
void equip(uint64_t id, uint8_t sides);
[[nodiscard]] bool can_equip(const Item& item);
// Puts everything equipped on again in the match you are in (gloves included).
void reapply();
// The custom player model (visuals/model_changer.cpp), game thread: the model an entity has ("" none), setting one (precached, the
// collision box kept), and keeping the agent changer off the model while the custom one is on.
std::string player_model(uintptr_t entity);
bool set_player_model(uintptr_t entity, const char* path);
void custom_model_active(bool on);
// A custom knife model (visuals/weapon_models.cpp), game thread, every frame a knife is in hand: the knife turned into the kind the
// model is made for (`definition` 500...526, 0 = it stays what it is), its finish off, the model on it and on its first-person
// model; `path` empty: none (the knife as it was again). What happened this frame, for the log ("" nothing).
std::string custom_knife(uintptr_t weapon, uint16_t definition, const std::string& path);
// A weapon's first-person model (game thread): its name ("" none) / setting one.
std::string first_person_model(uintptr_t weapon);
bool set_first_person_model(uintptr_t weapon, const char* path);

// ---- names for the menu (valid once status().schema_ready; empty before) ----------------------------------------------------------
// The lists are built once and stay valid until the next schema change (never in practice): safe to hold a reference.
// `icon`: the item's picture in the game's art, as ui::icons names it ("econ/weapons/base_weapons/weapon_ak47"; empty = none).
struct Definition {
    uint16_t id = 0;
    std::string name;  // "AK-47", "Karambit", "Sport Gloves", "Sir Bloody Miami Darryl"
    uint8_t sides = 0; // sides it can be worn on: guns / knives / gloves both, agents the side they play on
    std::string icon;  // the plain item (agents: the agent)
};
struct Finish {
    int id = 0;        // 0 = vanilla
    std::string name;  // "Redline"
    int rarity = 0;    // items_game number: 1 consumer ... 6 covert
    std::string icon;  // this finish on this weapon (finishes(definition)); the sticker / music kit (their lists)
};
[[nodiscard]] const std::vector<Definition>& guns();
[[nodiscard]] const std::vector<Definition>& knives();
[[nodiscard]] const std::vector<Definition>& gloves();
[[nodiscard]] const std::vector<Definition>& agents();
[[nodiscard]] const std::vector<Finish>& finishes(uint16_t definition); // the finishes that exist for this weapon / knife / gloves
[[nodiscard]] const std::vector<Finish>& music_kits();
[[nodiscard]] const std::vector<Finish>& sticker_kits();
[[nodiscard]] Kind kind_of(uint16_t definition);
[[nodiscard]] constexpr uint16_t music_kit_definition() { return 1314; }
// "StatTrak(TM) AK-47 | Redline (Field-Tested)". Plain ASCII: the menu font has no star / trademark glyphs.
[[nodiscard]] std::string display_name(const Item& item);
[[nodiscard]] const char* wear_name(float wear);
[[nodiscard]] std::string sticker_name(int kit);
// The picture of an item as it is (with its finish, or the plain weapon / the agent / the music kit): see Definition::icon.
[[nodiscard]] std::string icon_path(uint16_t definition, int paint_kit);

// ---- pro players' inventories (inventory tab, "pros") ------------------------------------------------------------------------------
// The skins a tracker last saw some pros use (tools/pro_inventories.json, turned into the game's internal names by
// tools/gen_pro_presets.py: they are looked up in the item list by those, whatever language the game is in).
struct ProItem {
    const char* weapon; // "weapon_ak47", "weapon_knife_butterfly", "sporty_gloves"
    const char* kit;    // the paint kit's name, "cu_ak_island_floral"
    float wear;
    uint8_t sides;      // kEquipT | kEquipCT: the side(s) the pro uses it on
    const char* label;  // as the tracker writes it: "AK-47 | Wild Lotus (FT)"
};
struct ProPreset {
    const char* name;
    const char* team;
    std::vector<ProItem> items;
};
[[nodiscard]] const std::vector<ProPreset>& pro_presets();
// That item in this game: false when the item list does not know it (not read yet, or a build without it).
[[nodiscard]] bool resolve_pro_item(const ProItem& p, Item& out);
// Adds every item of pro_presets()[index]; `equip`: each is worn on the side(s) the pro uses it on. How many were added.
int add_pro_preset(size_t index, bool equip);

} // namespace inv
