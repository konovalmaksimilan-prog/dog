// Offline tests of the custom weapon models (visuals/weapon_models.cpp): the weapon in hand told by its item definition, the models
// kept per weapon, put back, and never on another weapon made in the same memory. A fake weapon stands in for the game.
#include "config.hpp"
#include "core/log.hpp"
#include "visuals/weapon_models.hpp"

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (cond) {                                       \
            ++g_pass;                                     \
        } else {                                          \
            ++g_fail;                                     \
            std::printf("  FAIL %s:%d  %s\n    ", __FILE__, __LINE__, #cond); \
            std::printf(__VA_ARGS__);                     \
            std::printf("\n");                            \
        }                                                 \
    } while (0)

namespace wm = weapon_models;

// A weapon as the game holds it: its model, every SetModel made on it, the knife calls.
struct Weapon {
    wm::Held held;
    std::string model;
    std::vector<std::string> sets;
    std::vector<std::string> knives;
    bool error_for_ours = false; // SetModel gives the error model

    wm::Engine engine() {
        return wm::Engine{
            [this] { return model; },
            [this](const char* path) {
                sets.push_back(path);
                model = error_for_ours && sets.size() == 1 ? "models/dev/error.vmdl" : path;
                return true;
            },
            [this](uint16_t kind, const std::string& path) {
                knives.push_back(std::to_string(kind) + ":" + path);
                return std::string();
            },
        };
    }
    void frame() { wm::frame_with(held, engine()); }
};

Weapon weapon(uint32_t handle, uint16_t def, const char* designer, const char* model) {
    Weapon w;
    w.held.handle = handle;
    w.held.definition = def;
    w.held.designer = designer;
    w.model = model;
    return w;
}

constexpr const char* kUspStock = "weapons/models/usp_silencer/weapon_pist_usp_silencer.vmdl";
constexpr const char* kUspOurs = "phase2/weapons/models/miyu_usp/miyu_usp_ag2.vmdl";
constexpr const char* kM4a4Stock = "weapons/models/m4a4/weapon_rif_m4a4.vmdl";
constexpr const char* kM4a4Ours = "phase2/weapons/models/2en0w/m4a4_zaomeng/m4a4_zaomeng_ag2.vmdl";
constexpr const char* kM4a1sStock = "weapons/models/m4a1s/weapon_rif_m4a1_s.vmdl";
constexpr const char* kM4a1sOurs = "phase2/weapons/models/aur1c/m4a1s_am/m4a1s_am_ag2.vmdl";
constexpr const char* kHeStock = "weapons/models/grenade/hegrenade/weapon_hegrenade.vmdl";
constexpr const char* kC4Stock = "weapons/models/c4/weapon_c4.vmdl";

void fresh() {
    cfg::reset_defaults();
    wm::reset_for_tests();
    cfg::get().weapon_models = true;
}

void test_usp() {
    std::printf("[usp-s]\n");
    fresh();
    wm::set_model_for("usp", kUspOurs);
    wm::set_model_for("p2000", "phase2/weapons/models/p2000_x/p2000_x.vmdl");
    // the designer name says P2000; the definition (61) says USP-S
    Weapon usp = weapon(0x10021, 61, "weapon_hkp2000", kUspStock);
    usp.frame();
    CHECK(wm::held_key() == "usp", "held %s", wm::held_key().c_str());
    CHECK(usp.model == kUspOurs, "model %s", usp.model.c_str());
    usp.frame();
    CHECK(usp.sets.size() == 1, "set again while on: %zu", usp.sets.size());
    // a real P2000 gets the P2000's
    Weapon p2000 = weapon(0x10022, 32, "weapon_hkp2000", "weapons/models/hkp2000/weapon_pist_hkp2000.vmdl");
    p2000.frame();
    CHECK(wm::held_key() == "p2000" && p2000.model == "phase2/weapons/models/p2000_x/p2000_x.vmdl", "p2000 %s", p2000.model.c_str());
}

