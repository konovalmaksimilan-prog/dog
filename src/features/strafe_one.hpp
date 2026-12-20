#pragma once
// The "classic" edge bug: strafe.one's, from the reversed functions the user gave (Downloads\src: edgebug.cpp sub_19CFB0 / sub_19D7F0 /
// sub_19D680). No keys, only the crouch.
//
// The fall is followed as many ticks as the "ticks" setting (strafe.one: 64) with the keys up, first without the crouch (pass 0), then
// with it held (pass 1). The first tick that ends in the air falling slower than it started is the edge bug (with "only by velocity":
// strafe.one's own, the first whose vertical speed ends in the slip window -8.293 ... -5.629); that pass's crouch is held, the keys up,
// until the tick has gone by (one-shot: active until then). The game's own movement cannot be run ahead on the live pawn here (its RunCommand on
// the real player would move it), so the ticks are the DLL's copy of CS2's air movement (edgebug_sim.hpp); and a tick only counts when
// the speed before it was below the window (a fall cut short), not a jump's apex passing through it.
#include "edgebug.hpp"

namespace feat {

void run_edgebug_s1(Ctx& c, const EdgebugTrace& trace);
void reset_strafe_one();

} // namespace feat
