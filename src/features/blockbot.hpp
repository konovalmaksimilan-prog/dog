#pragma once
// Blockbot, the port of blockbot.lua (movement tab; no lock). The nearest teammate
// (within 800 units, kept while within 1000). Standing on their head (more than 5 units above their feet, within 15 units across): moved
// to where they will be (10 ticks ahead plus both pings) at their speed plus a catch-up. Else, "view angles": the side keys keep them on
// the line the view looks along (they are predicted 1 to 4 ticks ahead by their speed, with their acceleration; a teammate going left
// and right quickly is followed tighter for 0.3 s), the forward key stays the player's; "front block": moved to 35 units in front of
// them (where they run, or where they look when slow). "Auto jump": a jump when they jump (vertical speed over 200), not on their head.
#include "movement.hpp"

namespace feat {

void run_blockbot(Ctx& c);
void reset_blockbot();

// What the overlay draws (the target's feet a few ticks ahead, the player's feet, standing on their head), from the last 100 ms.
struct BlockbotView {
    sdk::Vec3 target{}, local{};
    bool on_head = false;
};
bool blockbot_view(BlockbotView& out);

} // namespace feat
