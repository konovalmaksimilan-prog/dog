#pragma once
#include "vec.hpp"

#include <cstdint>

namespace game {

using sdk::Vec3;

enum class Sig {
#define SIG(name, module, pattern, mode, off) name,
#include "signatures.inc"
#undef SIG
    Count
};

// Resolves every signature in signatures.inc (each must match exactly once) and locates the CCSGOInput vtable.
// Returns false if something required for the hook itself is missing.
bool init();

uintptr_t addr(Sig s);
inline bool ok(Sig s) { return addr(s) != 0; }

// CCSGOInput vtable slots (verified: [5] = CreateMove, [6] = move-crc builder, [25] = the hooked command stage).
constexpr int kVtSlotCreateMove = 5;
constexpr int kVtSlotCrc = 6;
constexpr int kVtSlotCmdStage = 25;

void** cmd_stage_slot();            // &vtable[25], null until init() succeeded
// &vtable[index] of CCSGOInput, null until init() succeeded. [8] is ValidateInput, which copies the command's angles to the camera.
void** input_slot(int index);
void refresh_move_crc(void* input, void* cmd); // calls vtable[6](input, cmd)

// Does `cmd` look like a real CUserCmd (vtable inside client.dll, readable base message)? The hook refuses to write into
// anything else.
bool plausible_cmd(const void* cmd);

// Local player pawn for a split-screen slot (0 for normal play). Null when not in a map / dead.
uintptr_t local_pawn(int slot);

// Subtick helpers backed by the engine's own allocator.
void* subtick_alloc(void* arena);
void repeated_add(void* field, void* element);

// CGlobalVarsBase::m_nTickCount, or -1.
int tick_count();

struct TraceOut {
    float fraction = 1.f;
    Vec3 normal{};
    Vec3 hit_pos{};
    Vec3 end_pos{};
    bool all_solid = false;
    uintptr_t hit_entity = 0;
    bool started = false;
};

// The game time in seconds (CGlobalVarsBase +0x30; the tick count / 64 when that field does not agree with it), or -1.
float cur_time();

// Turns the camera (CCSGOInput's own view angles, what the mouse moves). False when the setter was not found.
bool set_view_angles(void* input, const Vec3& angles);
// The camera's own view angles (what the mouse moves, without any punch). False when the getter or the input object was not found.
bool view_angles(Vec3& out);

bool trace_available();

// Sweep the player hull from start to end with the same filter/mask the movement code uses.
// `pawn` is the local C_CSPlayerPawn, `ms` its CCSPlayer_MovementServices.
bool trace_hull(uintptr_t pawn, uintptr_t ms, const Vec3& start, const Vec3& end, const Vec3& mins, const Vec3& maxs, TraceOut& out);

// A line traced the way a shot sees the world (the game's TraceShape, mask 0x1C3003: no player clips), `skip` left out. False when the
// trace could not be made (its signatures missing).
bool shot_trace_available();
bool trace_shot(uintptr_t skip, const Vec3& start, const Vec3& end, TraceOut& out);

} // namespace game
