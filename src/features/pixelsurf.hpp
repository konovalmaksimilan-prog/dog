#pragma once
// Pixel surf: the port of ps.txt as it was on 2026-10-13 (that day's release, with that evening's "tick's own state"), restored on
// request. In the air, eight 1-unit hull sweeps (the axes and the diagonals) look for a wall (|normal.z| < 0.7); the closest gives the yaw along it,
// leaned by asin(30.006 / speed) in the slip band (-8.29 ... -5.63) or asin(29.933 / speed) otherwise, and the sideways key. No wall: the
// same from 32 units down-left, then from 8 units above the ground below. Unless "Silent" or "Free yaw" is on the camera turns too (free
// yaw also holds it with the mouse). A wall the scans lose while the fall is still caught is held 3 ticks. A surf is told (indicator, chat,
// Lua) after 2 ticks in the slip band beside the wall; its end is logged with why. "Assist": no wall within a unit, the nearest within 32
// is gone to (along it, the side key toward it) until the routine finds it. "fov": only walls whose run is within it of the view.
// "Acceleration": on the pixel, the push angled so the air adds speed along the wall. See pixelsurf.cpp.
#include "movement.hpp"

#include <functional>

namespace feat {

// Sweeps a hull from `from` to `to` (zero mins / maxs = a ray); false when the trace could not be made.
using HullTrace = std::function<bool(const sdk::Vec3& from, const sdk::Vec3& to, const sdk::Vec3& mins, const sdk::Vec3& maxs, game::TraceOut& out)>;
// Turns the camera (pitch, yaw in degrees).
using ViewSetter = std::function<void(float pitch, float yaw)>;

// run_pixelsurf with the engine supplied by the caller (the tests pass a synthetic wall).
void run_pixelsurf_with(Ctx& c, const HullTrace& trace, const ViewSetter& set_view);
// The "second" method (the user's source as given, 2026-10-24: four sweeps from the drawn origin, no fov / hold / assist / acceleration).
void run_pixelsurf_second_with(Ctx& c, const HullTrace& trace, const ViewSetter& set_view);

} // namespace feat
