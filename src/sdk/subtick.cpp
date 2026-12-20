#include "subtick.hpp"

#include "game.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace sdk {
namespace {

using namespace layout;

struct Field {
    uint8_t* raw;
    void*& arena() const { return *reinterpret_cast<void**>(raw); }
    int& size() const { return *reinterpret_cast<int*>(raw + kRepSize); }
    uint8_t*& rep() const { return *reinterpret_cast<uint8_t**>(raw + kRepRep); }
};

uint32_t& step_bits(uint8_t* msg) { return *reinterpret_cast<uint32_t*>(msg + kStepHasBits); }
float& step_when(uint8_t* msg) { return *reinterpret_cast<float*>(msg + kStepWhen); }

// Returns an element of the repeated field ready to be filled (presence bits cleared), growing it if needed.
uint8_t* acquire(const BaseCmd& base) {
    Field f{base.raw() + kBaseSubtick};

    // Reuse storage the field already owns (after a Clear() the elements stay allocated).
    if (uint8_t* rep = f.rep()) {
        const int allocated = *reinterpret_cast<int*>(rep);
        if (f.size() >= 0 && f.size() < allocated) {
            auto* elem = *reinterpret_cast<uint8_t**>(rep + 8 + 8 * static_cast<size_t>(f.size()));
            if (elem) {
                f.size()++;
                memset(elem + 0x10, 0, kStepSize - 0x10);
                return elem;
            }
        }
    }

    // Otherwise allocate through the engine so the element lives in the same arena as the command.
    auto* msg = static_cast<uint8_t*>(game::subtick_alloc(f.arena()));
    if (!msg)
        return nullptr;
    game::repeated_add(f.raw, msg);
    return msg;
}

float when_of(uint8_t* msg) { return (step_bits(msg) & kStepHasWhen) ? step_when(msg) : 0.f; }

} // namespace

uint8_t* BaseCmd::subtick(int i) const {
    Field f{b_ + kBaseSubtick};
    uint8_t* rep = f.rep();
    if (!rep || i < 0 || i >= f.size())
        return nullptr;
    return *reinterpret_cast<uint8_t**>(rep + 8 + 8 * static_cast<size_t>(i));
}

bool subtick_add_button(const BaseCmd& base, uint64_t button, bool pressed, float when) {
    if (!base.valid())
        return false;
    uint8_t* msg = acquire(base);
    if (!msg)
        return false;
    *reinterpret_cast<uint64_t*>(msg + kStepButton) = button;
    *reinterpret_cast<uint8_t*>(msg + kStepPressed) = pressed ? 1 : 0;
    step_when(msg) = clampf(when, 0.f, 0.9999f);
    step_bits(msg) |= kStepHasButton | kStepHasPressed | kStepHasWhen;
    return true;
}

bool subtick_add_analog(const BaseCmd& base, float when, float d_forward, float d_left) {
    if (!base.valid())
        return false;
    uint8_t* msg = acquire(base);
    if (!msg)
        return false;
    step_when(msg) = clampf(when, 0.f, 0.9999f);
    step_bits(msg) |= kStepHasWhen;
    if (d_forward != 0.f) {
        *reinterpret_cast<float*>(msg + kStepFwdDelta) = d_forward;
        step_bits(msg) |= kStepHasFwd;
    }
    if (d_left != 0.f) {
        *reinterpret_cast<float*>(msg + kStepLeftDelta) = d_left;
        step_bits(msg) |= kStepHasLeft;
    }
    return true;
}

bool subtick_replace(const BaseCmd& base, const StepSpec* specs, size_t count) {
    if (!base.valid() || (count != 0 && !specs))
        return false;
    Field f{base.raw() + kBaseSubtick};
    const int n = f.size();
    if (n < 0 || n > 512 || count > 512)
        return false;

    // Exactly the current list: nothing to do.
    bool identity = count == static_cast<size_t>(n);
    for (size_t i = 0; identity && i < count; ++i)
        identity = specs[i].source == static_cast<int>(i);
    if (identity)
        return true;

    // Every kept step is used once at most.
    std::vector<char> used(static_cast<size_t>(n), 0);
    size_t fresh_needed = 0;
    for (size_t i = 0; i < count; ++i) {
        const int s = specs[i].source;
        if (s < 0) {
            ++fresh_needed;
        } else if (s >= n || used[static_cast<size_t>(s)]) {
            return false;
        } else {
            used[static_cast<size_t>(s)] = 1;
        }
    }

    // Allocate the new steps first; they are appended behind the existing ones.
    std::vector<uint8_t*> fresh;
    for (size_t i = 0; i < fresh_needed; ++i) {
        uint8_t* e = acquire(base);
        if (!e) {
            f.size() = n; // give back what we took; the existing steps are untouched
            return false;
        }
        fresh.push_back(e);
    }

    auto** elems = reinterpret_cast<uint8_t**>(f.rep() + 8);
    const int total = n + static_cast<int>(fresh_needed);
    if (f.size() != total) {
        f.size() = n;
        return false;
    }
    std::vector<uint8_t*> all(elems, elems + total);

    // Active steps in spec order; every other pointer goes behind them as an allocated-but-unused element (the protobuf
    // "cleared object" pool), so nothing is lost or freed.
    std::vector<uint8_t*> active;
    std::vector<char> in_active(static_cast<size_t>(total), 0);
    size_t next_fresh = 0;
    for (size_t i = 0; i < count; ++i) {
        const int s = specs[i].source;
        const int index = s >= 0 ? s : n + static_cast<int>(next_fresh++);
        in_active[static_cast<size_t>(index)] = 1;
        active.push_back(all[static_cast<size_t>(index)]);
    }
    size_t w = 0;
    for (uint8_t* p : active)
        elems[w++] = p;
    for (int i = 0; i < total; ++i)
        if (!in_active[static_cast<size_t>(i)])
            elems[w++] = all[static_cast<size_t>(i)];
    f.size() = static_cast<int>(count);

    next_fresh = 0;
    for (size_t i = 0; i < count; ++i) {
        if (specs[i].source >= 0)
            continue;
        uint8_t* msg = fresh[next_fresh++];
        *reinterpret_cast<uint64_t*>(msg + kStepButton) = specs[i].button;
        *reinterpret_cast<uint8_t*>(msg + kStepPressed) = specs[i].pressed ? 1 : 0;
        step_when(msg) = clampf(specs[i].when, 0.f, 1.f);
        step_bits(msg) |= kStepHasButton | kStepHasPressed | kStepHasWhen;
    }
    return true;
}

