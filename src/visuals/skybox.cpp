// Custom sky texture: the list of skyboxes the menu offers and the material that draws one of them.
//
// A sky is drawn with a material the map names. To show another texture, a material is made at run time from a few lines of
// KeyValues3 text ("sky.vfx" with the texture as its sky texture) after the texture itself was loaded through the resource
// system; the sky draw hook then swaps this material in for the duration of the draw call and puts the map's own back.
#include "visuals.hpp"
#include "visuals_internal.hpp"

#include "../config.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace visuals {
namespace {

struct Builtin {
    const char* name;
    const char* path;
};

// Every one of these textures is in CS2 1.41.8.9's pak01 (checked against the archive index).
constexpr Builtin kBuiltin[] = {
    {"Map default", ""},
    {"Vertigo", "materials/skybox/sky_de_vertigo_exr_c70a3937.vtex"},
    {"Mirage", "materials/skybox/sky_de_mirage_exr_71e5f2a1.vtex"},
    {"Dust 2", "materials/skybox/sky_de_dust2_exr_908a35ba.vtex"},
    {"Nuke", "materials/skybox/sky_de_nuke_exr_f04e84b2.vtex"},
    {"Anubis", "materials/skybox/sky_de_annubis_exr_2c5e0b53.vtex"},
    {"Overpass", "materials/skybox/sky_de_overpass_01_exr_f8534391.vtex"},
    {"Train", "materials/skybox/sky_de_train03_exr_4fdb8a38.vtex"},
    {"Aztec", "materials/skybox/sky_hr_aztec_02_exr_f84f8de9.vtex"},
    {"Italy", "materials/skybox/cs_italy_s2_skybox_sunset_2_exr_e56cedf6.vtex"},
    {"Office", "materials/skybox/sky_cs_office_45_0_exr_d0152542.vtex"},
    {"Cloudy", "materials/skybox/sky_csgo_cloudy01_cube_pfm_f9a0b177.vtex"},
    {"Rain night", "materials/skybox/sky_rain_night_01_exr_8d775aee.vtex"},
    {"Daylight", "materials/skybox/sky_cs15_daylight01_hdr_cube_pfm_a4b050d1.vtex"},
    {"Jungle", "materials/skybox/jungle_cube_pfm_bc16d813.vtex"},
    {"Sunset", "materials/skybox/tests/src/lightingtest_sky_sunset_light_exr_f7b19a45.vtex"},
};

std::filesystem::path find_skybox_directory() {
    wchar_t module_path[MAX_PATH * 4] = {};
    const DWORD length = GetModuleFileNameW(nullptr, module_path, static_cast<DWORD>(sizeof(module_path) / sizeof(wchar_t)));
    if (!length || length >= sizeof(module_path) / sizeof(wchar_t))
        return {};
    std::filesystem::path root(module_path, module_path + length);
    std::error_code ec;
    for (int depth = 0; depth < 6 && root.has_parent_path(); ++depth) {
        root = root.parent_path();
        const auto candidate = root / L"game" / L"csgo" / L"materials" / L"skybox";
        if (std::filesystem::is_directory(candidate, ec))
            return candidate;
        ec.clear();
    }
    return {};
}

std::string prettify(std::string name) {
    static const char* const prefixes[] = {"sky_de_", "sky_hr_", "sky_cs15_", "sky_cs_", "sky_csgo_", "sky_", "cs_"};
    for (const char* prefix : prefixes) {
        const size_t n = std::strlen(prefix);
        if (name.size() > n && name.compare(0, n, prefix) == 0) {
            name.erase(0, n);
            break;
        }
    }
    bool capital = true;
    for (char& ch : name) {
        if (ch == '_') {
            ch = ' ';
            capital = true;
            continue;
        }
        const unsigned char u = static_cast<unsigned char>(ch);
        ch = static_cast<char>(capital ? std::toupper(u) : std::tolower(u));
        capital = false;
    }
    return name;
}

} // namespace

