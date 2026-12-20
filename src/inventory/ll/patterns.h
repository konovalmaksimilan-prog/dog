#pragma once

namespace Patterns
{
    inline constexpr const char* InputPointer = "48 8B 0D ? ? ? ? 8B D3 E8 ? ? ? ? ? ? ? ? F2 0F 11 45";
    inline constexpr const char* GetLocalPawn = "48 83 EC ? 83 F9 ? 75 ? 48 8B 0D ? ? ? ? 48 8D 54 24 ? ? ? ? FF 90 ? ? ? ? ? ? 48 63 C1 4C 8D 05";
    // Only its address is needed: the Source2Client vtable slot that holds it gets swapped (no code patch, so
    // Chadware can hook the same function at the same time).
    inline constexpr const char* FrameStageNotify = "48 89 5C 24 ? 48 89 6C 24 ? 57 48 83 EC ? 48 8B F9 33 ED 48 8B 89";

    // Still referenced by the entity headers shared with Chadware (unused by Unboxer, not in the checker list).
    inline constexpr const char* GetBaseEntity = "4C 8D 49 ? 81 FA";
    inline constexpr const char* AddKeyChainEntity = "44 88 44 24 ? 48 89 54 24 ? 48 89 4C 24 ? 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24";
    inline constexpr const char* SetMeshGroupMask = "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8D 99 ? ? ? ? 48 8B 71";

    // ── skin changer (equipped Lootline items on your weapons in a match) — the same signatures as Chadware ──
    inline constexpr const char* AgentSetModel = "40 53 48 83 EC ? 48 8B D9 4C 8B C2 48 8B 0D ? ? ? ? 48 8D 54 24";
    inline constexpr const char* AgentPrecache = "40 53 55 57 48 81 EC ? ? ? ? 48 8B 01 49 8B E8 48 8B FA";
    inline constexpr const char* GloveCreatePaintKit = "48 89 5C 24 ? 56 48 83 EC ? 48 8B 01 FF 50";
    inline constexpr const char* GloveSetBodyGroup = "E8 ? ? ? ? EB 0C 48 8B CF";
    inline constexpr const char* KnifeUpdateSubclass = "4C 8B DC 53 48 81 EC ? ? ? ? 48 8B 41";
    // AnimGraphRebuild(controller, mode): rebuilds an entity's AG2 animation graph (mode 2). The first-person knife
    // keeps the previous knife's graph after a knife change (inspect / reload restart, stutter) - UC recipe. Unique on
    // the 2026-10-01 build @client.dll+0x9347D0.
    inline constexpr const char* AnimGraphRebuild = "40 55 56 48 83 EC 28 4C 89 74 24 58 48 8B F1 80 FA FF 75 04 0F B6 51 18";
    inline constexpr const char* RegenerateSkins = "48 83 EC ? E8 ? ? ? ? 48 85 C0 0F 84 ? ? ? ? 48 8B 10";
    inline constexpr const char* FindHudElement = "40 53 48 83 EC ? 48 8B 05 ? ? ? ? 48 8B D9 48 85 C0 74 ? 48 89 5C 24";
    inline constexpr const char* ClearHudWeapon = "E8 ? ? ? ? 8B F8 C6 84 24";
    inline constexpr const char* BuildModernSkin = "48 85 C9 0F 84 ? ? ? ? 48 8B C4 48 89 50 10";
    inline constexpr const char* FindHudKeychainAddon = "48 89 5C 24 18 57 41 56 41 57 48 83 EC 20 49 8B F9 45 8B F0 45 33 C9 4C 8B FA 48 8B D9 E8";
    inline constexpr const char* RemoveHudKeychainAddon = "48 83 EC 28 48 85 C9 0F 84 ? ? ? ? 48 8B 51 10 8B 42 30 0F BA E0 0B 73 07 C1 E8";
    // Removes a client-side entity right away (UTIL_RemoveImmediate): what AddKeyChainEntity takes a gun's old charm
    // off with. Used to clear EVERY charm on a gun before ours goes on. Unique on the 2026-10-01 build @+0xA1B940.
    inline constexpr const char* RemoveKeychainModule = "48 83 EC 28 48 85 C9 74 ? 48 8B 51 10 8B 42 30 0F BA E0 0B 73 ? C1 E8 06";
    // ReleaseCompositeMaterials clears stale materials.
    inline constexpr const char* ReleaseCompositeMaterials = "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 56 41 57 48 83 EC 20 44 0F B6 F2 48 8B F9 E8 ? ? ? ? 45 33 FF 48 8B F0";

