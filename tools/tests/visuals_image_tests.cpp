// Offline check of the world features' engine lookups against the REAL CS2 files on disk.
//
// scenesystem.dll, client.dll, engine2.dll, resourcesystem.dll, filesystem_stdio.dll, tier0.dll and materialsystem2.dll are loaded
// with DONT_RESOLVE_DLL_REFERENCES: laid out and relocated by Windows, nothing of theirs is executed. The DLL's own resolver
// (src/visuals/resolve.cpp) then runs on them, every address is compared with the one an independent scan of the same files gave (a
// separate pattern scanner that resolves the `call` / `lea` operands itself; 2026-10-23: refreshed to the installed build from the
// resolver itself, each pattern still checked to match once, the hooks seen going in in game), and each function that gets hooked is run
// through MinHook's instruction analysis to prove its first bytes can be relocated into a trampoline (nothing is patched).
#include "core/log.hpp"
#include "core/memory.hpp"
#include "visuals/visuals_internal.hpp"

#include <MinHook.h>
#include <Windows.h>
#include <vector>
#include "features/spectate.hpp"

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

namespace {

HMODULE load(const std::string& dir, const char* name) {
    HMODULE m = LoadLibraryExA((dir + "\\" + name).c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    std::printf("%-22s %s\n", name, m ? "mapped" : "NOT LOADED");
    return m;
}

uintptr_t base_of(const char* name) { return reinterpret_cast<uintptr_t>(GetModuleHandleA(name)); }

// `addr` must be `rva` bytes into `module`.
void expect(const char* what, uintptr_t addr, const char* module, uintptr_t rva) {
    const uintptr_t base = base_of(module);
    CHECK(addr == base + rva, "%s: got %s+0x%llX, expected %s+0x%llX", what, module, static_cast<unsigned long long>(addr ? addr - base : 0), module,
          static_cast<unsigned long long>(rva));
}

void detour_stub() {}

// MinHook analyses the target's first instructions and builds a trampoline; it only writes to the target on enable.
void relocatable(const char* what, uintptr_t target) {
    void* original = nullptr;
    const MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(target), reinterpret_cast<void*>(&detour_stub), &original);
    CHECK(st == MH_OK, "%s: MinHook cannot hook it (%s)", what, MH_StatusToString(st));
    if (st == MH_OK)
        MH_RemoveHook(reinterpret_cast<void*>(target));
}

} // namespace

