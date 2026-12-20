#pragma once
// Raw-offset views over CS2's CUserCmd / protobuf messages.
//
// Every offset here was derived from the shipping client.dll (CS2 1.41.8.9) by disassembling CCSGOInput::CreateMove
// (vtable[5]) and its helpers, and cross-checked against an independent open-source SDK:
//
//   CUserCmd (stride 0x98, ring of 150 per controller)
//     +0x08  int  sequence number
//     +0x10  CSGOUserCmdPB  (protobuf message; has_bits at +0x20, input_history repeated at +0x28, base* at +0x40)
//     +0x58  CInButtonState nButtons { vtable +0x58, value +0x60, changed +0x68, scroll +0x70 }
//
//   CBaseUserCmdPB (reached through CUserCmd+0x40), offsets from the start of the message object:
//     +0x10 has_bits | +0x18 subtick_moves (RepeatedPtrField) | +0x30 move_crc | +0x38 buttons_pb*
//     +0x40 viewangles* (CMsgQAngle: x +0x18, y +0x1C, z +0x20) | +0x54 client_tick
//     +0x58 forwardmove (has bit 0x40) | +0x5C leftmove (0x80) | +0x60 upmove (0x100) | +0x64 impulse (0x200)
//
//   CSubtickMoveStep (0x38 bytes), has_bits at +0x10:
//     0x01 button u64 +0x18 | 0x02 pressed u8 +0x20 | 0x04 when f32 +0x24 | 0x08 analog_forward_delta +0x28
//     0x10 analog_left_delta +0x2C | 0x20 pitch_delta +0x30 | 0x40 yaw_delta +0x34
//
// "forwardmove / leftmove" are analog in [-1, 1]; positive leftmove = LEFT.
#include "vec.hpp"

#include <cstdint>

namespace sdk {

// Button bits (EInputButtons), the CS2 values.
struct Buttons {
    static constexpr uint64_t jump = 1ull << 1;
    static constexpr uint64_t duck = 1ull << 2;
    static constexpr uint64_t forward = 1ull << 3;
    static constexpr uint64_t back = 1ull << 4;
    static constexpr uint64_t use = 1ull << 5;
    static constexpr uint64_t moveleft = 1ull << 9;
    static constexpr uint64_t moveright = 1ull << 10;
    static constexpr uint64_t sprint = 1ull << 16; // walk (shift)
    static constexpr uint64_t move_keys() { return forward | back | moveleft | moveright; }
};

namespace layout {
constexpr uintptr_t kCmdSequence = 0x08;
constexpr uintptr_t kCmdBase = 0x40;
constexpr uintptr_t kCmdButtons = 0x58;
constexpr uintptr_t kBtnValue = 0x60;
constexpr uintptr_t kBtnChanged = 0x68;
constexpr uintptr_t kBtnScroll = 0x70;

constexpr uintptr_t kBaseHasBits = 0x10;
constexpr uintptr_t kBaseSubtick = 0x18;
constexpr uintptr_t kBaseMoveCrc = 0x30;
constexpr uintptr_t kBaseButtonsPb = 0x38;
constexpr uintptr_t kBaseViewAngles = 0x40;
constexpr uintptr_t kBaseClientTick = 0x54;
constexpr uintptr_t kBaseForward = 0x58;
constexpr uintptr_t kBaseLeft = 0x5C;
constexpr uintptr_t kBaseUp = 0x60;

// CMsgQAngle (the viewangles message): has_bits +0x10 (x 0x1, y 0x2, z 0x4), x +0x18, y +0x1C, z +0x20. The y setter in client.dll
// is `or dword [this+10h], 2 ; movss [this+1Ch], xmm1`.
constexpr uintptr_t kQAngleHasBits = 0x10;
constexpr uint32_t kQAngleHasYaw = 0x2;

constexpr uint32_t kHasForward = 0x40;
constexpr uint32_t kHasLeft = 0x80;
constexpr uint32_t kHasUp = 0x100;

constexpr uintptr_t kStepHasBits = 0x10;
constexpr uintptr_t kStepButton = 0x18;
constexpr uintptr_t kStepPressed = 0x20;
constexpr uintptr_t kStepWhen = 0x24;
constexpr uintptr_t kStepFwdDelta = 0x28;
constexpr uintptr_t kStepLeftDelta = 0x2C;
constexpr uintptr_t kStepPitchDelta = 0x30;
constexpr uintptr_t kStepYawDelta = 0x34;
constexpr uintptr_t kStepSize = 0x38;
constexpr uint32_t kStepHasButton = 0x01;
constexpr uint32_t kStepHasPressed = 0x02;
constexpr uint32_t kStepHasWhen = 0x04;
constexpr uint32_t kStepHasFwd = 0x08;
constexpr uint32_t kStepHasLeft = 0x10;
constexpr uint32_t kStepHasPitch = 0x20;
constexpr uint32_t kStepHasYaw = 0x40;

// RepeatedPtrField<T>: arena* +0 | current_size +8 | total_size +0xC | rep* +0x10 ; rep: allocated_size +0, elements +8
constexpr uintptr_t kRepSize = 0x08;
constexpr uintptr_t kRepRep = 0x10;
} // namespace layout

class UserCmd {
public:
    explicit UserCmd(void* cmd) : p_(reinterpret_cast<uint8_t*>(cmd)) {}
    bool valid() const { return p_ != nullptr; }
    uint8_t* raw() const { return p_; }

