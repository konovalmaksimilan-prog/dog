#include "weapon_models.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../inventory/inventory.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/game.hpp"
#include "../sdk/offsets.hpp"
#include "../sdk/schema.hpp"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <unordered_map>

namespace weapon_models {
namespace {

namespace fs = std::filesystem;

// "weapon models.lua"'s RULES: the first word the text holds names the weapon (word, keyword, label). (Its plain "m4a1" is CS2's M4A4:
// weapon_m4a1; the M4A1-S is weapon_m4a1_silencer. Both keep the M4A4 under "m4a4".) The knives come first: kKnives.
struct Rule {
    const char* word;
    const char* key;
    const char* label;
};
constexpr Rule kRules[] = {
    {"ak47", "ak47", "AK-47"}, {"m4a1_silencer", "m4a1_silencer", "M4A1-S"}, {"m4a1_s", "m4a1_silencer", "M4A1-S"}, {"m4a1", "m4a4", "M4A4"},
    {"m4a4", "m4a4", "M4A4"}, {"awp", "awp", "AWP"}, {"glock", "glock", "Glock-18"}, {"deagle", "deagle", "Desert Eagle"},
    {"usp", "usp", "USP-S"}, {"p250", "p250", "P250"}, {"tec9", "tec9", "Tec-9"}, {"fiveseven", "fiveseven", "Five-SeveN"},
    {"p2000", "p2000", "P2000"}, {"cz75", "cz75", "CZ75-Auto"}, {"revolver", "revolver", "R8 Revolver"}, {"elite", "elite", "Dual Berettas"},
    {"mac10", "mac10", "MAC-10"}, {"mp9", "mp9", "MP9"}, {"mp7", "mp7", "MP7"}, {"mp5", "mp5", "MP5-SD"}, {"ump45", "ump45", "UMP-45"},
    {"p90", "p90", "P90"}, {"bizon", "bizon", "PP-Bizon"}, {"galil", "galil", "Galil AR"}, {"famas", "famas", "FAMAS"}, {"aug", "aug", "AUG"},
    {"sg553", "sg553", "SG 553"}, {"sg556", "sg553", "SG 553"}, {"ssg08", "ssg08", "SSG 08"}, {"scout", "ssg08", "SSG 08"},
    {"g3sg1", "g3sg1", "G3SG1"}, {"scar20", "scar20", "SCAR-20"}, {"m249", "m249", "M249"}, {"negev", "negev", "Negev"}, {"nova", "nova", "Nova"},
    {"xm1014", "xm1014", "XM1014"}, {"mag7", "mag7", "MAG-7"}, {"sawedoff", "sawedoff", "Sawed-Off"},
    // not in the script: what the model packs' skeletons name besides
    {"hegrenade", "hegrenade", "HE Grenade"}, {"flashbang", "flashbang", "Flashbang"}, {"smokegrenade", "smokegrenade", "Smoke Grenade"},
    {"incgrenade", "incgrenade", "Incendiary"}, {"molotov", "molotov", "Molotov"}, {"decoy", "decoy", "Decoy"},
    {"healthshot", "healthshot", "Healthshot"}, {"taser", "taser", "Zeus x27"}, {"weapon_c4", "c4", "C4"},
};

// The weapon in hand goes by its item definition: CS2's designer name is the base weapon's for some (a USP-S can read
// "weapon_hkp2000", an M4A1-S "weapon_m4a1", a CZ75 "weapon_p250", an R8 "weapon_deagle").
struct Def {
    uint16_t def;
    const char* key;
};
constexpr Def kDefs[] = {
    {1, "deagle"}, {2, "elite"}, {3, "fiveseven"}, {4, "glock"}, {7, "ak47"}, {8, "aug"}, {9, "awp"}, {10, "famas"}, {11, "g3sg1"},
    {13, "galil"}, {14, "m249"}, {16, "m4a4"}, {17, "mac10"}, {19, "p90"}, {23, "mp5"}, {24, "ump45"}, {25, "xm1014"}, {26, "bizon"},
    {27, "mag7"}, {28, "negev"}, {29, "sawedoff"}, {30, "tec9"}, {31, "taser"}, {32, "p2000"}, {33, "mp7"}, {34, "mp9"}, {35, "nova"},
    {36, "p250"}, {38, "scar20"}, {39, "sg553"}, {40, "ssg08"}, {43, "flashbang"}, {44, "hegrenade"}, {45, "smokegrenade"},
    {46, "molotov"}, {47, "decoy"}, {48, "incgrenade"}, {49, "c4"}, {57, "healthshot"}, {60, "m4a1_silencer"}, {61, "usp"},
    {63, "cz75"}, {64, "revolver"},
};
constexpr uint16_t kKnifeDefs[] = {41, 42, 59, 74, 80};

// The knives are one weapon (the game names any knife in hand "weapon_knife": the inventory changer only changes its definition);
// the kind is the skeleton a model is made for - the knife is turned into it (that item definition) so the animations fit. `any`
// words count anywhere, the others only in a text that also says "knife" (the skeletons: "knife_canis", "knife_widowmaker"...).
struct Knife {
    const char* word;
    const char* kind;
    uint16_t def;
    bool any;
};
constexpr Knife kKnives[] = {
    {"karambit", "Karambit", 507, true}, {"m9", "M9 Bayonet", 508, false}, {"butterfly", "Butterfly", 515, true},
    {"bayonet", "Bayonet", 500, true}, {"flip", "Flip", 505, false}, {"gut", "Gut", 506, false}, {"huntsman", "Huntsman", 509, true},
    {"tactical", "Huntsman", 509, false}, {"falchion", "Falchion", 512, true}, {"bowie", "Bowie", 514, true},
    {"daggers", "Shadow Daggers", 516, true}, {"push", "Shadow Daggers", 516, false}, {"paracord", "Paracord", 517, true},
    {"cord", "Paracord", 517, false}, {"canis", "Survival", 518, false}, {"survival", "Survival", 518, false}, {"ursus", "Ursus", 519, true},
    {"navaja", "Navaja", 520, true}, {"gypsy", "Navaja", 520, false}, {"nomad", "Nomad", 521, true}, {"outdoor", "Nomad", 521, false},
    {"stiletto", "Stiletto", 522, true}, {"talon", "Talon", 523, true}, {"widowmaker", "Talon", 523, false},
    {"skeleton", "Skeleton", 525, false}, {"kukri", "Kukri", 526, true}, {"classic", "Classic", 503, false}, {"css", "Classic", 503, false},
};

// The weapons in the buy menu's order, with their picture (econ/weapons/base_weapons/<x>).
constexpr const char* kOrder[][2] = {
    {"knife", "weapon_knife"}, {"glock", "weapon_glock"}, {"usp", "weapon_usp_silencer"}, {"p2000", "weapon_hkp2000"},
    {"elite", "weapon_elite"}, {"p250", "weapon_p250"}, {"fiveseven", "weapon_fiveseven"}, {"tec9", "weapon_tec9"}, {"cz75", "weapon_cz75a"},
    {"deagle", "weapon_deagle"}, {"revolver", "weapon_revolver"}, {"mac10", "weapon_mac10"}, {"mp9", "weapon_mp9"}, {"mp7", "weapon_mp7"},
    {"mp5", "weapon_mp5sd"}, {"ump45", "weapon_ump45"}, {"p90", "weapon_p90"}, {"bizon", "weapon_bizon"}, {"galil", "weapon_galilar"},
    {"famas", "weapon_famas"}, {"ak47", "weapon_ak47"}, {"m4a4", "weapon_m4a1"}, {"m4a1_silencer", "weapon_m4a1_silencer"},
    {"sg553", "weapon_sg556"}, {"aug", "weapon_aug"}, {"ssg08", "weapon_ssg08"}, {"awp", "weapon_awp"}, {"g3sg1", "weapon_g3sg1"},
    {"scar20", "weapon_scar20"}, {"nova", "weapon_nova"}, {"xm1014", "weapon_xm1014"}, {"mag7", "weapon_mag7"}, {"sawedoff", "weapon_sawedoff"},
    {"m249", "weapon_m249"}, {"negev", "weapon_negev"}, {"taser", "weapon_taser"}, {"hegrenade", "weapon_hegrenade"},
    {"flashbang", "weapon_flashbang"}, {"smokegrenade", "weapon_smokegrenade"}, {"molotov", "weapon_molotov"},
    {"incgrenade", "weapon_incgrenade"}, {"decoy", "weapon_decoy"}, {"healthshot", "weapon_healthshot"}, {"c4", "weapon_c4"},
};
constexpr const char* kJunk[] = {"holster", "_phys", "animgraph", "hitbox", "_shadow"};
constexpr uintmax_t kMinSize = 32768;

std::string lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// What a text (a path, a skeleton's name, a weapon's designer name) names.
struct Named {
    std::string key, label = "?", kind;
    uint16_t knife = 0;
};
Named named_by(const std::string& text) {
    const std::string l = lower(text);
    const bool says_knife = l.find("knife") != std::string::npos;
    Named n;
    for (const Knife& k : kKnives)
        if ((k.any || says_knife) && l.find(k.word) != std::string::npos) {
            n.key = "knife";
            n.label = "Knife";
            n.kind = k.kind;
            n.knife = k.def;
            return n;
        }
    if (says_knife) {
        n.key = "knife";
        n.label = "Knife";
        return n;
    }
    for (const Rule& r : kRules)
        if (l.find(r.word) != std::string::npos || (l == "c4" && std::strcmp(r.key, "c4") == 0)) { // the skeleton is just "c4"
            n.key = r.key;
            n.label = r.label;
            return n;
        }
    return n;
}

// What a weapon's item definition names (none known: its designer name's).
Named named_by_definition(uint16_t def, const std::string& designer) {
    Named n;
    if ((def >= 500 && def <= 526) || std::find(std::begin(kKnifeDefs), std::end(kKnifeDefs), def) != std::end(kKnifeDefs)) {
        n.key = "knife";
        n.label = "Knife";
        return n;
    }
    for (const Def& d : kDefs)
        if (d.def == def)
            for (const Rule& r : kRules)
                if (std::strcmp(r.key, d.key) == 0) {
                    n.key = r.key;
                    n.label = r.label;
                    return n;
                }
    return named_by(designer);
}

// A keyword as the setting may hold it from before (the knives' kinds were weapons of their own then: "karambit=...").
std::string keyword(const std::string& k) {
    for (const Knife& kn : kKnives)
        if (k == kn.word)
            return "knife";
    return k == "knife" ? k : named_by(k).key;
}

std::string g_root_override;

// game\csgo, from where client.dll was loaded (game\csgo\bin\win64\client.dll).
fs::path csgo_folder() {
    if (!g_root_override.empty())
        return fs::path(g_root_override);
    char buf[MAX_PATH] = {};
    HMODULE client = GetModuleHandleA("client.dll");
    if (!client || !GetModuleFileNameA(client, buf, MAX_PATH))
        return {};
    return fs::path(buf).parent_path().parent_path().parent_path();
}

// The name shown for a model: its file's name without the usual prefixes, the "ag2" tag and the words that only name the weapon,
// underscores as spaces.
std::string skin_name(const std::string& stem) {
    std::string s = lower(stem);
    static const char* prefixes[] = {"v_", "w_", "weapon_", "models_", "rif_", "pist_", "smg_", "snip_", "shot_", "mach_", "knife_", "eq_"};
    for (bool again = true; again;) {
        again = false;
        for (const char* p : prefixes)
            if (s.rfind(p, 0) == 0) {
                s.erase(0, std::strlen(p));
                again = true;
            }
    }
    std::vector<std::string> words, kept;
    std::string cur;
    for (const char c : s + "_") {
        if (c == '_' || c == '-' || c == ' ') {
            if (!cur.empty())
                words.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    for (const std::string& w : words)
        if (w != "ag2" && named_by(w).key.empty())
            kept.push_back(w);
    if (kept.empty()) // nothing but the weapon's name: that, then
        for (const std::string& w : words)
            if (w != "ag2")
                kept.push_back(w);
    std::string out;
    for (const std::string& w : kept)
        out += (out.empty() ? "" : " ") + w;
    return out.empty() ? stem : out;
}

std::mutex g_lock;
std::vector<Model> g_models;
bool g_scanned = false;
size_t g_refined = 0;                             // the models read so far (their skeleton, their name); the rest are labelled by their path
std::unordered_map<std::string, uint16_t> g_knife_defs; // a knife model's kind (its item definition), read once (frame(), the menu not opened)

bool all_digits(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

void name_it(Model& m, const Named& n) {
    m.key = n.key;
    m.gun = n.label;
    m.kind = n.kind;
    m.knife = n.knife;
}

// A model read through: the skeleton it is made for ("animation/skeletons/weapons/ak47.vnmskel", "knife_karambit") names the weapon -
// packs name their files by number and their folders by anything; a file named by number gets the name of its material folder
// ("weapons/<pack>/<maker>/<name>/...", e.g. kastov762) before its number.
void refine(Model& m, const fs::path& root) {
    std::string path = m.path + "_c";
    std::ifstream f(root / fs::path(path), std::ios::binary);
    if (!f)
        return;
    const std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    constexpr const char kSkel[] = "animation/skeletons/weapons/";
    const size_t at = data.find(kSkel);
    if (at != std::string::npos) {
        const size_t from = at + sizeof(kSkel) - 1;
        size_t end = from;
        while (end < data.size() && end - from < 48 && (std::isalnum(static_cast<unsigned char>(data[end])) || data[end] == '_'))
            ++end;
        const Named n = named_by(data.substr(from, end - from));
        if (!n.key.empty())
            name_it(m, n);
    }
    if (all_digits(m.name)) {
        size_t w = 0;
        while ((w = data.find("weapons/", w)) != std::string::npos) {
            // weapons/<a>/<b>/<name>/
            size_t s = w + 8;
            std::string parts[3];
            int got = 0;
            for (; got < 3; ++got) {
                size_t e = s;
                while (e < data.size() && e - s < 40 && (std::isalnum(static_cast<unsigned char>(data[e])) || data[e] == '_'))
                    ++e;
                if (e == s || e >= data.size() || data[e] != '/')
                    break;
                parts[got] = data.substr(s, e - s);
                s = e + 1;
            }
            // the folder that names it: <name>, or <b> when <name> is only "materials" or the like
            static const char* generic[] = {"materials", "material", "textures", "texture", "models", "model", "shared", "common"};
            const auto word = [](const std::string& s) {
                return std::any_of(std::begin(generic), std::end(generic), [&](const char* g) { return s == g; });
            };
            const auto plain = [&](const std::string& s) { return all_digits(s) || word(s); };
            const std::string& folder = got == 3 && word(parts[2]) ? parts[1] : parts[2];
            if (got == 3 && !plain(folder)) {
                m.skin = skin_name(folder) + " " + m.name;
                return;
            }
            w += 8;
        }
    }
}

// A few more models read (about 8 MB a call: the menu's frame stays smooth); sorted again once all are.
void refine_some_locked() {
    if (g_refined >= g_models.size())
        return;
    static unsigned long long last = 0; // once a frame or so, however often the list is asked for
    const unsigned long long now = GetTickCount64();
    if (now - last < 15)
        return;
    last = now;
    const fs::path root = csgo_folder();
    uintmax_t budget = 8u << 20;
    std::error_code ec;
    while (g_refined < g_models.size() && budget > 0) {
        Model& m = g_models[g_refined++];
        const uintmax_t size = fs::file_size(root / fs::path(m.path + "_c"), ec);
        budget = size >= budget ? 0 : budget - size;
        refine(m, root);
        if (m.key == "knife")
            g_knife_defs[m.path] = m.knife;
    }
    if (g_refined >= g_models.size()) {
        std::sort(g_models.begin(), g_models.end(), [](const Model& a, const Model& b) {
            if (a.key.empty() != b.key.empty())
                return b.key.empty(); // the ones no weapon was found for last
            if (a.gun != b.gun)
                return a.gun < b.gun;
            return a.kind != b.kind ? a.kind < b.kind : a.skin < b.skin;
        });
        int unknown = 0;
        for (const Model& m : g_models)
            unknown += m.key.empty() ? 1 : 0;
        LOGI("weapon models: %zu models read through - %d with no weapon found", g_models.size(), unknown);
    }
}
std::string g_held_key, g_held_label;

// The folder a pack put a model in: the first one under weapons\ (models\), when it is not the model's own and names no weapon.
std::string pack_of(const std::string& rel) {
    std::vector<std::string> parts;
    size_t at = 0;
    while (at <= rel.size()) {
        const size_t end = std::min(rel.find('/', at), rel.size());
        parts.push_back(rel.substr(at, end - at));
        at = end + 1;
    }
    size_t i = 0;
    while (i < parts.size() && parts[i] != "weapons")
        ++i;
    if (++i < parts.size() && parts[i] == "models")
        ++i;
    if (i + 2 >= parts.size()) // <pack>/<folder>/<file> at least
        return {};
    return named_by(parts[i]).key.empty() ? parts[i] : std::string();
}

void scan_locked() {
    g_models.clear();
    g_scanned = true;
    g_refined = 0;
    const fs::path root = csgo_folder();
    if (root.empty())
        return;
    int skipped = 0;
    for (const fs::path& base : {root / "weapons", root / "phase2" / "weapons"}) {
        std::error_code ec;
        if (!fs::is_directory(base, ec))
            continue;
        for (auto it = fs::recursive_directory_iterator(base, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it.depth() > 6) {
                it.disable_recursion_pending();
                continue;
            }
            const fs::path& p = it->path();
            if (!it->is_regular_file(ec) || lower(p.extension().string()) != ".vmdl_c")
                continue;
            const std::string rel = lower(fs::relative(p, root, ec).generic_string());
            const uintmax_t size = it->file_size(ec);
            bool junk = size < kMinSize;
            for (const char* j : kJunk)
                junk = junk || rel.find(j) != std::string::npos;
            if (junk) {
                ++skipped;
                continue;
            }
            Model m;
            m.path = rel.substr(0, rel.size() - 2); // ".vmdl_c" -> ".vmdl"
            m.name = p.stem().string();
            name_it(m, named_by(m.path));
            m.skin = skin_name(m.name);
            m.pack = pack_of(rel);
            const std::string stem = lower(m.name);
            m.variant = stem.rfind("v_", 0) == 0 ? "view" : stem.rfind("w_", 0) == 0 ? "world" : "";
            g_models.push_back(std::move(m));
            if (g_models.size() >= 4000)
                break;
        }
    }
    std::sort(g_models.begin(), g_models.end(), [](const Model& a, const Model& b) { return a.gun != b.gun ? a.gun < b.gun : a.skin < b.skin; });
    LOGI("weapon models: %zu models under %s\\weapons and phase2\\weapons (%d pieces left out)", g_models.size(), root.string().c_str(), skipped);
}

// "key=path;key=path" (the setting) <-> pairs
std::vector<std::pair<std::string, std::string>> parse(const char* text) {
    std::vector<std::pair<std::string, std::string>> out;
    std::string s = text ? text : "";
    size_t at = 0;
    while (at < s.size()) {
        size_t end = s.find(';', at);
        if (end == std::string::npos)
            end = s.size();
        const std::string item = s.substr(at, end - at);
        const size_t eq = item.find('=');
        if (eq != std::string::npos && eq > 0 && eq + 1 < item.size())
            out.emplace_back(item.substr(0, eq), item.substr(eq + 1));
        at = end + 1;
    }
    return out;
}

// The weapons this changed, by handle and definition (a weapon freed and another made in its memory - a grenade, the C4 - is not
// the one changed): the model each had before, and ours.
struct Changed {
    uint32_t handle = 0;
    uint16_t definition = 0;
    std::string original, ours;
};
std::vector<Changed> g_changed;
std::set<std::string> g_failed;
int g_logged = 0;

bool is_error(const std::string& m) { return m.find("error.vmdl") != std::string::npos; }

// Two model names for the same model ("x.vmdl" / "x.vmdl_c", any case, either slash).
bool same_model(const std::string& a, const std::string& b) {
    const auto norm = [](std::string s) {
        for (char& c : s)
            c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (s.size() > 2 && s.compare(s.size() - 2, 2, "_c") == 0)
            s.resize(s.size() - 2);
        return s;
    };
    return norm(a) == norm(b);
}

uint32_t held_handle(uintptr_t pawn) {
    const uintptr_t ws = mem::read_or<uintptr_t>(pawn + off::C_BasePlayerPawn_m_pWeaponServices);
    return ws < 0x10000 ? 0 : mem::read_or<uint32_t>(ws + off::CPlayer_WeaponServices_m_hActiveWeapon);
}

// The weapon's item definition (C_EconEntity::m_AttributeManager.m_Item.m_iItemDefinitionIndex), 0 unread.
uint16_t definition_of(uintptr_t weapon) {
    static const int attr = schema::find_offset("C_EconEntity", "m_AttributeManager");
    static const int item = schema::find_offset("C_AttributeContainer", "m_Item");
    static const int def = schema::find_offset("C_EconItemView", "m_iItemDefinitionIndex");
    if (attr < 0 || item < 0 || def < 0)
        return 0;
    return mem::read_or<uint16_t>(weapon + attr + item + def, 0);
}

// The kind a knife model is made for (its item definition, 0 = none known): from the list once it is read, else the file read once.
uint16_t knife_def_of(const std::string& path) {
    std::lock_guard<std::mutex> l(g_lock);
    const auto it = g_knife_defs.find(path);
    if (it != g_knife_defs.end())
        return it->second;
    Model m;
    m.path = path;
    m.name = fs::path(path).stem().string();
    name_it(m, named_by(path));
    refine(m, csgo_folder());
    return g_knife_defs[path] = m.knife;
}

// What the knife code did, once (the same line again only after a while).
void log_knife(const std::string& done, const std::string& model) {
    static std::string last;
    static unsigned long long at = 0;
    const unsigned long long now = GetTickCount64();
    if (done == last && now - at < 5000)
        return;
    last = done;
    at = now;
    LOGI("weapon models: knife - %s%s%s", done.c_str(), model.empty() ? "" : ": ", model.c_str());
}

} // namespace

const std::vector<Model>& list() {
    std::lock_guard<std::mutex> l(g_lock);
    if (!g_scanned)
        scan_locked();
    refine_some_locked();
    return g_models;
}

void rescan() {
    std::lock_guard<std::mutex> l(g_lock);
    scan_locked();
}

std::vector<std::string> weapons() {
    std::vector<std::string> found;
    for (const Model& m : list())
        if (std::find(found.begin(), found.end(), m.key) == found.end())
            found.push_back(m.key);
    std::vector<std::string> out;
    for (const auto& o : kOrder) // every weapon, models found for it or not ("All models" puts any on it)
        out.push_back(o[0]);
    for (const std::string& k : found) // anything else, then the models nothing named
        if (!k.empty() && std::find(out.begin(), out.end(), k) == out.end())
            out.push_back(k);
    if (std::find(found.begin(), found.end(), std::string()) != found.end())
        out.push_back({});
    return out;
}

std::string label_of(const std::string& key) {
    if (key.empty())
        return "other";
    if (key == "knife")
        return "Knife";
    for (const Rule& r : kRules)
        if (key == r.key)
            return r.label;
    return key;
}

std::string icon_of(const std::string& key) {
    for (const auto& o : kOrder)
        if (key == o[0])
            return std::string("econ/weapons/base_weapons/") + o[1];
    return {};
}

void set_root_for_tests(const std::string& csgo_folder) { g_root_override = csgo_folder; }

std::string held_key() {
    std::lock_guard<std::mutex> l(g_lock);
    return g_held_key;
}

std::string held_label() {
    std::lock_guard<std::mutex> l(g_lock);
    return g_held_label;
}

std::string model_for(const std::string& key) {
    if (key.empty())
        return {};
    std::string found; // the last one kept for it (a knife's kinds were each kept on their own before)
    for (const auto& [k, v] : parse(cfg::get().weapon_models_map))
        if (keyword(k) == key)
            found = v;
    return found;
}

void set_model_for(const std::string& key, const std::string& path) {
    if (key.empty())
        return;
    auto pairs = parse(cfg::get().weapon_models_map);
    pairs.erase(std::remove_if(pairs.begin(), pairs.end(), [&](const auto& p) { return keyword(p.first) == key; }), pairs.end());
    if (!path.empty())
        pairs.emplace_back(key, path);
    std::string text;
    for (const auto& [k, v] : pairs) {
        if (!text.empty())
            text += ';';
        text += k + "=" + v;
    }
    auto& S = cfg::get();
    if (text.size() >= sizeof(S.weapon_models_map)) {
        LOGW("weapon models: too many models kept (the setting holds %zu characters) - %s not kept", sizeof(S.weapon_models_map) - 1, key.c_str());
        return;
    }
    std::snprintf(S.weapon_models_map, sizeof(S.weapon_models_map), "%s", text.c_str());
}

void frame_with(const Held& h, const Engine& e) {
    const auto& S = cfg::get();
    const Named held = h.handle ? named_by_definition(h.definition, h.designer) : Named{};
    const std::string& key = held.key;
    const std::string& label = held.label;
    {
        std::lock_guard<std::mutex> l(g_lock);
        g_held_key = key;
        g_held_label = h.handle ? label : std::string();
    }
    if (!h.handle)
        return;
    std::string want = S.weapon_models ? model_for(key) : std::string();
    if (g_failed.count(want))
        want.clear();

    if (key == "knife") {
        // the inventory changer's knife code: the kind, the finish, the model, first person (it puts the knife back when `want` is "")
        const std::string done = e.knife(want.empty() ? uint16_t{0} : knife_def_of(want), want);
        if (!want.empty() && is_error(e.model())) {
            g_failed.insert(want);
            LOGW("weapon models: %s would not load on the knife - left out", want.c_str());
            e.knife(0, std::string());
            return;
        }
        if (!done.empty())
            log_knife(done, want);
        return;
    }

    auto rec = std::find_if(g_changed.begin(), g_changed.end(),
                            [&](const Changed& c) { return c.handle == h.handle && c.definition == h.definition; });
    const std::string cur = e.model();
    if (want.empty()) {
        // nothing of ours wanted on it: the model it had back (whatever the game reports now: its name may not read back as given)
        if (rec != g_changed.end()) {
            if (!rec->original.empty() && !same_model(cur, rec->original)) {
                e.set_model(rec->original.c_str());
                LOGI("weapon models: %s back to %s", label.c_str(), rec->original.c_str());
            }
            g_changed.erase(rec);
        }
        return;
    }
    if (same_model(cur, want))
        return;
    if (rec == g_changed.end()) {
        if (cur.empty() || is_error(cur))
            return; // not loaded yet
        if (g_changed.size() > 64)
            g_changed.erase(g_changed.begin());
        g_changed.push_back(Changed{h.handle, h.definition, cur, {}});
        rec = g_changed.end() - 1;
    }
    e.set_model(want.c_str());
    const std::string now = e.model();
    if (is_error(now)) {
        g_failed.insert(want);
        if (!rec->original.empty())
            e.set_model(rec->original.c_str());
        LOGW("weapon models: %s would not load on %s (the game gave %s) - left out", want.c_str(), label.c_str(), now.c_str());
        return;
    }
    const bool first = rec->ours != want;
    rec->ours = want;
    if (first && g_logged < 30) {
        ++g_logged;
        LOGI("weapon models: %s -> %s (was %s)", label.c_str(), want.c_str(), rec->original.c_str());
    }
}

void frame() {
    const uintptr_t es = ents::entity_system();
    const uintptr_t pawn = game::local_pawn(0);
    const uint32_t handle = es && pawn && mem::read_or<int>(pawn + off::C_BaseEntity_m_iHealth, 0) > 0 ? held_handle(pawn) : 0;
    const uintptr_t weapon = handle ? ents::entity_from_handle(es, handle) : 0;
    Held h;
    if (weapon) {
        char dn[64] = {};
        h.handle = handle;
        h.definition = definition_of(weapon);
        if (ents::designer_name(weapon, dn, sizeof(dn)))
            h.designer = dn;
    }
    const Engine e{
        [weapon] { return inv::player_model(weapon); },
        [weapon](const char* path) { return inv::set_player_model(weapon, path); },
        [weapon](uint16_t definition, const std::string& path) { return inv::custom_knife(weapon, definition, path); },
    };
    frame_with(h, e);
}

void reset_for_tests() {
    g_changed.clear();
    g_failed.clear();
    std::lock_guard<std::mutex> l(g_lock);
    g_held_key.clear();
    g_held_label.clear();
}

} // namespace weapon_models
