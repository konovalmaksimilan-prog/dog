#pragma once
// The game's events (player_death, round_start, ...) for the Lua scripts. The client's event manager (CGameEventManager in client.dll,
// found by its RTTI name) fires every event the server sends through its vtable slot 8 (FireEventClientSide); an inline hook there copies
// the fields of the events listed in game_events.cpp into a queue the render thread drains. Nothing is changed: the original runs after.
//
// IGameEvent's slots on Windows (read from client.dll): 1 GetName, 6 GetBool, 7 GetInt, 9 GetFloat, 10 GetString, 15 GetPlayerSlot.
// A key is {MurmurHash2 of the lowercased name with seed 0x31415926, -1, the name}. A player field ("userid", "attacker") is a player slot:
// the controller's entity index is the slot + 1; -1 when the field is empty.
#include <string>
#include <vector>

namespace game_events {

struct Field {
    const char* key = nullptr; // static string (the event table's)
    enum Kind { Int, Float, String, Bool, Player } kind = Int;
    int i = 0;
    float f = 0.f;
    std::string s;
};

struct Event {
    std::string name;
    std::vector<Field> fields;
};

// Finds the event manager and hooks it. False (logged) when the game build moved it; the scripts then get no game events.
bool init();
// Render thread: the events fired since the last call, oldest first (at most 256 are kept).
void drain(std::vector<Event>& out);
// The map the last game_newmap named ("de_mirage"), empty before one.
std::string map_name();
// The event names the hook copies (for the docs and the "unknown event" message).
const std::vector<const char*>& names();
// A function called on the game thread for each copied event, as the game fires it (before the scripts see it). At most 8.
using Listener = void (*)(const Event&);
void add_listener(Listener fn);

} // namespace game_events
