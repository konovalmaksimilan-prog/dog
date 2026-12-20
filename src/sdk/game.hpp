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

// CCSGOInput vtable slots (verified in the parent tree: [5] = CreateMove, [6] = move-crc builder, [25] = the hooked command stage).
constexpr int kVtSlotCreateMove = 5;
constexpr int kVtSlotCrc = 6;
constexpr int kVtSlotCmdStage = 25;

void** cmd_stage_slot(); // &vtable[25], null until init() succeeded
// &vtable[index] of CCSGOInput, null until init() succeeded.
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

// CGlobalVarsBase::m_nTickCount, or -1. The +0x44 slot is the one the GlobalVars signature's readers use in this tree.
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

bool trace_available();

// Sweep the player hull from start to end with the same filter/mask the movement code uses.
// `pawn` is the local C_CSPlayerPawn, `ms` its CCSPlayer_MovementServices.
bool trace_hull(uintptr_t pawn, uintptr_t ms, const Vec3& start, const Vec3& end, const Vec3& mins, const Vec3& maxs, TraceOut& out);

} // namespace game
