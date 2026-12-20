#pragma once
// Stand-in for Lootline's "game update kit" (a built-in offsets dump + a patterns.txt override file). This project finds
// everything by signature / the game's own schema and verifies them offline (tools/verify_inventory_sigs.py), so there is no
// dump to fall back on and no override file: both answers are "nothing".
#include <cstdint>
#include <string>

namespace Offsets
{
    inline std::uintptr_t FreshClient(const char*) { return 0; }
    inline const std::string* PatternOverride(const std::string&) { return nullptr; }
}
