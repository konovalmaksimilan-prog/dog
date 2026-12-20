// World modulation: the rendering hooks and what they change.
//
// Seven engine functions are hooked (inline, MinHook), all of them on the draw path. Each detour does nothing unless its option is
// on (one atomic flag word), changes a value in the data the engine is about to draw with, calls the original, and where it was
// a temporary change (the sky material and colour) puts the engine's value back afterwards.
//
//   DrawSkyboxArray        sky material and sky colour (the sky's descriptor: material binding +0xD0, colour +0xE8)
//   LightSceneObject       lighting colour and intensity (floats at +0xE4 of the light object)
//   DrawSceneObjectArray   the world tint of aggregate (static prop) records, through the light data queue
//   DrawSceneObject        per-mesh tint (colour at +0x50 of each 0x70-byte mesh record): world, clouds and sun
//   SetupFog               replaces the map's fog with the configured one
//   SetShaderParam         bloom, gamma, wetness, wind, depth of field values, by shader parameter hash
//   SetPostProcessVec      depth of field is inserted here, as the engine only publishes it when the camera enables it
//
// The struct offsets and the parameter hashes come from the reference project; this build's code was checked for the ones
// that can be (see README). Nothing here reads other players: it only recolours what is already being drawn.
#include "visuals.hpp"
#include "visuals_internal.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../features/state.hpp"
#include "../sdk/game.hpp"

#include <Windows.h>
#include <immintrin.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace visuals {
namespace detail {

std::atomic<uint32_t> g_flags{0};

} // namespace detail

namespace {

using namespace detail;

constexpr int kHooksTotal = 7;

std::atomic<bool> g_attempted{false};

// the game thread's view of the player, for the detours that must only act in a match
std::atomic<bool> g_have_pawn{false};
std::atomic<ULONGLONG> g_last_tick{0};
bool in_game() { return g_have_pawn.load(std::memory_order_relaxed) && GetTickCount64() - g_last_tick.load(std::memory_order_relaxed) < 1500; }

// ---- helpers ----------------------------------------------------------------------------------------------------------------
float channel01(int v) { return static_cast<float>(std::clamp(v, 0, 255)) / 255.f; }
uint32_t byte(int v) { return static_cast<uint32_t>(std::clamp(v, 0, 255)); }
uint32_t pack_rgba(const cfg::Rgba& c) { return byte(c.r) | (byte(c.g) << 8) | (byte(c.b) << 16) | (byte(c.a) << 24); }
uint32_t pack_rgb(const cfg::Rgba& c) { return byte(c.r) | (byte(c.g) << 8) | (byte(c.b) << 16); }

constexpr uint32_t fnv1a(const char* s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= static_cast<uint8_t>(*s++);
        h *= 16777619u;
    }
    return h;
}

// ---- what a mesh's material is: ordinary, cloud or sun ---------------------------------------------------------------------------
constexpr uint32_t kCloudMaterials[] = {
    fnv1a("materials/effects/clouds_001.vmat"),
    fnv1a("materials/de_vertigo/vertigo_clouds_001.vmat"),
    fnv1a("materials/models/props/de_nuke/hr_nuke/nuke_skydome_001/nuke_clouds_003.vmat"),
    fnv1a("materials/models/props/de_nuke/hr_nuke/nuke_skydome_001/nuke_clouds_002.vmat"),
    fnv1a("materials/models/props/de_nuke/hr_nuke/nuke_skydome_001/nuke_clouds_001.vmat"),
};
constexpr uint32_t kSunMaterials[] = {
    fnv1a("materials/sun/overlay.vmat"),
    fnv1a("materials/effects/glows/sun_glow_001.vmat"),
    fnv1a("materials/effects/glows/sun_disc_glow_001.vmat"),
    fnv1a("materials/effects/glows/sun_disc_glow_003.vmat"),
    fnv1a("materials/effects/glows/sun_disc_glow_004.vmat"),
    fnv1a("materials/de_train/hr_train_s2/effects/sun_disc_glow_01_clouded.vmat"),
};
enum Kind : int { kOrdinary = 1, kCloud = 2, kSun = 3 };

