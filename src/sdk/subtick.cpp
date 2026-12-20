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

} // namespace sdk
