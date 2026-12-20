#pragma once
// Edge bug, the "assisted" method ("classic" is strafe_one.hpp): with its key held in the air, the inputs that make a tick run into
// something and end it still in the air, falling slower than before it, are looked for on a copy of CS2's own air movement
// (edgebug_sim.hpp, read from client.dll), then held. That is the hackvshack DLL's detection: a floor's edge, a slope's, a rounded corner,
// a steep ramp all count; "only by velocity" keeps only a fall cut to nothing on a floor (-6.25). The search runs rising too, as far ahead
// as the "ticks" setting. The structure is the one of the CS:GO edge bug the user gave (prediction of the whole fall per choice of inputs,
// the first that works held, the plan dropped when the real path leaves it); the prediction is this DLL's own, as the game's movement
// cannot be run ahead in CS2.
//
// The choices, least taken from the player first:
//   the player's own keys (the view going on turning as it did), the crouch as it is or changed
//   no keys, the crouch as it is, or changed as late as it still works (standing up only with 9 units of room under the feet, crouching
//   again only sv_timebetweenducks after the last crouch: the game refuses both otherwise)
//   the back key (the whole-key combination most against the motion) or a strafe key across it, held for part of every
//   tick (a weaker push without fractional input, which sv_quantize_movement_input rounds away), else for whole ticks from now; the
//   strength where "falls past" turns into "lands" by halving, then the middle of the strengths that work
// Every tick the plan is followed again from the real state, kept (and centred again) while it still ends on the edge. Lost to a small
// error (under half a unit) with nothing new found, it is still followed to its tick: the game drifts back into the window as often as
// out of it, and the next search catches it there. "classic" runs this search first and strafe.one's only when it holds nothing.
//
// The tick after an edge bug says whether it worked: still in the air with the fall slowed (cancelled: "only by velocity") = hit (the chat log, the indicator and the
// Lua "edgebug" event count it). The log has each plan, plans lost, and for each edge bug where the plan had the player against where
// the game put them.
#include "movement.hpp"

#include <functional>
#include <vector>

namespace feat {

// Sweeps a hull from `from` to `to`; false when the trace could not be made.
using EdgebugTrace = std::function<bool(const sdk::Vec3& from, const sdk::Vec3& to, const sdk::Vec3& mins, const sdk::Vec3& maxs, game::TraceOut& out)>;

// The assisted method with the trace supplied by the caller (a synthetic ledge offline).
void run_edgebug_with(Ctx& c, const EdgebugTrace& trace);
// run_edgebug with the trace supplied by the caller: the method set (assisted; classic = the assisted search, strafe.one's when that
// holds nothing).
void run_edgebug_method(Ctx& c, const EdgebugTrace& trace);

// The path to the coming edge bug (from the player to it), for the "draw path" option: published every command a plan is held, read on
// the render thread (false when none was published in the last 100 ms).
void publish_edgebug_path(const sdk::Vec3* pts, int n);
bool edgebug_path(std::vector<sdk::Vec3>& out);

} // namespace feat