    inline constexpr const char* RasteriseSvg = "48 8B C4 48 89 58 ? 48 89 70 ? 48 89 78 ? 55 41 54 41 55 41 56 41 57 48 8D 68 ? 48 81 EC ? ? ? ? 4C 8B AD";

    // Panorama: run a line of JS in the main menu (the case-opening result is handed to the UI this way).
    inline constexpr const char* UiEnginePointer = "48 89 78 ? 48 89 0D ? ? ? ?";
    inline constexpr const char* RunPanoramaScript = "4C 89 4C 24 ? 4C 89 44 24 ? 48 89 54 24 ? 55 53 56 57 41 54 41 56";
    // CEconTool_Sticker's "apply" (vfunc 9, @+0x119A6F0) reading where the sticker popup's 3D preview put the sticker:
    // slot (mov eax,[rip] at +5), offset x (movss at +0x1C), offset y (+0x35), rotation (+0x4C), wear (+0x62).
    inline constexpr const char* StickerPlacement = "40 84 F6 75 ? 8B 05 ? ? ? ? 48 8B 4C 24 ? 83 49 10 04 89 41 28 48 8B 44 24 ? F3 0F 10 05 ? ? ? ? 81 48 10 80 00 00 00 F3 0F 11 40 3C 48 8B 44 24 ? F3 0F 10 0D ? ? ? ? 81 48 10 00 01 00 00 F3 0F 11 48 40 0F 57 C9 F3 0F 10 05 ? ? ? ? 48 8B 44 24 ? 83 48 10 20 F3 0F 11 40 34 F3 0F 10 05 ? ? ? ? 0F 2F C1";
    // CEconTool_Keychain's "apply" (vfunc 9, @+0x119A310): the charm popup's placement, offset x / y / z read with
    // movss xmm, [rip] at +0, +0x27, +0x40 (globals @+0x25EF510/514/518 on the 2026-10-01 build).
    inline constexpr const char* KeychainPlacement = "F3 0F 10 05 ? ? ? ? 48 8B 0D ? ? ? ? 48 81 C1 A0 00 00 00 81 48 10 80 00 00 00 F3 0F 11 40 3C 48 8B 44 24 ? F3 0F 10 0D ? ? ? ? 81 48 10 00 01 00 00 F3 0F 11 48 40 48 8B 44 24 ? F3 0F 10 05 ? ? ? ? 81 48 10 00 02 00 00 F3 0F 11 40 44";
    // CEconTool_Patch's "apply" (vfunc 9, @+0x119A460): the patch popup's slot, mov eax, [rip] at +5 (-1 = none picked).
    inline constexpr const char* PatchSlot = "48 8D 54 24 ? 8B 05 ? ? ? ? 83 49 10 04 89 41 28 48 8B 0D ? ? ? ? 48 81 C1 A0 00 00 00";
    // ── the Add items tab's 3D preview (Chadware's model preview, unique on the 2026-10-01 build) ──
    inline constexpr const char* CreatePreviewItem = "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48 B8 FF 7F FF 7F FF 7F FF 7F 48 8B FA 48 39 05 ? ? ? ? 48 8B F1 75 1A";
    inline constexpr const char* PreviewBlockCtor = "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48 8B C2 33 F6 48 83 C8 02 48 8B F9 45 84 C0 48 8B DA 48 0F 44 C2 48 89 41 08 48 8D 05 ? ? ? ? 48 89 01 33 C0 48 89 41 10 48 83 C1 18 E8 ? ? ? ? 48 89 5F 30";
    inline constexpr const char* PreviewParseFromArray = "48 89 5C 24 10 48 89 74 24 18 55 57 41 56 48 8D 6C 24 B9 48 81 EC B0 00 00 00 48 8B 05 ? ? ? ? 48 33 C4 48 89 45 37 48 8B 01 48 8B DA 48 8B F9 49 63 F0 FF 50 18";
    inline constexpr const char* PreviewBlockDtor = "48 89 5C 24 10 57 48 83 EC 20 48 8D 05 ? ? ? ? 48 8B D9 48 89 01 F6 41 08 01 74 ? 48 83 C1 08 E8 ? ? ? ? EB ? 48 8B 41 08 48 83 E0 FC 48 85 C0 75 ? 48 8D 4B 18 E8 ? ? ? ? 48 83 7B 40 00 48 8D 4B 30";
    inline constexpr const char* PreviewStickerInModelPanel = "48 85 D2 0F 84 ? ? ? ? 48 89 6C 24 18 57 48 83 EC 40 48 8B CA 48 89 5C 24 50 49 8B F9";
    inline constexpr const char* PreviewPlayerConstructor = "48 89 5C 24 10 57 48 83 EC 20 48 8B F9 E8 ? ? ? ? C7 87 ? ? 00 00 00 00 80 3F 48 8D 05 ? ? ? ? 48 89 07";
    inline constexpr const char* HudPanelPointer = "48 89 35 ? ? ? ? E8 ? ? ? ? 48 85";
    inline constexpr const char* PanoramaCreateRenderTargets = "4C 8B DC 55 57 41 55 49 8D AB 68 FD FF FF 48 81 EC 80 03 00 00 48 83 B9 98 00 00 00 00 48 8B F9 0F 85 ? ? ? ?";
    inline constexpr const char* PanoramaAcquireLayerRt = "40 53 56 48 83 EC 78 48 FF 81 A0 00 00 00 48 8D B1 D0 02 00 00 48 89 7C 24 68 48 8B F9";
    // An inventory item by id (C_EconItemView*, faux ids too) @+0x83C100: what every InventoryAPI native looks items up with.
    inline constexpr const char* ItemViewById = "40 53 48 83 EC 20 48 8B D9 48 8B 0D ? ? ? ? 48 85 C9 74 ? 48 8B D3 E8 ? ? ? ? 48 85 C0 75 ? 48 B8 00 00 00 00 00 00 00 F0";
    // Misc tab (from Chadware): CCSPlayerBase_CameraServices::GetFOV (hooked: the FOV changer) and the input button
    // registration (the bunnyhop's +jump).
    inline constexpr const char* GetFov = "40 53 48 83 EC ? 48 8B D9 E8 ? ? ? ? 48 85 C0 74 ? 48 8B C8 48 83 C4 ? 5B E9";
    // C_CSWeaponBase "should draw crosshair" @+0x82A300 (bool(weapon)): no when the weapon's VData (weapon + 0x388)
    // has m_bShowCrosshair off - snipers. Hooked: the Misc tab's crosshair on snipers.
    inline constexpr const char* ShouldDrawCrosshair = "48 89 5C 24 ? 57 48 83 EC ? 48 8B D9 E8 ? ? ? ? 48 85 C0";
    inline constexpr const char* ButtonRegistration = "45 33 C0 48 8D 15 ? ? ? ? 48 8D 0D ? ? ? ? E8 ? ? ? ? 48 8B 05 ? ? ? ? 48 8D 0D ? ? ? ? 48 89 05 ? ? ? ? 48 8D 05 ? ? ? ? 48 89 05";
    // The chat print every chat line goes through, CS2's own "found in a container" message too. @+0x11A2760:
    // (unused, const uint8_t flags[2], int playerIndex, const char* format, ...).
    inline constexpr const char* ChatPrint = "4C 89 4C 24 20 53 56 B8 ? ? ? ? E8 ? ? ? ? 48 2B E0 48 8B 0D ? ? ? ? 41 8B D8 48 8B F2";
    // Includes the ItemPreviewPanel lookup. The global's displacement starts at +7.
    inline constexpr const char* MainMenuPanelPointer = "48 83 EC 28 48 8B 05 ? ? ? ? 48 8D 15 ? ? ? ? 48 8B 48 08 48 8B 01 FF 90 78 01 00 00 48 85 C0";

