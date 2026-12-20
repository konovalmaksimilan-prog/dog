#pragma once
// Test seam for tools/tests/inventory_tests.cpp: replaces the game (its item cache, loadout and item list) with fakes so the
// bookkeeping - equip rules, loadout requests, persistence, what the skin changer is handed - runs without CS2.
#include "inventory.hpp"

#include <array>
#include <string>
#include <vector>

namespace inv::test {

// One item the fake game was asked to create (what GameInv::CreateItem would receive).
struct Created {
    uint64_t id = 0;
    uint16_t definition = 0;
    int quality = 0;
    int rarity = 0;
    int paint_kit = 0;
    int music_kit = 0;
    int seed = 0;
    float wear = 0.f;
    bool stat_trak = false;
    int kills = 0;
    std::string name;
    std::array<int, kStickerSlots> sticker_kits{};
};

struct GameOps {
    bool (*ready)() = nullptr;
    bool (*create)(const Created&) = nullptr;
    bool (*remove)(uint64_t id) = nullptr;
    bool (*has)(uint64_t id) = nullptr;
    bool (*loadout)(const char* team, uint64_t id, const char* slot) = nullptr; // LoadoutAPI.EquipItemInSlot
};

struct FakeDefinition {
    uint16_t id = 0;
    Kind kind = Kind::Gun;
    uint8_t sides = kEquipBoth; // agents: their side
    std::string name;
    std::string slot; // CS2's default loadout slot for it ("rifle1", "melee", ...)
};

// Switches the module to the fake game: no hooks, no helper thread, the schema "ready". Call before anything else.
void install(const GameOps& ops, const std::vector<FakeDefinition>& definitions);
void uninstall();

void game_tick();                   // what the main-thread hook runs each frame
void sync_loadout();                // what tick_render hands the skin changer (and returns after publishing)
void on_loadout_equip(const char* team, const char* item_id, const char* slot);
bool force_loadout_equip(const char* team, const char* item_id, const char* slot);
bool on_delete_item(const char* item_id);
void save_now();                    // items.json
void forget_items();                // empties the list in memory (a new process) without telling the game
void load_now();                    // items.json -> the list
void new_session();                 // the game lost / regained its item service: everything is put back on the next tick

} // namespace inv::test
