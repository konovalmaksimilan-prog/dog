#include "spectate.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/cvars.hpp"
#include "../sdk/game.hpp"
#include "../sdk/offsets.hpp"
#include "../visuals/removals.hpp"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace spectate {
namespace {

constexpr uintptr_t kCalcViewSlot = 34;
constexpr uintptr_t kViewOrigin = 0x4A0, kViewAngles = 0x4B8; // CViewSetup: Vector m_vecOrigin, QAngle m_angView
constexpr unsigned long long kRetargetMs = 1000;   // how often the server's camera is moved to the teammate nearest the enemy
constexpr float kRetargetMargin = 200.f;           // units: only when that teammate is this much closer than the current one

using KeyInputFn = int(__fastcall*)(void* services, const char* binding, int key);
using OverrideViewFn = void(__fastcall*)(void* client_mode, uintptr_t view_setup);
using ClientCmdFn = void(__fastcall*)(int slot, const char* command);
using CalcViewFn = void(__fastcall*)(void* camera_services, float* origin, float* angles, float* fov);

KeyInputFn g_key_original = nullptr;
OverrideViewFn g_view_original = nullptr;
ClientCmdFn g_client_cmd = nullptr;
std::atomic<bool> g_installed{false};
std::atomic<bool> g_gave_up{false};

// The enemy the camera follows (main thread: both hooks run there).
int g_target_index = 0;
uintptr_t g_target_pawn = 0;
unsigned long long g_last_retarget = 0;

uint8_t team_of(uintptr_t e) { return mem::read_or<uint8_t>(e + off::C_BaseEntity_m_iTeamNum); }

bool alive(uintptr_t pawn) {
    return pawn && mem::read_or<uint8_t>(pawn + off::C_BaseEntity_m_lifeState, 1) == 0 && mem::read_or<int>(pawn + off::C_BaseEntity_m_iHealth) > 0;
}

uintptr_t pawn_of(uintptr_t es, uintptr_t controller) {
    return controller ? ents::entity_from_handle(es, mem::read_or<uint32_t>(controller + off::CCSPlayerController_m_hPlayerPawn)) : 0;
}

bool origin_of(uintptr_t pawn, float out[3]) {
    const uintptr_t node = mem::read_or<uintptr_t>(pawn + off::C_BaseEntity_m_pGameSceneNode);
    return node && mem::read_raw(node + off::CGameSceneNode_m_vecAbsOrigin, out, sizeof(float) * 3) && std::isfinite(out[0]);
}

std::vector<Candidate> alive_players(uintptr_t es) {
    std::vector<Candidate> out;
    for (int i = 1; i <= 64; ++i) {
        const uintptr_t pawn = pawn_of(es, ents::entity_at(es, i));
        if (alive(pawn) && ents::is_player_pawn(pawn))
            out.push_back({i, pawn, team_of(pawn)});
    }
    return out;
}

void clear_target() {
    g_target_index = 0;
    g_target_pawn = 0;
}

bool client_cmd_guarded(const char* command) {
    __try {
        g_client_cmd(0, command);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void spec_player(int index) {
    if (!g_client_cmd)
        return;
    char command[32];
    std::snprintf(command, sizeof(command), "spec_player %d", index);
    if (!client_cmd_guarded(command))
        LOGW("spectate: \"%s\" faulted", command);
}

// The observer services of your observer pawn: what the server shows you.
uintptr_t observed_by_server(uintptr_t es, uintptr_t local_controller) {
    const uintptr_t observer = ents::entity_from_handle(es, mem::read_or<uint32_t>(local_controller + off::CCSPlayerController_m_hObserverPawn));
    const uintptr_t services = observer ? mem::read_or<uintptr_t>(observer + off::C_BasePlayerPawn_m_pObserverServices) : 0;
    return services ? ents::entity_from_handle(es, mem::read_or<uint32_t>(services + off::CPlayer_ObserverServices_m_hObserverTarget)) : 0;
}

// While the camera is on an enemy: keep the server's camera on the teammate nearest to it, so the game keeps being told where
// the enemy is. A new teammate only when it is clearly nearer, at most once a second.
void keep_server_near(uintptr_t es, uintptr_t local_controller, uintptr_t enemy) {
    const unsigned long long now = GetTickCount64();
    if (now - g_last_retarget < kRetargetMs)
        return;
    g_last_retarget = now;
    float at[3];
    if (!origin_of(enemy, at))
        return;
    const int my_team = team_of(local_controller);
    const uintptr_t current = observed_by_server(es, local_controller);
    int best = 0;
    float best_d = FLT_MAX, current_d = FLT_MAX;
    for (const Candidate& c : alive_players(es)) {
        if (c.team != my_team)
            continue;
        float o[3];
        if (!origin_of(c.pawn, o))
            continue;
        const float d = std::sqrt((o[0] - at[0]) * (o[0] - at[0]) + (o[1] - at[1]) * (o[1] - at[1]) + (o[2] - at[2]) * (o[2] - at[2]));
        if (c.pawn == current)
            current_d = d;
        if (d < best_d) {
            best_d = d;
            best = c.index;
        }
    }
    if (best && pawn_of(es, ents::entity_at(es, best)) != current && best_d + kRetargetMargin < current_d)
        spec_player(best);
}

// The attack keys while observing. True: handled here (the game does not see the key).
bool on_key(void* services, const char* binding) {
    if (!cfg::get().spec_unlock || !services || !binding)
        return false;
    if (cvars::get_int("mp_forcecamera", 0) == 0)
        return false; // the server already lets you watch anyone: its own keys do it
    const bool next = _stricmp(binding, "+attack") == 0;
    if (!next && _stricmp(binding, "+attack2") != 0)
        return false;
    const uintptr_t es = ents::entity_system();
    if (!es)
        return false;
    const ents::Local loc = ents::find_local(es);
    if (!loc.controller || loc.pawn)
        return false; // alive (or no match)

    const std::vector<Candidate> players = alive_players(es);
    const uintptr_t current = g_target_pawn && alive(g_target_pawn)
                                  ? g_target_pawn
                                  : ents::entity_from_handle(es, mem::read_or<uint32_t>(reinterpret_cast<uintptr_t>(services) + off::CPlayer_ObserverServices_m_hObserverTarget));
    Candidate c;
    if (pick(players, current, next, &c) < 0)
        return false;
    if (c.team != team_of(loc.controller)) { // an enemy: our camera
        if (c.pawn != g_target_pawn)
            LOGI("spectate: watching an enemy (player %d)", c.index);
        g_target_index = c.index;
        g_target_pawn = c.pawn;
        g_last_retarget = 0;
        return true;
    }
    clear_target(); // a teammate: the server's camera, as the game would
    spec_player(c.index);
    return true;
}

bool calc_view_guarded(uintptr_t camera_services, uintptr_t view_setup) {
    __try {
        const uintptr_t vtable = *reinterpret_cast<const uintptr_t*>(camera_services);
        const auto calc = *reinterpret_cast<const CalcViewFn*>(vtable + kCalcViewSlot * sizeof(void*));
        float fov = 0.f;
        calc(reinterpret_cast<void*>(camera_services), reinterpret_cast<float*>(view_setup + kViewOrigin), reinterpret_cast<float*>(view_setup + kViewAngles), &fov);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The view the game is about to render: from the followed enemy's eyes.
void on_view(uintptr_t view_setup) {
    if (!g_target_pawn)
        return;
    if (!cfg::get().spec_unlock) {
        clear_target();
        return;
    }
    const uintptr_t es = ents::entity_system();
    if (!es)
        return;
    const ents::Local loc = ents::find_local(es);
    const uintptr_t pawn = pawn_of(es, ents::entity_at(es, g_target_index));
    if (!loc.controller || loc.pawn || pawn != g_target_pawn || !alive(pawn)) { // alive again, or the enemy died / left
        clear_target();
        return;
    }
    const uintptr_t camera = mem::read_or<uintptr_t>(pawn + off::C_BasePlayerPawn_m_pCameraServices);
    if (!camera || !calc_view_guarded(camera, view_setup)) {
        LOGW("spectate: the enemy's camera could not be read - back to the game's view");
        clear_target();
        return;
    }
    keep_server_near(es, loc.controller, pawn);
}

bool on_key_guarded(void* services, const char* binding) {
    __try {
        return on_key(services, binding);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void on_view_guarded(uintptr_t view_setup) {
    __try {
        on_view(view_setup);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        clear_target();
    }
}

int __fastcall hk_key_input(void* services, const char* binding, int key) {
    hooks::Scope scope;
    if (!hooks::unloading() && on_key_guarded(services, binding))
        return 0;
    return g_key_original ? g_key_original(services, binding, key) : 0;
}

void camera_guarded(uintptr_t view_setup) {
    __try {
        removals::on_override_view(view_setup);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void __fastcall hk_override_view(void* client_mode, uintptr_t view_setup) {
    hooks::Scope scope;
    if (g_view_original)
        g_view_original(client_mode, view_setup);
    if (!hooks::unloading() && view_setup) {
        on_view_guarded(view_setup);
        camera_guarded(view_setup); // the camera options (world tab): field of view, viewmodel
    }
}

std::atomic<bool> g_view_installed{false};

} // namespace

void tick() {
    if (g_gave_up.load() || hooks::unloading())
        return;
    const bool want_keys = cfg::get().spec_unlock && !g_installed.load();
    const bool want_view = (cfg::get().spec_unlock || removals::camera_wanted()) && !g_view_installed.load();
    if (!want_keys && !want_view)
        return;
    const Resolved r = resolve();
    if (want_view) {
        if (!r.override_view) {
            g_gave_up = true;
            LOGW("spectate: the client mode's OverrideView was not found - unlock spectating and the camera options do nothing");
            return;
        }
        if (!hooks::create_inline(reinterpret_cast<void*>(r.override_view), reinterpret_cast<void*>(&hk_override_view), reinterpret_cast<void**>(&g_view_original))) {
            g_gave_up = true;
            LOGW("spectate: hooking OverrideView failed");
            return;
        }
        g_view_installed = true;
        mem::Module client;
        mem::get_module("client.dll", client);
        LOGI("view: OverrideView hooked (client.dll+0x%llX)", static_cast<unsigned long long>(r.override_view - client.base));
    }
    if (want_keys) {
        if (!r.key_input || !r.client_cmd) {
            g_gave_up = true;
            LOGW("spectate: not every address was found (observer keys %s, spec_player %s) - unlock spectating does nothing", r.key_input ? "ok" : "MISSING",
                 r.client_cmd ? "ok" : "MISSING");
            return;
        }
        g_client_cmd = reinterpret_cast<ClientCmdFn>(r.client_cmd);
        if (hooks::create_inline(reinterpret_cast<void*>(r.key_input), reinterpret_cast<void*>(&hk_key_input), reinterpret_cast<void**>(&g_key_original))) {
            g_installed = true;
            LOGI("spectate: observer keys hooked");
        } else {
            g_gave_up = true;
            LOGW("spectate: hooking the observer keys failed");
        }
    }
}

} // namespace spectate
