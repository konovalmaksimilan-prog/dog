#pragma once
#include "usercmd.hpp"

namespace sdk {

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

// Keeps steps in ascending `when` order (the server walks them in list order).
void subtick_sort(const BaseCmd& base);

} // namespace sdk
