#include "game_events.hpp"

#include "../core/hooks.hpp"
#include "../core/log.hpp"

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>

namespace game_events {
namespace {

constexpr int kSlotFireEventClientSide = 8;
constexpr int kSlotGetName = 1, kSlotGetBool = 6, kSlotGetInt = 7, kSlotGetFloat = 9, kSlotGetString = 10, kSlotGetPlayerSlot = 15;
constexpr size_t kMaxQueued = 256;

struct Key {
    uint32_t hash;
    uint32_t index; // -1: look the key up by its hash
    const char* name;
};

uint32_t murmur2_lower(const char* s, uint32_t seed) {
    const auto lower = [](char c) -> uint32_t { return static_cast<uint32_t>(static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c + 32 : c)); };
    int len = static_cast<int>(std::strlen(s));
    constexpr uint32_t m = 0x5bd1e995;
    uint32_t h = seed ^ static_cast<uint32_t>(len);
    int i = 0;
    while (len >= 4) {
        uint32_t k = lower(s[i]) | (lower(s[i + 1]) << 8) | (lower(s[i + 2]) << 16) | (lower(s[i + 3]) << 24);
        k *= m;
        k ^= k >> 24;
        k *= m;
        h *= m;
        h ^= k;
        i += 4;
        len -= 4;
    }
    switch (len) {
    case 3: h ^= lower(s[i + 2]) << 16; [[fallthrough]];
    case 2: h ^= lower(s[i + 1]) << 8; [[fallthrough]];
    case 1: h ^= lower(s[i]); h *= m; break;
    default: break;
    }
    h ^= h >> 13;
    h *= m;
    h ^= h >> 15;
    return h;
}

// The game builds its keys the same way, with -1 in the second field (client.dll: {0x111833AB, 0xFFFFFFFF, "MapName"}).
Key key_of(const char* name) { return Key{murmur2_lower(name, 0x31415926), 0xFFFFFFFFu, name}; }

// ---- what is copied --------------------------------------------------------------------------------------------------------------------
struct Spec {
    const char* key;
    Field::Kind kind;
};
struct EventSpec {
    const char* name;
    std::vector<Spec> fields;
};

using K = Field::Kind;
// A plain global (built when the DLL loads): no function-local static, which a manual-mapped DLL cannot build safely.
const std::vector<EventSpec> g_specs = {
        {"player_death",
         {{"userid", K::Player}, {"attacker", K::Player}, {"assister", K::Player}, {"assistedflash", K::Bool}, {"weapon", K::String},
          {"headshot", K::Bool}, {"dominated", K::Int}, {"revenge", K::Int}, {"wipe", K::Int}, {"penetrated", K::Int}, {"noscope", K::Bool},
          {"thrusmoke", K::Bool}, {"attackerblind", K::Bool}, {"distance", K::Float}}},
        {"player_hurt",
         {{"userid", K::Player}, {"attacker", K::Player}, {"health", K::Int}, {"armor", K::Int}, {"weapon", K::String}, {"dmg_health", K::Int},
          {"dmg_armor", K::Int}, {"hitgroup", K::Int}}},
        {"player_spawn", {{"userid", K::Player}}},
        {"player_team", {{"userid", K::Player}, {"team", K::Int}, {"oldteam", K::Int}, {"disconnect", K::Bool}, {"silent", K::Bool}}},
        {"player_connect_full", {{"userid", K::Player}}},
        {"player_disconnect", {{"userid", K::Player}, {"reason", K::Int}, {"name", K::String}}},
        {"player_jump", {{"userid", K::Player}}},
        {"player_blind", {{"userid", K::Player}, {"attacker", K::Player}, {"blind_duration", K::Float}}},
        {"weapon_fire", {{"userid", K::Player}, {"weapon", K::String}, {"silenced", K::Bool}}},
        {"weapon_reload", {{"userid", K::Player}}},
        {"weapon_zoom", {{"userid", K::Player}}},
        {"bullet_impact", {{"userid", K::Player}, {"x", K::Float}, {"y", K::Float}, {"z", K::Float}}},
        {"item_purchase", {{"userid", K::Player}, {"team", K::Int}, {"weapon", K::String}}},
        {"item_pickup", {{"userid", K::Player}, {"item", K::String}, {"silent", K::Bool}}},
        {"hegrenade_detonate", {{"userid", K::Player}, {"x", K::Float}, {"y", K::Float}, {"z", K::Float}}},
        {"flashbang_detonate", {{"userid", K::Player}, {"x", K::Float}, {"y", K::Float}, {"z", K::Float}}},
        {"smokegrenade_detonate", {{"userid", K::Player}, {"x", K::Float}, {"y", K::Float}, {"z", K::Float}}},
        {"molotov_detonate", {{"userid", K::Player}, {"x", K::Float}, {"y", K::Float}, {"z", K::Float}}},
        {"decoy_started", {{"userid", K::Player}, {"x", K::Float}, {"y", K::Float}, {"z", K::Float}}},
        {"round_start", {{"timelimit", K::Int}, {"fraglimit", K::Int}, {"objective", K::String}}},
        {"round_end", {{"winner", K::Int}, {"reason", K::Int}, {"message", K::String}, {"player_count", K::Int}}},
        {"round_freeze_end", {}},
        {"round_prestart", {}},
        {"round_poststart", {}},
        {"round_officially_ended", {}},
        {"round_announce_match_start", {}},
        {"round_mvp", {{"userid", K::Player}, {"reason", K::Int}}},
        {"bomb_planted", {{"userid", K::Player}, {"site", K::Int}}},
        {"bomb_defused", {{"userid", K::Player}, {"site", K::Int}}},
        {"bomb_exploded", {{"userid", K::Player}, {"site", K::Int}}},
        {"begin_new_match", {}},
        {"cs_win_panel_match", {}},
        {"cs_intermission", {}},
        {"announce_phase_end", {}},
        {"game_newmap", {{"mapname", K::String}}},
};
const std::vector<EventSpec>& specs() { return g_specs; }

// ---- calls into the event (SEH guarded: no C++ objects in these) --------------------------------------------------------------------------
using GetNameFn = const char*(__fastcall*)(void*);
using GetBoolFn = bool(__fastcall*)(void*, const Key*, bool);
using GetIntFn = int(__fastcall*)(void*, const Key*, int);
using GetFloatFn = float(__fastcall*)(void*, const Key*, float);
using GetStringFn = const char*(__fastcall*)(void*, const Key*, const char*);
using GetSlotFn = int*(__fastcall*)(void*, int*, const Key*);

void* vfunc(void* obj, int slot) { return (*static_cast<void***>(obj))[slot]; }

bool safe_name(void* ev, char* out, size_t cap) {
    __try {
        const char* n = reinterpret_cast<GetNameFn>(vfunc(ev, kSlotGetName))(ev);
        if (!n)
            return false;
        size_t i = 0;
        for (; n[i] && i + 1 < cap; ++i)
            out[i] = n[i];
        out[i] = 0;
        return i > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool safe_read(void* ev, const Key* k, Field::Kind kind, int* i, float* f, char* s, size_t cap) {
    __try {
        switch (kind) {
        case Field::Bool: *i = reinterpret_cast<GetBoolFn>(vfunc(ev, kSlotGetBool))(ev, k, false) ? 1 : 0; return true;
        case Field::Int: *i = reinterpret_cast<GetIntFn>(vfunc(ev, kSlotGetInt))(ev, k, 0); return true;
        case Field::Float: *f = reinterpret_cast<GetFloatFn>(vfunc(ev, kSlotGetFloat))(ev, k, 0.f); return true;
        case Field::Player: {
            int slot = -1;
            reinterpret_cast<GetSlotFn>(vfunc(ev, kSlotGetPlayerSlot))(ev, &slot, k);
            *i = slot >= 0 && slot < 64 ? slot : -1;
            return true;
        }
        case Field::String: {
            const char* v = reinterpret_cast<GetStringFn>(vfunc(ev, kSlotGetString))(ev, k, "");
            size_t n = 0;
            for (; v && v[n] && n + 1 < cap; ++n)
                s[n] = v[n];
            s[n] = 0;
            return true;
        }
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---- the hook ---------------------------------------------------------------------------------------------------------------------------
using FireFn = bool(__fastcall*)(void*, void*);
std::atomic<Listener> g_listeners[8] = {};
FireFn g_original = nullptr;
std::mutex g_mx;
std::deque<Event> g_queue;
std::string g_map;

void copy_event(void* ev) {
    char name[64];
    if (!ev || !safe_name(ev, name, sizeof(name)))
        return;
    for (const EventSpec& spec : specs()) {
        if (std::strcmp(spec.name, name) != 0)
            continue;
        Event e;
        e.name = name;
        for (const Spec& fs : spec.fields) {
            const Key k = key_of(fs.key);
            Field f;
            f.key = fs.key;
            f.kind = fs.kind;
            char text[256];
            text[0] = 0;
            if (!safe_read(ev, &k, fs.kind, &f.i, &f.f, text, sizeof(text)))
                continue;
            if (fs.kind == Field::String)
                f.s = text;
            e.fields.push_back(std::move(f));
        }
        for (auto& slot : g_listeners)
            if (const Listener fn = slot.load())
                fn(e);
        std::lock_guard<std::mutex> l(g_mx);
        if (e.name == "game_newmap" && !e.fields.empty())
            g_map = e.fields[0].s;
        g_queue.push_back(std::move(e));
        while (g_queue.size() > kMaxQueued)
            g_queue.pop_front();
        return;
    }
}

bool __fastcall hk_fire_client_side(void* mgr, void* ev) {
    hooks::Scope scope;
    if (!hooks::unloading())
        copy_event(ev);
    return g_original(mgr, ev);
}

// ---- finding the manager's vtable through RTTI --------------------------------------------------------------------------------------------
struct Section {
    uintptr_t start = 0;
    size_t size = 0;
};

bool section(HMODULE mod, const char* want, Section& out) {
    const auto base = reinterpret_cast<uintptr_t>(mod);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        char n[9] = {};
        std::memcpy(n, sec[i].Name, 8);
        if (!std::strcmp(n, want)) {
            out.start = base + sec[i].VirtualAddress;
            out.size = sec[i].Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

uintptr_t find_bytes(const Section& s, const void* needle, size_t n, uintptr_t from = 0) {
    const auto* hay = reinterpret_cast<const uint8_t*>(s.start);
    size_t at = from > s.start ? from - s.start : 0;
    for (; at + n <= s.size; at += 1) {
        if (hay[at] == *static_cast<const uint8_t*>(needle) && !std::memcmp(hay + at, needle, n))
            return s.start + at;
    }
    return 0;
}

void* find_vtable(HMODULE mod, const char* rtti_name) {
    const auto base = reinterpret_cast<uintptr_t>(mod);
    Section data, rdata;
    if (!section(mod, ".data", data) || !section(mod, ".rdata", rdata))
        return nullptr;
    const uintptr_t name_at = find_bytes(data, rtti_name, std::strlen(rtti_name) + 1);
    if (!name_at)
        return nullptr;
    const auto td_rva = static_cast<uint32_t>(name_at - 0x10 - base);
    // the complete object locator (signature 1, offset 0, its own RVA at +0x14) that names this type
    for (uintptr_t p = find_bytes(rdata, &td_rva, 4); p; p = find_bytes(rdata, &td_rva, 4, p + 1)) {
        const uintptr_t col = p - 0xC;
        if (col < rdata.start)
            continue;
        const auto* c = reinterpret_cast<const uint32_t*>(col);
        if (c[0] != 1 || c[1] != 0 || c[5] != static_cast<uint32_t>(col - base))
            continue;
        const uint64_t col_va = col;
        const uintptr_t meta = find_bytes(rdata, &col_va, 8);
        if (meta)
            return reinterpret_cast<void*>(meta + 8);
    }
    return nullptr;
}

void** find_vtable_safe(HMODULE mod, const char* rtti_name) {
    __try {
        return static_cast<void**>(find_vtable(mod, rtti_name));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

} // namespace

bool init() {
    HMODULE client = GetModuleHandleA("client.dll");
    if (!client)
        return false;
    void** vt = find_vtable_safe(client, ".?AVCGameEventManager@@");
    if (!vt) {
        LOGW("game events: the event manager's vtable was not found (Lua game events off)");
        return false;
    }
    void* target = vt[kSlotFireEventClientSide];
    if (!hooks::create_inline(target, reinterpret_cast<void*>(&hk_fire_client_side), reinterpret_cast<void**>(&g_original))) {
        LOGW("game events: hook failed (Lua game events off)");
        return false;
    }
    LOGI("game events: hooked (vtable client+0x%llX)", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(vt) - reinterpret_cast<uintptr_t>(client)));
    return true;
}

void drain(std::vector<Event>& out) {
    std::lock_guard<std::mutex> l(g_mx);
    while (!g_queue.empty()) {
        out.push_back(std::move(g_queue.front()));
        g_queue.pop_front();
    }
}

std::string map_name() {
    std::lock_guard<std::mutex> l(g_mx);
    return g_map;
}

namespace {
const std::vector<const char*> g_names = [] {
    std::vector<const char*> v;
    for (const EventSpec& s : g_specs)
        v.push_back(s.name);
    return v;
}();
} // namespace

const std::vector<const char*>& names() { return g_names; }

void add_listener(Listener fn) {
    for (auto& slot : g_listeners) {
        Listener empty = nullptr;
        if (slot.load() == fn || slot.compare_exchange_strong(empty, fn))
            return;
    }
}

} // namespace game_events
