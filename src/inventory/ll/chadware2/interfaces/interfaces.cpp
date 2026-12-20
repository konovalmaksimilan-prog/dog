#include "interfaces.h"

#include "../../patterns.h"
#include "../utils/memory/Interface/Interface.h"
#include "../utils/memory/patternscan/patternscan.h"
#include "../utils/offsets/offsets.h"
#include "../../cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h"

#include <atomic>

bool I::Interfaces::init()
{
    const HMODULE tier0Base = GetModuleHandleA("tier0.dll");
    if (!tier0Base)
        return false;

    EngineClient = I::Get<IEngineClient>("engine2.dll", "Source2EngineToClient00");
    GameEntity = I::Get<IGameResourceService>("engine2.dll", "GameResourceServiceClientV00");
    InputSystem = I::Get<void>("inputsystem.dll", "InputSystemVersion001");
    Source2Client = I::Get<CSource2Client>("client.dll", "Source2Client002");
    FileSystem = I::Get<IFileSystem>("filesystem_stdio.dll", "VFileSystem017");
    Localize = I::Get<ILocalize>("localize.dll", "Localize_001");

    const auto inputPattern = M::FindPattern("client.dll", Patterns::InputPointer);
    if (inputPattern)
        Input = *reinterpret_cast<void**>(M::GetAbsoluteAddress(inputPattern, 0x3));
    else if (const std::uintptr_t input = Offsets::FreshClient("dwCSGOInput"))   // signature broke: offsets\offsets.json
        Input = *reinterpret_cast<void**>(input);

    ConstructUtlBuffer = reinterpret_cast<decltype(ConstructUtlBuffer)>(GetProcAddress(tier0Base, "??0CUtlBuffer@@QEAA@HHW4BufferFlags_t@0@@Z"));
    DetachUtlBufferMemory = reinterpret_cast<decltype(DetachUtlBufferMemory)>(GetProcAddress(tier0Base, "?DetachMemory@CUtlBuffer@@QEAAPEAXXZ"));
    MemAlloc = reinterpret_cast<decltype(MemAlloc)>(GetProcAddress(tier0Base, "MemAlloc_AllocFunc"));
    MemFree = reinterpret_cast<decltype(MemFree)>(GetProcAddress(tier0Base, "MemAlloc_FreeFunc"));

    return EngineClient && GameEntity && Input && InputSystem && Source2Client && FileSystem && Localize && ConstructUtlBuffer && DetachUtlBufferMemory && MemAlloc && MemFree;
}

C_CSPlayerPawn* I::GetLocalPawn()
{
    using Fn = C_CSPlayerPawn* (__fastcall*)(int);

    // Scan once. (ResolveCached retries a failed scan on every call, which is every frame here.)
    static constinit std::atomic<Fn> function{ nullptr };
    static constinit std::atomic_bool scanned{ false };

    if (!scanned.load(std::memory_order_acquire))
    {
        function.store(reinterpret_cast<Fn>(M::scan("client.dll", Patterns::GetLocalPawn)), std::memory_order_release);
        scanned.store(true, std::memory_order_release);
    }

    if (const Fn fn = function.load(std::memory_order_acquire))
        return fn(0);

    // Signature broke after a CS2 update: the pawn pointer from a fresh offsets\offsets.json.
    if (const std::uintptr_t pawn = Offsets::FreshClient("dwLocalPlayerPawn"))
        return *reinterpret_cast<C_CSPlayerPawn**>(pawn);

    return nullptr;
}
