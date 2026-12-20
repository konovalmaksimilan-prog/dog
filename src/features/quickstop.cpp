// The quick stop: the port of quickstop.txt (inverse movement keys). On the ground and moving (20 u/s and up), each axis the player holds
// no key on (forward / back, left / right) gets the key against the speed along it while that is over 18 u/s; the keys in the command
// follow the move. Not on the tick a jump goes out (the bhop's landing keeps its speed).
#include "../config.hpp"
#include "movement.hpp"

#include <cmath>

namespace feat {
namespace {

constexpr float kVelocityThreshold = 20.f;
constexpr float kRelativeVelocityThreshold = 18.f;

} // namespace

void run_quickstop(Ctx& c) {
    using sdk::Buttons;
    if (!cfg::active(cfg::get().quickstop))
        return;
    if (c.s.move_type == kMoveLadder || c.s.move_type == kMoveNoclip)
        return;
    if (!c.s.on_ground || c.holding(Buttons::jump) || c.jump_this_tick)
        return;
    const sdk::Vec3 vel = c.s.has_tick ? c.s.tick_vel : c.s.vel;
    if (std::sqrt(vel.x * vel.x + vel.y * vel.y) < kVelocityThreshold)
        return;

    // the speed along the view (forward) and across it (left)
    const float yaw = c.view_yaw * sdk::kDeg2Rad;
    const float forward_speed = vel.x * std::cos(yaw) + vel.y * std::sin(yaw);
    const float left_speed = -vel.x * std::sin(yaw) + vel.y * std::cos(yaw);

    float forward = c.user_fwd, left = c.user_left;
    if (!c.holding(Buttons::forward) && !c.holding(Buttons::back)) {
        if (forward_speed > kRelativeVelocityThreshold)
            forward = -1.f;
        else if (forward_speed < -kRelativeVelocityThreshold)
            forward = 1.f;
    }
    if (!c.holding(Buttons::moveleft) && !c.holding(Buttons::moveright)) {
        if (left_speed > kRelativeVelocityThreshold)
            left = -1.f;
        else if (left_speed < -kRelativeVelocityThreshold)
            left = 1.f;
    }
    if (forward == c.user_fwd && left == c.user_left)
        return;

    set_move(c, forward, left);
    set_move_keys(c, forward, left);
    c.fired_quickstop = true;
}

} // namespace feat
