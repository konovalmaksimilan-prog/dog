// Offline end-to-end test of the DLL's injection-time code against the REAL client.dll from the CS2 install.
//
// client.dll is read from disk, laid out in memory by section (a manual "load" with relocations applied - nothing in it is
// ever executed), registered as the process' client.dll, and then the DLL's own game::init() (signature scan, E8/RIP
// resolution, CCSGOInput vtable discovery) and schema::validate() (netvar offsets vs the game's class tables) run on it.
#include "core/log.hpp"
#include "core/memory.hpp"
#include "sdk/game.hpp"
#include "sdk/schema.hpp"

#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <vector>

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                                              \
    do {                                                              \
        if (cond) { ++g_pass; }                                       \
        else { ++g_fail; std::printf("  FAIL %s\n    ", #cond); std::printf(__VA_ARGS__); std::printf("\n"); } \
    } while (0)

static std::vector<unsigned char> read_file(const char* path) {
    std::vector<unsigned char> d;
    FILE* f = nullptr;
    if (fopen_s(&f, path, "rb") != 0 || !f)
        return d;
    fseek(f, 0, SEEK_END);
    d.resize(static_cast<size_t>(ftell(f)));
    fseek(f, 0, SEEK_SET);
    fread(d.data(), 1, d.size(), f);
    fclose(f);
    return d;
}

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Counter-Strike Global Offensive\\game\\csgo\\bin\\win64\\client.dll";
    std::printf("mapping %s\n", path);
    const auto file = read_file(path);
    if (file.size() < 0x1000) {
        std::printf("cannot read client.dll\n");
        return 2;
    }

    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
    const size_t image_size = nt->OptionalHeader.SizeOfImage;
    auto* image = static_cast<unsigned char*>(VirtualAlloc(nullptr, image_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!image) {
        std::printf("VirtualAlloc failed\n");
        return 2;
    }
    memcpy(image, file.data(), nt->OptionalHeader.SizeOfHeaders);

    mem::Module m;
    m.name = "client.dll";
    m.base = reinterpret_cast<uintptr_t>(image);
    m.size = image_size;
    const auto* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        const size_t raw = sec[i].SizeOfRawData;
        const size_t virt = sec[i].Misc.VirtualSize;
        if (raw)
            memcpy(image + sec[i].VirtualAddress, file.data() + sec[i].PointerToRawData, raw < virt ? raw : virt);
        char n[9] = {};
        memcpy(n, sec[i].Name, 8);
        const uintptr_t start = m.base + sec[i].VirtualAddress;
        if (!strcmp(n, ".text")) { m.text = start; m.text_size = virt; }
        if (!strcmp(n, ".rdata")) { m.rdata = start; m.rdata_size = virt; }
        if (!strcmp(n, ".data")) { m.data = start; m.data_size = virt; }
    }

    // base relocations, so absolute pointers (vtables, schema name pointers) point into OUR mapping
    const auto& reloc_dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    const intptr_t delta = static_cast<intptr_t>(m.base) - static_cast<intptr_t>(nt->OptionalHeader.ImageBase);
    size_t patched = 0;
    for (DWORD off = 0; off < reloc_dir.Size;) {
        const auto* blk = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(image + reloc_dir.VirtualAddress + off);
        if (!blk->SizeOfBlock)
            break;
        const size_t n = (blk->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / 2;
        const auto* ent = reinterpret_cast<const WORD*>(blk + 1);
        for (size_t i = 0; i < n; ++i) {
            if ((ent[i] >> 12) == IMAGE_REL_BASED_DIR64) {
                *reinterpret_cast<intptr_t*>(image + blk->VirtualAddress + (ent[i] & 0xFFF)) += delta;
                ++patched;
            }
        }
        off += blk->SizeOfBlock;
    }
    std::printf("mapped %zu MB, %zu relocations applied (delta %+lld)\n", image_size >> 20, patched, static_cast<long long>(delta));

    mem::set_module_override("client.dll", m);
    logger::init("bin/tests/image_tests_log.txt"); // not the real log: running the tests must never truncate a session log

    // ---- the DLL's own startup code against the real image -------------------------------------------------------------
    std::printf("\n[game::init]\n");
    CHECK(game::init(), "game::init() must resolve the hook target, pawn lookup and the CCSGOInput vtable");

    // the installed build's addresses (tools/verify_sigs.py derives them from the disassembly on its own; refresh both on a CS2 update)
    struct Expect { game::Sig sig; const char* name; uintptr_t rva; };
    const Expect expect[] = {
        {game::Sig::CreateMoveCmd, "CreateMoveCmd", 0xD03790},   {game::Sig::GetLocalPawn, "GetLocalPawn", 0x96B720},
        {game::Sig::SubtickStepAlloc, "SubtickStepAlloc", 0x4F82A0}, {game::Sig::RepeatedAddAlloc, "RepeatedAddAlloc", 0x1235270},
        {game::Sig::TraceHull, "TraceHull", 0x8E15D0},           {game::Sig::TraceFilterInit, "TraceFilterInit", 0x8BE590},
        {game::Sig::GlobalVars, "GlobalVars", 0x2232088},
    };
    for (const auto& e : expect) {
        const uintptr_t got = game::addr(e.sig);
        CHECK(got == m.base + e.rva, "%s resolved to +0x%llX, expected +0x%llX (independently derived by disassembly)", e.name,
              static_cast<unsigned long long>(got ? got - m.base : 0), static_cast<unsigned long long>(e.rva));
    }
    void** slot = game::cmd_stage_slot();
    CHECK(slot && reinterpret_cast<uintptr_t>(slot) == m.base + 0x1C9FA58 + 25 * 8, "hooked vtable slot at +0x%llX (expected +0x%llX)",
          static_cast<unsigned long long>(slot ? reinterpret_cast<uintptr_t>(slot) - m.base : 0), static_cast<unsigned long long>(0x1C9FA58 + 25 * 8));
    CHECK(game::trace_available(), "trace functions resolved");

    std::printf("\n[schema::validate]\n");
    const int corrected = schema::validate();
    CHECK(corrected == 0, "no generated netvar offset may differ from the game's own tables (corrected %d)", corrected);

    std::printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
    logger::shutdown();
    return g_fail ? 1 : 0;
}
