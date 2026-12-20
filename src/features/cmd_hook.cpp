#include "cmd_hook.hpp"

#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../esp/esp.hpp"
#include "../sdk/game.hpp"
#include "../visuals/visuals.hpp"
#include "movement.hpp"

#include <cstdint>
#include <cstring>

namespace cmdhook {
namespace {

// CCSGOInput::<vtable[25]>(CCSGOInput* this, int slot, CUserCmd* cmd). The caller (CreateMove) ignores the result, so we
// just hand back whatever the original produced.
using Fn = uintptr_t (*)(void*, int, void*);
Fn g_original = nullptr;

uintptr_t detour(void* input, int slot, void* cmd) {
    hooks::Scope scope;
    const uintptr_t result = g_original(input, slot, cmd);
    if (!hooks::unloading()) {
        feat::on_command(input, slot, cmd);
        visuals::on_game_tick(slot); // sky material and weather: the game's own thread, every command
        esp::chams_game_tick();      // the chams materials, once wanted
    }
    return result;
}

// CCSGOInput::ValidateInput (vtable[8]): copies the command's angles to the camera. While a feature keeps the camera (the fast ladder's
// turned command), the camera is put back after it, like velocity's handle_view_angles hook.
using ValidateFn = void (*)(void*, int);
ValidateFn g_validate = nullptr;

void validate_detour(void* input, int a2) {
    hooks::Scope scope;
    sdk::Vec3 camera{};
    const bool keep = !hooks::unloading() && feat::camera_kept() && game::view_angles(camera);
    g_validate(input, a2);
    if (keep)
        game::set_view_angles(input, camera);
}

void install_validate() {
    void** slot = game::input_slot(8);
    static const uint8_t kPrologue[] = {0x40, 0x53, 0x48, 0x83, 0xEC}; // push rbx; sub rsp, imm8 (VALIDATEINPUT_PATTERN's start)
    if (!slot || !*slot || std::memcmp(*slot, kPrologue, sizeof(kPrologue)) != 0) {
        LOGW("ValidateInput (CCSGOInput vtable[8]) not recognised: the fast ladder may turn the camera");
        return;
    }
    if (hooks::hook_vtable_slot(slot, reinterpret_cast<void*>(&validate_detour), reinterpret_cast<void**>(&g_validate)))
        LOGI("ValidateInput hooked (the camera stays put while the fast ladder turns the command)");
}

} // namespace

bool install() {
    void** slot = game::cmd_stage_slot();
    if (!slot) {
        LOGE("cmd stage vtable slot unavailable");
        return false;
    }
    if (!hooks::hook_vtable_slot(slot, reinterpret_cast<void*>(&detour), reinterpret_cast<void**>(&g_original))) {
        LOGE("failed to hook the command stage");
        return false;
    }
    LOGI("command hook installed (original %p)", reinterpret_cast<void*>(g_original));
    install_validate();
    return true;
}

} // namespace cmdhook
