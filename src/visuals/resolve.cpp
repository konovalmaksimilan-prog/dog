// Finds the engine functions the world features hook or call. Every signature must match exactly once in its module; a group
// that cannot be completed is reported and its features stay off (the rest of the DLL is not affected).
//
// All of these were checked against CS2 1.41.8.9 (tools\tests\build_visuals_image_tests.bat runs this code on the real files).
#include "visuals_internal.hpp"

#include "../core/log.hpp"
#include "../core/memory.hpp"

#include <Windows.h>

namespace visuals::detail {

Resolved g_res;

uintptr_t scan(const char* module, const char* pattern, const char* what) {
    mem::Module m;
    if (!mem::get_module(module, m)) {
        LOGW("visuals: %s: %s is not loaded", what, module);
        return 0;
    }
    size_t count = 0;
    const uintptr_t at = mem::find_pattern(m, pattern, &count);
    if (!at || count != 1) {
        LOGW("visuals: %s: signature %s", what, at ? "is not unique" : "not found");
        return 0;
    }
    return at;
}

uintptr_t call_target(uintptr_t at) { return at ? mem::rel32(at + 1) : 0; }

namespace {

uintptr_t direct(const char* module, const char* pattern, const char* what) { return scan(module, pattern, what); }

// `lea reg, [rip+x]` / `mov reg, [rip+x]` whose 4-byte displacement starts `disp` bytes into the match: the address it names.
uintptr_t rip_target(const char* module, const char* pattern, int disp, const char* what) {
    const uintptr_t at = scan(module, pattern, what);
    return at ? mem::rel32(at + static_cast<uintptr_t>(disp)) : 0;
}

uintptr_t via_call(const char* module, const char* pattern, int call_offset, const char* what) {
    const uintptr_t at = scan(module, pattern, what);
    return at ? call_target(at + static_cast<uintptr_t>(call_offset)) : 0;
}

bool all(std::initializer_list<uintptr_t> values) {
    for (const uintptr_t v : values)
        if (!v)
            return false;
    return true;
}

} // namespace

bool resolve_scene(Resolved& r) {
    r.draw_skybox_array = direct("scenesystem.dll", "45 85 C9 0F 8E ? ? ? ? 4C 8B DC", "DrawSkyboxArray");
    r.light_scene_object = via_call("scenesystem.dll", "E8 ? ? ? ? 44 0F 28 5C 24 60", 0, "LightSceneObject");
    r.draw_scene_object_array = direct("scenesystem.dll",
                                       "48 8B C4 48 89 50 ? 48 89 48 ? 55 53 56 57 41 54 41 55 41 56 41 57 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 0F 29 70",
                                       "DrawSceneObjectArray");

    // DrawSceneObject is the second entry of the vtable that `lea rax, [rip+x]` names.
    if (const uintptr_t vtable = rip_target("scenesystem.dll", "48 8D 05 ? ? ? ? 48 89 07 48 8B 7C 24 48", 3, "DrawSceneObject"))
        r.draw_scene_object = mem::read_or<uintptr_t>(vtable + 8);

    // The light data queue: the pointer sits 8 bytes after the global the instruction loads.
    if (const uintptr_t global = rip_target("scenesystem.dll", "48 8B 05 ? ? ? ? 48 C1 E1 04", 3, "LightDataQueue"))
        r.light_data_queue = global + 8;

    r.setup_fog = direct("client.dll", "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 48 89 4C 24 ? 57 41 54 41 55 41 56 41 57 48 83 EC 20 48 63 02", "SetupFog");
    r.set_shader_param = via_call("client.dll", "BA 7E 99 0D EB 48 8B CB 66 0F 7F 45 F0 E8 ? ? ? ? F3 0F 10 4D D0", 13, "SetShaderParam");
    r.set_shader_param_i = direct("client.dll", "48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC 20 66 0F 6E CA 41 8B F0", "SetShaderParamInt");
    r.set_postprocess_vec = via_call("engine2.dll", "E8 ? ? ? ? 44 0F 28 94 24", 0, "SetPostProcessVec");

    return all({r.draw_skybox_array, r.light_scene_object, r.draw_scene_object_array, r.draw_scene_object, r.light_data_queue, r.setup_fog,
                r.set_shader_param, r.set_shader_param_i, r.set_postprocess_vec});
}

bool resolve_weather(Resolved& r) {
    r.game_rules_global = rip_target("client.dll", "48 8B 0D ? ? ? ? 4C 89 70 10", 3, "GameRules");
    r.particle_manager_global = rip_target("client.dll", "48 8B 35 ? ? ? ? 44 89 6C 24 ?", 3, "ParticleManager");
    r.particle_create = direct("client.dll", "4C 8B DC 53 48 81 EC ? ? ? ? F2 0F 10 05", "ParticleCreateEffect");
    r.particle_destroy = direct("client.dll", "83 FA FF 0F 84 ? ? ? ? 41 54", "ParticleDestroyEffect");
    r.particle_set_control_point = direct("client.dll", "48 83 EC 58 F3 41 0F 10 51 04 F3 41 0F 10 09 F3 41 0F 10 59 08", "ParticleSetControlPoint");
    r.particle_set_transform = direct("client.dll", "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC 40 48 8B F9 49 8B E9", "ParticleSetTransform");
    r.path_buffer_init = direct("client.dll", "48 89 5C 24 ? 57 48 83 EC ? 8B 41 ? 48 8D 79", "ResourcePathBufferInit");
    r.resource_load = direct("resourcesystem.dll", "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B 01", "ResourceLoad");
    r.resource_precache = direct("resourcesystem.dll", "40 53 55 57 48 81 EC 80 00 00 00", "ResourcePrecache");

    // The file service's read function is the first entry of the vtable that `lea rax, [rip+x]` names.
    if (const uintptr_t vtable = rip_target("filesystem_stdio.dll", "00 48 89 07 48 8D 05 ? ? ? ? 48 89 87 E0 00 00 00", 7, "FileServiceRead"))
        r.service_read = mem::read_or<uintptr_t>(vtable);
    r.filesystem_close = via_call("filesystem_stdio.dll", "E8 ? ? ? ? FF D3 4C 8D 5C 24 60 49 8B 5B 40", 0, "FileClose");

    return all({r.game_rules_global, r.particle_manager_global, r.particle_create, r.particle_destroy, r.particle_set_control_point, r.particle_set_transform,
                r.path_buffer_init, r.resource_load, r.resource_precache, r.service_read, r.filesystem_close});
}

bool resolve_material_functions(Resolved& r) {
    if (!r.kv3_alloc)
        r.kv3_alloc = direct("tier0.dll", "40 53 48 83 EC 30 80 FA 06 0F B6 C2 41 B9 16", "KV3 alloc");
    if (!r.kv3_destroy)
        r.kv3_destroy = direct("tier0.dll", "40 57 41 57 48 83 EC 38 4C 8B 01 44 8B FA 49 8B C0 48 8B F9 48 C1 E8 02", "KV3 destroy");
    if (!r.kv3_load) {
        if (HMODULE tier0 = GetModuleHandleA("tier0.dll"))
            r.kv3_load = reinterpret_cast<uintptr_t>(GetProcAddress(tier0, "?LoadKV3@@YA_NPEAVKeyValues3@@PEAVCUtlString@@PEBDAEBUKV3ID_t@@2I@Z"));
        if (!r.kv3_load)
            LOGW("visuals: LoadKV3 export not found");
    }
    if (!r.material_create)
        r.material_create = direct("materialsystem2.dll",
                                   "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 81 EC ? ? ? ? 48 8B 05 ? ? ? ? 48 8B F2", "MaterialCreate");
    return all({r.kv3_alloc, r.kv3_destroy, r.kv3_load, r.material_create});
}

bool resolve_sky(Resolved& r) {
    resolve_material_functions(r);
    // the resource functions the texture preload goes through are shared with the weather group
    if (!r.path_buffer_init)
        r.path_buffer_init = direct("client.dll", "48 89 5C 24 ? 57 48 83 EC ? 8B 41 ? 48 8D 79", "ResourcePathBufferInit");
    if (!r.resource_precache)
        r.resource_precache = direct("resourcesystem.dll", "40 53 55 57 48 81 EC 80 00 00 00", "ResourcePrecache");
    return all({r.kv3_alloc, r.kv3_destroy, r.kv3_load, r.material_create, r.path_buffer_init, r.resource_precache});
}

void path_buffer_reset(PathBuffer& b) {
    memset(&b, 0, sizeof(b));
    b.b = 0xC00000C8u;
}

} // namespace visuals::detail
