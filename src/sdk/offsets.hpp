#pragma once
// Netvar offsets. The defaults come from tools/gen_offsets.py (client_dll.json); schema::validate() cross-checks them
// against the game's own schema tables at startup and overrides them if the build differs.
#include "offsets_generated.hpp"

namespace off {
#define X(cls, field, def) inline int cls##_##field = def;
SCHEMA_FIELDS(X)
#undef X

// Not netvars: internal offsets verified from the engine's own call sites.
constexpr uintptr_t kMovementTraceContext = 0x7B0; // CCSPlayer_MovementServices + this = trace cache context
} // namespace off
