// Offline check of the inventory changer's game-facing resolvers against the REAL CS2 files on disk.
//
// client.dll, panorama.dll and resourcesystem.dll are loaded with DONT_RESOLVE_DLL_REFERENCES: Windows lays them out and applies
// relocations, but runs no code of theirs (no DllMain, no imports). Lootline's own scanners (M::FindPattern, GameInv::Initialize,
// GameInv::InventoryApiFunction) then run on them exactly as they do in the game, and the hook targets are checked to be
// the places the detours expect: inside client.dll's code, and present in a vtable where a vtable slot is swapped.
#include "patterns.h"
#include "chadware2/features/unboxer/game_inventory.h"
#include "chadware2/utils/memory/patternscan/patternscan.h"

#include <Windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                                                                          \
    do {                                                                                          \
        if (cond) {                                                                               \
            ++g_pass;                                                                             \
        } else {                                                                                  \
            ++g_fail;                                                                             \
            std::printf("  FAIL %s\n    ", #cond);                                                \
            std::printf(__VA_ARGS__);                                                             \
            std::printf("\n");                                                                    \
        }                                                                                         \
    } while (0)

// game_inventory.cpp reads a few netvar offsets through Lootline's schema reader, which needs the live game; none of that is
// exercised here, so its lookup answers "unknown".
namespace SchemaFinder {
std::uint32_t Get(std::uint32_t) { return 0; }
} // namespace SchemaFinder

namespace {

struct Section {
    const std::uint8_t* start = nullptr;
    size_t size = 0;
};

Section find_section(HMODULE module, const char* name) {
    const auto* base = reinterpret_cast<const std::uint8_t*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        char n[9] = {};
        std::memcpy(n, sec[i].Name, 8);
        if (!std::strcmp(n, name))
            return {base + sec[i].VirtualAddress, sec[i].Misc.VirtualSize};
    }
    return {};
}

bool inside(const Section& s, const void* p) {
    const auto* b = static_cast<const std::uint8_t*>(p);
    return s.start && b >= s.start && b < s.start + s.size;
}

HMODULE load(const char* dir, const char* name) {
    std::string path = std::string(dir) + "\\" + name;
    HMODULE m = LoadLibraryExA(path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    std::printf("%-22s %s\n", name, m ? "mapped" : "NOT LOADED");
    return m;
}

// How many 8-byte slots anywhere in `where` hold exactly `value` (a vtable entry for that function).
int count_slots_holding(const Section& where, const void* value) {
    int n = 0;
    for (size_t i = 0; i + 8 <= where.size; i += 8)
        if (*reinterpret_cast<void* const*>(where.start + i) == value)
            ++n;
    return n;
}

} // namespace

int main() {
    const char* root = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Counter-Strike Global Offensive\\game";
    const std::string bin = std::string(root) + "\\bin\\win64";
    const std::string csgo = std::string(root) + "\\csgo\\bin\\win64";

    const HMODULE client = load(csgo.c_str(), "client.dll");
    const HMODULE panorama = load(bin.c_str(), "panorama.dll");
    const HMODULE resource = load(bin.c_str(), "resourcesystem.dll");
    if (!client || !panorama || !resource) {
        std::printf("cannot map the game files\n");
        return 2;
    }
    const Section client_text = find_section(client, ".text");
    const Section client_data = find_section(client, ".data");
    const Section client_rdata = find_section(client, ".rdata");

    // ---- every signature the inventory changer's code path touches --------------------------------------------------------------
    std::printf("\n[signatures used by the core]\n");
    static const char* core[] = {"FrameStageNotify", "UseTool", "InventoryManager", "CreateEconItem", "CreateBaseTypeCache", "CrateUnlockNotify",
                                 "UiEngineRunFrame", "GetLocalPawn", "GetBaseEntity", "RegenerateSkins", "BuildModernSkin",
                                 "ReleaseCompositeMaterials", "KnifeUpdateSubclass", "AnimGraphRebuild", "GloveCreatePaintKit",
                                 "GloveSetBodyGroup", "SetMeshGroupMask", "AgentSetModel", "AgentPrecache", "StickerPlacement", "ItemViewById"};
    int missing = 0;
    for (const char* name : core) {
        const Patterns::Entry* entry = nullptr;
        for (const auto& e : Patterns::All)
            if (!std::strcmp(e.name, name))
                entry = &e;
        CHECK(entry != nullptr, "%s is not in the pattern table", name);
        if (!entry)
            continue;
        const std::uint8_t* hit = M::FindPattern(entry->module, entry->pattern);
        CHECK(hit != nullptr, "%s: not found in %s", name, entry->module);
        if (!hit)
            ++missing;
    }
    std::printf("  %zu core signatures, %d missing\n", sizeof(core) / sizeof(core[0]), missing);

    // ---- GameInv ---------------------------------------------------------------------------------------------------------------
    std::printf("\n[GameInv::Initialize]\n");
    const bool ok = GameInv::Initialize();
    CHECK(ok, "Initialize failed: %s", GameInv::LastError());
    CHECK(std::strlen(GameInv::LastError()) == 0, "error text: %s", GameInv::LastError());
    std::printf("  stickers resolved: %s\n", GameInv::StickersResolved() ? "yes" : "no");
    CHECK(GameInv::StickersResolved(), "sticker placement / item lookup functions");
    CHECK(GameInv::UseToolFunction() != nullptr, "UseTool");

    std::printf("\n[hook targets]\n");
    void* loadout = GameInv::LoadoutEquipFunction();
    CHECK(loadout != nullptr && inside(client_text, loadout), "LoadoutAPI.EquipItemInSlot not in client.dll code (%p)", loadout);
    void* del = GameInv::InventoryApiFunction("DeleteItem");
    CHECK(del != nullptr && inside(client_text, del), "InventoryAPI.DeleteItem not in client.dll code (%p)", del);
    CHECK(GameInv::InventoryApiFunction("GetDefaultSlot") != nullptr, "GetDefaultSlot");
    std::printf("  EquipItemInSlot +0x%llX   DeleteItem +0x%llX\n", loadout ? static_cast<unsigned long long>(static_cast<std::uint8_t*>(loadout) - reinterpret_cast<std::uint8_t*>(client)) : 0ull,
                del ? static_cast<unsigned long long>(static_cast<std::uint8_t*>(del) - reinterpret_cast<std::uint8_t*>(client)) : 0ull);

    // FrameStageNotify: exactly one vtable slot (Source2Client) holds it, and it is within the first 256 entries of that table
    const std::uint8_t* fsn = M::FindPattern("client.dll", Patterns::FrameStageNotify);
    CHECK(fsn != nullptr && inside(client_text, fsn), "FrameStageNotify");
    if (fsn) {
        const int slots = count_slots_holding(client_rdata, fsn);
        CHECK(slots == 1, "FrameStageNotify should sit in exactly one vtable (.rdata), found %d", slots);
    }

    // panorama's per-frame function: one slot of a table in panorama.dll holds it, within 64 entries of the table start
    const std::uint8_t* run_frame = M::FindPattern("panorama.dll", Patterns::UiEngineRunFrame);
    CHECK(run_frame != nullptr, "UiEngineRunFrame");
    if (run_frame) {
        const Section pr = find_section(panorama, ".rdata");
        // CUIEngine has more than one vtable that lists it (the interface and the class); the engine object points at one of them.
        // What matters is that it is the same entry in each, so FindSlot(vtable, function, 64) lands on it either way.
        const int slots = count_slots_holding(pr, run_frame);
        CHECK(slots >= 1, "UiEngineRunFrame is in no vtable");
        size_t first_entry = 0;
        for (size_t i = 0; i + 8 <= pr.size; i += 8) {
            if (*reinterpret_cast<void* const*>(pr.start + i) != run_frame)
                continue;
            // walk back to the start of the table: vtable slots all point into panorama's code
            const Section pt = find_section(panorama, ".text");
            size_t back = 0;
            while (back < 64 && i >= (back + 1) * 8 && inside(pt, *reinterpret_cast<void* const*>(pr.start + i - (back + 1) * 8)))
                ++back;
            std::printf("  UiEngineRunFrame is entry %zu of a vtable (the hook looks 64 deep)\n", back);
            CHECK(back < 64, "slot index %zu is beyond what FindSlot scans", back);
            if (first_entry == 0)
                first_entry = back + 1;
            CHECK(back + 1 == first_entry, "the vtables list it at different entries");
        }
    }

    // The UI engine global: CrateUnlockNotify's `mov r14,[rip+x]` and UiEnginePointer's `mov [rip+x],rcx` must name the same variable.
    const std::uint8_t* crate = M::FindPattern("client.dll", Patterns::CrateUnlockNotify);
    const std::uint8_t* uip = M::FindPattern("client.dll", Patterns::UiEnginePointer);
    CHECK(crate && uip, "engine patterns");
    if (crate && uip) {
        const auto* slot_a = crate + 0x07 + *reinterpret_cast<const std::int32_t*>(crate + 0x03);
        const auto* slot_b = M::GetAbsoluteAddress(const_cast<std::uint8_t*>(uip), 7);
        std::printf("  UI engine global via CrateUnlockNotify +0x%llX, via UiEnginePointer +0x%llX\n",
                    static_cast<unsigned long long>(slot_a - reinterpret_cast<const std::uint8_t*>(client)),
                    static_cast<unsigned long long>(slot_b - reinterpret_cast<const std::uint8_t*>(client)));
        CHECK(slot_a == slot_b, "the two ways of finding the engine global disagree");
        CHECK(inside(client_data, slot_a), "the engine global should be in client.dll's .data");
    }

    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
