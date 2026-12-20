// The movement tests link the movement code without the ESP: the grenade landing simulation it calls does nothing here, and the aim
// tab reads no bones. Not used by the DLL.
#include "esp/esp.hpp"

namespace esp {
void trajectory_tick(uintptr_t) {}
bool bone_pos(uintptr_t, int, sdk::Vec3&) { return false; }
} // namespace esp