    // ── case opening (all verified unique on the 2026-09-29 build, client.dll) ──
    // InventoryAPI.UseTool(toolId, itemId) — what the Unlock button calls. @+0xFFC080. Hooked: an Unboxer case never
    // reaches Valve's servers (that's the "something went wrong"); the opening is done locally instead.
    inline constexpr const char* UseTool = "48 85 D2 0F 84 ? ? ? ? 53 41 57 48 83 EC 28 49 8B D8 4C 8B F9 48 85 DB 0F 84";
    // CCSInventoryManager::GetInstance: lea rax,[manager]; ret. @+0x83A6C0.
    inline constexpr const char* InventoryManager = "48 8D 05 ? ? ? ? C3 CC CC CC CC CC CC CC CC 8B 91 ? ? ? ? B8";
    // CEconItem factory (allocates 0x48 and sets the vtables). @+0x10D5E40.
    inline constexpr const char* CreateEconItem = "48 83 EC 28 B9 48 00 00 00 E8 ? ? ? ? 48 85";
    // GCSDK::CGCClientSharedObjectCache::CreateBaseTypeCache(classId). @+0x16236D0 (prologue was 40 53, now 40 57).
    inline constexpr const char* CreateBaseTypeCache = "40 ? 48 83 EC ? 4C 8B 49 ? 44 8B D2";

