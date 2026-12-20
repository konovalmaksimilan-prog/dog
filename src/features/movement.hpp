#pragma once
#include "../sdk/game.hpp"
#include "../sdk/subtick.hpp"
#include "../sdk/usercmd.hpp"
#include "state.hpp"

#include <cstdint>
#include <functional>

namespace feat {

// One tick's worth of shared state, handed to every feature in turn.
struct Ctx {
    void* input = nullptr; // CCSGOInput*
    int slot = 0;
    sdk::UserCmd cmd{nullptr};
    sdk::BaseCmd base{nullptr};
    PawnState s;
    const Env* env = nullptr;

    // What the player themselves asked for, captured before any feature touched the command.
    uint64_t user_buttons = 0;
    float user_fwd = 0.f; // analog, [-1, 1]
    float user_left = 0.f;
    float view_yaw = 0.f; // camera yaw carried by the command (degrees)

    // Tracked across ticks by the pipeline (ticks, not calls: see TickLatch).
    int ticks_on_ground = 0;
    int ticks_in_air = 0;
    std::int64_t tick = -1; // command_tick()
    bool new_tick = true;   // the first call on this tick's command

    // Direction conventions, auto-calibrated from the player's own key presses (see movement.cpp).
    float fwd_sign = 1.f;
    float left_sign = 1.f;

    // Written by features.
    bool jump_this_tick = false; // a jump from the ground will be executed this tick
    bool bhop_active = false;    // the subtick bhop owns the jump button this tick
    bool jumpbug_active = false;
    bool edgebug_active = false; // the edge bug holds the movement keys at zero and the duck where its look-ahead had it
    bool edgebug_owns_jump = false; // its key is held while falling: the bhop does not jump on the landing (it would take the edge bug)
    float edgebug_chance = -1.f;    // the assist's estimate for the coming landing, 0 ... 1 (-1 none)
    bool pixelsurf_active = false;  // the pixel surf wrote this tick's yaw and side key (the jump bug, the edge bug and the strafers stand down)
    bool view_written = false; // a feature changed the yaw in the command (the move CRC has to be refreshed)

    // Indicators for the overlay (fired this tick).
    bool fired_bhop = false, fired_strafe = false, fired_edgejump = false, fired_jumpbug = false, fired_edgebug = false,
         fired_quickstop = false, fired_jumpstyle = false;
    bool fired_fastladder = false;
    bool fired_moonwalk = false;
    bool fired_pixelsurf = false; // a pixel surf caught (the chat log, the indicator, the Lua event)
    bool edgebug_hit = false; // the edge bug caught the fall this tick (the chat log)

    bool holding(uint64_t bit) const { return (user_buttons & bit) != 0; }
    bool has_move_input() const;
};

// ---- helpers shared by features -------------------------------------------------------------------------------
// The command hook runs once per FRAME, not once per tick: the game log showed 5-6 calls on the same command per 64-tick tick (the game
// rebuilds the command every frame, so a feature writes it again on each call). Between them the game predicts the command as it is so
// far, so only the first call sees the tick's start: the pipeline hands every call that first call's pawn state (movement.cpp). The tick
// the command is for: client_tick, else the globals' tick count, else -1 (unknown: every call counts as a tick).
std::int64_t command_tick(const Ctx& c);

// A feature's state across ticks when it runs once per frame: `done` is the state at the end of the last finished tick, `cur` this
// tick's, made again from `done` on every call (begin() copies it); the last call's `cur` becomes `done` when the next tick starts. So
// counters move once a tick, with what the tick's last call saw.
template <class T>
struct TickLatch {
    T done{}, cur{};
    std::int64_t tick = -1;
    bool have = false;

