#include "nades.hpp"

#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/game_events.hpp"
#include "../sdk/offsets.hpp"

#include <Windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>

namespace nades {
namespace {

struct Lineup {
    int map;
    int type;
    bool jump;
    float stand[3], aim[3];
    float angles[2];
    float land[3];
    bool has_land;
    const char* title;
    const char* desc;
};
#include "nade_data.inc"

constexpr const char* kFile = "C:\\doliprane_cs2\\grenades.txt";
constexpr const char* kLevelSig = "48 83 EC ? E8 ? ? ? ? 84 C0 74 ? 48 8D 05 ? ? ? ? 48 83 C4 ? C3 48 8B 0D ? ? ? ? 48 85 C9 74 ? 83 B9 ? ? ? ? ? 7C ? "
                                  "48 8B 89 ? ? ? ? 48 8D 05 ? ? ? ? 48 85 C9 48 0F 45 C1 48 83 C4 ? C3 48 8D 05 ? ? ? ? 48 83 C4 ? C3 ? ? ? ? ? ? ? ? ? ? ? "
                                  "? 48 8B 0D";

std::mutex g_lock;
std::vector<Spot> g_spots;  // the current map's
std::vector<std::string> g_own_lines; // grenades.txt as read
bool g_own_read = false;
std::string g_map;

using LevelFn = const char* (*)();

const char* level_guarded(LevelFn fn) {
    __try {
        return fn();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

// engine2's GetLevelNameShort (found once); "" when it is not there or says nothing.
std::string level_name() {
    static LevelFn fn = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        mem::Module engine;
        size_t n = 0;
        const uintptr_t at = mem::get_module("engine2.dll", engine) ? mem::find_pattern(engine, kLevelSig, &n) : 0;
        if (n == 1 && at)
            fn = reinterpret_cast<LevelFn>(at);
        LOGI("grenade helper: engine2 GetLevelNameShort %s", fn ? "found" : "NOT found (the map comes from the next map load)");
    }
    if (!fn)
        return {};
    const char* s = level_guarded(fn);
    if (!s || !mem::is_readable(reinterpret_cast<uintptr_t>(s), 1))
        return {};
    char buf[64] = {};
    if (!mem::read_cstr(reinterpret_cast<uintptr_t>(s), buf, sizeof(buf)))
        return {};
    std::string out = buf;
    if (out == "<empty>" || out.find(' ') != std::string::npos)
        return {};
    return out;
}

std::string own_line(const std::string& map, int type, bool jump, const sdk::Vec3& stand, float pitch, float yaw, const std::string& title) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s|%s|%d|%.3f %.3f %.3f|%.4f %.4f|%s", map.c_str(), kTypeNames[type], jump ? 1 : 0, stand.x, stand.y, stand.z, pitch,
                  yaw, title.c_str());
    return buf;
}

sdk::Vec3 forward(float pitch, float yaw) {
    const float p = pitch * sdk::kDeg2Rad, y = yaw * sdk::kDeg2Rad;
    return {std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), -std::sin(p)};
}

void read_own_locked() {
    g_own_read = true;
    g_own_lines.clear();
    std::ifstream f(kFile);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (!line.empty() && line[0] != '#')
            g_own_lines.push_back(line);
    }
}

void write_own_locked() {
    CreateDirectoryA("C:\\doliprane_cs2", nullptr);
    std::ofstream f(kFile, std::ios::trunc);
    f << "# map|type|jump|stand x y z|aim pitch yaw|title (doliprane's grenade helper)\n";
    for (const std::string& l : g_own_lines)
        f << l << "\n";
}

// "map|type|jump|x y z|pitch yaw|title" -> a Spot for `map` (false: another map or broken)
bool parse_own(const std::string& line, const std::string& map, Spot& s) {
    std::vector<std::string> parts;
    std::stringstream ss(line);
    std::string p;
    while (std::getline(ss, p, '|'))
        parts.push_back(p);
    if (parts.size() < 6 || parts[0] != map)
        return false;
    s = Spot{};
    s.type = -1;
    for (int i = 0; i < 4; ++i)
        if (parts[1] == kTypeNames[i])
            s.type = i;
    if (s.type < 0)
        return false;
    s.jump = parts[2] == "1";
    if (std::sscanf(parts[3].c_str(), "%f %f %f", &s.stand.x, &s.stand.y, &s.stand.z) != 3 || std::sscanf(parts[4].c_str(), "%f %f", &s.pitch, &s.yaw) != 2)
        return false;
    // the aim point: 200 units out along the view from the eyes (64 above the feet)
    const sdk::Vec3 eye{s.stand.x, s.stand.y, s.stand.z + 64.f};
    s.aim = eye + forward(s.pitch, s.yaw) * 200.f;
    s.title = parts[5];
    s.mine = true;
    return true;
}

