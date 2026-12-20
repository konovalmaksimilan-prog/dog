#pragma once
#include "bhop_core.hpp"
#include "movement.hpp"

#include <functional>
#include <optional>

namespace feat {

// Sweeps the player hull from `from` to `to`; nullopt when the trace could not be made.
using BhopTrace = std::function<std::optional<bhop::Hit>(const bhop::Vec3& from, const bhop::Vec3& to, const bhop::Hull& hull)>;

// run_bhop with the trace supplied by the caller. The real feature passes the engine's hull trace; the tests pass a synthetic floor.
// Everything else (the pawn state, the cvars, the command's step list and buttons) is read from `c`.
void run_bhop_with(Ctx& c, const BhopTrace& trace);

} // namespace feat