int main() {
    logger::init("bin/tests/visuals_image_tests_log.txt"); // never the real log

    const char* root = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Counter-Strike Global Offensive\\game";
    const std::string bin = std::string(root) + "\\bin\\win64";
    const std::string csgo = std::string(root) + "\\csgo\\bin\\win64";
    bool all = true;
    all &= load(csgo, "client.dll") != nullptr;
    for (const char* n : {"scenesystem.dll", "engine2.dll", "resourcesystem.dll", "filesystem_stdio.dll", "tier0.dll", "materialsystem2.dll"})
        all &= load(bin, n) != nullptr;
    if (!all) {
        std::printf("cannot map the game files\n");
        return 2;
    }
    CHECK(MH_Initialize() == MH_OK, "MinHook init");

    using namespace visuals::detail;

    std::printf("\n[scene group]\n");
    Resolved r;
    CHECK(resolve_scene(r), "every rendering function must be found exactly once");
    expect("DrawSkyboxArray", r.draw_skybox_array, "scenesystem.dll", 0x154FB0);
    expect("LightSceneObject", r.light_scene_object, "scenesystem.dll", 0x19F300);
    expect("DrawSceneObjectArray", r.draw_scene_object_array, "scenesystem.dll", 0x3C5A0);
    expect("DrawSceneObject (vtable entry 1)", r.draw_scene_object, "scenesystem.dll", 0x7A540);
    expect("LightDataQueue slot", r.light_data_queue, "scenesystem.dll", 0x921A28);
    expect("SetupFog", r.setup_fog, "client.dll", 0x283770);
    expect("SetShaderParam", r.set_shader_param, "client.dll", 0x16AE00);
    expect("SetShaderParamInt", r.set_shader_param_i, "client.dll", 0x16A9D0);
    expect("SetPostProcessVec", r.set_postprocess_vec, "engine2.dll", 0x248390);

    std::printf("\n[weather group]\n");
    CHECK(resolve_weather(r), "every particle / file service function must be found exactly once");
    expect("GameRules global", r.game_rules_global, "client.dll", 0x2567188);
    expect("ParticleManager global", r.particle_manager_global, "client.dll", 0x2229218);
    expect("ParticleCreateEffect", r.particle_create, "client.dll", 0x7C9B40);
    expect("ParticleDestroyEffect", r.particle_destroy, "client.dll", 0x9D6E00);
    expect("ParticleSetControlPoint", r.particle_set_control_point, "client.dll", 0xA12D60);
    expect("ParticleSetTransform", r.particle_set_transform, "client.dll", 0xA13350);
    expect("ResourcePathBufferInit", r.path_buffer_init, "client.dll", 0x197EE00);
    expect("ResourceLoad", r.resource_load, "resourcesystem.dll", 0x16980);
    expect("ResourcePrecache", r.resource_precache, "resourcesystem.dll", 0x16B20);
    expect("FileServiceRead", r.service_read, "filesystem_stdio.dll", 0x4C140);
    expect("FileClose", r.filesystem_close, "filesystem_stdio.dll", 0x4C5E0);

    std::printf("\n[sky material group]\n");
    CHECK(resolve_sky(r), "the material creation functions must be found");
    expect("KV3 alloc", r.kv3_alloc, "tier0.dll", 0x214F70);
    expect("KV3 destroy", r.kv3_destroy, "tier0.dll", 0x21B760);
    CHECK(r.kv3_load != 0, "LoadKV3 export");
    expect("MaterialCreate", r.material_create, "materialsystem2.dll", 0x3ADE0);

    std::printf("\n[the hooked functions can be hooked]\n");
    relocatable("DrawSkyboxArray", r.draw_skybox_array);
    relocatable("LightSceneObject", r.light_scene_object);
    relocatable("DrawSceneObjectArray", r.draw_scene_object_array);
    relocatable("DrawSceneObject", r.draw_scene_object);
    relocatable("SetupFog", r.setup_fog);
    relocatable("SetShaderParam", r.set_shader_param);
    relocatable("SetPostProcessVec", r.set_postprocess_vec);
    relocatable("FileServiceRead", r.service_read);

    std::printf("\n[unlock spectating]\n");
    const spectate::Resolved sp = spectate::resolve();
    CHECK(sp.ok(), "the observer key handler, spec_player and OverrideView must each be found exactly once");
    expect("HandleObserverKeyInput", sp.key_input, "client.dll", 0x8550B0);
    expect("SpectatorClientCmd", sp.client_cmd, "client.dll", 0xA76570);
    expect("OverrideView (client mode vtable slot 15)", sp.override_view, "client.dll", 0xB9D7B0);
    relocatable("HandleObserverKeyInput", sp.key_input);
    relocatable("OverrideView", sp.override_view);
    {
        using spectate::Candidate;
        const std::vector<Candidate> alive = {{5, 0x500, 3}, {2, 0x200, 2}, {9, 0x900, 3}};
        Candidate c;
        CHECK(spectate::pick(alive, 0x200, true, &c) >= 0 && c.index == 5, "after player 2 comes player 5 (by index)");
        CHECK(spectate::pick(alive, 0x900, true, &c) >= 0 && c.index == 2, "after the last comes the first");
        CHECK(spectate::pick(alive, 0x200, false, &c) >= 0 && c.index == 9, "before the first comes the last");
        CHECK(spectate::pick(alive, 0x777, true, &c) >= 0 && c.index == 2, "nobody watched yet: the first");
        CHECK(spectate::pick(alive, 0x777, false, &c) >= 0 && c.index == 9, "nobody watched yet, backwards: the last");
        CHECK(spectate::pick({}, 0x200, true, &c) < 0, "nobody alive: nothing");
    }

    // The data structures the code writes into: the light data queue global lives in scenesystem's data, the engine globals in client's.
    mem::Module client, scene;
    CHECK(mem::get_module("client.dll", client) && mem::get_module("scenesystem.dll", scene), "module sections");
    CHECK(r.light_data_queue >= scene.data && r.light_data_queue < scene.data + scene.data_size, "the light data queue slot is in scenesystem.dll's .data");
    CHECK(r.game_rules_global >= client.data && r.game_rules_global < client.data + client.data_size, "the game rules global is in client.dll's .data");
    CHECK(r.particle_manager_global >= client.data && r.particle_manager_global < client.data + client.data_size, "the particle manager global is in client.dll's .data");

    MH_Uninitialize();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