    // Returns true on the first call of a new tick.
    bool begin(std::int64_t t) {
        const bool fresh = t <= 0 || t != tick;
        if (fresh && have)
            done = cur;
        tick = t;
        have = true;
        cur = done;
        return fresh;
    }
    void reset() { *this = TickLatch{}; }
};

void set_button(Ctx& c, uint64_t bit, bool on);
// Writes forward/left (already in the "positive = forward / left" convention); applies the calibrated signs.
void set_move(Ctx& c, float forward, float left);
// Sets IN_FORWARD/BACK/MOVELEFT/MOVERIGHT to match a forward/left vector (keeps key state and analog state consistent).
void set_move_keys(Ctx& c, float forward, float left);
// The wish vector (in the command's view frame) that points along world yaw `heading` (degrees).
void wish_for_heading(const Ctx& c, float heading_deg, float magnitude, float& forward, float& left);

// ---- features (each is a no-op unless its config entry is live) ----------------------------------------------
void run_bhop(Ctx& c);       // the subtick bhop: planner in bhop_core.hpp (see bhop.cpp)
void run_autostrafe(Ctx& c); // the sub-tick auto strafe: planner in strafe_core.hpp (see autostrafe.cpp)
void run_quickstop(Ctx& c);
void run_moonwalk(Ctx& c); // the port of moonwalk.txt (moonwalk.cpp)
void run_edgejump(Ctx& c); // jump when the whole footprint is over a drop (4-ray scan)
void run_jumpbug(Ctx& c); // the user's jumpbug.cpp (jumpbug.hpp)
void run_edgebug(Ctx& c); // experimental: the port of edgebug.txt (see edgebug.hpp)
void run_pixelsurf(Ctx& c); // the port of ps.txt, as on 2026-10-13 (pixelsurf.hpp)

// Ray used by the edge scan: from -> to, writes the hit fraction (1 = nothing hit); false when the trace failed.
using RayFn = std::function<bool(const sdk::Vec3& from, const sdk::Vec3& to, float& fraction)>;
// The decision behind run_edgejump, separated from the engine so it can be tested against a synthetic world.
bool edge_scan_over_void(const sdk::Vec3& origin, float offset, const RayFn& ray);
// How far out the edge jump's corner rays go: 14 units, 13 with its safety on.
float edge_scan_offset();
void run_jump_styles(Ctx& c);
// Forgets the bhop planner's last press / first press / follow-up (new map, death, tests).
void reset_bhop();
// Forgets the auto strafe's side and command (new map, death, tests).
void reset_autostrafe();
// Forgets the jump bug planner's per-fall state (new map, death, tests).
void reset_jumpbug();
// Drops the edge bug's lock (new map, death, tests).
void reset_edgebug();
// Drops the pixel surf's lock (new map, death, tests).
void reset_pixelsurf();
// Forgets that the last command ended on the moonwalk's backwards step.
void reset_moonwalk();
// Fast ladder (fastladder.cpp): only on a ladder, where the other features do not run.
void run_fastladder(Ctx& c);

// ---- pipeline ---------------------------------------------------------------------------------------------------
// Entry point from the CCSGOInput command-stage hook. Never throws; a fault disables the features briefly.
void on_command(void* input, int slot, void* cmd);

// ---- overlay data ------------------------------------------------------------------------------------------------
struct Hud {
    bool in_game = false;
    float speed = 0.f;
    bool on_ground = false;
    uint64_t user_buttons = 0; // what the player is pressing (the keystroke indicator)
    float view_yaw = 0.f;      // the camera's yaw as the player had it (before any feature wrote the command), degrees

    // which features fired recently (milliseconds since they last did)
    unsigned long long now_ms = 0;
    float land_speed = -1.f; // horizontal speed on the last landing (the first tick on the ground); below 0 = none yet
    // how many edge bugs hit so far, with the speed of the last one (the chat log counts them)
    unsigned edgebug_count = 0, pixelsurf_count = 0;
    float edgebug_speed = 0.f, pixelsurf_speed = 0.f;
    unsigned long long t_bhop = 0, t_strafe = 0, t_edgejump = 0, t_jumpbug = 0, t_edgebug = 0, t_quickstop = 0, t_jumpstyle = 0, t_fastladder = 0, t_moonwalk = 0, t_pixelsurf = 0;
};

Hud hud_snapshot();

// Called on the game thread for every command after the features ran (the Lua scripts' create_move); null = none.
// A feature that turns the command's angles without wanting the camera to follow (the fast ladder) calls keep_camera() on the tick;
// for a short while after, the input's ValidateInput hook (cmd_hook.cpp) puts the camera back where it was.
void keep_camera();
bool camera_kept();

using CommandListener = void (*)(Ctx& c);
void set_command_listener(CommandListener fn);
// Test/preview only: replaces the published snapshot (the overlay preview tool uses it to draw without a game).
void hud_set_for_preview(const Hud& h);

} // namespace feat
