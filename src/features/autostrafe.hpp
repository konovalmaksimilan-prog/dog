#pragma once
#include "movement.hpp"
#include "strafe_core.hpp"

namespace feat {

// run_autostrafe with "this tick's motion reaches a surface it can stand on" given by the caller. The real feature sweeps the hull
// with the engine's trace (the bhop planner's landing prediction); the tests say it themselves.
void run_autostrafe_with(Ctx& c, bool contact_this_tick);

} // namespace feat
