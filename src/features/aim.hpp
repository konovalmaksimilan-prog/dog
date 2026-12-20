#pragma once
// The aim tab's lock. The aimbot, the triggerbot and the blockbot run only with -insecure on the command line and only bots in the match.
#include "movement.hpp"

namespace feat {

// Every command: the lock checked again (the launch option once, the players every time).
void run_aim(Ctx& c);
// The lock is open.
bool aim_allowed();
void reset_aim();

} // namespace feat
