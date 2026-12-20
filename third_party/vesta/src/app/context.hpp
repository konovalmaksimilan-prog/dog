#pragma once
// doliprane port: vesta's composition root (app/context.hpp) without its own overlay window and menu - inside the game doliprane's menu
// and render thread take their place (vesta_bridge.cpp binds them through render::presentation). The rest is vesta's own.
#include <platform/windows/input.hpp>
#include <game/memory/addresses.hpp>
#include <game/memory/memory_services.hpp>
#include <game/memory/modules.hpp>
#include <platform/windows/process.hpp>
#include <diagnostics/log.hpp>

namespace app
{

struct context_t
{
    diagnostics::logger diagnostics{};
    platform::windows::input_gateway input{};
    platform::windows::process_session process{};
    game::module_catalog modules{};
    game::address_catalog addresses{};
    // What the game-memory adapters need, bound to the objects above; they never reach for this context.
    game::memory_services memory{process, modules, diagnostics};
};

inline context_t& context()
{
    static context_t instance{};
    return instance;
}

} // namespace app
