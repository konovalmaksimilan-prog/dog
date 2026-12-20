#include "cvars.hpp"

#include "../core/log.hpp"
#include "../core/memory.hpp"

#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace cvars {
namespace {

// CCvar / ConVar layout as used by the open-source reference SDK for this build:
//   CCvar: +0x4A u16 allocation count (low 15 bits) | +0x50 container* | +0x58 u16 list head
//   container entry (0x10): +0x00 ConVar* | +0x0A u16 next index
//   ConVar: +0x00 name* | +0x58 value (float / int / bool share the union)
constexpr uintptr_t kAllocCount = 0x4A;
constexpr uintptr_t kContainer = 0x50;
constexpr uintptr_t kHead = 0x58;
constexpr uintptr_t kEntrySize = 0x10;
constexpr uintptr_t kEntryNext = 0x0A;
constexpr uintptr_t kConVarName = 0x00;
constexpr uintptr_t kConVarValue = 0x58;
constexpr uint16_t kInvalid = 0xFFFF;

uintptr_t g_cvar = 0;
std::unordered_map<std::string, uintptr_t> g_cache;
std::mutex g_cache_mutex; // the game thread (movement) and the render thread (camera, removals) both look convars up

uintptr_t find(const char* name) {
    std::lock_guard<std::mutex> lock(g_cache_mutex);
    const auto it = g_cache.find(name);
    if (it != g_cache.end())
        return it->second;

    uintptr_t found = 0;
    const uint16_t cap = mem::read_or<uint16_t>(g_cvar + kAllocCount) & 0x7FFF;
    const uintptr_t container = mem::read_or<uintptr_t>(g_cvar + kContainer);
    uint16_t cur = mem::read_or<uint16_t>(g_cvar + kHead, kInvalid);

    if (container && cap) {
        for (uint32_t visited = 0; cur != kInvalid && visited < cap && !found; ++visited) {
            if (cur >= cap)
                break;
            const uintptr_t entry = container + static_cast<uintptr_t>(cur) * kEntrySize;
            const uintptr_t convar = mem::read_or<uintptr_t>(entry);
            if (convar) {
                char buf[96];
                const uintptr_t name_ptr = mem::read_or<uintptr_t>(convar + kConVarName);
                if (name_ptr && mem::read_cstr(name_ptr, buf, sizeof(buf)) && strcmp(buf, name) == 0)
                    found = convar;
            }
            cur = mem::read_or<uint16_t>(entry + kEntryNext, kInvalid);
        }
    }
    g_cache[name] = found;
    return found;
}

} // namespace

bool init() {
    g_cvar = reinterpret_cast<uintptr_t>(mem::get_interface("tier0.dll", "VEngineCvar007"));
    if (!g_cvar) {
        LOGW("VEngineCvar007 not found: convars fall back to stock CS2 defaults");
        return false;
    }

    const float g = get_float("sv_gravity", -1.f);
    if (g > 100.f && g < 5000.f)
        LOGI("cvars ready (sv_gravity=%.1f, sv_airaccelerate=%.1f)", g, get_float("sv_airaccelerate", -1.f));
    else
        LOGW("cvar lookup returned sv_gravity=%.2f (implausible) - using stock defaults", g);
    return true;
}

float get_float(const char* name, float fallback) {
    if (!g_cvar)
        return fallback;
    const uintptr_t cv = find(name);
    if (!cv)
        return fallback;
    const float v = mem::read_or<float>(cv + kConVarValue, fallback);
    return std::isfinite(v) ? v : fallback;
}

int get_int(const char* name, int fallback) {
    if (!g_cvar)
        return fallback;
    const uintptr_t cv = find(name);
    if (!cv)
        return fallback;
    return mem::read_or<int>(cv + kConVarValue, fallback);
}

bool get_bool(const char* name, bool fallback) {
    if (!g_cvar)
        return fallback;
    const uintptr_t cv = find(name);
    if (!cv)
        return fallback;
    return mem::read_or<uint8_t>(cv + kConVarValue, fallback ? 1 : 0) != 0;
}

bool get_string(const char* name, char* out, size_t cap) {
    if (!g_cvar || !out || cap < 2)
        return false;
    const uintptr_t cv = find(name);
    const uintptr_t text = cv ? mem::read_or<uintptr_t>(cv + kConVarValue) : 0;
    if (text < 0x10000 || !mem::read_cstr(text, out, cap) || !out[0])
        return false;
    for (const char* p = out; *p; ++p)
        if (static_cast<unsigned char>(*p) < 0x20)
            return false; // not text: not a string convar
    return true;
}

bool set_float(const char* name, float value) {
    if (!g_cvar || !std::isfinite(value))
        return false;
    const uintptr_t cv = find(name);
    return cv && mem::write_raw(cv + kConVarValue, &value, sizeof(value));
}

bool set_bool(const char* name, bool value) {
    if (!g_cvar)
        return false;
    const uintptr_t cv = find(name);
    const uint8_t v = value ? 1 : 0;
    return cv && mem::write_raw(cv + kConVarValue, &v, 1);
}

} // namespace cvars