void test_m4s() {
    std::printf("[m4a4 / m4a1-s]\n");
    fresh();
    wm::set_model_for("m4a4", kM4a4Ours);
    wm::set_model_for("m4a1_silencer", kM4a1sOurs);
    // an M4A1-S whose designer name reads as the M4A4's: its own model, not the M4A4's
    Weapon s = weapon(0x20031, 60, "weapon_m4a1", kM4a1sStock);
    s.frame();
    CHECK(wm::held_key() == "m4a1_silencer", "held %s", wm::held_key().c_str());
    CHECK(s.model == kM4a1sOurs, "m4a1-s wears %s", s.model.c_str());
    Weapon s2 = weapon(0x20032, 60, "weapon_m4a1_silencer", kM4a1sStock);
    s2.frame();
    CHECK(s2.model == kM4a1sOurs, "m4a1-s (own designer name) wears %s", s2.model.c_str());
    Weapon a = weapon(0x20033, 16, "weapon_m4a1", kM4a4Stock);
    a.frame();
    CHECK(wm::held_key() == "m4a4" && a.model == kM4a4Ours, "m4a4 wears %s", a.model.c_str());
    // only the M4A4's model kept: the M4A1-S stays as it is
    wm::set_model_for("m4a1_silencer", "");
    Weapon s3 = weapon(0x20034, 60, "weapon_m4a1", kM4a1sStock);
    s3.frame();
    CHECK(s3.sets.empty() && s3.model == kM4a1sStock, "m4a1-s took %s", s3.model.c_str());
}

void test_reused_memory() {
    std::printf("[a grenade / the c4 after a changed weapon]\n");
    fresh();
    wm::set_model_for("m4a4", kM4a4Ours);
    Weapon m4 = weapon(0x30040, 16, "weapon_m4a1", kM4a4Stock);
    m4.frame();
    CHECK(m4.model == kM4a4Ours, "m4a4 %s", m4.model.c_str());
    // the M4A4 gone (dropped, a new round); a grenade, then the C4, made in the same slot (another serial) and at the same handle
    // with another definition: neither is touched
    Weapon he = weapon(0x30040 + 0x8000, 44, "weapon_hegrenade", kHeStock);
    he.frame();
    CHECK(he.sets.empty() && he.model == kHeStock, "grenade took %zu models: %s", he.sets.size(), he.model.c_str());
    Weapon c4 = weapon(0x30040, 49, "weapon_c4", kC4Stock);
    c4.frame();
    CHECK(c4.sets.empty() && c4.model == kC4Stock, "c4 took %zu models: %s", c4.sets.size(), c4.model.c_str());
    CHECK(wm::held_key() == "c4", "held %s", wm::held_key().c_str());
    // models switched off with a grenade in hand: still nothing on it
    cfg::get().weapon_models = false;
    he.frame();
    c4.frame();
    CHECK(he.sets.empty() && c4.sets.empty(), "switched off: grenade %zu, c4 %zu", he.sets.size(), c4.sets.size());
}

void test_default_and_off() {
    std::printf("[default / switched off]\n");
    fresh();
    wm::set_model_for("ak47", "phase2/weapons/models/ak_x/ak_x.vmdl");
    Weapon ak = weapon(0x40050, 7, "weapon_ak47", "weapons/models/ak47/weapon_rif_ak47.vmdl");
    ak.frame();
    CHECK(ak.model == "phase2/weapons/models/ak_x/ak_x.vmdl", "ak %s", ak.model.c_str());
    // another model picked: on, and "default" still gives the stock one back
    wm::set_model_for("ak47", "phase2/weapons/models/ak_y/ak_y.vmdl");
    ak.frame();
    CHECK(ak.model == "phase2/weapons/models/ak_y/ak_y.vmdl", "ak %s", ak.model.c_str());
    wm::set_model_for("ak47", "");
    CHECK(wm::model_for("ak47").empty(), "kept %s", wm::model_for("ak47").c_str());
    ak.frame();
    CHECK(ak.model == "weapons/models/ak47/weapon_rif_ak47.vmdl", "default: %s", ak.model.c_str());
    const size_t sets = ak.sets.size();
    ak.frame();
    CHECK(ak.sets.size() == sets, "default set again");
    // on again, then the switch off: the stock one back
    wm::set_model_for("ak47", "phase2/weapons/models/ak_x/ak_x.vmdl");
    ak.frame();
    CHECK(ak.model == "phase2/weapons/models/ak_x/ak_x.vmdl", "ak %s", ak.model.c_str());
    cfg::get().weapon_models = false;
    ak.frame();
    CHECK(ak.model == "weapons/models/ak47/weapon_rif_ak47.vmdl", "off: %s", ak.model.c_str());
}

