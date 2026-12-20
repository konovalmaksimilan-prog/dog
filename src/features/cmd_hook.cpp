#include "cmd_hook.hpp"

#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../sdk/game.hpp"
#include "movement.hpp"

namespace cmdhook {
namespace {

// CCSGOInput::<vtable[25]>(CCSGOInput* this, int slot, CUserCmd* cmd). The caller (CreateMove) ignores the result.
using Fn = uintptr_t (*)(void*, int, void*);
Fn g_original = nullptr;

uintptr_t detour(void* input, int slot, void* cmd) {
    hooks::Scope scope;
    const uintptr_t result = g_original(input, slot, cmd);
    if (!hooks::unloading())
        feat::on_command(input, slot, cmd);
    return result;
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
    return true;
}

} // namespace cmdhook
