#include "movement.hpp"

#include "../config.hpp"
#include "../esp/esp.hpp"
#include "aim.hpp"
#include "blockbot.hpp"
#include "graph.hpp"
#include "pixelfinder.hpp"
#include "strafe_one.hpp"
#include "../core/log.hpp"
#include "../input.hpp"

#include <Windows.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace feat {
namespace {

std::atomic<CommandListener> g_listener{nullptr};

struct Tracker {
    struct Counts {
        int ground = 0, air = 0;
    };
    TickLatch<Counts> ticks; // ticks on the ground / in the air in a row
    std::int64_t last_tick = -1;
    uint64_t last_sent_buttons = 0;

    // forward/left sign conventions learned from the player's own key presses
    float fwd_sign = 1.f;
    float left_sign = 1.f;
    bool logged_fwd_cal = false;
    bool logged_left_cal = false;
};

Tracker g_trk;

// The pawn as the first call of a tick saw it. The hook runs once per frame on the tick's command, and the game predicts that
// command, as it is so far, between frames: the later calls of a tick see the tick's END, our own earlier writes included (the game log:
// the first call's state is the previous tick's end; m_flCmdForwardMove / LeftMove read later are this command's own move, so a move
// written against them is taken as "no change" and the previous tick's keys run). Every call of a tick works from this one.
struct TickState {
    std::int64_t tick = -1;
    uintptr_t pawn = 0;
    PawnState s;
} g_start;
std::mutex g_hud_lock;
Hud g_hud;
ULONGLONG g_disabled_until = 0;
int g_faults = 0;
// the last fault: its code and where it happened (for the log)
DWORD g_fault_code = 0;
void* g_fault_at = nullptr;
float g_last_out_fwd = 0.f, g_last_out_left = 0.f;

void reset_tracker() {
    g_start = TickState{};
    g_trk.ticks.reset();
    g_trk.last_tick = -1;
    reset_bhop();
    reset_autostrafe();
    reset_jumpbug();
    reset_edgebug();
    reset_pixelsurf();
    reset_pixelfinder();
    reset_strafe_one();
    reset_moonwalk();
    reset_aim();
    reset_blockbot();
}

void calibrate_directions(const sdk::UserCmd& cmd, float raw_fwd, float raw_left) {
    using sdk::Buttons;
    const uint64_t b = cmd.buttons();
    if ((b & Buttons::moveleft) && !(b & Buttons::moveright) && std::fabs(raw_left) > 0.5f) {
        const float sign = raw_left > 0.f ? 1.f : -1.f;
        if (sign != g_trk.left_sign || !g_trk.logged_left_cal) {
            LOGI("calibration: IN_MOVELEFT writes leftmove %+.2f -> positive leftmove = %s", raw_left, sign > 0 ? "LEFT" : "RIGHT");
            g_trk.logged_left_cal = true;
        }
        g_trk.left_sign = sign;
    } else if ((b & Buttons::moveright) && !(b & Buttons::moveleft) && std::fabs(raw_left) > 0.5f) {
        const float sign = raw_left < 0.f ? 1.f : -1.f;
        if (sign != g_trk.left_sign || !g_trk.logged_left_cal) {
            LOGI("calibration: IN_MOVERIGHT writes leftmove %+.2f -> positive leftmove = %s", raw_left, sign > 0 ? "LEFT" : "RIGHT");
            g_trk.logged_left_cal = true;
        }
        g_trk.left_sign = sign;
    }
    if ((b & Buttons::forward) && !(b & Buttons::back) && std::fabs(raw_fwd) > 0.5f) {
        const float sign = raw_fwd > 0.f ? 1.f : -1.f;
        if (sign != g_trk.fwd_sign || !g_trk.logged_fwd_cal) {
            LOGI("calibration: IN_FORWARD writes forwardmove %+.2f -> positive forwardmove = %s", raw_fwd, sign > 0 ? "FORWARD" : "BACK");
            g_trk.logged_fwd_cal = true;
        }
        g_trk.fwd_sign = sign;
    }
}

void update_tracker(Ctx& c) {
    c.tick = command_tick(c);
    c.new_tick = c.tick <= 0 || c.tick != g_trk.last_tick;
    g_trk.last_tick = c.tick;
    auto& t = g_trk.ticks;
    t.begin(c.tick);
    if (c.s.on_ground) {
        t.cur.ground = t.done.ground + 1;
        t.cur.air = 0;
    } else {
        t.cur.air = t.done.air + 1;
        t.cur.ground = 0;
    }
    c.ticks_on_ground = t.cur.ground;
    c.ticks_in_air = t.cur.air;
}

void publish(const Ctx& c, Hud& hud) {
    const ULONGLONG now = GetTickCount64();
    hud.in_game = true;
    hud.speed = c.s.speed2d;
    hud.on_ground = c.s.on_ground;
    if (c.s.on_ground && c.ticks_on_ground == 1)
        hud.land_speed = c.s.speed2d;
    hud.user_buttons = c.user_buttons;
    hud.view_yaw = c.view_yaw;
    if (c.fired_bhop) hud.t_bhop = now;
    if (c.fired_strafe) hud.t_strafe = now;
    if (c.fired_edgejump) hud.t_edgejump = now;
    if (c.fired_jumpbug) hud.t_jumpbug = now;
    if (c.fired_edgebug) hud.t_edgebug = now;
    if (c.fired_quickstop) hud.t_quickstop = now;
    if (c.fired_jumpstyle) hud.t_jumpstyle = now;
    if (c.fired_fastladder) hud.t_fastladder = now;
    if (c.fired_moonwalk) hud.t_moonwalk = now;
    if (c.fired_pixelsurf) {
        hud.t_pixelsurf = now;
        ++hud.pixelsurf_count;
        hud.pixelsurf_speed = c.s.speed2d;
    }
    if (c.edgebug_hit) {
        ++hud.edgebug_count;
        hud.edgebug_speed = c.s.speed2d;
    }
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

    Hud hud;
    {
        std::lock_guard<std::mutex> l(g_hud_lock);
        hud = g_hud; // keep the accumulated jump stats / timestamps
    }

    if (!read_pawn_state(game::local_pawn(slot), c.s)) {
        reset_tracker();
        hud.in_game = false;
        std::lock_guard<std::mutex> l(g_hud_lock);
        g_hud = hud;
        return;
    }
    {
        const std::int64_t tick = command_tick(c);
        if (tick > 0 && tick == g_start.tick && c.s.pawn == g_start.pawn) {
            static int logged = 0;
            if (logged < 3 && (c.s.last_cmd_fwd != g_start.s.last_cmd_fwd || c.s.last_cmd_left != g_start.s.last_cmd_left)) {
                ++logged;
                LOGI("pipeline: a later call of tick %lld reads the last move %.2f / %.2f, z %.3f; the tick's start %.2f / %.2f, z %.3f (the start is used)",
                     static_cast<long long>(tick), c.s.last_cmd_fwd, c.s.last_cmd_left, c.s.tick_origin.z, g_start.s.last_cmd_fwd, g_start.s.last_cmd_left,
                     g_start.s.tick_origin.z);
            }
            c.s = g_start.s; // a later call of the tick: the tick's start, not the prediction of its end
        } else {
            g_start.tick = tick;
            g_start.pawn = c.s.pawn;
            g_start.s = c.s;
        }
    }
    c.env = &env();
    esp::trajectory_tick(game::local_pawn(slot)); // where the grenade in your hand lands (the ESP draws it)

    const float raw_fwd = c.base.forward();
    const float raw_left = c.base.left();
    calibrate_directions(c.cmd, raw_fwd, raw_left);
    c.fwd_sign = g_trk.fwd_sign;
    c.left_sign = g_trk.left_sign;

    c.user_buttons = c.cmd.buttons();
    c.user_fwd = raw_fwd * c.fwd_sign; // logical: +forward, +left
    c.user_left = raw_left * c.left_sign;
    c.view_yaw = c.base.view_yaw();

    update_tracker(c);
    c.jump_this_tick = c.s.on_ground && c.holding(sdk::Buttons::jump);

    const uint64_t before_buttons = c.cmd.buttons();
    const int before_subticks = c.base.subtick_count();
    g_last_out_fwd = raw_fwd;
    g_last_out_left = raw_left;

    if (S.master && movement_supported(c.s)) {
        // Order matters: the trace based air tricks claim the tick first (the pixel surf, then the jump bug and the edge bug, which stand
        // down when it acted), then the bhop's jump timing, the ground helpers and the jump styles. The auto strafe goes
        // last: it fills what is left of the command's sub-tick steps with its yaw turns, after every other feature has written its own.
        run_pixelsurf(c);
        run_pixelfinder(c); // the pixels around: found and marked (its own switch)
        run_jumpbug(c);
        run_edgebug(c);
        run_bhop(c);
        run_edgejump(c);
        run_quickstop(c);
        run_jump_styles(c);
        run_blockbot(c); // behind the aim tab's lock
        run_moonwalk(c);
        run_autostrafe(c);
    }
    if (S.master)
        run_fastladder(c); // only does anything on a ladder
    run_aim(c); // the aim tab: its lock inside
    if (const CommandListener listener = g_listener.load())
        listener(c); // the Lua scripts, after every feature

    // ---- finalize ----------------------------------------------------------------------------------------------
    const uint64_t final_buttons = c.cmd.buttons();
    const uint64_t touched = before_buttons ^ final_buttons;
    if (touched) {
        // `changed` = buttons whose state differs from what the previous command sent; keep it truthful for the bits
        // we flipped (the engine computed the rest).
        c.cmd.changed() = (c.cmd.changed() & ~touched) | ((final_buttons ^ g_trk.last_sent_buttons) & touched);
    }
    g_trk.last_sent_buttons = final_buttons;

    if (c.new_tick)
        graph_push({c.s.speed2d, c.s.vel.z, c.s.on_ground}); // one sample a tick

    g_last_out_fwd = c.base.forward();
    g_last_out_left = c.base.left();
    const bool moved = g_last_out_fwd != raw_fwd || g_last_out_left != raw_left;
    const bool steps_changed = c.base.subtick_count() != before_subticks;

    if (touched || moved || steps_changed || c.view_written) {
        sdk::subtick_sort(c.base);
        game::refresh_move_crc(input, c.cmd.raw()); // move_crc covers buttons + view angles, both are final now
    }

    publish(c, hud);
    std::lock_guard<std::mutex> l(g_hud_lock);
    g_hud = hud;
}

// __try can't live in a function that needs C++ unwinding, so the guard is its own tiny frame.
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

// "module+offset" of an address (the DLL's own or the game's).
void describe(void* at, char* out, size_t n) {
    HMODULE mod = nullptr;
    char name[MAX_PATH] = "?";
    if (at && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(at), &mod) &&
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

bool Ctx::has_move_input() const {
    return std::fabs(user_fwd) > 0.01f || std::fabs(user_left) > 0.01f || (user_buttons & sdk::Buttons::move_keys()) != 0;
}

void set_button(Ctx& c, uint64_t bit, bool on) {
    if (on)
        c.cmd.buttons() |= bit;
    else
        c.cmd.buttons() &= ~bit;
}

void set_move(Ctx& c, float forward, float left) {
    sdk::override_move(c.base, forward * c.fwd_sign, left * c.left_sign, c.s.last_cmd_fwd, c.s.last_cmd_left);
}

void set_move_keys(Ctx& c, float forward, float left) {
    using sdk::Buttons;
    uint64_t& b = c.cmd.buttons();
    b &= ~Buttons::move_keys();
    if (forward > 0.01f) b |= Buttons::forward;
    if (forward < -0.01f) b |= Buttons::back;
    if (left > 0.01f) b |= Buttons::moveleft;
    if (left < -0.01f) b |= Buttons::moveright;
}

void wish_for_heading(const Ctx& c, float heading_deg, float magnitude, float& forward, float& left) {
    const float rel = (heading_deg - c.view_yaw) * sdk::kDeg2Rad;
    forward = std::cos(rel) * magnitude;
    left = std::sin(rel) * magnitude; // world heading CCW from the view yaw = to the player's left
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
        LOGE("exception inside the movement pipeline (fault #%d: code 0x%08lX at %s)%s", g_faults, static_cast<unsigned long>(g_fault_code), where,
             cfg::get().paranoid ? ", sitting out 3s" : "");
        if (cfg::get().paranoid)
            g_disabled_until = now + 3000;
    }
}

void set_command_listener(CommandListener fn) { g_listener = fn; }

Hud hud_snapshot() {
    std::lock_guard<std::mutex> l(g_hud_lock);
    Hud h = g_hud;
    h.now_ms = GetTickCount64();
    return h;
}

void hud_set_for_preview(const Hud& h) {
    std::lock_guard<std::mutex> l(g_hud_lock);
    g_hud = h;
}

} // namespace feat
