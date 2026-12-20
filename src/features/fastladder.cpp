// Fast ladder, botox's (CS:GO: n_movement::fast_ladder): forward or back with a side key, both pushed to full (CS:GO's 450 = CS2's 1),
// the command turned so the two keys together push straight into the ladder (or straight out of it going down). The ladder turns the
// push into its face into the climb and keeps the rest as sideways movement: one key alone climbs at the key's speed, the two keys
// together, square to the face, at 1.41 times it with nothing left over sideways (botox's 1 degree turn left half the push sideways in CS2:
// the player went up at an angle and off the ladder). The direction comes from the ladder's own normal (m_vecLadderNormal, out of the
// ladder towards the player), the command looks level (the ladder counts the forward key's pitch: looking up or down would tilt the push
// off the face). Up or down is what the player's own keys would do. A missing side key is held for them, the one that turns the command
// the least. Only the command turns: the game copies its angles to the camera in ValidateInput, which puts the camera back (keep_camera).
#include "movement.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../sdk/subtick.hpp"

#include <Windows.h>

#include <atomic>
#include <cmath>

namespace feat {

namespace {
int g_logged = 0;
std::atomic<ULONGLONG> g_keep_until{0};
} // namespace

void keep_camera() { g_keep_until.store(GetTickCount64() + 60, std::memory_order_relaxed); }
bool camera_kept() { return GetTickCount64() < g_keep_until.load(std::memory_order_relaxed); }

void run_fastladder(Ctx& c) {
    using sdk::Buttons;
    if (!cfg::active(cfg::get().fastladder) || c.s.move_type != kMoveLadder || !c.base.has_view())
        return;

    // the player's keys: +1 forward / left
    const uint64_t buttons = c.cmd.buttons();
    float f = 0.f, l = 0.f;
    if (buttons & Buttons::forward) f += 1.f;
    if (buttons & Buttons::back) f -= 1.f;
    if (buttons & Buttons::moveleft) l += 1.f;
    if (buttons & Buttons::moveright) l -= 1.f;
    if (f == 0.f)
        f = c.base.forward() * c.fwd_sign > 0.5f ? 1.f : (c.base.forward() * c.fwd_sign < -0.5f ? -1.f : 0.f);
    if (l == 0.f)
        l = c.base.left() * c.left_sign > 0.5f ? 1.f : (c.base.left() * c.left_sign < -0.5f ? -1.f : 0.f);
    if (f == 0.f)
        return; // only sideways along the ladder: nothing to make faster

    // into the ladder: against its normal; without one, where the camera looks
    const float cam_yaw = c.view_yaw, cam_pitch = c.base.view_pitch();
    float into = cam_yaw;
    const sdk::Vec3 n = c.s.ladder_normal;
    const float nh = std::sqrt(n.x * n.x + n.y * n.y);
    const bool have_normal = std::isfinite(nh) && nh > 0.5f;
    if (have_normal)
        into = std::atan2(-n.y, -n.x) * sdk::kRad2Deg;

    // up or down: what the player's own keys climb (the push into the face plus the forward key's pitch)
    const float cy = std::cos(cam_yaw * sdk::kDeg2Rad), sy = std::sin(cam_yaw * sdk::kDeg2Rad);
    const float cp = std::cos(cam_pitch * sdk::kDeg2Rad), sp = std::sin(cam_pitch * sdk::kDeg2Rad);
    const float ix = std::cos(into * sdk::kDeg2Rad), iy = std::sin(into * sdk::kDeg2Rad);
    const float vx = f * cp * cy - l * sy, vy = f * cp * sy + l * cy, vz = -f * sp;
    const float climb = vz + vx * ix + vy * iy;
    if (std::fabs(climb) < 0.05f)
        return;
    const bool up = climb > 0.f;
    const float target = up ? into : into + 180.f;

    // the keys together point `atan2(l, f)` from the command's yaw: turned so that is the target
    const auto yaw_for = [&](float side) { return sdk::normalize_yaw(target - std::atan2(side, f) * sdk::kRad2Deg); };
    if (l == 0.f) {
        const float right = yaw_for(-1.f), left = yaw_for(1.f);
        l = std::fabs(sdk::normalize_yaw(right - cam_yaw)) <= std::fabs(sdk::normalize_yaw(left - cam_yaw)) ? -1.f : 1.f;
    }
    const float yaw = yaw_for(l);

    set_move(c, f, l);
    set_move_keys(c, f, l);
    sdk::subtick_strip_yaw(c.base);
    sdk::subtick_strip_pitch(c.base);
    c.base.set_view_pitch(0.f);
    c.base.set_view_yaw(yaw);
    c.view_written = true;
    c.fired_fastladder = true;
    keep_camera(); // the command turns, the camera does not

    if (g_logged < 30) {
        ++g_logged;
        LOGI("fast ladder: %s - ladder normal (%.2f, %.2f)%s, camera yaw %.1f pitch %.1f, command yaw %.1f pitch 0, forward %.0f, left %.0f",
             up ? "up" : "down", n.x, n.y, have_normal ? "" : " (none: the camera's)", cam_yaw, cam_pitch, yaw, f, l);
    }
}

} // namespace feat
