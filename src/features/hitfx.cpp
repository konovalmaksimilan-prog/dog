#include "hitfx.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/memory.hpp"
#include "../sdk/cvars.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/game_events.hpp"
#include "../sdk/offsets.hpp"
#include "../ui/hitlog.hpp"
#include "../ui/namechanger.hpp"
#include "../visuals/visuals.hpp"
#include "movement.hpp"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>

namespace hitfx {
namespace {

constexpr const char* kLocalEffect = "particles/blood_impact/impact_taser_bodyfx.vpcf";
constexpr float kEffectSeconds = 3.f;
constexpr unsigned long long kVolumeHoldMs = 5000;

// snd_toolvolume: the player's own value, put back once no sound played for 5 seconds.
std::mutex g_volume_lock;
bool g_volume_changed = false;
float g_volume_original = 1.f;
unsigned long long g_volume_restore_at = 0;

void play(int type, int volume) {
    const auto& S = cfg::get();
    type = std::clamp(type, 0, kSoundCount - 1);
    const char* path = kSoundPaths[type] ? kSoundPaths[type] : S.hitsound_custom;
    if (!path || !*path || std::strpbrk(path, "\";\r\n"))
        return;
    {
        std::lock_guard<std::mutex> l(g_volume_lock);
        if (!g_volume_changed) {
            g_volume_original = cvars::get_float("snd_toolvolume", 1.f);
            g_volume_changed = true;
        }
        cvars::set_float("snd_toolvolume", static_cast<float>(std::clamp(volume, 0, 100)) / 100.f);
        g_volume_restore_at = GetTickCount64() + kVolumeHoldMs;
    }
    ui::namechanger::run_command((std::string("play ") + path).c_str());
}

int field(const game_events::Event& e, const char* key) {
    for (const auto& f : e.fields)
        if (!std::strcmp(f.key, key))
            return f.i;
    return -1;
}

// The pawn's world position (its scene node's), false when it cannot be read.
bool pawn_origin(uintptr_t pawn, float out[3]) {
    const uintptr_t node = pawn ? mem::read_or<uintptr_t>(pawn + off::C_BaseEntity_m_pGameSceneNode) : 0;
    return node && mem::read_raw(node + off::CGameSceneNode_m_vecAbsOrigin, out, sizeof(float) * 3);
}

uintptr_t pawn_of_slot(uintptr_t es, int slot) {
    const uintptr_t ctrl = ents::entity_at(es, slot + 1);
    if (!ctrl)
        return 0;
    return ents::entity_from_handle(es, mem::read_or<uint32_t>(ctrl + off::CCSPlayerController_m_hPlayerPawn));
}

// celerity's names for player_hurt's hitgroup.
const char* hitgroup_name(int g) {
    switch (g) {
    case 1: return "head";
    case 2: return "chest";
    case 3: return "stomach";
    case 4:
    case 5: return "arm";
    case 6:
    case 7: return "leg";
    case 8: return "neck";
    case 10: return "gear";
    default: return "body";
    }
}

std::string name_of_slot(uintptr_t es, int slot) {
    const uintptr_t ctrl = ents::entity_at(es, slot + 1);
    char name[64] = {};
    if (ctrl)
        ents::read_text(mem::read_or<uintptr_t>(ctrl + off::CCSPlayerController_m_sSanitizedPlayerName), name, sizeof(name));
    return name;
}

// The game thread, when the game fires an event (game_events' hook).
void on_event(const game_events::Event& e) {
    const auto& S = cfg::get();
    const bool hurt = e.name == "player_hurt", death = e.name == "player_death";
    if ((!hurt && !death) || hooks::unloading())
        return;
    if (hurt ? !(S.hitsound || S.hitlog || S.hitlog_chat) : !(S.fx_victim || S.fx_local))
        return;
    const uintptr_t es = ents::entity_system();
    if (!es)
        return;
    const ents::Local me = ents::find_local(es);
    int local_slot = -1;
    for (int i = 1; i <= 64 && me.controller; ++i)
        if (ents::entity_at(es, i) == me.controller) {
            local_slot = i - 1;
            break;
        }
    const int attacker = field(e, "attacker"), victim = field(e, "userid");
    if (local_slot < 0 || attacker != local_slot || victim < 0 || victim == local_slot)
        return;

    if (hurt) {
        if (S.hitsound)
            play(S.hitsound_type, S.hitsound_volume);
        if (S.hitlog || S.hitlog_chat) {
            const int damage = field(e, "dmg_health");
            if (damage > 0)
                ui::hitlog::add(name_of_slot(es, victim), damage, hitgroup_name(field(e, "hitgroup")), field(e, "health"));
        }
        return;
    }
    float at[3];
    if (S.fx_victim && pawn_origin(pawn_of_slot(es, victim), at))
        visuals::queue_effect(kEffectPaths[std::clamp(S.fx_victim_effect, 0, kEffectCount - 1)], at[0], at[1], at[2], kEffectSeconds);
    if (S.fx_local && pawn_origin(me.pawn, at))
        visuals::queue_effect(kLocalEffect, at[0], at[1], at[2], kEffectSeconds);
}

} // namespace

void init() { game_events::add_listener(&on_event); }

void tick() {
    const auto& S = cfg::get();
    static unsigned last_edgebugs = 0;
    static bool seen = false;
    const feat::Hud h = feat::hud_snapshot();
    if (!seen) {
        seen = true;
        last_edgebugs = h.edgebug_count;
    }
    if (h.edgebug_count != last_edgebugs) {
        last_edgebugs = h.edgebug_count;
        if (S.ebsound && !hooks::unloading())
            play(S.ebsound_type, S.ebsound_volume);
    }
    std::lock_guard<std::mutex> l(g_volume_lock);
    if (g_volume_changed && (GetTickCount64() >= g_volume_restore_at || hooks::unloading())) {
        cvars::set_float("snd_toolvolume", g_volume_original);
        g_volume_changed = false;
    }
}

} // namespace hitfx