void rebuild_locked(const std::string& map) {
    g_map = map;
    g_spots.clear();
    if (map.empty())
        return;
    int index = -1;
    for (int i = 0; i < static_cast<int>(sizeof(kNadeMaps) / sizeof(kNadeMaps[0])); ++i)
        if (map == kNadeMaps[i])
            index = i;
    if (index >= 0) {
        for (const Lineup& l : kLineups) {
            if (l.map != index)
                continue;
            Spot s;
            s.type = l.type;
            s.jump = l.jump;
            s.stand = {l.stand[0], l.stand[1], l.stand[2]};
            s.aim = {l.aim[0], l.aim[1], l.aim[2]};
            s.pitch = l.angles[0];
            s.yaw = l.angles[1];
            s.land = {l.land[0], l.land[1], l.land[2]};
            s.has_land = l.has_land;
            s.title = l.title;
            s.desc = l.desc;
            g_spots.push_back(std::move(s));
        }
    }
    if (!g_own_read)
        read_own_locked();
    for (const std::string& line : g_own_lines) {
        Spot s;
        if (parse_own(line, map, s))
            g_spots.push_back(std::move(s));
    }
    LOGI("grenade helper: %s - %zu lineups", map.c_str(), g_spots.size());
}

} // namespace

std::string map() {
    static std::string cached;
    static unsigned long long next = 0;
    const unsigned long long now = GetTickCount64();
    if (now >= next) {
        next = now + 1000;
        std::string m = game_events::map_name();
        if (m.empty())
            m = level_name();
        cached = m;
    }
    return cached;
}

void current(std::vector<Spot>& out) {
    const std::string m = map();
    std::lock_guard<std::mutex> l(g_lock);
    if (m != g_map)
        rebuild_locked(m);
    out = g_spots;
}

int type_of(const char* designer) {
    if (!designer)
        return -1;
    if (std::strcmp(designer, "weapon_smokegrenade") == 0)
        return kSmoke;
    if (std::strcmp(designer, "weapon_flashbang") == 0)
        return kFlash;
    if (std::strcmp(designer, "weapon_molotov") == 0 || std::strcmp(designer, "weapon_incgrenade") == 0)
        return kMolotov;
    if (std::strcmp(designer, "weapon_hegrenade") == 0)
        return kHe;
    return -1;
}

bool save(const sdk::Vec3& stand, const sdk::Vec3& eye, float pitch, float yaw, int type, bool jump, std::string& message) {
    (void)eye;
    const std::string m = map();
    if (m.empty()) {
        message = "map not known yet";
        return false;
    }
    if (type < 0 || type > 3) {
        message = "hold a grenade";
        return false;
    }
    std::lock_guard<std::mutex> l(g_lock);
    if (!g_own_read)
        read_own_locked();
    int n = 1;
    for (const std::string& line : g_own_lines)
        if (line.compare(0, m.size() + 1, m + "|") == 0)
            ++n;
    char title[48];
    std::snprintf(title, sizeof(title), "my %s %d", kTypeNames[type], n);
    g_own_lines.push_back(own_line(m, type, jump, stand, pitch, yaw, title));
    write_own_locked();
    rebuild_locked(m);
    message = std::string("saved: ") + title;
    LOGI("grenade helper: saved %s on %s at %.1f %.1f %.1f, view %.2f %.2f%s", title, m.c_str(), stand.x, stand.y, stand.z, pitch, yaw, jump ? ", jump throw" : "");
    return true;
}

bool remove_near(const sdk::Vec3& at, std::string& message) {
    const std::string m = map();
    std::lock_guard<std::mutex> l(g_lock);
    if (!g_own_read)
        read_own_locked();
    int best = -1;
    float best_d = 64.f;
    for (int i = 0; i < static_cast<int>(g_own_lines.size()); ++i) {
        Spot s;
        if (!parse_own(g_own_lines[static_cast<size_t>(i)], m, s))
            continue;
        const float d = (s.stand - at).length();
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    if (best < 0) {
        message = "none of yours within 64 units";
        return false;
    }
    g_own_lines.erase(g_own_lines.begin() + best);
    write_own_locked();
    rebuild_locked(m);
    message = "removed";
    return true;
}

bool local(sdk::Vec3& feet, sdk::Vec3& eye, int& held) {
    held = -1;
    const uintptr_t es = ents::entity_system();
    const ents::Local loc = es ? ents::find_local(es) : ents::Local{};
    if (!loc.pawn || mem::read_or<int>(loc.pawn + off::C_BaseEntity_m_iHealth, 0) <= 0)
        return false;
    const uintptr_t node = mem::read_or<uintptr_t>(loc.pawn + off::C_BaseEntity_m_pGameSceneNode);
    if (node < 0x10000)
        return false;
    feet = mem::read_or<sdk::Vec3>(node + off::CGameSceneNode_m_vecAbsOrigin);
    eye = feet + mem::read_or<sdk::Vec3>(loc.pawn + off::C_BaseModelEntity_m_vecViewOffset);
    if (!feet.finite())
        return false;
    const uintptr_t ws = mem::read_or<uintptr_t>(loc.pawn + off::C_BasePlayerPawn_m_pWeaponServices);
    const uintptr_t weapon = ws >= 0x10000 ? ents::entity_from_handle(es, mem::read_or<uint32_t>(ws + off::CPlayer_WeaponServices_m_hActiveWeapon)) : 0;
    char dn[64] = {};
    if (weapon && ents::designer_name(weapon, dn, sizeof(dn)))
        held = type_of(dn);
    return true;
}

} // namespace nades
