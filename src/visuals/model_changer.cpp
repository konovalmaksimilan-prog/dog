#include "model_changer.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../inventory/inventory.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/game.hpp"
#include "../sdk/offsets.hpp"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <mutex>

namespace models {
namespace {

namespace fs = std::filesystem;

constexpr const char* kFragments[] = {"nohitbox", "no_hitbox", "nohbox", "hitbox", "cloth",  "swim",   "prefab",       "arm",
                                      "_lod",     "gib",       "phys",   "ragdoll", "attach", "_part",  "helmet",       "hat",
                                      "mask",     "prop",      "normal", "player_model", "dress", "sk2model", "gfl2", "sleeve"};

std::mutex g_lock;
std::vector<Model> g_models;
bool g_scanned = false;

std::string lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool fragment(const std::string& name) {
    const std::string l = lower(name);
    for (const char* m : kFragments)
        if (l.find(m) != std::string::npos)
            return true;
    return false;
}

// game\csgo\characters\models, from where client.dll was loaded (game\csgo\bin\win64\client.dll).
fs::path models_folder() {
    char buf[MAX_PATH] = {};
    HMODULE client = GetModuleHandleA("client.dll");
    if (!client || !GetModuleFileNameA(client, buf, MAX_PATH))
        return {};
    return fs::path(buf).parent_path().parent_path().parent_path() / "characters" / "models";
}

// "characters/..../x.vmdl" for a .vmdl_c file ("" when it is not under characters\).
std::string game_path(const fs::path& p) {
    const std::string full = p.generic_string();
    const size_t at = full.find("characters/");
    if (at == std::string::npos)
        return {};
    const std::string rel = full.substr(at);
    return rel.substr(0, rel.size() - 2); // ".vmdl_c" -> ".vmdl"
}

// The model's first-person arms: "<name>_arms" (or any "...arms" model) next to it or in an "arms" folder beside it.
std::string arms_of(const fs::path& model) {
    const fs::path dir = model.parent_path();
    const std::string stem = model.stem().string();
    std::error_code ec;
    for (const fs::path& c : {dir / (stem + "_arms.vmdl_c"), dir / "arms" / (stem + "_arms.vmdl_c")})
        if (fs::exists(c, ec))
            return game_path(c);
    for (const fs::path& d : {dir / "arms", dir}) {
        for (auto it = fs::directory_iterator(d, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            const fs::path& p = it->path();
            if (p.extension() == ".vmdl_c" && lower(p.stem().string()).find("arms") != std::string::npos)
                return game_path(p);
        }
        ec.clear();
    }
    return {};
}

void scan_locked() {
    g_models.clear();
    const fs::path root = models_folder();
    std::error_code ec;
    if (root.empty() || !fs::exists(root, ec))
        return;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const fs::path& p = it->path();
        if (p.extension() != ".vmdl_c")
            continue;
        const std::string stem = p.stem().string();
        if (stem.empty() || std::isdigit(static_cast<unsigned char>(stem[0])) || fragment(stem))
            continue;
        const std::string rel = game_path(p);
        if (rel.empty())
            continue;
        g_models.push_back({stem, rel, arms_of(p)});
    }
    std::sort(g_models.begin(), g_models.end(), [](const Model& a, const Model& b) { return a.name < b.name; });
    LOGI("models: %zu player models found", g_models.size());
}

bool is_error(const std::string& m) { return m.find("error.vmdl") != std::string::npos; }

// The game's default agents (no agent picked in the loadout).
constexpr const char* kDefaultT = "characters/models/tm_phoenix/tm_phoenix.vmdl";
constexpr const char* kDefaultCT = "characters/models/ctm_sas/ctm_sas.vmdl";

std::string arms_for(const std::string& path) {
    std::lock_guard<std::mutex> l(g_lock);
    for (const Model& m : g_models)
        if (m.path == path)
            return m.arms;
    return {};
}

// What is on now and what was there before it (put back when the custom model is switched off).
std::string g_applied;       // the custom model last set ("" = none)
std::string g_failed;        // a model that would not load (the error model came back): not tried again until another is picked
std::string g_original;      // the pawn's own model (the game's, or the inventory's agent)
std::string g_arms_original; // its first-person arms' own model
uintptr_t g_pawn = 0, g_arms = 0;
bool g_was_on = false;
int g_logged = 0;

void log_line(const char* fmt, auto... args) {
    if (g_logged < 60) {
        ++g_logged;
        LOGI(fmt, args...);
    }
}

uintptr_t arms_entity(uintptr_t pawn) {
    const uintptr_t es = ents::entity_system();
    return es ? ents::entity_from_handle(es, mem::read_or<uint32_t>(pawn + off::C_CSPlayerPawn_m_hHudModelArms)) : 0;
}

// Sets `want` on `entity` unless it already has it; `own` keeps what the game had on it (not `ours`, what was set here before). False:
// it would not load (put back).
bool hold(uintptr_t entity, const std::string& want, std::string& own, const std::string& ours) {
    const std::string cur = inv::player_model(entity);
    if (cur.empty() || cur == want)
        return true;
    if (cur != ours && !is_error(cur))
        own = cur;
    inv::set_player_model(entity, want.c_str());
    if (is_error(inv::player_model(entity))) {
        if (!own.empty())
            inv::set_player_model(entity, own.c_str());
        return false;
    }
    return true;
}

} // namespace

const std::vector<Model>& list() {
    std::lock_guard<std::mutex> l(g_lock);
    if (!g_scanned) {
        g_scanned = true;
        scan_locked();
    }
    return g_models;
}

void rescan() {
    std::lock_guard<std::mutex> l(g_lock);
    g_scanned = true;
    scan_locked();
}

void frame() {
    if (hooks::unloading())
        return;
    const auto& S = cfg::get();
    const bool on = S.custom_model && S.custom_model_path[0];
    const uintptr_t pawn = game::local_pawn(0);
    const bool alive = pawn && mem::read_or<int>(pawn + off::C_BaseEntity_m_iHealth, 0) > 0;

    if (!on) {
        if (g_was_on) { // the model (and the arms) the game had on, then the inventory's agent if one is picked
            g_was_on = false;
            inv::custom_model_active(false);
            if (alive && g_original.empty()) {
                // what it had is not known (ours was on before this pawn was watched): the game's default agent of its side; the
                // inventory's agent, if one is picked, comes back with the reapply below
                const int team = mem::read_or<int>(pawn + off::C_BaseEntity_m_iTeamNum, 0);
                if (team == 2 || team == 3) {
                    g_original = team == 2 ? kDefaultT : kDefaultCT;
                    g_pawn = pawn;
                }
            }
            if (alive && pawn == g_pawn && !g_original.empty() && inv::player_model(pawn) != g_original)
                inv::set_player_model(pawn, g_original.c_str());
            const uintptr_t arms = alive ? arms_entity(pawn) : 0;
            if (arms && arms == g_arms && !g_arms_original.empty() && inv::player_model(arms) != g_arms_original)
                inv::set_player_model(arms, g_arms_original.c_str());
            log_line("models: off - back to %s", g_original.empty() ? "the game's model" : g_original.c_str());
            g_applied.clear();
            g_original.clear();
            g_arms_original.clear();
            g_pawn = g_arms = 0;
            inv::reapply();
        }
        return;
    }
    if (!g_was_on) {
        g_was_on = true;
        inv::custom_model_active(true); // the inventory's agent changer leaves the model alone meanwhile
    }
    if (!alive)
        return;
    if (pawn != g_pawn) { // a new pawn (spawn, new map): what it comes with is its own
        g_pawn = pawn;
        g_original.clear();
        g_arms_original.clear();
        g_arms = 0;
    }

    // The first-person arms stay the game's own: your gloves are built for them. (The model's own arms came with the game's gloves
    // on top after a respawn - two pairs of hands.) Their model is written down before the body changes; when the game then gives
    // them the custom body (it stood in a T pose in front of the camera), they get theirs back.
    const std::string path = S.custom_model_path;
    const std::string custom_arms = arms_for(path);
    const uintptr_t arms = arms_entity(pawn);
    if (arms != g_arms) {
        g_arms = arms;
        g_arms_original.clear();
    }
    const std::string arms_now = arms ? inv::player_model(arms) : std::string();
    const bool arms_ours = arms_now == path || (!custom_arms.empty() && arms_now == custom_arms);
    if (!arms_now.empty() && !is_error(arms_now) && !arms_ours)
        g_arms_original = arms_now;

    // held every frame: the game puts its own model back on a spawn, a team change or a model refresh
    if (path == g_failed)
        return;
    if (path != g_applied)
        g_failed.clear();
    if (!hold(pawn, path, g_original, g_applied)) {
        log_line("models: %s did not load - kept %s", path.c_str(), g_original.c_str());
        g_failed = path;
        return;
    }
    if (path != g_applied) {
        log_line("models: %s on (was %s)", path.c_str(), g_original.c_str());
        g_applied = path;
    }

    // the arms given the custom body (or the model's own arms, an older build's): the game's back - else the side's default agent,
    // when theirs was never seen (injected with the model already on)
    if (arms && arms_ours) {
        std::string back = g_arms_original;
        if (back.empty()) {
            const int team = mem::read_or<int>(pawn + off::C_BaseEntity_m_iTeamNum, 0);
            back = team == 2 ? kDefaultT : team == 3 ? kDefaultCT : "";
        }
        if (!back.empty() && inv::set_player_model(arms, back.c_str()) && !is_error(inv::player_model(arms)))
            log_line("models: first-person arms back to %s", back.c_str());
    }
}

} // namespace models