const std::vector<Skybox>& skyboxes() {
    static std::vector<Skybox> list;
    static std::once_flag once;
    std::call_once(once, [] {
        for (const Builtin& b : kBuiltin)
            list.push_back({b.name, b.path});

        // loose texture files someone put next to the game's own content
        const std::filesystem::path dir = find_skybox_directory();
        if (dir.empty())
            return;
        std::vector<Skybox> extra;
        std::error_code ec;
        for (const auto& file : std::filesystem::directory_iterator(dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (ec)
                break;
            if (!file.is_regular_file(ec))
                continue;
            const std::string filename = file.path().filename().string();
            if (filename.size() < 8 || filename.compare(filename.size() - 7, 7, ".vtex_c") != 0)
                continue;
            const std::string base = filename.substr(0, filename.size() - 7);
            std::string lower = base;
            for (char& ch : lower)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (lower.find("_fog") != std::string::npos || lower.find("_lighting") != std::string::npos || lower.find("_v1") != std::string::npos)
                continue;
            const std::string path = "materials/skybox/" + base + ".vtex";
            const auto same = [&](const Skybox& s) { return s.path == path; };
            if (std::any_of(list.begin(), list.end(), same) || std::any_of(extra.begin(), extra.end(), same))
                continue;
            extra.push_back({prettify(base), path});
        }
        std::sort(extra.begin(), extra.end(), [](const Skybox& a, const Skybox& b) { return a.name < b.name; });
        list.insert(list.end(), extra.begin(), extra.end());
    });
    return list;
}

namespace detail {
namespace {

bool g_prepared = false;
bool g_ok = false;
void* g_resource_system = nullptr;

std::atomic<uintptr_t> g_material{0}; // the material for the chosen skybox (0 = none)
int g_loaded_index = -1;                // game thread only
std::unordered_map<std::string, uintptr_t> g_cache; // path -> material, game thread only. Handles are never released.

struct Kv3 {
    uint64_t a;
    uint64_t b;
};
struct Kv3Id {
    const char* format;
    uintptr_t low;
    uintptr_t high;
};
struct Handle {
    const void* binding;
};

uint32_t fnv1a(const char* s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= static_cast<uint8_t>(*s++);
        h *= 16777619u;
    }
    return h;
}

bool safe_path(const char* path) {
    const size_t n = std::strlen(path);
    if (n == 0 || n > 512 || n < 5 || std::strcmp(path + n - 5, ".vtex") != 0)
        return false;
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(path[i]);
        if (c < 0x20 || c == '"' || c == '\'')
            return false;
    }
    return true;
}

// The engine calls, in one frame without C++ objects so they can be guarded. Returns the material (0 = failed).
uintptr_t make_material_native(const char* path, const char* vmat_text, const char* name) {
    __try {
        using PathInit = void (*)(void*, const char*);
        using Precache = void (*)(void*, void*, const char*);
        using Vfunc79 = uintptr_t (*)(void*, void*, long long);
        using Kv3Alloc = Kv3* (*)(Kv3*, unsigned, unsigned);
        using Kv3Load = bool (*)(Kv3*, void*, const char*, const Kv3Id*, void*, unsigned);
        using MatCreate = void* (*)(void*, Handle*, const char*, Kv3*, int, bool);
        using Kv3Destroy = void (*)(Kv3*, unsigned);

        const auto path_init = reinterpret_cast<PathInit>(g_res.path_buffer_init);
        const auto precache = reinterpret_cast<Precache>(g_res.resource_precache);
        void* const rs = g_resource_system;

        PathBuffer buffer;
        path_buffer_reset(buffer);
        path_init(&buffer, path);
        buffer.type = 'xetv'; // "vtex"
        precache(rs, &buffer, "");

        path_buffer_reset(buffer);
        path_init(&buffer, path);
        buffer.type = 'xetv';
        const auto vtable = *static_cast<void***>(rs);
        const uintptr_t binding = reinterpret_cast<Vfunc79>(vtable[79])(rs, &buffer, 0ll);
        if (!binding || !*reinterpret_cast<const uintptr_t*>(binding))
            return 0;

        const Kv3Id id{"generic", 0x41B818518343427Eull, 0xB5F447C23C0CDF8Cull};
        Kv3 kv3{};
        if (reinterpret_cast<Kv3Alloc>(g_res.kv3_alloc)(&kv3, 1u, 6u) != &kv3)
            return 0;
        Handle handle{};
        const bool loaded = reinterpret_cast<Kv3Load>(g_res.kv3_load)(&kv3, nullptr, vmat_text, &id, nullptr, 0u);
        if (loaded)
            reinterpret_cast<MatCreate>(g_res.material_create)(nullptr, &handle, name, &kv3, 0, true);
        reinterpret_cast<Kv3Destroy>(g_res.kv3_destroy)(&kv3, 0u);
        if (!loaded || !handle.binding)
            return 0;
        return *reinterpret_cast<const uintptr_t*>(handle.binding);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// A material from its KV3 text alone (the chams'): no texture to preload. Returns the material (0 = failed).
uintptr_t make_text_material_native(const char* vmat_text, const char* name) {
    __try {
        using Kv3Alloc = Kv3* (*)(Kv3*, unsigned, unsigned);
        using Kv3Load = bool (*)(Kv3*, void*, const char*, const Kv3Id*, void*, unsigned);
        using MatCreate = void* (*)(void*, Handle*, const char*, Kv3*, int, bool);
        using Kv3Destroy = void (*)(Kv3*, unsigned);
        const Kv3Id id{"generic", 0x41B818518343427Eull, 0xB5F447C23C0CDF8Cull};
        Kv3 kv3{};
        if (reinterpret_cast<Kv3Alloc>(g_res.kv3_alloc)(&kv3, 1u, 6u) != &kv3)
            return 0;
        Handle handle{};
        const bool loaded = reinterpret_cast<Kv3Load>(g_res.kv3_load)(&kv3, nullptr, vmat_text, &id, nullptr, 0u);
        if (loaded)
            reinterpret_cast<MatCreate>(g_res.material_create)(nullptr, &handle, name, &kv3, 0, true);
        reinterpret_cast<Kv3Destroy>(g_res.kv3_destroy)(&kv3, 0u);
        if (!loaded || !handle.binding)
            return 0;
        return *reinterpret_cast<const uintptr_t*>(handle.binding);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uintptr_t load_material(const char* path) {
    if (const auto it = g_cache.find(path); it != g_cache.end())
        return it->second;
    if (!safe_path(path)) {
        LOGW("visuals: refusing the skybox path '%s'", path);
        return 0;
    }
    char text[1024];
    snprintf(text, sizeof(text),
             "<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n"
             "{\n\tShader = \"sky.vfx\"\n\tg_flBrightnessExposureBias = 0.0\n\tg_flRenderOnlyExposureBias = 0.0\n"
             "\tSkyTexture = resource:\"%s\"\n\tg_tSkyTexture = resource:\"%s\"\n}\n",
             path, path);
    char name[64];
    snprintf(name, sizeof(name), "doliprane_skybox_%08x", fnv1a(path));
    const uintptr_t material = make_material_native(path, text, name);
    if (!material) {
        LOGW("visuals: could not make a sky material for %s", path);
        return 0;
    }
    g_cache.emplace(path, material);
    LOGI("visuals: sky material ready for %s", path);
    return material;
}

} // namespace

uintptr_t make_text_material(const char* vmat_text, const char* name) {
    if (!vmat_text || !name || !resolve_material_functions(g_res))
        return 0;
    return make_text_material_native(vmat_text, name);
}

void* resource_system() {
    if (!g_resource_system)
        g_resource_system = mem::get_interface("resourcesystem.dll", "ResourceSystem013");
    return g_resource_system;
}

bool sky_prepare() {
    if (g_prepared)
        return g_ok;
    g_prepared = true;
    g_ok = resolve_sky(g_res) && resource_system() != nullptr;
    if (!g_ok)
        LOGW("visuals: custom skyboxes are unavailable (a function of the material system was not found)");
    return g_ok;
}

bool sky_ready() { return g_prepared && g_ok; }

uintptr_t sky_material() { return g_material.load(std::memory_order_acquire); }

void sky_tick(bool alive) {
    if (!alive) {
        g_material.store(0, std::memory_order_release);
        g_loaded_index = -1;
        return;
    }
    if (!on(kSkyMaterial) || !sky_ready()) {
        if (g_loaded_index != -1) {
            g_material.store(0, std::memory_order_release);
            g_loaded_index = -1;
        }
        return;
    }
    const auto& list = skyboxes();
    const int index = std::clamp(cfg::get().vis_sky_index, 0, static_cast<int>(list.size()) - 1);
    if (index == g_loaded_index)
        return;
    g_loaded_index = index;
    const std::string& path = list[static_cast<size_t>(index)].path;
    g_material.store(path.empty() ? 0 : load_material(path.c_str()), std::memory_order_release);
}

} // namespace detail
} // namespace visuals