    // The Game Coordinator reply handler firing PanoramaComponent_Inventory_ItemCustomizationNotification(int32, string,
    // string) for "crate_unlock" @+0xF81B51: UI engine global (+3), allocator call (+0x1F), event id (+0x2C),
    // event vtable (+0x4C), string setter call (+0x64); the dispatch is the engine's vfunc at [vtable + disp @+0x1B].
    inline constexpr const char* CrateUnlockNotify = "4C 8B 35 ? ? ? ? 44 8B 60 38 4D 85 F6 0F 84 ? ? ? ? 49 8B 06 B9 30 00 00 00 4C 8B B8 ? ? ? ? E8 ? ? ? ? 48 8B F0 48 85 C0 74 ? 0F B7 0D ? ? ? ? 48 8B D7 66 89 48 08 48 B8 00 00 00 00 FF FF FF FF 48 89 46 0C 48 8D 4E 20 48 8D 05";
    // panorama.dll CUIEngine::RunFrame (vfunc 5) @+0xB6AC0: the main thread, once a frame. The engine's event dispatch
    // (vfunc 47) calls tier0 ThreadInMainThread() and silently deletes events sent from any other thread — so the
    // case result has to be sent from here. Only its address is needed: the engine's vtable slot gets swapped.
    inline constexpr const char* UiEngineRunFrame = "48 89 5C 24 ? 48 89 6C 24 ? 56 57 41 54 41 56 41 57 48 81 EC ? ? ? ? 45 33 F6 48 8B F1 44 89 B1 ? ? ? ? 0F 31";
    // Every signature by name. offsets\patterns.txt replaces them by these names, and Settings -> Game Update checks
    // them after a CS2 update. Add new signatures here too.
    struct Entry
    {
        const char* name;
        const char* module;
        const char* pattern;
        const char* usedFor;        // what stops working when it's broken (shown in the menu)
    };

