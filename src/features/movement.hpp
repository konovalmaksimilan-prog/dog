#pragma once
#include "../sdk/game.hpp"
#include "../sdk/subtick.hpp"
#include "../sdk/usercmd.hpp"
#include "state.hpp"

#include <cstdint>

namespace feat {

// One command, shared by the pipeline and the subtick bhop.
struct Ctx {
    void* input = nullptr; // CCSGOInput*
    int slot = 0;
    sdk::UserCmd cmd{nullptr};
    sdk::BaseCmd base{nullptr};
    PawnState s;
    const Env* env = nullptr;

    // What the player asked for, captured before the bhop touched the command.
    uint64_t user_buttons = 0;

    std::int64_t tick = -1;
    bool new_tick = true;

    bool jump_this_tick = false;
    bool bhop_active = false; // the planner owns the jump button this tick
    bool fired_bhop = false;

    bool holding(uint64_t bit) const { return (user_buttons & bit) != 0; }
};

// The command hook runs once per frame, not once per tick. Between calls the game predicts the command, so only the first
// call sees the tick's start. command_tick() is client_tick, else the globals' tick count, else -1.
std::int64_t command_tick(const Ctx& c);

void set_button(Ctx& c, uint64_t bit, bool on);

void run_bhop(Ctx& c);
void reset_bhop();

// Entry from the CCSGOInput command-stage hook. Never throws; a fault disables the bhop briefly when paranoid is on.
void on_command(void* input, int slot, void* cmd);

} // namespace feat