void test_every_weapon() {
    std::printf("[every weapon]\n");
    fresh();
    struct One {
        uint16_t def;
        const char* designer;
        const char* key;
    };
    const One all[] = {
        {1, "weapon_deagle", "deagle"}, {64, "weapon_deagle", "revolver"}, {2, "weapon_elite", "elite"}, {3, "weapon_fiveseven", "fiveseven"},
        {4, "weapon_glock", "glock"}, {30, "weapon_tec9", "tec9"}, {36, "weapon_p250", "p250"}, {63, "weapon_p250", "cz75"},
        {32, "weapon_hkp2000", "p2000"}, {61, "weapon_hkp2000", "usp"}, {7, "weapon_ak47", "ak47"}, {8, "weapon_aug", "aug"},
        {9, "weapon_awp", "awp"}, {10, "weapon_famas", "famas"}, {11, "weapon_g3sg1", "g3sg1"}, {13, "weapon_galilar", "galil"},
        {14, "weapon_m249", "m249"}, {16, "weapon_m4a1", "m4a4"}, {60, "weapon_m4a1", "m4a1_silencer"}, {17, "weapon_mac10", "mac10"},
        {19, "weapon_p90", "p90"}, {23, "weapon_mp5sd", "mp5"}, {24, "weapon_ump45", "ump45"}, {25, "weapon_xm1014", "xm1014"},
        {26, "weapon_bizon", "bizon"}, {27, "weapon_mag7", "mag7"}, {28, "weapon_negev", "negev"}, {29, "weapon_sawedoff", "sawedoff"},
        {31, "weapon_taser", "taser"}, {33, "weapon_mp7", "mp7"}, {34, "weapon_mp9", "mp9"}, {35, "weapon_nova", "nova"},
        {38, "weapon_scar20", "scar20"}, {39, "weapon_sg556", "sg553"}, {40, "weapon_ssg08", "ssg08"}, {43, "weapon_flashbang", "flashbang"},
        {44, "weapon_hegrenade", "hegrenade"}, {45, "weapon_smokegrenade", "smokegrenade"}, {46, "weapon_molotov", "molotov"},
        {47, "weapon_decoy", "decoy"}, {48, "weapon_incgrenade", "incgrenade"}, {49, "weapon_c4", "c4"}, {57, "weapon_healthshot", "healthshot"},
        {0, "weapon_ak47", "ak47"}, {0, "weapon_usp_silencer", "usp"}, {0, "weapon_m4a1_silencer", "m4a1_silencer"},
    };
    const std::vector<std::string> listed = wm::weapons();
    uint32_t handle = 0x50000;
    for (const One& o : all) {
        const std::string path = std::string("phase2/weapons/models/test/") + o.key + ".vmdl";
        wm::set_model_for(o.key, path);
        Weapon w = weapon(++handle, o.def, o.designer, "weapons/models/stock.vmdl");
        w.frame();
        CHECK(wm::held_key() == o.key, "def %d %s: held %s, wanted %s", o.def, o.designer, wm::held_key().c_str(), o.key);
        CHECK(w.model == path, "def %d %s wears %s", o.def, o.designer, w.model.c_str());
        CHECK(std::find(listed.begin(), listed.end(), o.key) != listed.end(), "%s not on the models page", o.key);
        wm::set_model_for(o.key, "");
        w.frame();
        CHECK(w.model == "weapons/models/stock.vmdl", "def %d default: %s", o.def, w.model.c_str());
    }
    // a knife (any kind, 42 the CT's, 507 a karambit) goes through the knife code
    for (const uint16_t def : {uint16_t{42}, uint16_t{59}, uint16_t{507}, uint16_t{526}}) {
        wm::set_model_for("knife", "phase2/weapons/models/knife_x/knife_karambit_x.vmdl");
        Weapon k = weapon(++handle, def, "weapon_knife", "weapons/models/knife/knife_default_ct.vmdl");
        k.frame();
        CHECK(wm::held_key() == "knife", "knife %d held %s", def, wm::held_key().c_str());
        CHECK(k.knives.size() == 1 && k.knives[0] == "507:phase2/weapons/models/knife_x/knife_karambit_x.vmdl", "knife %d: %s", def,
              k.knives.empty() ? "no call" : k.knives[0].c_str());
        CHECK(k.sets.empty(), "knife %d set directly", def);
        wm::set_model_for("knife", "");
        k.frame();
        CHECK(k.knives.size() == 2 && k.knives[1] == "0:", "knife %d default: %s", def, k.knives.size() > 1 ? k.knives[1].c_str() : "no call");
    }
    // nothing in hand
    Weapon none;
    none.frame();
    CHECK(wm::held_key().empty() && none.sets.empty(), "nothing in hand: %s", wm::held_key().c_str());
}