// A mesh's material pointer is stable while a map is loaded, so its kind is remembered: a direct-mapped table of
// (pointer << 2 | kind), one 64-bit word each so a racing writer can never leave a pointer paired with another's kind.
std::atomic<uint64_t> g_kind_cache[4096];
void clear_kind_cache() {
    for (auto& e : g_kind_cache)
        e.store(0, std::memory_order_relaxed);
}

int classify_native(uintptr_t material) {
    __try {
        const auto vtable = *reinterpret_cast<void***>(material);
        const char* name = reinterpret_cast<const char* (*)(uintptr_t)>(vtable[0])(material);
        if (!name)
            return kOrdinary;
        const uint32_t h = [&] {
            uint32_t v = 2166136261u;
            for (const char* p = name; *p; ++p) {
                v ^= static_cast<uint8_t>(*p);
                v *= 16777619u;
            }
            return v;
        }();
        for (const uint32_t c : kCloudMaterials)
            if (c == h)
                return kCloud;
        for (const uint32_t c : kSunMaterials)
            if (c == h)
                return kSun;
        return kOrdinary;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return kOrdinary;
    }
}

int kind_of(uintptr_t material) {
    const size_t slot = static_cast<size_t>(((material >> 4) * 0x9E3779B97F4A7C15ull) >> 52);
    const uint64_t e = g_kind_cache[slot].load(std::memory_order_relaxed);
    if ((e >> 2) == material && (e & 3))
        return static_cast<int>(e & 3);
    const int kind = classify_native(material);
    g_kind_cache[slot].store((static_cast<uint64_t>(material) << 2) | static_cast<uint64_t>(kind), std::memory_order_relaxed);
    return kind;
}

// ---- originals --------------------------------------------------------------------------------------------------------------------
using DrawSkyboxFn = void (*)(uintptr_t, uintptr_t, uintptr_t, int, int, uintptr_t, uintptr_t, uintptr_t);
using LightFn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t);
using ObjectArrayFn = void (*)(uintptr_t, uintptr_t, uintptr_t);
using DrawObjectFn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, int, int, uintptr_t, uintptr_t, uintptr_t);
using FogFn = uintptr_t (*)(__m128i*, int*);
using ParamFn = uintptr_t (*)(__m128i*, uint32_t, __m128i*);
using ParamIntFn = uintptr_t (*)(__m128i*, uint32_t, int);

DrawSkyboxFn o_draw_skybox = nullptr;
LightFn o_light = nullptr;
ObjectArrayFn o_object_array = nullptr;
DrawObjectFn o_draw_object = nullptr;
FogFn o_fog = nullptr;
ParamFn o_set_param = nullptr;
ParamFn o_set_postprocess = nullptr;

// ---- sky -------------------------------------------------------------------------------------------------------------------------
struct SkyScratch {
    uintptr_t binding = 0;
    uintptr_t original_material = 0;
    uintptr_t descriptor = 0;
    float original_color[3] = {};
    bool tinted = false;
};

void sky_pre(SkyScratch& sc, uintptr_t mesh_array, int mesh_count) {
    if (!mesh_array || mesh_count <= 0 || !in_game())
        return;
    const uintptr_t custom = on(kSkyMaterial) ? sky_material() : 0;
    const bool tint = on(kSkyColor);
    if (!custom && !tint)
        return;

    // Sky records are 0x70 bytes; the last one stores its descriptor pointer at -0x58.
    const uintptr_t descriptor = mem::read_or<uintptr_t>(mesh_array + static_cast<size_t>(mesh_count) * 0x70 - 0x58);
    if (!descriptor)
        return;
    sc.descriptor = descriptor;

    if (custom) {
        const uintptr_t binding = mem::read_or<uintptr_t>(descriptor + 0xD0);
        const uintptr_t original = binding ? mem::read_or<uintptr_t>(binding) : 0;
        if (original && mem::write_raw(binding, &custom, sizeof(custom))) {
            sc.binding = binding;
            sc.original_material = original;
        }
    }
    if (tint) {
        float old[3];
        if (mem::read_raw(descriptor + 0xE8, old, sizeof(old))) {
            const auto& c = cfg::get().vis_sky_tint;
            const float now[3] = {channel01(c.r), channel01(c.g), channel01(c.b)};
            if (mem::write_raw(descriptor + 0xE8, now, sizeof(now))) {
                std::memcpy(sc.original_color, old, sizeof(old));
                sc.tinted = true;
            }
        }
    }
}