    inline constexpr Entry All[] = {
        { "FrameStageNotify",            "client.dll",         FrameStageNotify,            "everything" },
        { "UseTool",                     "client.dll",         UseTool,                     "case opening" },
        { "InventoryManager",            "client.dll",         InventoryManager,            "case opening" },
        { "CreateEconItem",              "client.dll",         CreateEconItem,              "case opening" },
        { "CreateBaseTypeCache",         "client.dll",         CreateBaseTypeCache,         "case opening" },
        { "CrateUnlockNotify",           "client.dll",         CrateUnlockNotify,           "case opening" },
        { "UiEngineRunFrame",            "panorama.dll",       UiEngineRunFrame,            "case opening" },
        { "UiEnginePointer",             "client.dll",         UiEnginePointer,             "case opening" },
        { "MainMenuPanelPointer",        "client.dll",         MainMenuPanelPointer,        "case opening" },
        { "RunPanoramaScript",           "panorama.dll",       RunPanoramaScript,           "case opening" },
        { "ChatPrint",                   "client.dll",         ChatPrint,                   "drop message in chat" },
        { "StickerPlacement",            "client.dll",         StickerPlacement,            "stickers on Lootline guns" },
        { "ItemViewById",                "client.dll",         ItemViewById,                "stickers on Lootline guns" },
        { "KeychainPlacement",           "client.dll",         KeychainPlacement,           "charms on Lootline guns" },
        { "PatchSlot",                   "client.dll",         PatchSlot,                   "patches on Lootline agents" },
        { "CreatePreviewItem",           "client.dll",         CreatePreviewItem,           "3D preview" },
        { "PreviewBlockCtor",            "client.dll",         PreviewBlockCtor,            "3D preview" },
        { "PreviewParseFromArray",       "client.dll",         PreviewParseFromArray,       "3D preview" },
        { "PreviewBlockDtor",            "client.dll",         PreviewBlockDtor,            "3D preview" },
        { "PreviewStickerInModelPanel",  "client.dll",         PreviewStickerInModelPanel,  "3D preview" },
        { "PreviewPlayerConstructor",    "client.dll",         PreviewPlayerConstructor,    "3D preview" },
        { "HudPanelPointer",             "client.dll",         HudPanelPointer,             "3D preview" },
        { "PanoramaCreateRenderTargets", "panorama.dll",       PanoramaCreateRenderTargets, "3D preview" },
        { "PanoramaAcquireLayerRt",      "panorama.dll",       PanoramaAcquireLayerRt,      "3D preview" },
        { "GetLocalPawn",                "client.dll",         GetLocalPawn,                "everything" },
        { "GetBaseEntity",               "client.dll",         GetBaseEntity,               "skins in matches" },
        { "RegenerateSkins",             "client.dll",         RegenerateSkins,             "skins in matches" },
        { "BuildModernSkin",             "client.dll",         BuildModernSkin,             "skins in matches" },
        { "ReleaseCompositeMaterials",   "client.dll",         ReleaseCompositeMaterials,   "skins in matches" },
        { "KnifeUpdateSubclass",         "client.dll",         KnifeUpdateSubclass,         "knives in matches" },
        { "AnimGraphRebuild",            "client.dll",         AnimGraphRebuild,            "knives in matches" },
        { "GloveCreatePaintKit",         "client.dll",         GloveCreatePaintKit,         "gloves in matches" },
        { "GloveSetBodyGroup",           "client.dll",         GloveSetBodyGroup,           "gloves in matches" },
        { "SetMeshGroupMask",            "client.dll",         SetMeshGroupMask,            "knives / gloves in matches" },
        { "AgentSetModel",               "client.dll",         AgentSetModel,               "knives / gloves in matches" },
        { "AgentPrecache",               "resourcesystem.dll", AgentPrecache,               "knives / gloves in matches" },
        { "AddKeyChainEntity",           "client.dll",         AddKeyChainEntity,           "charms" },
        { "FindHudKeychainAddon",        "client.dll",         FindHudKeychainAddon,        "charms" },
        { "RemoveHudKeychainAddon",      "client.dll",         RemoveHudKeychainAddon,      "charms" },
        { "RemoveKeychainModule",        "client.dll",         RemoveKeychainModule,        "charms" },
        { "FindHudElement",              "client.dll",         FindHudElement,              "HUD weapon icons" },
        { "ClearHudWeapon",              "client.dll",         ClearHudWeapon,              "HUD weapon icons" },
        { "InputPointer",                "client.dll",         InputPointer,                "menu mouse" },
        { "GetFov",                      "client.dll",         GetFov,                      "FOV changer" },
        { "ShouldDrawCrosshair",         "client.dll",         ShouldDrawCrosshair,         "crosshair on snipers" },
        { "ButtonRegistration",          "client.dll",         ButtonRegistration,          "bunnyhop" },
        { "RasteriseSvg",                "panorama.dll",       RasteriseSvg,                "menu images" },
    };
}