bool subtick_append_turns(const BaseCmd& base, const float* when, const float* yaw, size_t count, const float* pitch) {
    if (!base.valid() || (count != 0 && (!when || !yaw)) || count > 512)
        return false;
    Field f{base.raw() + kBaseSubtick};
    const int n = f.size();
    if (n < 0 || n > 512)
        return false;
    for (size_t i = 0; i < count; ++i)
        if (!std::isfinite(when[i]) || !std::isfinite(yaw[i]) || (pitch && !std::isfinite(pitch[i])))
            return false;

    std::vector<uint8_t*> fresh;
    for (size_t i = 0; i < count; ++i) {
        uint8_t* e = acquire(base);
        if (!e) {
            f.size() = n; // give back what we took; the existing steps are untouched
            return false;
        }
        fresh.push_back(e);
    }
    if (f.size() != n + static_cast<int>(count)) {
        f.size() = n;
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        uint8_t* msg = fresh[i];
        *reinterpret_cast<uint64_t*>(msg + kStepButton) = 0;
        *reinterpret_cast<uint8_t*>(msg + kStepPressed) = 0;
        step_when(msg) = clampf(when[i], 0.f, 1.f);
        *reinterpret_cast<float*>(msg + kStepFwdDelta) = 0.f;
        *reinterpret_cast<float*>(msg + kStepLeftDelta) = 0.f;
        *reinterpret_cast<float*>(msg + kStepPitchDelta) = pitch ? pitch[i] : 0.f;
        *reinterpret_cast<float*>(msg + kStepYawDelta) = yaw[i];
        step_bits(msg) |= kStepHasButton | kStepHasPressed | kStepHasWhen | kStepHasFwd | kStepHasLeft | kStepHasPitch | kStepHasYaw;
    }
    return true;
}

void subtick_strip_analog(const BaseCmd& base) {
    if (!base.valid())
        return;
    const int n = base.subtick_count();
    for (int i = 0; i < n; ++i) {
        uint8_t* msg = base.subtick(i);
        if (!msg)
            continue;
        step_bits(msg) &= ~(kStepHasFwd | kStepHasLeft);
        *reinterpret_cast<float*>(msg + kStepFwdDelta) = 0.f;
        *reinterpret_cast<float*>(msg + kStepLeftDelta) = 0.f;
    }
}

void subtick_strip_yaw(const BaseCmd& base) {
    if (!base.valid())
        return;
    const int n = base.subtick_count();
    for (int i = 0; i < n; ++i) {
        uint8_t* msg = base.subtick(i);
        if (!msg)
            continue;
        step_bits(msg) &= ~kStepHasYaw;
        *reinterpret_cast<float*>(msg + kStepYawDelta) = 0.f;
    }
}

void subtick_strip_pitch(const BaseCmd& base) {
    if (!base.valid())
        return;
    const int n = base.subtick_count();
    for (int i = 0; i < n; ++i) {
        uint8_t* msg = base.subtick(i);
        if (!msg)
            continue;
        step_bits(msg) &= ~kStepHasPitch;
        *reinterpret_cast<float*>(msg + kStepPitchDelta) = 0.f;
    }
}

void subtick_sort(const BaseCmd& base) {
    if (!base.valid())
        return;
    Field f{base.raw() + kBaseSubtick};
    uint8_t* rep = f.rep();
    const int n = f.size();
    if (!rep || n < 2 || n > 512)
        return;
    auto** elems = reinterpret_cast<uint8_t**>(rep + 8);
    std::stable_sort(elems, elems + n, [](uint8_t* a, uint8_t* b) { return when_of(a) < when_of(b); });
}

void override_move(const BaseCmd& base, float forward, float left, float last_fwd, float last_left) {
    if (!base.valid())
        return;
    forward = clampf(forward, -1.f, 1.f);
    left = clampf(left, -1.f, 1.f);
    base.set_forward(forward);
    base.set_left(left);

    // The deltas must sum to (new - previous), otherwise the server integrates a different move than the one in the
    // command header.
    subtick_strip_analog(base);
    const float df = forward - last_fwd;
    const float dl = left - last_left;
    if (df != 0.f || dl != 0.f)
        subtick_add_analog(base, 0.f, df, dl);
}

} // namespace sdk
