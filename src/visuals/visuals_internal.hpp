#pragma once
// Shared between the visuals translation units.
#include <atomic>
#include <cstdint>

namespace visuals::detail {

// Which options are on right now; the detours read this instead of the config (one atomic load on a hot path).
enum Flag : uint32_t {
    kSkyMaterial = 1u << 0,
    kSkyColor = 1u << 1,
    kWorld = 1u << 2,
    kLighting = 1u << 3,
    kBloom = 1u << 4,
    kGamma = 1u << 5,
    kDof = 1u << 6,
    kFog = 1u << 7,
    kWetness = 1u << 8,
    kWind = 1u << 9,
    kWeather = 1u << 10,
};
extern std::atomic<uint32_t> g_flags;
inline bool on(uint32_t f) { return (g_flags.load(std::memory_order_relaxed) & f) != 0; }

// Everything the world features call or hook, found by signature in the loaded game. Filled in three groups, each only when its
// feature is first needed. A group is complete when its resolve function returns true.
struct Resolved {
    // scene: the rendering hooks (scenesystem.dll, client.dll, engine2.dll)
    uintptr_t draw_skybox_array = 0;
    uintptr_t light_scene_object = 0;
    uintptr_t draw_scene_object_array = 0;
    uintptr_t draw_scene_object = 0;
    uintptr_t light_data_queue = 0; // address of the pointer to the per-object light data queue
    uintptr_t setup_fog = 0;
    uintptr_t set_shader_param = 0;
    uintptr_t set_shader_param_i = 0;
    uintptr_t set_postprocess_vec = 0;

    // weather: the particle system, the resource system and the file loader the particle files come through
    uintptr_t game_rules_global = 0;
    uintptr_t particle_manager_global = 0;
    uintptr_t particle_create = 0;
    uintptr_t particle_destroy = 0;
    uintptr_t particle_set_control_point = 0;
    uintptr_t particle_set_transform = 0;
    uintptr_t path_buffer_init = 0;
    uintptr_t resource_load = 0;
    uintptr_t resource_precache = 0;
    uintptr_t service_read = 0;
    uintptr_t filesystem_close = 0;

    // sky material: building a material from text
    uintptr_t kv3_alloc = 0;
    uintptr_t kv3_destroy = 0;
    uintptr_t kv3_load = 0;
    uintptr_t material_create = 0;

};
extern Resolved g_res;

bool resolve_scene(Resolved& r);
bool resolve_weather(Resolved& r);
bool resolve_sky(Resolved& r);
// KV3 + material creation only (what making a material from text needs); resolve_sky calls it.
bool resolve_material_functions(Resolved& r);

// A pattern that has to match exactly once in `module`'s code. Logs and returns 0 otherwise.
uintptr_t scan(const char* module, const char* pattern, const char* what);
// The target of the E8 call at `at`.
uintptr_t call_target(uintptr_t at);

// ---- skybox.cpp --------------------------------------------------------------------------------------------------------------
// Resolves the material-creation functions and the resource system (once). False = a custom sky texture cannot be made.
bool sky_prepare();
bool sky_ready();
// Game thread: loads the material for the chosen skybox when it changed; `alive` false forgets it (map change, death).
void sky_tick(bool alive);
// Any thread: the material to draw the sky with (0 = leave the map's own).
uintptr_t sky_material();
// A material made from KV3 text ("materials/..." name), 0 when the engine refused it. Handles are never released.
uintptr_t make_text_material(const char* vmat_text, const char* name);
// The resource system object (ResourceSystem013), found once.
void* resource_system();

// ---- weather.cpp -------------------------------------------------------------------------------------------------------------
bool weather_prepare();
bool weather_ready();
bool weather_active(); // an effect is currently alive in the game
// Game thread. `have_origin` is false when there is no local pawn.
void weather_tick(bool have_origin, float x, float y, float z);
void weather_release();
// One-shot effects (the kill effects), game thread: the particle functions and the resource system (no hook), an effect made at a point
// and taken out after `seconds`, and the tick that takes out the expired ones (`alive` false: the map went away, they are forgotten).
bool particles_prepare();
void effect_spawn(const char* path, float x, float y, float z, float seconds);
void effects_tick(bool alive);

// ---- shared with the detours -----------------------------------------------------------------------------------------------
// Resource-path buffer the engine's string helpers fill in (layout as the engine uses it: 0xE0 bytes).
struct PathBuffer {
    uint32_t a;
    uint32_t b; // 0xC00000C8
    union {
        uintptr_t ptr;
        uint8_t data[0xC8];
    };
    uintptr_t c;
    uintptr_t type; // the resource type as a four character code: 'vtex', 'vpcf'
};
static_assert(sizeof(PathBuffer) == 0xE0);
void path_buffer_reset(PathBuffer& b);

} // namespace visuals::detail
