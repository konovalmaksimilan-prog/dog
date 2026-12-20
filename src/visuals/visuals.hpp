#pragma once
// World modulation (the "visuals" tab): sky texture and colours, world / lighting colour, bloom, gamma, depth of field, fog,
// wetness, wind and falling snow / rain / stars. Each one is a small override on a rendering function of the engine; nothing is
// read about other players and nothing becomes see-through (the world tint keeps the engine's own alpha).
//
// The engine hooks are installed the first time an option is switched on, never before. Everything here is a no-op until then.
#include <string>
#include <vector>

namespace visuals {

struct Skybox {
    std::string name; // "Mirage"
    std::string path; // "materials/skybox/sky_de_mirage_exr_71e5f2a1.vtex"; empty = the map's own sky
};
// The built-in list (every file exists in CS2 1.41.8.9's archives) followed by any loose .vtex_c files in csgo\materials\skybox.
const std::vector<Skybox>& skyboxes();

// Render thread, once per frame: installs the hooks the first time an option is on and publishes which options are on.
void tick();
// Game thread (from the command hook, ~64 times a second): custom sky material, the weather particles and the one-shot effects.
void on_game_tick(int slot);
// Any thread: a particle effect (a .vpcf path) to make at a point on the game thread's next tick, gone after `seconds` (the kill effects).
void queue_effect(const char* path, float x, float y, float z, float seconds);
// Before the hooks are removed: takes the weather effect out of the game.
void shutdown();

} // namespace visuals
