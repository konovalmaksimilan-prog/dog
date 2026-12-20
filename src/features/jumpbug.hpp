#pragma once
// Jump bug, the port of the user's jumpbug.cpp (its jumpbug_algo, on this project's state, convars, hull trace and sub-tick steps).
// With the jump held in the air, falling: one hull trace along this tick's move (and 2 units below) says where the feet meet a floor
// you can stand on, in ticks from now ("contact"). Then, at sub-tick precision (1/64 of a tick):
//   in this tick   the crouch goes in (after the player's own steps), comes out a unit above the floor with the jump let go and
//                  pressed again at that instant, and pressed once more just after the contact (let go first when the jump spam
//                  penalty would eat the first press);
//   across ticks   contact early in the next tick: the crouch goes in and comes out at the end of this one, and the next command
//                  presses the jump again at its start.
// Once a fall (a new jump starts another); not while the crouch is held, nor without the duck speed for it (sv_timebetweenducks,
// m_flDuckSpeed 1.5 or more). The player's own jump / crouch steps of that command give way; the others are kept, everything in
// order of when.
#include "edgebug.hpp" // EdgebugTrace

namespace feat {

// run_jumpbug with the trace supplied by the caller.
void run_jumpbug_with(Ctx& c, const EdgebugTrace& trace);

} // namespace feat
