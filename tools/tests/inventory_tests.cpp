// Offline tests for the inventory changer's own logic: the item list, equip rules, the loadout requests sent to CS2, what the
// skin changer is handed, persistence and the safety rules. The game is replaced by a fake item cache and a fake loadout (see
// src/inventory/inventory_test.hpp); nothing here touches CS2 or the real C:\doliprane_cs2 folder.
#include "core/log.hpp"
#include "inventory/inventory.hpp"
#include "inventory/inventory_internal.hpp"
#include "inventory/inventory_test.hpp"

#include "chadware2/config/config.h"

#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// ---- the hooks file is not part of this test: its three entry points are inert here ------------------------------------------
namespace inv::detail {
bool install_hooks() { return true; }
bool try_install_ui_hook() { return true; }
bool ui_hook_installed() { return true; }
bool add_main_thread_callback(void (*)(void*)) { return true; }
} // namespace inv::detail

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                                                                          \
    do {                                                                                          \
        if (cond) {                                                                               \
            ++g_pass;                                                                             \
        } else {                                                                                  \
            ++g_fail;                                                                             \
            std::printf("  FAIL %s  (line %d)\n    ", #cond, __LINE__);                          \
            std::printf(__VA_ARGS__);                                                             \
            std::printf("\n");                                                                    \
        }                                                                                         \
    } while (0)

namespace {

constexpr uint64_t kIdBase = 0x0000700000000000ull;

// definitions of the fake item list
constexpr uint16_t kAk = 7, kAwp = 9, kBayonet = 500, kKarambit = 507, kGloves = 5027, kAgentT = 4619, kAgentCT = 4680, kMusic = 1314, kJunk = 99;

struct FakeGame {
    bool ready = true;
    std::map<uint64_t, inv::test::Created> items;
    struct Call {
        std::string team;
        uint64_t id;
        std::string slot;
        bool ok;
    };
    std::vector<Call> calls;
    bool refuse_loadout = false;
    int create_budget = -1; // -1 = unlimited; N = the game accepts N more creations
    int created_total = 0;
} G;

bool fake_ready() { return G.ready; }
bool fake_create(const inv::test::Created& c) {
    if (G.create_budget == 0)
        return false;
    if (G.create_budget > 0)
        --G.create_budget;
    if (G.items.count(c.id))
        return false;
    G.items[c.id] = c;
    ++G.created_total;
    return true;
}
bool fake_remove(uint64_t id) { return G.items.erase(id) > 0; }
bool fake_has(uint64_t id) { return G.items.count(id) > 0; }
bool fake_loadout(const char* team, uint64_t id, const char* slot) {
    G.calls.push_back({team, id, slot, !G.refuse_loadout});
    if (G.refuse_loadout)
        return false;
    // what the game does next: its EquipItemInSlot detour tells the inventory changer
    char text[32];
    std::snprintf(text, sizeof(text), "%llu", static_cast<unsigned long long>(id));
    inv::test::on_loadout_equip(team, text, slot);
    return true;
}

void reset_game() {
    G = FakeGame{};
}

void setup() {
    reset_game();
    const inv::test::GameOps ops{fake_ready, fake_create, fake_remove, fake_has, fake_loadout};
    std::vector<inv::test::FakeDefinition> defs = {
        {kAk, inv::Kind::Gun, inv::kEquipBoth, "AK-47", "rifle1"},
        {kAwp, inv::Kind::Gun, inv::kEquipBoth, "AWP", "rifle2"},
        {kBayonet, inv::Kind::Knife, inv::kEquipBoth, "Bayonet", "melee"},
        {kKarambit, inv::Kind::Knife, inv::kEquipBoth, "Karambit", "melee"},
        {kGloves, inv::Kind::Gloves, inv::kEquipBoth, "Bloodhound Gloves", "clothing_hands"},
        {kAgentT, inv::Kind::Agent, inv::kEquipT, "Dragomir", "customplayer"},
        {kAgentCT, inv::Kind::Agent, inv::kEquipCT, "Sir Bloody", "customplayer"},
        {kMusic, inv::Kind::MusicKit, inv::kEquipBoth, "Music Kit", "musickit"},
    };
    inv::test::install(ops, defs);
    Config::skins = {};
    Config::PublishSkins(true);
}

// runs the main-thread tick a few times (requests and loadout calls settle over several frames)
void ticks(int n = 3) {
    for (int i = 0; i < n; ++i)
        inv::test::game_tick();
}

inv::Item gun(uint16_t def, int paint, int seed = 100, float wear = 0.03f) {
    inv::Item it;
    it.definition = def;
    it.paintKit = paint;
    it.seed = seed;
    it.wear = wear;
    return it;
}

const inv::Item* find(const std::vector<inv::Item>& v, uint64_t id) {
    for (const auto& i : v)
        if (i.id == id)
            return &i;
    return nullptr;
}

std::vector<inv::Item> sorted_items() {
    auto v = inv::items();
    std::sort(v.begin(), v.end(), [](const inv::Item& a, const inv::Item& b) { return a.id < b.id; });
    return v;
}

int calls_for(const char* team, uint64_t id) {
    int n = 0;
    for (const auto& c : G.calls)
        if (c.team == team && c.id == id)
            ++n;
    return n;
}

// ---------------------------------------------------------------------------------------------------------------------------------
void test_add() {
    std::printf("[add]\n");
    setup();
    inv::add(gun(kAk, 282), 3);
    CHECK(inv::items().empty(), "nothing exists before the game thread runs");
    ticks(1);
    const auto items = sorted_items();
    CHECK(items.size() == 3, "3 items, got %zu", items.size());
    CHECK(G.items.size() == 3, "the game got 3 items, got %zu", G.items.size());
    CHECK(items.size() == 3 && items[0].id >= kIdBase && items[0].id != items[1].id && items[1].id != items[2].id, "ids are ours and unique");
    CHECK(items.size() == 3 && items[0].quality == 4, "plain skin is quality 4");
    const auto& c = G.items.begin()->second;
    CHECK(c.paint_kit == 282 && c.seed == 100 && c.definition == kAk, "attributes reach the game: paint %d seed %d", c.paint_kit, c.seed);
    CHECK(c.rarity == 3, "gun with a finish gets the schema rarity (fake: 3), got %d", c.rarity);

    // kind rules
    setup();
    inv::Item sk = gun(kKarambit, 415, 7, 0.01f);
    sk.stat_trak = true;
    sk.kills = 250;
    inv::add(sk, 1);
    inv::Item gl = gun(kGloves, 10006);
    gl.stat_trak = true; // gloves have none
    inv::add(gl, 1);
    inv::Item ag;
    ag.definition = kAgentT;
    ag.paintKit = 55;
    ag.seed = 9;
    ag.wear = 0.5f;
    inv::add(ag, 1);
    inv::Item mk;
    mk.definition = kMusic;
    mk.paintKit = 12;
    mk.stat_trak = true;
    inv::add(mk, 1);
    inv::add(gun(kJunk, 1), 1); // not an item the changer knows
    ticks(1);
    const auto items2 = sorted_items();
    CHECK(items2.size() == 4, "4 items (the unknown one is refused), got %zu", items2.size());
    for (const auto& it : items2) {
        const auto& cr = G.items[it.id];
        if (it.definition == kKarambit) {
            CHECK(it.quality == 3 && it.stat_trak && it.rarity == 6, "knife: star quality, StatTrak kept, covert (q %d r %d)", it.quality, it.rarity);
            CHECK(cr.stat_trak && cr.kills == 250 && cr.quality == 3, "knife StatTrak reaches the game with its 250 kills");
        } else if (it.definition == kGloves) {
            CHECK(!it.stat_trak && it.quality == 3, "gloves: no StatTrak, star quality");
        } else if (it.definition == kAgentT) {
            CHECK(it.paintKit == 0 && it.seed == 0 && it.wear == 0.f, "agent: no finish / seed / wear");
        } else if (it.definition == kMusic) {
            CHECK(it.quality == 9 && it.stat_trak, "music kit with StatTrak is quality 9");
            CHECK(cr.music_kit == 12 && cr.paint_kit == 0, "music kit id goes in 'music id', not the paint kit (%d / %d)", cr.music_kit, cr.paint_kit);
        }
    }

    // counts
    setup();
    inv::add(gun(kAk, 1), 1000);
    ticks(1);
    CHECK(inv::items().size() == 50, "50 items per frame, got %zu", inv::items().size());
    ticks(1);
    CHECK(inv::items().size() == 100, "the request is clamped to 100 and finishes on the next frame, got %zu", inv::items().size());
    ticks(2);
    CHECK(inv::items().size() == 100, "no more than 100 for one add");

    // the game's own cap on a bag of items
    setup();
    for (int i = 0; i < 11; ++i)
        inv::add(gun(kAk, 1), 100);
    ticks(40);
    CHECK(inv::items().size() == 1000, "the list stops at 1000 items, got %zu", inv::items().size());

    // the game refusing
    setup();
    G.create_budget = 2;
    inv::add(gun(kAk, 1), 10);
    ticks(3);
    CHECK(inv::items().size() == 2, "the game took only 2, the rest is dropped, got %zu", inv::items().size());
    G.create_budget = -1;
    ticks(3);
    CHECK(inv::items().size() == 2, "a refused request is not retried forever");

    // off: nothing is accepted
    setup();
    inv::stop();
    inv::add(gun(kAk, 1), 1);
    ticks(2);
    CHECK(inv::items().empty(), "add does nothing while the module is off");
}

void test_equip_rules() {
    std::printf("[equip rules]\n");
    setup();
    inv::add(gun(kAk, 282), 2);
    inv::add(gun(kKarambit, 415), 1);
    inv::add(gun(kBayonet, 0), 1);
    inv::add(gun(kGloves, 10006), 1);
    ticks(2);
    auto items = sorted_items();
    uint64_t ak1 = 0, ak2 = 0, kara = 0, bayo = 0, glove = 0;
    for (const auto& i : items) {
        if (i.definition == kAk)
            (ak1 ? ak2 : ak1) = i.id;
        if (i.definition == kKarambit) kara = i.id;
        if (i.definition == kBayonet) bayo = i.id;
        if (i.definition == kGloves) glove = i.id;
    }

    inv::equip(ak1, inv::kEquipBoth);
    ticks(2);
    items = inv::items();
    CHECK(find(items, ak1)->equipped == 3, "ak1 worn on both");
    CHECK(find(items, ak1)->slot_t == "rifle1" && find(items, ak1)->slot_ct == "rifle1", "slots recorded from CS2's answer: '%s' '%s'",
          find(items, ak1)->slot_t.c_str(), find(items, ak1)->slot_ct.c_str());
    CHECK(calls_for("t", ak1) == 1 && calls_for("ct", ak1) == 1, "CS2's loadout was asked once per side");

    // a second AK on T only: the first loses T, keeps CT; its T slot gets the default item back
    G.calls.clear();
    inv::equip(ak2, inv::kEquipT);
    ticks(2);
    items = inv::items();
    CHECK(find(items, ak2)->equipped == inv::kEquipT, "ak2 worn on T");
    CHECK(find(items, ak1)->equipped == inv::kEquipCT, "ak1 keeps CT only, got %d", find(items, ak1)->equipped);
    CHECK(find(items, ak1)->slot_t.empty() && find(items, ak1)->slot_ct == "rifle1", "ak1's T slot was cleared");
    CHECK(calls_for("t", 0) == 1, "the default item was put back in ak1's T slot (%d)", calls_for("t", 0));
    CHECK(calls_for("t", ak2) == 1, "ak2 asked into the T loadout");

    // knives and gloves: one each
    inv::equip(kara, inv::kEquipBoth);
    inv::equip(glove, inv::kEquipBoth);
    ticks(2);
    inv::equip(bayo, inv::kEquipT);
    ticks(2);
    items = inv::items();
    CHECK(find(items, kara)->equipped == inv::kEquipCT, "the karambit keeps CT only after the bayonet took T");
    CHECK(find(items, bayo)->equipped == inv::kEquipT && find(items, bayo)->slot_t == "melee", "bayonet on T in 'melee'");
    CHECK(find(items, glove)->slot_t == "clothing_hands", "gloves go in 'clothing_hands'");

    // take off
    G.calls.clear();
    inv::equip(kara, 0);
    ticks(2);
    items = inv::items();
    CHECK(find(items, kara)->equipped == 0 && find(items, kara)->slot_ct.empty(), "karambit off");
    CHECK(calls_for("ct", 0) == 1, "the default knife is back on CT");

    // unknown id / non-equippable
    inv::equip(0xDEAD, inv::kEquipBoth);
    ticks(1);
    CHECK(true, "equip of an unknown id is harmless");
}

void test_agents_and_music() {
    std::printf("[agents and music]\n");
    setup();
    inv::add([] { inv::Item a; a.definition = kAgentT; return a; }(), 1);
    inv::add([] { inv::Item a; a.definition = kAgentCT; return a; }(), 1);
    inv::Item mk;
    mk.definition = kMusic;
    mk.paintKit = 12;
    inv::add(mk, 1);
    ticks(2);
    uint64_t at = 0, ac = 0, mus = 0;
    for (const auto& i : inv::items()) {
        if (i.definition == kAgentT) at = i.id;
        if (i.definition == kAgentCT) ac = i.id;
        if (i.definition == kMusic) mus = i.id;
    }
    inv::equip(at, inv::kEquipBoth);
    inv::equip(ac, inv::kEquipT); // wrong side asked: it still plays on its own
    inv::equip(mus, inv::kEquipT);
    ticks(2);
    auto items = inv::items();
    CHECK(find(items, at)->equipped == inv::kEquipT, "the T agent plays on T only (got %d)", find(items, at)->equipped);
    CHECK(find(items, ac)->equipped == inv::kEquipCT, "the CT agent plays on CT only (got %d)", find(items, ac)->equipped);
    CHECK(find(items, mus)->equipped == 3, "a music kit is one for both sides (got %d)", find(items, mus)->equipped);
    bool noteam = false;
    for (const auto& c : G.calls)
        if (c.team == "noteam" && c.id == mus && c.slot == "musickit")
            noteam = true;
    CHECK(noteam, "the music kit went to CS2's 'noteam' loadout in 'musickit'");

    inv::equip(at, 0);
    inv::equip(at, 0); // twice: no harm
    ticks(2);
    CHECK(find(inv::items(), at)->equipped == 0, "agent taken off");
}

void test_skin_changer_handover() {
    std::printf("[skin changer hand-over]\n");
    setup();
    inv::Item ak = gun(kAk, 282, 321, 0.12f);
    ak.stat_trak = true; // kills -1: real counting
    ak.custom_name = "Sandy";
    ak.stickers[0] = {1234, 0.25f, 0.f, 0.f, 0.f, -1};
    ak.stickers[3] = {4321, 0.f, 0.f, 0.f, 0.f, -1};
    inv::add(ak, 1);
    inv::Item awp = gun(kAwp, 344, 5, 0.5f);
    awp.stat_trak = true;
    awp.kills = 250;
    inv::add(awp, 1);
    inv::add(gun(kKarambit, 415, 66, 0.02f), 1);
    inv::add(gun(kGloves, 10006, 1, 0.3f), 1);
    inv::Item ag;
    ag.definition = kAgentCT;
    inv::add(ag, 1);
    inv::Item mk;
    mk.definition = kMusic;
    mk.paintKit = 12;
    inv::add(mk, 1);
    ticks(2);
    for (const auto& i : inv::items())
        inv::equip(i.id, i.definition == kAk ? inv::kEquipT : inv::kEquipBoth);
    ticks(3);
    inv::test::sync_loadout();

    const auto& s = Config::skins;
    CHECK(s.enabled, "skins are on while something is equipped");
    CHECK(s.musicKit == 12, "music kit id handed over (%d)", s.musicKit);
    const auto& t = s.loadouts[Config::TEAM_T];
    const auto& ct = s.loadouts[Config::TEAM_CT];
    CHECK(t.weapons.count(kAk) == 1 && ct.weapons.count(kAk) == 0, "the AK is on T only");
    CHECK(ct.weapons.count(kAwp) == 1 && t.weapons.count(kAwp) == 1, "the AWP is on both");
    if (t.weapons.count(kAk)) {
        const auto& k = t.weapons.at(kAk);
        CHECK(k.enabled && k.paintKit == 282 && k.seed == 321 && std::abs(k.wear - 0.12f) < 1e-6f, "AK paint %d seed %d wear %.3f", k.paintKit, k.seed, k.wear);
        CHECK(k.statTrakEnabled && k.statTrakReal, "StatTrak with -1 kills counts your real kills");
        CHECK(k.customName == "Sandy", "name tag handed over");
        CHECK(k.stickers[0].enabled && k.stickers[0].kit == 1234 && std::abs(k.stickers[0].wear - 0.25f) < 1e-6f, "sticker 1");
        CHECK(!k.stickers[1].enabled && k.stickers[3].enabled && k.stickers[3].kit == 4321, "sticker 4 only, slots 2-3 empty");
    }
    if (t.weapons.count(kAwp)) {
        const auto& k = t.weapons.at(kAwp);
        CHECK(k.statTrakEnabled && !k.statTrakReal && k.statTrakKills == 250, "a set kill count is shown as it is (%d)", k.statTrakKills);
    }
    CHECK(t.knifeDefinition == kKarambit && t.knives.count(kKarambit) == 1 && ct.knifeDefinition == kKarambit, "knife on both sides");
    CHECK(t.gloveDefinition == kGloves && ct.gloveDefinition == kGloves && t.gloves.count(kGloves) == 1, "gloves on both sides");
    CHECK(ct.agentDefinition == kAgentCT && t.agentDefinition == 0, "the CT agent is CT's only");

    // nothing equipped: the skin changer is told to stand down
    for (const auto& i : inv::items())
        inv::equip(i.id, 0);
    ticks(3);
    inv::test::sync_loadout();
    CHECK(!Config::skins.enabled, "skins off when nothing is equipped");
    CHECK(Config::skins.loadouts[Config::TEAM_T].weapons.empty(), "and the loadout is empty");
}

void test_remove() {
    std::printf("[remove]\n");
    setup();
    inv::add(gun(kAk, 1), 3);
    ticks(2);
    auto items = sorted_items();
    const uint64_t first = items[0].id;
    inv::equip(first, inv::kEquipBoth);
    ticks(2);
    const uint32_t rev = inv::revision();
    inv::remove(first);
    ticks(2);
    CHECK(inv::items().size() == 2 && G.items.size() == 2 && !G.items.count(first), "one removed from the list and from the game");
    CHECK(inv::revision() != rev, "the revision moved");
    inv::test::sync_loadout();
    CHECK(!Config::skins.enabled, "the removed item was the only equipped one: skins off");
    inv::remove(0xBEEF);
    ticks(1);
    CHECK(inv::items().size() == 2, "removing an unknown id changes nothing");
    inv::remove_all();
    ticks(2);
    CHECK(inv::items().empty() && G.items.empty(), "remove all empties both");
}

void test_hooks_logic() {
    std::printf("[loadout hook logic]\n");
    setup();
    inv::add(gun(kAk, 1), 2);
    inv::add(gun(kKarambit, 2), 1);
    ticks(2);
    uint64_t a = 0, b = 0, k = 0;
    for (const auto& i : sorted_items()) {
        if (i.definition == kAk) (a ? b : a) = i.id;
        if (i.definition == kKarambit) k = i.id;
    }
    char ida[32], idb[32], idk[32];
    std::snprintf(ida, sizeof(ida), "%llu", static_cast<unsigned long long>(a));
    std::snprintf(idb, sizeof(idb), "%llu", static_cast<unsigned long long>(b));
    std::snprintf(idk, sizeof(idk), "%llu", static_cast<unsigned long long>(k));

    // CS2's own loadout screen equips a: mirrored
    inv::test::on_loadout_equip("ct", ida, "rifle1");
    auto items = inv::items();
    CHECK(find(items, a)->equipped == inv::kEquipCT && find(items, a)->slot_ct == "rifle1", "equipped from CS2's loadout screen");
    // then b on the same side and slot: a comes out
    inv::test::on_loadout_equip("ct", idb, "rifle1");
    items = inv::items();
    CHECK(find(items, b)->equipped == inv::kEquipCT && find(items, a)->equipped == 0, "b took a's place");
    // CS2 puts the default item in that slot (id 0): b comes out
    inv::test::on_loadout_equip("ct", "0", "rifle1");
    items = inv::items();
    CHECK(find(items, b)->equipped == 0, "the default item back in the slot takes ours out");
    // a real (non-ours) item id: harmless
    inv::test::on_loadout_equip("t", "123456", "rifle1");
    CHECK(true, "a Valve item id is ignored");
    // garbage
    inv::test::on_loadout_equip(nullptr, nullptr, nullptr);
    inv::test::on_loadout_equip("t", ida, "");
    CHECK(true, "null / empty arguments are ignored");

    // competitive lock: CS2 refuses; ours is equipped anyway, in a slot of its kind only
    CHECK(inv::test::force_loadout_equip("t", idk, "melee"), "forced into 'melee'");
    CHECK(find(inv::items(), k)->equipped == inv::kEquipT, "the knife is worn on T");
    CHECK(!inv::test::force_loadout_equip("t", idk, "rifle1"), "a knife is not forced into a rifle slot");
    CHECK(!inv::test::force_loadout_equip("t", "123456", "melee"), "a Valve item is not forced");
    CHECK(!inv::test::force_loadout_equip("t", ida, "melee"), "a rifle is not forced into 'melee'");
    CHECK(inv::test::force_loadout_equip("ct", ida, "rifle2"), "a rifle fits the other rifle slot too");

    // CS2's own Delete button
    CHECK(inv::test::on_delete_item(idb), "delete on ours is handled");
    CHECK(!find(inv::items(), b) && !G.items.count(b), "and removes it");
    CHECK(!inv::test::on_delete_item("123456"), "delete on Valve's item is left to the game");
    CHECK(!inv::test::on_delete_item(nullptr) && !inv::test::on_delete_item(""), "null / empty delete is left to the game");
}

void test_persistence_and_restore() {
    std::printf("[persistence and restore]\n");
    std::filesystem::remove_all("bin/tests/inv_scratch");
    inv::set_folder(L"bin\\tests\\inv_scratch");
    setup();
    inv::Item ak = gun(kAk, 282, 321, 0.123456f);
    ak.stat_trak = true;
    ak.kills = 77;
    ak.custom_name = "Name \"quoted\" \xC3\xA9";
    ak.stickers[2] = {999, 0.5f, 10.f, 0.1f, -0.2f, 3};
    inv::add(ak, 1);
    inv::add(gun(kKarambit, 415), 1);
    inv::Item mk;
    mk.definition = kMusic;
    mk.paintKit = 12;
    inv::add(mk, 1);
    ticks(2);
    for (const auto& i : inv::items())
        inv::equip(i.id, i.definition == kKarambit ? inv::kEquipT : inv::kEquipBoth);
    ticks(3);
    const auto before = sorted_items();
    inv::test::save_now();
    CHECK(std::filesystem::exists("bin/tests/inv_scratch/inventory/items.json"), "items.json written under the configured folder");

    inv::test::forget_items();
    CHECK(inv::items().empty(), "forgotten");
    inv::test::load_now();
    const auto after = sorted_items();
    CHECK(after.size() == before.size(), "same number back: %zu vs %zu", after.size(), before.size());
    bool same = after.size() == before.size();
    for (size_t i = 0; same && i < after.size(); ++i) {
        const auto& a = before[i];
        const auto& b = after[i];
        same = a.id == b.id && a.definition == b.definition && a.paintKit == b.paintKit && a.seed == b.seed && std::abs(a.wear - b.wear) < 1e-5f &&
               a.stat_trak == b.stat_trak && a.kills == b.kills && a.custom_name == b.custom_name && a.equipped == b.equipped && a.slot_t == b.slot_t &&
               a.slot_ct == b.slot_ct && a.quality == b.quality && a.rarity == b.rarity;
        for (size_t s = 0; same && s < a.stickers.size(); ++s)
            same = a.stickers[s].kit == b.stickers[s].kit && a.stickers[s].wear == b.stickers[s].wear && a.stickers[s].rotation == b.stickers[s].rotation &&
                   a.stickers[s].x == b.stickers[s].x && a.stickers[s].y == b.stickers[s].y && a.stickers[s].schema == b.stickers[s].schema;
    }
    CHECK(same, "every field survives a save and a load (including a quoted, non-ASCII name and a sticker's placement)");

    // a new game session: the game's cache is empty, the items go back, the equipped ones back into the loadout
    G.items.clear();
    G.calls.clear();
    inv::test::new_session();
    ticks(2);
    CHECK(G.items.size() == after.size(), "all %zu items put back into the game's inventory, got %zu", after.size(), G.items.size());
    CHECK(calls_for("t", before[0].id) + calls_for("ct", before[0].id) + calls_for("t", before[1].id) + calls_for("ct", before[1].id) +
                  calls_for("noteam", before[2].id) >= 3,
          "equipped ones asked back into CS2's loadout");

    // still there: not created twice
    const int created = G.created_total;
    inv::test::new_session();
    ticks(2);
    CHECK(G.created_total == created, "items that are already in the game are not made again");

    // new ids continue above the saved ones
    inv::add(gun(kAk, 5), 1);
    ticks(2);
    uint64_t max_before = 0;
    for (const auto& i : before)
        max_before = std::max(max_before, i.id);
    uint64_t max_now = 0;
    for (const auto& i : inv::items())
        max_now = std::max(max_now, i.id);
    CHECK(max_now > max_before, "a new id never reuses a saved one");

    // a damaged file must not crash or poison the list
    {
        FILE* f = nullptr;
        fopen_s(&f, "bin/tests/inv_scratch/inventory/items.json", "wb");
        if (f) {
            std::fputs("{ this is not json", f);
            std::fclose(f);
        }
    }
    inv::test::load_now();
    CHECK(inv::items().empty(), "a damaged items.json loads as empty");
    {
        FILE* f = nullptr;
        fopen_s(&f, "bin/tests/inv_scratch/inventory/items.json", "wb");
        if (f) {
            std::fputs("{\"version\":1,\"items\":[{\"id\":5,\"def\":7},{\"id\":123456789012345,\"def\":0},{\"id\":123456789012345,\"def\":7,\"wear\":9,\"seed\":99999}]}", f);
            std::fclose(f);
        }
    }
    inv::test::load_now();
    const auto odd = inv::items();
    CHECK(odd.size() == 1, "entries with a foreign id or no definition are skipped (kept %zu)", odd.size());
    CHECK(odd.size() == 1 && odd[0].wear <= 1.f && odd[0].seed <= 1000, "out-of-range values are clamped (wear %.2f seed %d)", odd.empty() ? 0.f : odd[0].wear,
          odd.empty() ? 0 : odd[0].seed);
    inv::set_folder(L"bin\\tests\\inv_scratch"); // stay on the scratch folder: nothing in this file may touch C:\doliprane_cs2
}

void test_off_and_on() {
    std::printf("[switch off and on]\n");
    setup();
    inv::add(gun(kAk, 282), 2);
    ticks(2);
    inv::equip(inv::items()[0].id, inv::kEquipBoth);
    ticks(2);
    inv::test::sync_loadout();
    CHECK(Config::skins.enabled, "on: skins applied");
    CHECK(G.items.size() == 2, "on: items in the game");

    inv::stop();
    ticks(2);
    inv::test::sync_loadout();
    CHECK(G.items.empty(), "off: the items left the game's inventory");
    CHECK(inv::items().size() == 2, "off: but the list (and the file) keep them");
    CHECK(!Config::skins.enabled, "off: the skin changer was told to stand down");
    inv::add(gun(kAk, 1), 5);
    ticks(2);
    CHECK(G.items.empty() && inv::items().size() == 2, "off: nothing is added");

    inv::start();
    ticks(3);
    inv::test::sync_loadout();
    CHECK(G.items.size() == 2, "on again: the saved items are back in the game");
    CHECK(Config::skins.enabled, "on again: the equipped one is applied again");

    // the game's item service going away and coming back
    G.ready = false;
    ticks(2);
    G.items.clear();
    G.ready = true;
    ticks(3);
    CHECK(G.items.size() == 2, "after reconnecting to the game's item service the items return");
}

void test_names_and_catalog() {
    std::printf("[names and catalog]\n");
    setup();
    inv::Item it = gun(kAk, 282, 1, 0.01f);
    CHECK(inv::display_name(it) == "AK-47 | Finish 282 (Factory New)", "display name: '%s'", inv::display_name(it).c_str());
    it.stat_trak = true;
    it.wear = 0.2f;
    CHECK(inv::display_name(it) == "StatTrak(TM) AK-47 | Finish 282 (Field-Tested)", "StatTrak name: '%s'", inv::display_name(it).c_str());
    inv::Item kn = gun(kKarambit, 0);
    CHECK(inv::display_name(kn) == "* Karambit", "vanilla knife: '%s'", inv::display_name(kn).c_str());
    inv::Item mk;
    mk.definition = kMusic;
    mk.paintKit = 3;
    CHECK(inv::display_name(mk) == "Music Kit | Kit 3", "music kit: '%s'", inv::display_name(mk).c_str());
    CHECK(std::strcmp(inv::wear_name(0.0f), "Factory New") == 0 && std::strcmp(inv::wear_name(0.07f), "Minimal Wear") == 0 &&
              std::strcmp(inv::wear_name(0.15f), "Field-Tested") == 0 && std::strcmp(inv::wear_name(0.38f), "Well-Worn") == 0 &&
              std::strcmp(inv::wear_name(0.45f), "Battle-Scarred") == 0 && std::strcmp(inv::wear_name(1.0f), "Battle-Scarred") == 0,
          "wear names at their boundaries");
    CHECK(inv::kind_of(kAk) == inv::Kind::Gun && inv::kind_of(kKarambit) == inv::Kind::Knife && inv::kind_of(kGloves) == inv::Kind::Gloves &&
              inv::kind_of(kAgentCT) == inv::Kind::Agent && inv::kind_of(kMusic) == inv::Kind::MusicKit && inv::kind_of(kJunk) == inv::Kind::Other,
          "kinds");
    CHECK(inv::can_equip(gun(kAk, 1)) && !inv::can_equip(gun(kJunk, 1)), "can_equip follows the kind");

    const auto& guns = inv::guns();
    CHECK(guns.size() == 2 && guns[0].name == "AK-47" && guns[1].name == "AWP", "guns listed A-Z");
    CHECK(inv::knives().size() == 2 && inv::gloves().size() == 1, "knives and gloves");
    const auto& agents = inv::agents();
    CHECK(agents.size() == 2 && agents[0].sides + agents[1].sides == 3, "agents carry their side");
}

} // namespace

int main() {
    logger::init("bin/tests/inventory_tests_log.txt"); // never the real log
    std::filesystem::create_directories("bin/tests");
    inv::set_folder(L"bin\\tests\\inv_scratch"); // never the real C:\doliprane_cs2

    test_add();
    test_equip_rules();
    test_agents_and_music();
    test_skin_changer_handover();
    test_remove();
    test_hooks_logic();
    test_persistence_and_restore();
    test_off_and_on();
    test_names_and_catalog();

    inv::test::uninstall();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