void sky_post(const SkyScratch& sc) {
    if (sc.binding && sc.original_material)
        mem::write_raw(sc.binding, &sc.original_material, sizeof(sc.original_material));
    if (sc.tinted && sc.descriptor)
        mem::write_raw(sc.descriptor + 0xE8, sc.original_color, sizeof(sc.original_color));
}

void hk_draw_skybox(uintptr_t self, uintptr_t a2, uintptr_t mesh_array, int mesh_count, int a5, uintptr_t a6, uintptr_t a7, uintptr_t a8) {
    hooks::Scope scope;
    SkyScratch sc;
    if (!hooks::unloading() && (on(kSkyMaterial) || on(kSkyColor)))
        sky_pre(sc, mesh_array, mesh_count);
    o_draw_skybox(self, a2, mesh_array, mesh_count, a5, a6, a7, a8);
    sky_post(sc);
}

// ---- lighting -----------------------------------------------------------------------------------------------------------------
// The light objects outlive a frame and the engine does not always rewrite their colour, so what was changed is remembered
// (the engine's colour and the one written) and put back when the option is off, as long as the engine has not updated it since.
struct LightMemo {
    float original[3];
    float written[3];
};
std::mutex g_light_lock;
std::unordered_map<uintptr_t, LightMemo> g_lights;
std::atomic<bool> g_lights_dirty{false};

uintptr_t hk_light(uintptr_t self, uintptr_t object, uintptr_t a3) {
    hooks::Scope scope;
    if (object && !hooks::unloading()) {
        if (on(kLighting)) {
            const auto& S = cfg::get();
            const float k = std::clamp(S.vis_light_intensity, 0.f, 2.f);
            const float color[3] = {channel01(S.vis_light_color.r) * k, channel01(S.vis_light_color.g) * k, channel01(S.vis_light_color.b) * k};
            float now[3];
            if (mem::read_raw(object + 0xE4, now, sizeof(now))) {
                std::lock_guard<std::mutex> l(g_light_lock);
                auto it = g_lights.find(object);
                const bool ours = it != g_lights.end() && std::memcmp(now, it->second.written, sizeof(now)) == 0;
                if (!ours) {
                    LightMemo memo;
                    std::memcpy(memo.original, now, sizeof(now));
                    std::memcpy(memo.written, color, sizeof(color));
                    g_lights[object] = memo;
                } else {
                    std::memcpy(it->second.written, color, sizeof(color));
                }
                g_lights_dirty = true;
            }
            mem::write_raw(object + 0xE4, color, sizeof(color));
        } else if (g_lights_dirty.load(std::memory_order_relaxed)) {
            std::lock_guard<std::mutex> l(g_light_lock);
            const auto it = g_lights.find(object);
            if (it != g_lights.end()) {
                float now[3];
                if (mem::read_raw(object + 0xE4, now, sizeof(now)) && std::memcmp(now, it->second.written, sizeof(now)) == 0)
                    mem::write_raw(object + 0xE4, it->second.original, sizeof(now));
                g_lights.erase(it);
            }
            if (g_lights.empty())
                g_lights_dirty = false;
        }
    }
    return o_light(self, object, a3);
}

