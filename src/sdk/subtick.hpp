#pragma once
#include "usercmd.hpp"

namespace sdk {

// Adds a button press/release that the server applies `when` (0..1) of the way through the tick.
bool subtick_add_button(const BaseCmd& base, uint64_t button, bool pressed, float when);

// Adds an analog movement sample: forward/left CHANGE at `when`. Mirrors how the engine itself records movement
// (only the non-zero deltas get a presence bit, button/pressed stay unset).
bool subtick_add_analog(const BaseCmd& base, float when, float d_forward, float d_left);

// One entry of a rewritten step list. `source` >= 0 keeps the existing step at that index untouched (it only moves);
// `source` < 0 creates a new button step with the given button / pressed / when (`when` is only limited to 0..1, so 1.0 stays 1.0).
struct StepSpec {
    int source = -1;
    float when = 0.f;
    uint64_t button = 0;
    bool pressed = false;
};
// Replaces the whole step list with `specs`, in that order. Existing steps that no spec keeps are dropped. Returns false
// (leaving the list as it was) when a spec is invalid or a step could not be allocated; returns true without touching
// anything when the specs are exactly the current list.
bool subtick_replace(const BaseCmd& base, const StepSpec* specs, size_t count);

// Appends `count` steps, each a view-yaw turn of `yaw[i]` degrees at `when[i]` (kept as given inside 0..1, so 1.0 stays 1.0). Every field
// of these steps is present: button 0 / not pressed, no analog or pitch change, the yaw delta (the step shape the velocity reference's
// sub-tick strafer writes). All or nothing: when a step cannot be allocated nothing is added and it returns false.
// `pitch`, when given, is a pitch change for each step in the same way.
bool subtick_append_turns(const BaseCmd& base, const float* when, const float* yaw, size_t count, const float* pitch = nullptr);

// Removes the analog forward/left content from every existing step (button info is kept) so a movement override
// doesn't fight the player's own recorded analog deltas.
void subtick_strip_analog(const BaseCmd& base);

// Removes the yaw delta from every existing step, so a yaw written into the command is the yaw the whole tick runs with
// instead of that plus whatever the player's mouse did during the tick. Everything else in the steps is kept.
void subtick_strip_yaw(const BaseCmd& base);
// The same for the pitch delta (the legitbot writes a whole view).
void subtick_strip_pitch(const BaseCmd& base);

// Keeps steps in ascending `when` order (the server walks them in list order).
void subtick_sort(const BaseCmd& base);

// Sets base forward/left AND rewrites the analog samples so the deltas still add up to the new value
// (`last_fwd/last_left` = what the movement services processed last tick).
void override_move(const BaseCmd& base, float forward, float left, float last_fwd, float last_left);

} // namespace sdk
