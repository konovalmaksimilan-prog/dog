// Glow (visuals tab): the port of celerity's. client's CGlowProperty::IsGlowing and its colour getter are hooked: an enemy (alive),
// and with their options the bomb and dropped weapons, report glowing, in the menu's colour. The glow property's +0x18 is its entity.
//
//   is_glowing      client.dll "00 00 48 8B EA 48 8B F9 E8 ? ? ? ? 45 33 F6 84 C0", the call at +8   (unique on 1.41.9.1)
//   get_glow_color  client.dll "E8 ? ? ? ? F3 0F 10 BE ? ? ? ? 48 8B CF", the call at +0             (unique on 1.41.9.1)
// Nothing is hooked until one of the options is on.
#include "esp.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/game.hpp"
#include "../sdk/offsets.hpp"
#include "../visuals/visuals_internal.hpp"

#include <Windows.h>

#include <atomic>
#include <cstring>

namespace esp {
namespace {

struct Snap {
    bool players = false, bomb = false, drops = false;
    cfg::Rgba player_color, bomb_color, drops_color;
    uintptr_t local_pawn = 0;
    int local_team = 0;
};
Snap g_snap[2];
std::atomic<int> g_cur{0};

using IsGlowingFn = bool (*)(uintptr_t);
using GlowColorFn = void (*)(uintptr_t, float*);
IsGlowingFn g_is_glowing = nullptr;
GlowColorFn g_glow_color = nullptr;

// The colour `glow_property`'s entity glows in, false when it is not ours to light up.
bool target(uintptr_t glow_property, cfg::Rgba& out) {
    __try {
        const Snap& s = g_snap[g_cur.load(std::memory_order_acquire)];
        if (!glow_property || !(s.players || s.bomb || s.drops))
            return false;
        const uintptr_t e = *reinterpret_cast<const uintptr_t*>(glow_property + 0x18);
        if (e < 0x10000)
            return false;
        if (s.players && ents::is_player_pawn(e)) {
            if (e == s.local_pawn || *reinterpret_cast<const int*>(e + off::C_BaseEntity_m_iHealth) <= 0)
                return false;
            const int team = *reinterpret_cast<const uint8_t*>(e + off::C_BaseEntity_m_iTeamNum);
            if (s.local_team != 0 && team == s.local_team)
                return false;
            out = s.player_color;
            return true;
        }
        if (!s.bomb && !s.drops)
            return false;
        char dn[48];
        if (!ents::designer_name(e, dn, sizeof(dn)))
            return false;
        const bool planted = !std::strcmp(dn, "planted_c4");
        if (!planted) {
            if (std::strncmp(dn, "weapon_", 7) != 0)
                return false;
            const uint32_t owner = *reinterpret_cast<const uint32_t*>(e + off::C_BaseEntity_m_hOwnerEntity);
            if (owner != 0 && owner != 0xFFFFFFFFu)
                return false; // carried
        }
        if (planted || !std::strcmp(dn, "weapon_c4")) {
            if (!s.bomb)
                return false;
            out = s.bomb_color;
            return true;
        }
        if (!s.drops)
            return false;
        out = s.drops_color;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool hk_is_glowing(uintptr_t glow_property) {
    hooks::Scope scope;
    cfg::Rgba c;
    if (!hooks::unloading() && target(glow_property, c))
        return true;
    return g_is_glowing(glow_property);
}

void hk_glow_color(uintptr_t glow_property, float* color) {
    hooks::Scope scope;
    cfg::Rgba c;
    if (color && !hooks::unloading() && target(glow_property, c)) {
        color[0] = c.r / 255.f;
        color[1] = c.g / 255.f;
        color[2] = c.b / 255.f;
        color[3] = c.a / 255.f;
        return;
    }
    g_glow_color(glow_property, color);
}

bool g_tried = false;

void install() {
    if (g_tried)
        return;
    g_tried = true;
    const uintptr_t a = visuals::detail::scan("client.dll", "00 00 48 8B EA 48 8B F9 E8 ? ? ? ? 45 33 F6 84 C0", "IsGlowing");
    const uintptr_t b = visuals::detail::scan("client.dll", "E8 ? ? ? ? F3 0F 10 BE ? ? ? ? 48 8B CF", "GetGlowColor");
    const uintptr_t is_glowing = a ? visuals::detail::call_target(a + 8) : 0;
    const uintptr_t glow_color = b ? visuals::detail::call_target(b) : 0;
    if (!is_glowing || !glow_color) {
        LOGW("glow: the glow functions were not found: glow stays off");
        return;
    }
    if (!hooks::create_inline(reinterpret_cast<void*>(glow_color), reinterpret_cast<void*>(&hk_glow_color), reinterpret_cast<void**>(&g_glow_color)))
        return;
    if (hooks::create_inline(reinterpret_cast<void*>(is_glowing), reinterpret_cast<void*>(&hk_is_glowing), reinterpret_cast<void**>(&g_is_glowing)))
        LOGI("glow: hooked");
}

} // namespace

void glow_tick() {
    if (hooks::unloading())
        return;
    const auto& S = cfg::get();
    const int next = 1 - g_cur.load(std::memory_order_relaxed);
    Snap& s = g_snap[next];
    s.players = S.glow;
    s.bomb = S.esp_bomb && S.esp_bomb_glow;
    s.drops = S.esp_drops && S.esp_drops_glow;
    s.player_color = S.glow_color;
    s.bomb_color = S.esp_bomb_color;
    s.drops_color = S.esp_drops_color;
    s.local_pawn = game::local_pawn(0);
    const uintptr_t es = ents::entity_system();
    s.local_team = es ? ents::find_local(es).team : 0; // alive or watching someone
    g_cur.store(next, std::memory_order_release);
    if (s.players || s.bomb || s.drops)
        install();
}

} // namespace esp
