#include "movement.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../input.hpp"

#include <Windows.h>
#include <cstdio>
#include <cstring>

namespace feat {
namespace {

struct TickState {
    std::int64_t tick = -1;
    uintptr_t pawn = 0;
    PawnState s;
} g_start;

struct Tracker {
    std::int64_t last_tick = -1;
    uint64_t last_sent_buttons = 0;
} g_trk;

ULONGLONG g_disabled_until = 0;
int g_faults = 0;
DWORD g_fault_code = 0;
void* g_fault_at = nullptr;

void reset_tracker() {
    g_start = TickState{};
    g_trk.last_tick = -1;
    reset_bhop();
}

void run(void* input, int slot, void* cmd_ptr) {
    auto& S = cfg::get();

    input::update(input::menu_open());
    cfg::update_binds();

    Ctx c;
    c.input = input;
    c.slot = slot;
    c.cmd = sdk::UserCmd(cmd_ptr);
    c.base = sdk::BaseCmd(c.cmd.base());
    if (!c.base.valid())
        return;

    if (!read_pawn_state(game::local_pawn(slot), c.s)) {
        reset_tracker();
        return;
    }
    {
        const std::int64_t tick = command_tick(c);
        if (tick > 0 && tick == g_start.tick && c.s.pawn == g_start.pawn)
            c.s = g_start.s; // a later call of the tick: the tick's start, not the prediction of its end
        else {
            g_start.tick = tick;
            g_start.pawn = c.s.pawn;
            g_start.s = c.s;
        }
    }
    c.env = &env();
    c.user_buttons = c.cmd.buttons();
    c.tick = command_tick(c);
    c.new_tick = c.tick <= 0 || c.tick != g_trk.last_tick;
    g_trk.last_tick = c.tick;
    c.jump_this_tick = c.s.on_ground && c.holding(sdk::Buttons::jump);

    const uint64_t before_buttons = c.cmd.buttons();
    const int before_subticks = c.base.subtick_count();

    if (S.master && movement_supported(c.s))
        run_bhop(c);

    const uint64_t final_buttons = c.cmd.buttons();
    const uint64_t touched = before_buttons ^ final_buttons;
    if (touched)
        c.cmd.changed() = (c.cmd.changed() & ~touched) | ((final_buttons ^ g_trk.last_sent_buttons) & touched);
    g_trk.last_sent_buttons = final_buttons;

    const bool steps_changed = c.base.subtick_count() != before_subticks;
    if (touched || steps_changed) {
        sdk::subtick_sort(c.base);
        game::refresh_move_crc(input, c.cmd.raw());
    }
}

int note_fault(EXCEPTION_POINTERS* ep) {
    g_fault_code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    g_fault_at = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    return EXCEPTION_EXECUTE_HANDLER;
}

bool run_guarded(void* input, int slot, void* cmd) {
    __try {
        run(input, slot, cmd);
        return true;
    } __except (note_fault(GetExceptionInformation())) {
        return false;
    }
}

void describe(void* at, char* out, size_t n) {
    HMODULE mod = nullptr;
    char name[MAX_PATH] = "?";
    if (at && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                 static_cast<LPCSTR>(at), &mod) &&
        mod) {
        char path[MAX_PATH];
        if (GetModuleFileNameA(mod, path, MAX_PATH)) {
            const char* slash = std::strrchr(path, '\\');
            std::snprintf(name, sizeof(name), "%s", slash ? slash + 1 : path);
        }
        std::snprintf(out, n, "%s+0x%llx", name, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(at) - reinterpret_cast<uintptr_t>(mod)));
        return;
    }
    std::snprintf(out, n, "%p", at);
}

} // namespace

std::int64_t command_tick(const Ctx& c) {
    const int tick = c.base.valid() ? c.base.client_tick() : 0;
    if (tick > 0)
        return tick;
    const int now = game::tick_count();
    return now > 0 ? now : -1;
}

void set_button(Ctx& c, uint64_t bit, bool on) {
    if (on)
        c.cmd.buttons() |= bit;
    else
        c.cmd.buttons() &= ~bit;
}

void on_command(void* input, int slot, void* cmd) {
    if (!cmd)
        return;
    const ULONGLONG now = GetTickCount64();
    if (now < g_disabled_until)
        return;
    if (!game::plausible_cmd(cmd)) {
        static bool warned = false;
        if (!warned) {
            warned = true;
            LOGW("command stage called with something that doesn't look like a CUserCmd (%p) - ignoring it", cmd);
        }
        return;
    }
    if (!run_guarded(input, slot, cmd)) {
        ++g_faults;
        char where[160];
        describe(g_fault_at, where, sizeof(where));
        LOGE("exception inside the bhop pipeline (fault #%d: code 0x%08lX at %s)%s", g_faults, static_cast<unsigned long>(g_fault_code), where,
             cfg::get().paranoid ? ", sitting out 3s" : "");
        if (cfg::get().paranoid)
            g_disabled_until = now + 3000;
    }
}

} // namespace feat