    int sequence() const { return *reinterpret_cast<int*>(p_ + layout::kCmdSequence); }
    uint8_t* base() const { return *reinterpret_cast<uint8_t**>(p_ + layout::kCmdBase); }

    uint64_t& buttons() const { return *reinterpret_cast<uint64_t*>(p_ + layout::kBtnValue); }
    uint64_t& changed() const { return *reinterpret_cast<uint64_t*>(p_ + layout::kBtnChanged); }
    uint64_t& scroll() const { return *reinterpret_cast<uint64_t*>(p_ + layout::kBtnScroll); }

private:
    uint8_t* p_;
};

// View over CBaseUserCmdPB.
class BaseCmd {
public:
    explicit BaseCmd(uint8_t* base) : b_(base) {}
    bool valid() const { return b_ != nullptr; }
    uint8_t* raw() const { return b_; }

    uint32_t& has_bits() const { return *reinterpret_cast<uint32_t*>(b_ + layout::kBaseHasBits); }

    float forward() const { return *reinterpret_cast<float*>(b_ + layout::kBaseForward); }
    float left() const { return *reinterpret_cast<float*>(b_ + layout::kBaseLeft); }
    float up() const { return *reinterpret_cast<float*>(b_ + layout::kBaseUp); }
    int client_tick() const { return *reinterpret_cast<int*>(b_ + layout::kBaseClientTick); }

    // Mirrors what the engine does: zero clears the presence bit, non-zero sets it.
    void set_forward(float v) const { set_float(layout::kBaseForward, layout::kHasForward, v); }
    void set_left(float v) const { set_float(layout::kBaseLeft, layout::kHasLeft, v); }
    void set_up(float v) const { set_float(layout::kBaseUp, layout::kHasUp, v); }

    // Camera angles carried by the command (degrees). Null message => 0.
    float view_pitch() const { return angle(0x18); }
    float view_yaw() const { return angle(0x1C); }
    bool has_view() const { return *reinterpret_cast<uint8_t**>(b_ + layout::kBaseViewAngles) != nullptr; }
    // Writes the yaw the server will move with (and marks the field present). False when the command has no angle message.
    // The move CRC covers the angles, so the caller refreshes it afterwards.
    bool set_view_yaw(float yaw) const {
        auto* va = *reinterpret_cast<uint8_t**>(b_ + layout::kBaseViewAngles);
        if (!va)
            return false;
        *reinterpret_cast<float*>(va + 0x1C) = yaw;
        *reinterpret_cast<uint32_t*>(va + layout::kQAngleHasBits) |= layout::kQAngleHasYaw;
        return true;
    }
    // The same for the pitch (presence bit 1, the message's first field). Lua's cmd.set_view_angles.
    bool set_view_pitch(float pitch) const {
        auto* va = *reinterpret_cast<uint8_t**>(b_ + layout::kBaseViewAngles);
        if (!va)
            return false;
        *reinterpret_cast<float*>(va + 0x18) = pitch;
        *reinterpret_cast<uint32_t*>(va + layout::kQAngleHasBits) |= 0x1;
        return true;
    }

    // --- subtick steps -----------------------------------------------------------------------------------------
    int subtick_count() const { return *reinterpret_cast<int*>(b_ + layout::kBaseSubtick + layout::kRepSize); }
    uint8_t* subtick(int i) const;

private:
    float angle(uintptr_t off) const {
        auto* va = *reinterpret_cast<uint8_t**>(b_ + layout::kBaseViewAngles);
        return va ? *reinterpret_cast<float*>(va + off) : 0.f;
    }
    void set_float(uintptr_t off, uint32_t bit, float v) const {
        *reinterpret_cast<float*>(b_ + off) = v;
        if (v != 0.f)
            has_bits() |= bit;
        else
            has_bits() &= ~bit;
    }
    uint8_t* b_;
};

} // namespace sdk
