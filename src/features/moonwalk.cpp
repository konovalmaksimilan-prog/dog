// The moonwalk: the port of moonwalk.txt (its "slide walk"). On the ground, walking: one analog step at the end of the tick (63/64) turns
// the move to half of it backwards (less when the move the game adds up would leave +-2), so every tick ends on it. Not while attacking,
// when a step of the command is that late or is an attack, on a jump's tick or when the quick stop acted.
//
// The game adds the command's analog steps up from where the previous command left the move (m_flCmdForwardMove / LeftMove, as the rest
// of the DLL takes it): when the steps do not come back to the command's move from there (the previous tick ended on the backwards step),
// one step at the start of the tick makes up the difference, so the tick runs with the player's keys until its end. The same is done
// the tick after the last one that ended backwards.
#include "../config.hpp"
#include "movement.hpp"

#include <algorithm>
#include <cmath>

namespace feat {
namespace {

constexpr float kLastWhen = 63.f / 64.f; // SUBTICK_RESOLUTION 64
constexpr float kMaxAnalog = 2.f;        // SUBTICK_MAX_ANALOG
constexpr float kImpulseScale = 0.5f;
constexpr float kImpulseDecay = 0.8f;
constexpr int kMaxAttempts = 12;
constexpr int kMaxSteps = 32; // the game's sub-tick moves per command
constexpr float kEpsilon = 1e-4f;
constexpr uint64_t kAttack = 1ull << 0, kAttack2 = 1ull << 11;

// whether a tick's command ended on the backwards step (`done`: the previous tick's; the hook runs once per frame, see TickLatch)
TickLatch<bool> g_slid;

struct Steps {
    bool ok = true;       // every step is before the end of the tick and no attack
    float sum_f = 0.f, sum_l = 0.f;
    float peak_f[kMaxSteps + 1] = {}, peak_l[kMaxSteps + 1] = {}; // the running sums after each step
    int n = 0;
};

Steps read_steps(const sdk::BaseCmd& base) {
    using namespace sdk::layout;
    Steps st;
    st.n = base.subtick_count();
    if (st.n < 0 || st.n > kMaxSteps) {
        st.ok = false;
        return st;
    }
    for (int i = 0; i < st.n; ++i) {
        uint8_t* s = base.subtick(i);
        if (!s) {
            st.ok = false;
            return st;
        }
        const uint32_t bits = *reinterpret_cast<uint32_t*>(s + kStepHasBits);
        const float when = (bits & kStepHasWhen) ? *reinterpret_cast<float*>(s + kStepWhen) : 0.f;
        const uint64_t button = (bits & kStepHasButton) ? *reinterpret_cast<uint64_t*>(s + kStepButton) : 0;
        if (!(when < kLastWhen) || (button & (kAttack | kAttack2)))
            st.ok = false;
        if (bits & kStepHasFwd)
            st.sum_f += *reinterpret_cast<float*>(s + kStepFwdDelta);
        if (bits & kStepHasLeft)
            st.sum_l += *reinterpret_cast<float*>(s + kStepLeftDelta);
        st.peak_f[i] = st.sum_f;
        st.peak_l[i] = st.sum_l;
    }
    return st;
}

// The command's steps add up to its move again, from where the previous command left it (one step at the start of the tick).
bool make_consistent(Ctx& c, const Steps& st) {
    const float fix_f = c.base.forward() - (c.s.last_cmd_fwd + st.sum_f);
    const float fix_l = c.base.left() - (c.s.last_cmd_left + st.sum_l);
    if (std::fabs(fix_f) <= kEpsilon && std::fabs(fix_l) <= kEpsilon)
        return true;
    return sdk::subtick_add_analog(c.base, 0.f, std::fabs(fix_f) > kEpsilon ? fix_f : 0.f, std::fabs(fix_l) > kEpsilon ? fix_l : 0.f);
}

} // namespace

void run_moonwalk(Ctx& c) {
    using sdk::Buttons;
    g_slid.begin(command_tick(c));
    const bool slid_last = g_slid.done;
    g_slid.cur = false;
    const auto restore = [&]() {
        if (!slid_last)
            return;
        const Steps st = read_steps(c.base);
        if (st.n < kMaxSteps)
            make_consistent(c, st);
    };

    if (!cfg::active(cfg::get().moonwalk) || !c.s.on_ground || c.s.move_type == kMoveLadder || c.s.move_type == kMoveNoclip ||
        c.jump_this_tick || c.bhop_active || c.fired_quickstop || ((c.user_buttons | c.cmd.buttons()) & (kAttack | kAttack2))) {
        restore();
        return;
    }
    const Steps st = read_steps(c.base);
    if (!st.ok || st.n + 2 > kMaxSteps) {
        restore();
        return;
    }

    // the move the slide goes against: the command's, or straight forward when the keys cancel out
    const float move_f = c.base.forward(), move_l = c.base.left();
    float wish_f = move_f, wish_l = move_l;
    if ((c.cmd.buttons() & Buttons::move_keys()) && std::fabs(move_f) + std::fabs(move_l) < kEpsilon) {
        wish_f = c.fwd_sign;
        wish_l = 0.f;
    }
    if (std::fabs(wish_f) + std::fabs(wish_l) < kEpsilon) {
        restore();
        return;
    }

    // the move the game holds through the tick: from the previous command's, made consistent at the start, then each step
    const float fix_f = move_f - (c.s.last_cmd_fwd + st.sum_f), fix_l = move_l - (c.s.last_cmd_left + st.sum_l);
    const float start_f = c.s.last_cmd_fwd + fix_f, start_l = c.s.last_cmd_left + fix_l;
    float peak = std::max(std::fabs(start_f), std::fabs(start_l));
    for (int i = 0; i < st.n; ++i)
        peak = std::max({peak, std::fabs(start_f + st.peak_f[i]), std::fabs(start_l + st.peak_l[i])});

    float scale = kImpulseScale, slide_f = 0.f, slide_l = 0.f;
    bool valid = false;
    for (int attempt = 0; attempt < kMaxAttempts && !valid; ++attempt, scale *= kImpulseDecay) {
        slide_f = -wish_f * scale;
        slide_l = -wish_l * scale;
        valid = std::max({peak, std::fabs(slide_f), std::fabs(slide_l)}) <= kMaxAnalog - kEpsilon;
    }
    if (!valid || !make_consistent(c, st)) {
        restore();
        return;
    }
    if (!sdk::subtick_add_analog(c.base, kLastWhen, slide_f - move_f, slide_l - move_l))
        return;
    g_slid.cur = true;
    c.fired_moonwalk = true;
}

void reset_moonwalk() { g_slid.reset(); }

} // namespace feat
