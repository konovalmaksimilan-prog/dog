// Jump bug, the user's jumpbug.cpp (jumpbug.hpp).
#include "jumpbug.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../sdk/subtick.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace feat {
namespace {

// ---- jumpbug_algo, as written ----------------------------------------------------------------------------------------------------
constexpr float grid = 1.0f / 64.0f;
constexpr float interval = 1.0f / 64.0f; // the tick
constexpr std::size_t capacity = 32;
constexpr float probe = 2.0f;
constexpr float stand_clearance = 1.0f;
constexpr float standable = 0.7f;
constexpr float max_contact = 4.0f;
constexpr float highest_press = 1.0f - grid;
constexpr float highest_leading = 1.0f - 2.0f * grid;
constexpr float landing_offset = 3.0f * grid;
constexpr float min_duck_speed = 1.5f;

struct Motion {
    sdk::Vec3 origin{}, velocity{};
    sdk::Vec3 mins{}, maxs{};
    float gravity{}, gravity_scale{};
};
struct Hit {
    float fraction{1.0f};
    sdk::Vec3 normal{};
    bool start_solid{}, all_solid{};
};
struct Contact {
    float ticks{}, fall{}, drop{};
};

float dot(const sdk::Vec3& a, const sdk::Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
bool finite(const sdk::Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
float snap(float when) { return (when + 131072.0f) - 131072.0f; } // to the 1/64 grid the sub-tick times are sent with

struct NativeStep {
    float when{};
    uint64_t button{};
    bool pressed{};
};

// Where the feet meet a standable floor along this tick's move (and `probe` below it): in ticks from now, the fall a tick, the drop.
template <class Trace>
std::optional<Contact> predict_contact(const Motion& motion, Trace&& trace) {
    if (!finite(motion.origin) || !finite(motion.velocity) || !finite(motion.mins) || !finite(motion.maxs) || motion.mins.x >= motion.maxs.x ||
        motion.mins.y >= motion.maxs.y || motion.mins.z >= motion.maxs.z || !std::isfinite(motion.gravity) ||
        !std::isfinite(motion.gravity_scale) || motion.gravity < 0.0f || motion.gravity_scale < 0.0f)
        return {};

    sdk::Vec3 velocity = motion.velocity;
    velocity.z -= motion.gravity * motion.gravity_scale * interval;
    const sdk::Vec3 travel{velocity.x * interval, velocity.y * interval, velocity.z * interval};
    const sdk::Vec3 end{motion.origin.x + travel.x, motion.origin.y + travel.y, motion.origin.z + travel.z - probe};
    if (!finite(end))
        return {};

    const std::optional<Hit> hit = trace(motion.origin, end);
    if (!hit || hit->start_solid || hit->all_solid || !finite(hit->normal) || !(hit->fraction > 0.0f && hit->fraction < 1.0f) ||
        !(hit->normal.z >= standable))
        return {};

    const float tick = dot(hit->normal, travel);
    const float segment = tick - probe * hit->normal.z;
    if (!(tick < 0.0f))
        return {};

    const float ticks = hit->fraction * segment / tick;
    if (!(ticks > 0.0f && ticks < max_contact))
        return {};

    return Contact{ticks, -tick / hit->normal.z, -travel.z};
}

enum class Shape { in_tick, across, across_jump };
struct Plan {
    Shape shape{};
    float duck{}, stand{}, landing{};
    bool landing_edge{};
    std::size_t steps() const { return shape == Shape::in_tick ? (landing_edge ? 6 : 5) : 2; }
};

float after_contact(float contact) { return std::max(std::min(snap(contact + landing_offset), highest_leading), contact + grid); }

std::optional<Plan> plan_in_tick(Contact c, float floor, float penalty) {
    if (!(c.fall > 0.0f) || !(c.ticks > 0.0f && c.ticks < 1.0f + probe / c.fall))
        return {};
    const float duck = std::max(floor, 0.0f);
    const float contact = snap(c.ticks);
    const float aimed = c.ticks - stand_clearance / c.fall;
    const float aimed_point = aimed > 0.0f ? std::floor(aimed / grid) * grid : 0.0f;
    const float stand = std::max(std::min(aimed_point, highest_leading), duck + grid);
    if (!(stand < contact) || !(stand <= highest_press))
        return {};
    if (!((c.ticks - duck) * c.fall > probe))
        return {};
    const float clearance = (c.ticks - stand) * c.fall;
    if (!(clearance > 0.0f && clearance < probe))
        return {};
    const float landing = after_contact(c.ticks < 1.0f ? contact : stand);
    if (!(landing > stand) || !(landing <= highest_press))
        return {};
    return Plan{Shape::in_tick, duck, stand, landing, (landing - stand) * interval > penalty};
}

std::optional<Plan> plan_across(Contact c, float floor) {
    if (!(c.fall > 0.0f) || !(c.ticks >= 1.0f && c.ticks < 1.0f + probe / c.fall))
        return {};
    const float duck = std::max(floor, 0.0f);
    if (!((c.ticks - duck) * c.fall > probe) || !(duck + grid <= 1.0f))
        return {};
    if (!((c.ticks - 1.0f) * c.fall >= stand_clearance))
        return {};
    return Plan{Shape::across, duck, 1.0f, 0.0f, false};
}

struct Frame {
    uint32_t command{};
    bool enabled{}, movement_allowed{}, grounded{}, falling{};
    bool jump_held{}, duck_held{};
    bool ducking{};
    float penalty{};
    float sim_time{};
    float duck_speed{}, last_duck_time{}, duck_interval{};
    std::optional<int64_t> last_jump_tick;
    std::optional<Contact> contact;
};

enum class Key : uint8_t { other, jump, duck };
struct Step {
    int source{-1}; // the player's step it keeps (its index), -1 one of ours
    float when{};
    Key key{};
    bool down{};
};
struct Batch {
    std::array<Step, capacity> steps{};
    std::size_t count{};
};

struct State {
    bool attempted_this_fall{};
    std::optional<int64_t> attempt_jump_tick;
    std::optional<uint32_t> across_command;
};
struct Decision {
    std::optional<Plan> plan;
    State after;
};

bool duck_ready(const Frame& f) {
    return std::isfinite(f.duck_speed) && std::isfinite(f.last_duck_time) && std::isfinite(f.duck_interval) && f.duck_interval >= 0.0f &&
           f.duck_speed >= min_duck_speed && (f.ducking || f.sim_time >= f.last_duck_time + f.duck_interval);
}

Decision decide(const State& state, const Frame& f, float floor, std::size_t room) {
    Decision result{{}, state};
    State& next = result.after;
    if (f.grounded || (f.last_jump_tick && state.attempt_jump_tick && *f.last_jump_tick != *state.attempt_jump_tick))
        next.attempted_this_fall = false;

    const bool owed = state.across_command == f.command;
    next.across_command.reset();
    if (!f.enabled || !f.movement_allowed || !f.jump_held || f.duck_held)
        return result;

    std::optional<Plan> plan;
    if (owed)
        plan = Plan{Shape::across_jump};
    else if (!f.grounded && f.contact && (f.falling || f.contact->drop > 0.0f) && !next.attempted_this_fall && duck_ready(f) &&
             std::isfinite(f.penalty) && f.penalty >= 0.0f) {
        if (f.contact->ticks >= 1.0f)
            plan = plan_across(*f.contact, floor);
        if (!plan)
            plan = plan_in_tick(*f.contact, floor, f.penalty);
    }

    if (!plan || plan->steps() > room)
        return result;
    if (plan->shape != Shape::across_jump) {
        next.attempted_this_fall = true;
        next.attempt_jump_tick = f.last_jump_tick;
    }
    if (plan->shape == Shape::across)
        next.across_command = f.command + 1;
    result.plan = plan;
    return result;
}

void emit(const Plan& plan, Batch& b) {
    const auto push = [&](float when, Key key, bool down) {
        if (b.count < capacity)
            b.steps[b.count++] = {-1, when, key, down};
    };
    switch (plan.shape) {
    case Shape::in_tick:
        push(plan.duck, Key::duck, true);
        push(plan.stand, Key::duck, false);
        push(plan.stand, Key::jump, false);
        push(plan.stand, Key::jump, true);
        if (plan.landing_edge)
            push(plan.landing, Key::jump, false);
        push(plan.landing, Key::jump, true);
        break;
    case Shape::across:
        push(plan.duck, Key::duck, true);
        push(1.0f, Key::duck, false);
        break;
    case Shape::across_jump:
        push(0.0f, Key::jump, false);
        push(0.0f, Key::jump, true);
        break;
    }
}

// The player's steps (their jump / crouch ones dropped for a plan) and the plan's, in order of when (stable: at the same instant the
// plan's order holds - the jump let go before it is pressed again).
bool merge(const std::vector<NativeStep>& native, const std::optional<Plan>& plan, Batch& output) {
    Batch batch{};
    if (native.size() > capacity)
        return false;

    for (std::size_t i = 0; i < native.size(); ++i) {
        const NativeStep step = native[i];
        if (!std::isfinite(step.when) || step.when < 0.0f || step.when > 1.0f)
            return false;

        const Key key = step.button == sdk::Buttons::jump ? Key::jump : step.button == sdk::Buttons::duck ? Key::duck : Key::other;
        if (plan && key != Key::other)
            continue;

        batch.steps[batch.count++] = {static_cast<int>(i), step.when, key, step.pressed};
    }

    if (plan) {
        if (batch.count + plan->steps() > capacity)
            return false;
        emit(*plan, batch);
    }

    for (std::size_t i = 1; i < batch.count; ++i) {
        const Step value = batch.steps[i];
        std::size_t j = i;
        while (j != 0 && batch.steps[j - 1].when > value.when) {
            batch.steps[j] = batch.steps[j - 1];
            --j;
        }
        batch.steps[j] = value;
    }
    output = batch;
    return true;
}

// ---- this project's side ---------------------------------------------------------------------------------------------------------
// The hook runs every frame, 5-6 times on the same command: the decision is made once a command (its sequence number), the state moves
// on with it, and every call of that command writes the same plan into its steps again.
State g_state{};
std::optional<uint32_t> g_command{};
std::optional<Plan> g_plan{};
int g_logged = 0;

std::vector<NativeStep> native_steps(const sdk::BaseCmd& base) {
    std::vector<NativeStep> out;
    const int n = base.subtick_count();
    out.reserve(static_cast<std::size_t>(std::max(0, n)));
    for (int i = 0; i < n; ++i) {
        const uint8_t* step = base.subtick(i);
        if (!step)
            continue;
        out.push_back({*reinterpret_cast<const float*>(step + sdk::layout::kStepWhen), *reinterpret_cast<const uint64_t*>(step + sdk::layout::kStepButton),
                       *(step + sdk::layout::kStepPressed) != 0});
    }
    return out;
}

// The merged list written over the command's steps: the player's kept by their index, ours made.
bool write(const sdk::BaseCmd& base, const Batch& batch) {
    std::array<sdk::StepSpec, capacity> specs{};
    for (std::size_t i = 0; i < batch.count; ++i) {
        const Step& s = batch.steps[i];
        specs[i].source = s.source;
        specs[i].when = s.when;
        specs[i].button = s.key == Key::jump ? sdk::Buttons::jump : s.key == Key::duck ? sdk::Buttons::duck : 0;
        specs[i].pressed = s.down;
    }
    return sdk::subtick_replace(base, specs.data(), batch.count);
}

const char* shape_name(Shape s) {
    switch (s) {
    case Shape::in_tick: return "in this tick";
    case Shape::across: return "across ticks (crouch)";
    default: return "across ticks (the jump)";
    }
}

} // namespace

void reset_jumpbug() {
    g_state = State{};
    g_command.reset();
    g_plan.reset();
}

void run_jumpbug_with(Ctx& c, const EdgebugTrace& trace) {
    using sdk::Buttons;
    const auto& S = cfg::get();
    const PawnState& s = c.s;
    // the pixel surf has this tick (its key is often the same): no crouch from here would let it hold the wall
    if (!cfg::active(S.jumpbug) || c.pixelsurf_active || !c.env) {
        reset_jumpbug();
        return;
    }
    if (!(c.cmd.buttons() & Buttons::jump))
        return;
    if (s.move_type == kMoveLadder || s.move_type == kMoveNoclip || s.move_type == kMoveObserver)
        return;

    const std::vector<NativeStep> native = native_steps(c.base);
    const uint32_t command = static_cast<uint32_t>(c.cmd.sequence());

    if (!g_command || *g_command != command) {
        Frame frame{};
        frame.command = command;
        frame.enabled = true;
        frame.movement_allowed = true;
        frame.grounded = s.on_ground;
        const sdk::Vec3 velocity = s.has_tick ? s.tick_vel : s.vel;
        const sdk::Vec3 origin = s.has_tick ? s.tick_origin : s.origin;
        frame.falling = velocity.z < 0.0f;
        frame.jump_held = (c.cmd.buttons() & Buttons::jump) != 0;
        frame.duck_held = (c.cmd.buttons() & Buttons::duck) != 0;
        frame.ducking = s.duck_amount > 0.5f;
        frame.duck_speed = s.duck_speed;
        frame.last_duck_time = s.last_duck_time;
        frame.duck_interval = c.env->time_between_ducks;
        frame.penalty = c.env->jump_spam_penalty;
        frame.sim_time = static_cast<float>(c.base.client_tick() > 0 ? c.base.client_tick() : game::tick_count()) * interval;
        if (s.last_jump_tick >= 0)
            frame.last_jump_tick = static_cast<int64_t>(s.last_jump_tick);

        if (!frame.grounded && !frame.duck_held) {
            const Motion motion{origin, velocity, s.mins, s.maxs, c.env->gravity, s.gravity_scale};
            frame.contact = predict_contact(motion, [&](const sdk::Vec3& from, const sdk::Vec3& to) -> std::optional<Hit> {
                game::TraceOut t;
                if (!trace(from, to, s.mins, s.maxs, t))
                    return {};
                Hit hit;
                hit.fraction = t.fraction;
                hit.normal = t.normal;
                hit.all_solid = t.all_solid;
                return hit;
            });
        }

        float floor = 0.0f;
        for (const NativeStep& step : native)
            floor = std::max(floor, step.when);
        const std::size_t room = native.size() < capacity ? capacity - native.size() : 0;
        const Decision decision = decide(g_state, frame, floor, room);
        g_command = command;
        g_plan = decision.plan;
        g_state = decision.after;

        if (g_plan) {
            if (g_plan->shape != Shape::across)
                c.fired_jumpbug = true; // the jump that does it goes out with this command
            if (g_logged < 50) {
                ++g_logged;
                if (frame.contact)
                    LOGI("jump bug: %s - contact in %.3f ticks (falling %.2f a tick), crouch %.3f, stand %.3f, jump %.3f%s", shape_name(g_plan->shape),
                         frame.contact->ticks, frame.contact->fall, g_plan->duck, g_plan->stand, g_plan->landing, g_plan->landing_edge ? " (let go first)" : "");
                else
                    LOGI("jump bug: %s", shape_name(g_plan->shape));
            }
        }
    }

    if (!g_plan)
        return;
    Batch batch{};
    if (!merge(native, g_plan, batch) || !write(c.base, batch))
        return;
    c.jumpbug_active = true;
}

void run_jumpbug(Ctx& c) {
    if (!game::trace_available())
        return;
    const EdgebugTrace trace = [&](const sdk::Vec3& from, const sdk::Vec3& to, const sdk::Vec3& mins, const sdk::Vec3& maxs, game::TraceOut& out) {
        return game::trace_hull(c.s.pawn, c.s.ms, from, to, mins, maxs, out);
    };
    run_jumpbug_with(c, trace);
}

} // namespace feat
