// Single source of truth for every code signature the DLL needs.
// Parsed by BOTH src/sdk/game.cpp (X-macro) and tools/verify_sigs.py, so what you verify is what ships.
//
//   SIG(Name, "module.dll", "IDA pattern", MODE, offset)
//
//   MODE  DIRECT : result = address of the match (+ offset)
//         CALL   : an E8 rel32 sits at match+offset, result = its call target
//         RIP    : a rip-relative disp32 sits at match+offset, result = the address it points at
//
// Keep patterns unique: the scanner refuses a signature that matches more than once.
// All entries below were verified (exactly 1 match) against client.dll of CS2 patch 1.41.8.9 and again 1.41.9.0 (2026-10-08).

// CCSGOInput vtable[25]: (CCSGOInput*, int slot, CUserCmd* cmd). Called at the end of CreateMove (vtable[5])
// with the freshly built command, BEFORE nButtons is copied into buttons_pb. This is our hook point.
SIG(CreateMoveCmd,     "client.dll", "48 8B C4 4C 89 40 ? 48 89 48 ? 55 53 57", DIRECT, 0)

// CBasePlayerController[slot]->m_hPawn -> entity list. Returns the local C_CSPlayerPawn* (or null).
SIG(GetLocalPawn,      "client.dll", "48 83 EC ? 83 F9 ? 75 ? 48 8B 0D ? ? ? ? 48 8D 54 24 ? ? ? ? FF 90 ? ? ? ? ? ? 48 63 C1 4C 8D 05", DIRECT, 0)

// Arena-allocates + constructs a CSubtickMoveStep (0x38 bytes). Arg: arena*.
SIG(SubtickStepAlloc,  "client.dll", "48 8B 54 CA 08 8D 41 01 89 47 08 EB 16 48 8B 0F E8 ? ? ? ? 48 8B D0 48 8B CF", CALL, 16)

// google::protobuf RepeatedPtrField<T>::AddAllocated(field*, element*)
SIG(RepeatedAddAlloc,  "client.dll", "E8 ? ? ? ? 4C 8B D0 45 8B 4A 10", CALL, 0)

// CCSPlayer_MovementServices hull trace: (ms+0x7B0, result*, start*, end*, bbox*, filter*)
SIG(TraceHull,         "client.dll", "48 89 74 24 18 55 57 41 54 41 55 41 56 48 8D AC 24 ? ? ? ? 48 81 EC A0 01 00 00 4C 8B B5", DIRECT, 0)

// CTraceFilterPlayerMovementCS init: (filter*, entity*, interacts_with_mask, collision_group)
SIG(TraceFilterInit,   "client.dll", "00 00 41 B8 00 01 00 00 E8 ? ? ? ? 4C 39 7F 38", CALL, 8)

// CGlobalVarsBase** (tick count lives at +0x44)
SIG(GlobalVars,        "client.dll", "48 8B 05 ? ? ? ? 44 8B 40 44", RIP, 3)

// ---- the camera (velocity reference; verified unique on the installed client.dll, 2026-10-13) ----------------------------------------
// CCSGOInput view angles setter: (CCSGOInput*, int slot, const QAngle*). Slot 0 writes CCSGOInput+0x688 (or the current entry of its
// angle history); the edge bug's "lock camera" holds the camera with it.
SIG(SetViewAngles,     "client.dll", "85 D2 75 ? 48 63 81", DIRECT, 0)

// ---- the entity system (unlock spectating, the camera options, the scope overlay, the watermark, the spectator list) --------------------
// CGameEntitySystem** : chunk table at [*global + 0x10 + 8*chunk], 112-byte identities inside a chunk (entity pointer first).
SIG(EntityList,        "client.dll", "48 8B 0D ? ? ? ? 8B FB C1 EB 0E", RIP, 3)

// ---- bomb, radar, view punch (velocity reference; verified unique on the installed client.dll 1.41.9.1, 2026-10-15) --------------------
// The 4x4 world-to-screen matrix (row major; the last row gives the depth along the camera's forward).
SIG(ViewMatrix,        "client.dll", "48 8D 0D ? ? ? ? 48 C1 E0 06", RIP, 3)
// The game's list of planted bombs: the global holds the first C_PlantedC4, each links the next at +0x1280 (client.dll's own walk of it
// is at +0xCB36F0 on 1.41.9.1).
SIG(PlantedC4,         "client.dll", "48 8B 1D ? ? ? ? 48 8B D3 4C 8B 81", RIP, 3)
// The CCSGOInput object itself (lea rcx, [global]).
SIG(CSGOInput,         "client.dll", "84 C0 74 0C 48 8D 0D ? ? ? ? E8", RIP, 7)
// CCSGOInput view angles getter: (CCSGOInput*, int slot) -> QAngle*. Slot 0: the current entry of the angle history (+0xB58, 0x440
// apart, +0x430 in it) or +0x688; reads only.
SIG(GetViewAngles,     "client.dll", "8B 0D ? ? ? ? 8B D3 E8 ? ? ? ? F2 0F 10 00", CALL, 8)

// ---- the aim tab (features/aim.hpp; celerity's patterns, verified unique on the installed client.dll, 2026-10-19) ---------------------
// The spread seed of a shot: (unused, const QAngle* angles, int tick) -> uint32 (a hash of the quantised pitch / yaw and the tick).
SIG(SpreadSeed,        "client.dll", "48 89 5C 24 ? 57 48 81 EC ? ? ? ? ? ? ? ? 48 8D 8C 24", DIRECT, 0)
// The spread a seed draws: (int16 item definition, int bullets, int mode, uint32 seed + 1, float inaccuracy, float spread, float recoil
// index, float* x, float* y).
SIG(CalcSpread,        "client.dll", "48 8B C4 48 89 58 18 48 89 68 20 89 50 10", DIRECT, 0)
// C_CSWeaponBase::GetInaccuracy: (weapon, float*, float*) -> float.
SIG(GetInaccuracy,     "client.dll", "48 89 5C 24 ? 55 56 57 48 81 EC ? ? ? ? 44 0F 29 84 24", DIRECT, 0)
// The aim punch the shot adds to the view: (pawn, QAngle* out, bool) -> out (via m_pAimPunchServices; the game's own shot code calls it).
SIG(AimPunch,          "client.dll", "E8 ? ? ? ? 4C 8B C0 48 8D 55 ? 48 8B CB E8 ? ? ? ? 48 8D 0D", CALL, 0)

// ---- the shot's line of sight (velocity reference's game trace; verified unique on the installed client.dll, 2026-10-21) ------------
// CGameTraceManager::TraceShape: (manager, Ray_t*, const Vec3* start, const Vec3* end, CTraceFilter*, CGameTrace* out) -> bool.
SIG(TraceShape,        "client.dll", "48 89 54 24 ? 48 89 4C 24 ? 55 53 56 57 41 54 41 56 41 57 48 8D AC 24 ? ? ? ? B8", DIRECT, 0)
// CTraceFilter init: (filter*, skip entity, uint64 mask, uint8 layer, int type).
SIG(TraceFilterShot,   "client.dll", "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 0F B6 41 ? 33 FF 24", DIRECT, 0)
// CGameTraceManager** (the manager is read through it).
SIG(GameTraceManager,  "client.dll", "48 8B 0D ? ? ? ? ? ? ? ? 48 03 F6", RIP, 3)