void test_error_model() {
    std::printf("[a model that will not load]\n");
    fresh();
    wm::set_model_for("awp", "phase2/weapons/models/broken/broken.vmdl");
    Weapon awp = weapon(0x60001, 9, "weapon_awp", "weapons/models/awp/weapon_snip_awp.vmdl");
    awp.error_for_ours = true;
    awp.frame();
    CHECK(awp.model == "weapons/models/awp/weapon_snip_awp.vmdl", "after the error: %s", awp.model.c_str());
    const size_t sets = awp.sets.size();
    awp.frame();
    CHECK(awp.sets.size() == sets, "tried again (%zu sets)", awp.sets.size());
}

// The models read off a folder: each labelled by its skeleton (an M4A1-S's file named "m4a1" is the M4A1-S's, not the M4A4's).
void test_labels(const std::string& root) {
    std::printf("[labels]\n");
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::remove_all(root, ec);
    const auto put = [&](const std::string& rel, const std::string& skeleton) {
        const fs::path p = fs::path(root) / rel;
        fs::create_directories(p.parent_path(), ec);
        std::ofstream f(p, std::ios::binary);
        std::string data(40000, '\0');
        if (!skeleton.empty())
            data.replace(1000, skeleton.size(), skeleton);
        f << data;
    };
    put("phase2/weapons/models/reimu_m4a1/reimu_m4a1_ag2.vmdl_c", "animation/skeletons/weapons/m4a1_silencer.vnmskel");
    put("phase2/weapons/models/m4a4_x/m4a4_x_ag2.vmdl_c", "animation/skeletons/weapons/m4a4.vnmskel");
    put("phase2/weapons/models/usp_zaomeng/usp_zaomeng_ag2.vmdl_c", "animation/skeletons/weapons/usp_silencer.vnmskel");
    put("phase2/weapons/models/c4_x/c4_x_ag2.vmdl_c", "animation/skeletons/weapons/c4.vnmskel");
    put("phase2/weapons/exg/10016/10016.vmdl_c", "animation/skeletons/weapons/hegrenade.vnmskel");
    put("weapons/models/m4a1s/weapon_rif_m4a1_s.vmdl_c", "");
    wm::set_root_for_tests(root);
    wm::rescan();
    for (int i = 0; i < 100; ++i) { // read a few a call
        wm::list();
        Sleep(16);
    }
    const auto key_of = [&](const char* path) {
        for (const wm::Model& m : wm::list())
            if (m.path == path)
                return m.key;
        return std::string("(missing)");
    };
    CHECK(key_of("phase2/weapons/models/reimu_m4a1/reimu_m4a1_ag2.vmdl") == "m4a1_silencer", "%s", key_of("phase2/weapons/models/reimu_m4a1/reimu_m4a1_ag2.vmdl").c_str());
    CHECK(key_of("phase2/weapons/models/m4a4_x/m4a4_x_ag2.vmdl") == "m4a4", "%s", key_of("phase2/weapons/models/m4a4_x/m4a4_x_ag2.vmdl").c_str());
    CHECK(key_of("phase2/weapons/models/usp_zaomeng/usp_zaomeng_ag2.vmdl") == "usp", "%s", key_of("phase2/weapons/models/usp_zaomeng/usp_zaomeng_ag2.vmdl").c_str());
    CHECK(key_of("phase2/weapons/models/c4_x/c4_x_ag2.vmdl") == "c4", "%s", key_of("phase2/weapons/models/c4_x/c4_x_ag2.vmdl").c_str());
    CHECK(key_of("phase2/weapons/exg/10016/10016.vmdl") == "hegrenade", "%s", key_of("phase2/weapons/exg/10016/10016.vmdl").c_str());
    CHECK(key_of("weapons/models/m4a1s/weapon_rif_m4a1_s.vmdl") == "m4a1_silencer", "%s", key_of("weapons/models/m4a1s/weapon_rif_m4a1_s.vmdl").c_str());
    fs::remove_all(root, ec);
}

int main(int argc, char** argv) {
    const std::string here = std::filesystem::path(argv[0]).parent_path().string();
    logger::init((here + "\\weapon_models_tests_log.txt").c_str());
    test_usp();
    test_m4s();
    test_reused_memory();
    test_default_and_off();
    test_every_weapon();
    test_error_model();
    test_labels(here + "\\wm_root");
    (void)argc;
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    logger::shutdown();
    return g_fail ? 1 : 0;
}
