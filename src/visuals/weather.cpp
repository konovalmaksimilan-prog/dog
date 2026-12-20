// Weather: snow, rain or stars falling around the player.
//
// The particle systems are not part of the game's files. They are small compiled particle resources (particle_data.hpp) that
// the engine's file service is made to find: its read function is hooked and, for a request for particles/embedded/snow.vpcf
// (or rain / stars), it is handed this data instead of going to disk. Everything else passes through untouched.
// The effect itself is created through the client's particle manager and follows the local player.
#include "visuals.hpp"
#include "visuals_internal.hpp"
#include "particle_data.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../sdk/offsets.hpp"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <vector>

namespace visuals::detail {
namespace {

constexpr uint32_t kInvalidEffect = 0xFFFFFFFFu;

struct Transform {
    float px, py, pz, pw;
    float qx, qy, qz, qw;
};
static_assert(sizeof(Transform) == 0x20);

bool g_prepared = false;
bool g_ok = false;
bool g_hook_in = false;
void* g_resource_system = nullptr;

uint32_t g_effect = kInvalidEffect;
int g_effect_type = -1;
float g_last_round_start = 0.f;

using ServiceRead = uintptr_t (*)(uintptr_t);
ServiceRead g_service_read = nullptr;

const char* path_for(int type) {
    switch (type) {
    case 0: return "particles/embedded/snow.vpcf";
    case 1: return "particles/embedded/rain.vpcf";
    case 2: return "particles/embedded/stars.vpcf";
    default: return nullptr;
    }
}

// The data for a requested file name, or null. Only the three weather files are ours.
const unsigned char* embedded_for(const char* filename, size_t& size) {
    if (!std::strstr(filename, "particles/embedded/"))
        return nullptr;
    if (std::strstr(filename, "snow")) {
        size = sizeof(data::snow);
        return data::snow;
    }
    if (std::strstr(filename, "rain")) {
        size = sizeof(data::rain);
        return data::rain;
    }
    if (std::strstr(filename, "stars")) {
        size = sizeof(data::stars);
        return data::stars;
    }
    return nullptr;
}

// The file service's request record `a1`: the file name sits just before it (inline when bit 30 of the length word is set,
// otherwise behind a pointer), the async file system object at +24. For one of ours the data is copied into a buffer the
// async file system allocates and the request is closed as if the read had finished. False = not ours / could not.
// No C++ objects in here: it is guarded as a whole.
bool serve_native(uintptr_t a1) {
    __try {
        const uint32_t flags_len = *reinterpret_cast<const uint32_t*>(a1 - 212);
        const uint32_t len = flags_len & 0x3FFFFFFFu;
        if (len == 0 || len >= 512)
            return false;
        char name[512] = {};
        if (flags_len & 0x40000000u) {
            std::memcpy(name, reinterpret_cast<const void*>(a1 - 208), std::min<uint32_t>(len, 511u));
        } else {
            const uintptr_t string = *reinterpret_cast<const uintptr_t*>(a1 - 208);
            if (!string)
                return false;
            std::memcpy(name, reinterpret_cast<const void*>(string), std::min<uint32_t>(len, 511u));
        }

        size_t size = 0;
        const unsigned char* blob = embedded_for(name, size);
        if (!blob)
            return false;
        const uintptr_t fs = *reinterpret_cast<const uintptr_t*>(a1 + 24);
        if (!fs)
            return false;

        using Alloc = uintptr_t (*)(uintptr_t, size_t, const char*);
        const auto vtable = *reinterpret_cast<void***>(fs);
        const uintptr_t buffer = reinterpret_cast<Alloc>(vtable[22])(fs, size, name);
        if (!buffer)
            return false;
        std::memcpy(reinterpret_cast<void*>(buffer), blob, size);
        *reinterpret_cast<uintptr_t*>(a1 + 56) = buffer;
        *reinterpret_cast<uintptr_t*>(a1 + 64) = size;
        *reinterpret_cast<uintptr_t*>(a1 + 72) = size;
        using Close = void (*)(uintptr_t, int);
        reinterpret_cast<Close>(g_res.filesystem_close)(a1 - 224, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uintptr_t service_read_detour(uintptr_t a1) {
    hooks::Scope scope;
    if (!hooks::unloading() && on(kWeather) && serve_native(a1))
        return 0;
    return g_service_read(a1);
}

// ---- the particle effect ----------------------------------------------------------------------------------------------------
uintptr_t particle_manager() { return mem::read_or<uintptr_t>(g_res.particle_manager_global); }

// Engine calls without C++ objects, each guarded.
uint32_t create_native(const char* path) {
    __try {
        using PathInit = void (*)(void*, const char*);
        using Load = void (*)(void*, void*, const char*);
        using Create = int* (*)(uintptr_t, uint32_t*, const char*, int, long long, long long, long long, int);
        const uintptr_t pm = particle_manager();
        if (!pm || !g_resource_system)
            return kInvalidEffect;
        PathBuffer buffer;
        path_buffer_reset(buffer);
        reinterpret_cast<PathInit>(g_res.path_buffer_init)(&buffer, path);
        buffer.type = 'fcpv'; // "vpcf"
        reinterpret_cast<Load>(g_res.resource_load)(g_resource_system, &buffer, "");
        uint32_t index = kInvalidEffect;
        reinterpret_cast<Create>(g_res.particle_create)(pm, &index, path, 8, 0ll, 0ll, 0ll, 0);
        return index;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return kInvalidEffect;
    }
}

void destroy_native(uint32_t index) {
    __try {
        using Destroy = void (*)(uintptr_t, uint32_t, bool, bool);
        if (const uintptr_t pm = particle_manager())
            reinterpret_cast<Destroy>(g_res.particle_destroy)(pm, index, true, true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void set_cp_native(uint32_t index, int cp, const float (&v)[3]) {
    __try {
        using SetCp = bool (*)(uintptr_t, uint32_t, int, const void*, int);
        if (const uintptr_t pm = particle_manager())
            reinterpret_cast<SetCp>(g_res.particle_set_control_point)(pm, index, cp, v, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void set_transform_native(uint32_t index, const Transform& t) {
    __try {
        using SetTransform = bool (*)(uintptr_t, uint32_t, int, const void*, int);
        if (const uintptr_t pm = particle_manager())
            reinterpret_cast<SetTransform>(g_res.particle_set_transform)(pm, index, 0, &t, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void forget_effect() {
    g_effect = kInvalidEffect;
    g_effect_type = -1;
}

float wind_noise(double time, double a, double pa, double b, double pb, double c, double pc) {
    return static_cast<float>(0.60 * std::sin(time * a + pa) + 0.30 * std::sin(time * b + pb) + 0.15 * std::sin(time * c + pc));
}

} // namespace

bool particles_prepare() {
    static bool tried = false, ok = false;
    if (tried)
        return ok;
    tried = true;
    if (!g_resource_system)
        g_resource_system = resource_system();
    ok = g_resource_system && resolve_weather(g_res);
    if (!ok)
        LOGW("visuals: one-shot effects unavailable (a particle function was not found)");
    return ok;
}

namespace {
struct OneShot {
    uint32_t index;
    unsigned long long until;
};
std::vector<OneShot> g_one_shots;
} // namespace

void effect_spawn(const char* path, float x, float y, float z, float seconds) {
    if (!path || !*path || !particles_prepare() || g_one_shots.size() >= 32)
        return;
    const uint32_t index = create_native(path);
    if (index == kInvalidEffect)
        return;
    const float at[3] = {x, y, z};
    set_cp_native(index, 0, at);
    g_one_shots.push_back({index, GetTickCount64() + static_cast<unsigned long long>(std::clamp(seconds, 0.5f, 10.f) * 1000.f)});
}

void effects_tick(bool alive) {
    if (!alive) {
        g_one_shots.clear();
        return;
    }
    const unsigned long long now = GetTickCount64();
    for (size_t i = 0; i < g_one_shots.size();) {
        if (now >= g_one_shots[i].until) {
            destroy_native(g_one_shots[i].index);
            g_one_shots.erase(g_one_shots.begin() + static_cast<long>(i));
        } else {
            ++i;
        }
    }
}

bool weather_prepare() {
    if (g_prepared)
        return g_ok;
    g_prepared = true;
    g_resource_system = resource_system();
    if (!resolve_weather(g_res) || !g_resource_system) {
        LOGW("visuals: weather is unavailable (a particle or file service function was not found)");
        return false;
    }
    g_service_read = nullptr;
    if (!hooks::create_inline(reinterpret_cast<void*>(g_res.service_read), reinterpret_cast<void*>(&service_read_detour),
                              reinterpret_cast<void**>(&g_service_read))) {
        LOGW("visuals: weather is unavailable (the file service hook did not install)");
        return false;
    }
    g_hook_in = true;
    g_ok = true;
    LOGI("visuals: weather ready");
    return true;
}

bool weather_ready() { return g_prepared && g_ok; }
bool weather_active() { return g_effect != kInvalidEffect; }

void weather_release() {
    if (g_effect != kInvalidEffect)
        destroy_native(g_effect);
    forget_effect();
}

void weather_tick(bool have_origin, float x, float y, float z) {
    if (!weather_ready())
        return;
    const auto& S = cfg::get();
    if (!on(kWeather)) {
        weather_release();
        return;
    }

    // A new round (or a new map) rebuilds the world's particles: start over rather than keep poking an old effect.
    const uintptr_t rules = mem::read_or<uintptr_t>(g_res.game_rules_global);
    if (!rules) {
        forget_effect();
        return;
    }
    const float round_start = mem::read_or<float>(rules + off::C_CSGameRules_m_fRoundStartTime);
    if (round_start != g_last_round_start) {
        weather_release();
        g_last_round_start = round_start;
    }

    const int type = std::clamp(S.vis_weather_type, 0, 2);
    if (g_effect != kInvalidEffect && g_effect_type != type)
        weather_release();
    if (g_effect == kInvalidEffect) {
        g_effect = create_native(path_for(type));
        if (g_effect == kInvalidEffect)
            return;
        g_effect_type = type;
    }
    if (!have_origin)
        return;

    if (type == 1 && S.vis_wind) {
        // slanting rain: the effect's transform is tilted towards the wind
        const float dir = std::clamp(S.vis_wind_direction, 0.f, 360.f) * (std::numbers::pi_v<float> / 180.f);
        const float strength = std::clamp(S.vis_wind_strength / 5.f, 0.f, 1.f);
        const float turbulence = std::clamp(S.vis_wind_turbulence / 5.f, 0.f, 1.f);
        float vx = strength * std::cos(dir);
        float vy = strength * std::sin(dir);
        if (turbulence > 0.f) {
            const double t = static_cast<double>(GetTickCount64()) * 0.0006;
            vx += turbulence * 0.9f * wind_noise(t, 0.90, 0.3, 2.30, 1.7, 5.10, 4.2);
            vy += turbulence * 0.9f * wind_noise(t, 1.10, 2.0, 2.70, 0.5, 4.60, 3.1);
        }
        const float magnitude = std::min(std::sqrt(vx * vx + vy * vy), 1.f);
        const float tilt = magnitude * 80.f * (std::numbers::pi_v<float> / 180.f);
        const float heading = (vx != 0.f || vy != 0.f) ? std::atan2(vy, vx) : 0.f;
        const float s = std::sin(tilt * 0.5f);
        const Transform t{x, y, z, 0.f, std::sin(heading) * s, -std::cos(heading) * s, 0.f, std::cos(tilt * 0.5f)};
        set_transform_native(g_effect, t);
    } else {
        const float origin[3] = {x, y, z};
        set_cp_native(g_effect, 0, origin);
    }

    const auto channel = [](int v) { return static_cast<float>(std::clamp(v, 0, 255)); };
    const float color[3] = {channel(S.vis_weather_color.r), channel(S.vis_weather_color.g), channel(S.vis_weather_color.b)};
    set_cp_native(g_effect, 1, color);
}

} // namespace visuals::detail