// ---- world tint ---------------------------------------------------------------------------------------------------------------
// Records of 32 bytes in the light data queue, the first four being the colour. Only the three colour bytes are replaced.
void tint_records_native(uintptr_t base, int index, int count, uint32_t rgb) {
    __try {
        for (int i = 0; i < count; ++i) {
            auto* color = reinterpret_cast<uint32_t*>(base + ((static_cast<size_t>(index) + static_cast<size_t>(i)) << 5));
            *color = (*color & 0xFF000000u) | rgb;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void hk_object_array(uintptr_t self, uintptr_t a2, uintptr_t object_array) {
    hooks::Scope scope;
    o_object_array(self, a2, object_array);
    if (hooks::unloading() || !on(kWorld) || !object_array)
        return;
    const uintptr_t data = mem::read_or<uintptr_t>(object_array + 0x8);
    const uintptr_t queue = mem::read_or<uintptr_t>(g_res.light_data_queue);
    const uintptr_t base = queue ? mem::read_or<uintptr_t>(queue + 0x18) : 0;
    if (!data || !base)
        return;
    const int count = mem::read_or<int>(data + 0x4);
    const int index = mem::read_or<int>(data + 0x38);
    if (count <= 0 || count > (1 << 20) || index < 0 || index > (1 << 22))
        return;
    tint_records_native(base, index, count, pack_rgb(cfg::get().vis_world_color));
}

// Per-mesh tint: clouds and sun take their own colour (alpha included, so they can be hidden), everything else the world colour
// with the engine's own alpha kept.
void tint_batch_native(uintptr_t batch, int count, bool sky_color, bool world, uint32_t cloud, uint32_t sun, uint32_t world_rgb) {
    __try {
        for (int i = 0; i < count; ++i) {
            const uintptr_t mesh = batch + static_cast<size_t>(i) * 0x70;
            const uintptr_t material = *reinterpret_cast<const uintptr_t*>(mesh + 0x20);
            if (!material)
                continue;
            const int kind = kind_of(material);
            auto* color = reinterpret_cast<uint32_t*>(mesh + 0x50);
            if (kind == kCloud || kind == kSun) {
                if (sky_color)
                    *color = kind == kCloud ? cloud : sun;
            } else if (world) {
                *color = (*color & 0xFF000000u) | world_rgb;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// The batch records can be kept by the engine between frames, so the colours are put back once the draw is done.
// false: the batch could not be read (nothing saved)
bool save_colors_native(uintptr_t batch, int count, uint32_t* out) {
    __try {
        for (int i = 0; i < count; ++i)
            out[i] = *reinterpret_cast<const uint32_t*>(batch + static_cast<size_t>(i) * 0x70 + 0x50);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void restore_colors_native(uintptr_t batch, int count, const uint32_t* saved) {
    __try {
        for (int i = 0; i < count; ++i)
            *reinterpret_cast<uint32_t*>(batch + static_cast<size_t>(i) * 0x70 + 0x50) = saved[i];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

uintptr_t hk_draw_object(uintptr_t a1, uintptr_t a2, uintptr_t batch, int batch_count, int a5, uintptr_t a6, uintptr_t a7, uintptr_t a8) {
    hooks::Scope scope;
    const bool sky_color = on(kSkyColor);
    const bool world = on(kWorld);
    if (!hooks::unloading() && (sky_color || world) && batch && batch_count > 0 && batch_count <= (1 << 20)) {
        const auto& S = cfg::get();
        // the colours put back after the draw: on the stack for the usual small batch (this runs for every draw call), else on the heap
        // (a local either way: thread_local crashes, the DLL is mapped without TLS)
        uint32_t small[512];
        std::vector<uint32_t> big;
        uint32_t* saved = small;
        if (batch_count > 512) {
            big.resize(static_cast<size_t>(batch_count));
            saved = big.data();
        }
        const bool have = save_colors_native(batch, batch_count, saved);
        tint_batch_native(batch, batch_count, sky_color, world, pack_rgba(S.vis_cloud), pack_rgba(S.vis_sun), pack_rgb(S.vis_world_color));
        const uintptr_t result = o_draw_object(a1, a2, batch, batch_count, a5, a6, a7, a8);
        if (have)
            restore_colors_native(batch, batch_count, saved);
        return result;
    }
    return o_draw_object(a1, a2, batch, batch_count, a5, a6, a7, a8);
}

// ---- fog ------------------------------------------------------------------------------------------------------------------------
constexpr uint32_t kGradientFog = 0x4B01FF63;
constexpr uint32_t kGradientFog2 = 0x0AA49C2A;
constexpr uint32_t kGradientFog3 = 0xFBF6448D;
constexpr uint32_t kEnableGradientFog = 0x6E0FAD7E;

bool fog_apply_native(__m128i* output, int* mode, const __m128& p1, const __m128& p2, const __m128& p3) {
    __try {
        const ParamFn set_f = o_set_param ? o_set_param : reinterpret_cast<ParamFn>(g_res.set_shader_param);
        const auto set_i = reinterpret_cast<ParamIntFn>(g_res.set_shader_param_i);
        set_f(output, kGradientFog, reinterpret_cast<__m128i*>(const_cast<__m128*>(&p1)));
        set_f(output, kGradientFog2, reinterpret_cast<__m128i*>(const_cast<__m128*>(&p2)));
        set_f(output, kGradientFog3, reinterpret_cast<__m128i*>(const_cast<__m128*>(&p3)));
        set_i(output + 17, kEnableGradientFog, 1);
        *mode = 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uintptr_t hk_fog(__m128i* output, int* mode) {
    hooks::Scope scope;
    if (!hooks::unloading() && on(kFog) && output && mode) {
        const auto& S = cfg::get();
        // never thinner than a faint haze: this replaces the map's fog, it is not a way to switch the map's fog off
        const float density = std::clamp(S.vis_fog_density, 0.05f, 1.f);
        const float falloff = 0.5f + std::clamp(S.vis_fog_anisotropy, 0.f, 1.f) * 8.f;
        const float distance = std::clamp(S.vis_fog_distance, 500.f, 20000.f);
        const __m128 p1 = _mm_set_ps(0.f, 0.f, distance, 0.f);
        const __m128 p2 = _mm_set_ps(0.f, 0.f, falloff, density);
        const __m128 p3 = _mm_set_ps(0.f, channel01(S.vis_fog_color.b), channel01(S.vis_fog_color.g), channel01(S.vis_fog_color.r));
        if (fog_apply_native(output, mode, p1, p2, p3))
            return 0;
    }
    return o_fog(output, mode);
}

// ---- shader parameters: bloom, gamma, wetness, wind, depth of field ---------------------------------------------------------------
constexpr uint32_t kDofRanges = 0x2ACAB07C;
constexpr uint32_t kWindDirection = 0xCDE54581;
constexpr uint32_t kWindStrengthFrequency = 0xEB0D997E;
constexpr uint32_t kRainExposureToSky = 0x374C1B3C;
constexpr uint32_t kRainTimer = 0x2DBEE393;
constexpr uint32_t kRainWetness = 0x0F592812;
constexpr uint32_t kBloomScale = 0x565EAF76;
constexpr uint32_t kBloomThreshold = 0xBA98A9B0;
constexpr uint32_t kBloomWidth = 0x2AE72B37;
constexpr uint32_t kBloomStrength = 0xB692902E;
constexpr uint32_t kBloomSkybox = 0x1313A424;
constexpr uint32_t kGammaParam = 0x24470A87;

constexpr uint32_t kShaderFlags = kBloom | kGamma | kDof | kWetness | kWind;

// The values the parameters are pointed at: they must stay valid after the detour returns.
alignas(16) __m128 s_dof, s_wind_dir, s_wind_sf, s_bloom_scale, s_bloom_threshold, s_bloom_width, s_bloom_strength, s_bloom_sky, s_gamma, s_wet_sky,
    s_wet_density, s_wet_timer;

void override_param(__m128i*& value, uint32_t hash) {
    const uint32_t f = g_flags.load(std::memory_order_relaxed);
    if (!(f & kShaderFlags))
        return;
    const auto& S = cfg::get();
    const auto set = [&](__m128& slot, __m128 v) {
        slot = v;
        value = reinterpret_cast<__m128i*>(&slot);
    };

    switch (hash) {
    case kDofRanges:
        if (f & kDof)
            set(s_dof, _mm_set_ps(S.vis_dof_far_blurry, S.vis_dof_far_crisp, S.vis_dof_near_crisp, S.vis_dof_near_blurry));
        break;
    case kWindDirection:
        if (f & kWind) {
            const float d = std::clamp(S.vis_wind_direction, 0.f, 360.f) * (3.14159265f / 180.f);
            set(s_wind_dir, _mm_set_ps(0.f, 0.f, std::sin(d), std::cos(d)));
        }
        break;
    case kWindStrengthFrequency:
        if (f & kWind) {
            const float strength = std::clamp(S.vis_wind_strength, 0.f, 5.f);
            const float turbulence = std::clamp(S.vis_wind_turbulence, 0.f, 5.f);
            set(s_wind_sf, _mm_set_ps(turbulence, strength, turbulence, strength));
        }
        break;
    case kBloomScale:
    case kBloomThreshold:
    case kBloomWidth:
    case kBloomStrength:
    case kBloomSkybox:
        if (f & kBloom) {
            const float t = std::clamp(S.vis_bloom_value, 0.f, 2.f);
            if (hash == kBloomScale) set(s_bloom_scale, _mm_set_ps1(0.3f + t * 1.2f));
            else if (hash == kBloomThreshold) set(s_bloom_threshold, _mm_set_ps1(1.5f - t * 1.2f));
            else if (hash == kBloomWidth) set(s_bloom_width, _mm_set_ps1(0.5f + t * 1.5f));
            else if (hash == kBloomStrength) set(s_bloom_strength, _mm_set_ps1(0.2f + t * 0.6f));
            else set(s_bloom_sky, _mm_set_ps1(0.1f + t * 0.4f));
        }
        break;
    case kGammaParam:
        if (f & kGamma)
            set(s_gamma, _mm_set_ps1(std::clamp(S.vis_gamma_value, 0.5f, 5.f)));
        break;
    case kRainExposureToSky:
        if (f & kWetness)
            set(s_wet_sky, _mm_set_ps1(1.f));
        break;
    case kRainWetness:
        if (f & kWetness)
            set(s_wet_density, _mm_set_ps1(std::clamp(S.vis_wet_density, 0.f, 5.f)));
        break;
    case kRainTimer:
        if (f & kWetness) {
            const float seconds = static_cast<float>(GetTickCount64()) * 0.001f;
            set(s_wet_timer, _mm_set_ps1(seconds * std::clamp(S.vis_wet_speed, 0.f, 3.f)));
        }
        break;
    default: break;
    }
}

uintptr_t hk_set_param(__m128i* map, uint32_t hash, __m128i* value) {
    hooks::Scope scope;
    if (!hooks::unloading())
        override_param(value, hash);
    return o_set_param(map, hash, value);
}

uintptr_t hk_set_postprocess(__m128i* map, uint32_t hash, __m128i* value) {
    hooks::Scope scope;
    if (!hooks::unloading()) {
        // The engine only publishes the depth of field ranges when the active camera has it on: put them in next to any other
        // post-process vector.
        if (on(kDof) && hash != kDofRanges) {
            __m128i* dof = nullptr;
            override_param(dof, kDofRanges);
            if (dof)
                o_set_postprocess(map, kDofRanges, dof);
        }
        override_param(value, hash);
    }
    return o_set_postprocess(map, hash, value);
}

// ---- installing ----------------------------------------------------------------------------------------------------------------
bool hook(uintptr_t target, void* detour, void** original, const char* name) {
    if (!target)
        return false;
    if (!hooks::create_inline(reinterpret_cast<void*>(target), detour, original)) {
        LOGW("visuals: hook %s failed", name);
        return false;
    }
    return true;
}

void install_scene_hooks() {
    if (!resolve_scene(g_res)) {
        LOGW("visuals: the rendering functions were not all found; world options are unavailable");
        return;
    }
    int ok = 0;
    ok += hook(g_res.draw_skybox_array, reinterpret_cast<void*>(&hk_draw_skybox), reinterpret_cast<void**>(&o_draw_skybox), "DrawSkyboxArray");
    ok += hook(g_res.light_scene_object, reinterpret_cast<void*>(&hk_light), reinterpret_cast<void**>(&o_light), "LightSceneObject");
    ok += hook(g_res.draw_scene_object_array, reinterpret_cast<void*>(&hk_object_array), reinterpret_cast<void**>(&o_object_array), "DrawSceneObjectArray");
    ok += hook(g_res.draw_scene_object, reinterpret_cast<void*>(&hk_draw_object), reinterpret_cast<void**>(&o_draw_object), "DrawSceneObject");
    ok += hook(g_res.setup_fog, reinterpret_cast<void*>(&hk_fog), reinterpret_cast<void**>(&o_fog), "SetupFog");
    ok += hook(g_res.set_shader_param, reinterpret_cast<void*>(&hk_set_param), reinterpret_cast<void**>(&o_set_param), "SetShaderParam");
    ok += hook(g_res.set_postprocess_vec, reinterpret_cast<void*>(&hk_set_postprocess), reinterpret_cast<void**>(&o_set_postprocess), "SetPostProcessVec");
    LOGI("visuals: %d of %d rendering hooks installed", ok, kHooksTotal);
}

// ---- the game thread's per-tick work --------------------------------------------------------------------------------------------
void game_tick_inner(int slot) {
    feat::PawnState s;
    const bool have = feat::read_pawn_state(game::local_pawn(slot), s) && s.valid;
    const bool had = g_have_pawn.exchange(have);
    g_last_tick.store(GetTickCount64(), std::memory_order_relaxed);
    if (had && !have)
        clear_kind_cache(); // the map went away: its material pointers may be reused
    if (had && !have) {
        std::lock_guard<std::mutex> l(g_light_lock);
        g_lights.clear();
        g_lights_dirty = false;
    }
    sky_tick(have && s.health > 0);
    if (on(kWeather) || weather_active())
        weather_tick(have, s.origin.x, s.origin.y, s.origin.z);
}

bool game_tick_guarded(int slot) {
    __try {
        game_tick_inner(slot);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

// ---- public ------------------------------------------------------------------------------------------------------------------------
void tick() {
    const auto& S = cfg::get();
    uint32_t f = 0;
    if (S.vis_sky) f |= kSkyMaterial;
    if (S.vis_sky_color) f |= kSkyColor;
    if (S.vis_world) f |= kWorld;
    if (S.vis_lighting) f |= kLighting;
    if (S.vis_bloom) f |= kBloom;
    if (S.vis_gamma) f |= kGamma;
    if (S.vis_dof) f |= kDof;
    if (S.vis_fog) f |= kFog;
    if (S.vis_wetness) f |= kWetness;
    if (S.vis_wind) f |= kWind;
    if (S.vis_weather) f |= kWeather;
    if (hooks::unloading())
        f = 0;
    g_flags.store(f, std::memory_order_relaxed);
    if (!f)
        return;

    if (!g_attempted.exchange(true))
        install_scene_hooks();
    if (f & kWeather)
        weather_prepare();
    if (f & kSkyMaterial)
        sky_prepare();
}

namespace {
struct EffectRequest {
    std::string path;
    float x, y, z, seconds;
};
std::mutex g_fx_lock;
std::vector<EffectRequest> g_fx_queue;
bool g_fx_any = false; // one-shot effects were made (they are looked after every tick until gone)

void effects_guarded(const std::vector<EffectRequest>& todo, bool alive) {
    __try {
        for (const EffectRequest& r : todo)
            detail::effect_spawn(r.path.c_str(), r.x, r.y, r.z, r.seconds);
        detail::effects_tick(alive);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
} // namespace

void queue_effect(const char* path, float x, float y, float z, float seconds) {
    if (!path || !*path || hooks::unloading())
        return;
    std::lock_guard<std::mutex> l(g_fx_lock);
    if (g_fx_queue.size() < 16)
        g_fx_queue.push_back({path, x, y, z, seconds});
}

void on_game_tick(int slot) {
    if (hooks::unloading())
        return;
    std::vector<EffectRequest> todo;
    {
        std::lock_guard<std::mutex> l(g_fx_lock);
        todo.swap(g_fx_queue);
    }
    if (!todo.empty())
        g_fx_any = true;
    if (g_fx_any)
        effects_guarded(todo, game::local_pawn(slot) != 0);
    if (!g_attempted.load(std::memory_order_relaxed))
        return;
    static int faults = 0;
    if (!game_tick_guarded(slot) && ++faults <= 3)
        LOGE("visuals: exception in the per-tick work (#%d)", faults);
}

void shutdown() {
    g_flags.store(0, std::memory_order_relaxed);
    // The game thread's next tick sees the weather option off and takes the effect out itself; the engine's particle manager is
    // not touched from this thread. Not in a match = no ticks: the effect dies with the level.
    for (int i = 0; i < 40 && weather_active(); ++i)
        Sleep(10);
}

} // namespace visuals
