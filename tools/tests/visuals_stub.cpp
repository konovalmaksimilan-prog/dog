// A stand-in for src/visuals in the UI preview: the one lookup the visuals page makes, with sample data and no engine behind it.
// Not used by the DLL.
#include "visuals/visuals.hpp"

namespace visuals {

const std::vector<Skybox>& skyboxes() {
    static const std::vector<Skybox> list = {
        {"Map default", ""}, {"Vertigo", "x"}, {"Mirage", "x"}, {"Dust 2", "x"}, {"Nuke", "x"}, {"Anubis", "x"}, {"Overpass", "x"}, {"Train", "x"},
        {"Aztec", "x"},      {"Italy", "x"},   {"Office", "x"}, {"Cloudy", "x"}, {"Rain night", "x"}, {"Daylight", "x"}, {"Jungle", "x"}, {"Sunset", "x"},
    };
    return list;
}

} // namespace visuals

// The name changer (settings tab) needs the game's main thread: nothing happens in the preview.
#include "ui/namechanger.hpp"

namespace ui::namechanger {
bool set_name(const char*) { return false; }
void reset_name() {}
} // namespace ui::namechanger

// The chams and glow look their functions up and make their materials through these: nothing to find in the preview.
#include "visuals/visuals_internal.hpp"

namespace visuals::detail {
uintptr_t scan(const char*, const char*, const char*) { return 0; }
uintptr_t call_target(uintptr_t) { return 0; }
uintptr_t make_text_material(const char*, const char*) { return 0; }
} // namespace visuals::detail
