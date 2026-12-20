#pragma once
// The game's entity system, read straight from memory (SEH-guarded reads, no engine calls, so any thread may use it): an entity by
// slot or handle, its names, and who the local player is (alive, dead or spectating). Used by unlock spectating, the camera options,
// the scope overlay, the watermark and the spectator list.
#include <cstddef>
#include <cstdint>

namespace ents {

// The entity system (what the EntityList signature's global holds), or 0 outside a match.
uintptr_t entity_system();
// The entity in slot `index` of the entity system, or 0.
uintptr_t entity_at(uintptr_t entity_system, int index);
// The entity a handle refers to (checked against the slot's own handle), or 0.
uintptr_t entity_from_handle(uintptr_t entity_system, uint32_t handle);
// Every live entity (all 64 chunks of 512 slots; empty chunks skipped).
void for_each(uintptr_t entity_system, void (*visit)(uintptr_t entity, void* user), void* user);
// The address of the entity's designer name string (the same for every entity of a kind), or 0.
uintptr_t designer_name_ptr(uintptr_t entity);
// The entity's designer name ("weapon_ak47", "cs_player_controller"...), false when unreadable.
bool designer_name(uintptr_t entity, char* out, size_t cap);
// The entity's schema class name ("C_CSPlayerPawn"...): identity -> entity class -> class info -> name.
bool schema_class_name(uintptr_t entity, char* out, size_t cap);
// True for a player pawn: schema class C_CSPlayerPawn or designer name "player".
bool is_player_pawn(uintptr_t entity);
// A NUL-terminated string in game memory (read in small steps, so one ending just before an unmapped page still reads).
bool read_text(uintptr_t addr, char* out, size_t cap);

// The pawn `observer_pawn` is spectating (its observer services' target), or 0.
uintptr_t observer_target(uintptr_t entity_system, uintptr_t observer_pawn);

// The local player as the entity system sees it, alive or dead (the controller flagged as the local one).
struct Local {
    uintptr_t controller = 0;
    uintptr_t pawn = 0;   // your pawn while you live, else 0
    uintptr_t viewed = 0; // the pawn whose view you have: yours, or the one you spectate (0 in a free camera)
    int team = 0;         // the viewed pawn's team, else your controller's
};
Local find_local(uintptr_t entity_system);

} // namespace ents
