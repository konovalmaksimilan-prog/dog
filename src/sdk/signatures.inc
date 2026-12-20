// Signatures the DLL still resolves. Parsed by src/sdk/game.cpp and tools/verify_sigs.py.
//
//   SIG(Name, "module.dll", "IDA pattern", MODE, offset)
//
//   MODE  DIRECT : result = address of the match (+ offset)
//         CALL   : an E8 rel32 sits at match+offset, result = its call target
//         RIP    : a rip-relative disp32 sits at match+offset, result = the address it points at
//
// Kept from the parent tree (CS2 client.dll 1.41.8.9, rechecked 1.41.9.0 on 2026-10-08). Patterns were not
// re-scanned in this cut: they are the same bytes the parent used for the command hook, the local pawn, subtick
// allocation and the movement hull trace. Anything the removed features resolved (view matrix, entity list, aim
// spread, shot trace, camera) is gone.
//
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
