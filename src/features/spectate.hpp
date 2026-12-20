#pragma once
// Unlock spectating (world tab). Dead on a server that only lets you watch your own team (mp_forcecamera 1, competitive), the
// attack keys still cycle through every living player, enemies included:
//   * a teammate: asked of the server as usual ("spec_player <index>");
//   * an enemy: the server keeps you on a teammate, and this module puts the camera where the enemy's eyes are (its camera
//     services' CalcView, in the client mode's OverrideView), every frame. Meanwhile it keeps asking the server for the teammate
//     closest to that enemy, so the game keeps getting the enemy's movement.
// From the "unlock spec" snippet; the addresses are found by signature (all checked unique on client.dll 1.41.9.0):
//   HandleObserverKeyInput (hooked)  the observer's attack / attack2 keys
//   SpectatorClientCmd               runs "spec_player N" for slot 0
//   OverrideView (hooked)            slot 15 of the client mode's vtable; CViewSetup origin +0x4A0, angles +0x4B8
//   CalcView                         slot 34 of CCSPlayer_CameraServices' vtable: (origin*, angles*, fov*)
// Nothing is hooked until the option is first switched on.
#include <cstdint>
#include <vector>

namespace spectate {

// Every frame (render thread): installs the hooks the first time the option is on.
void tick();

// The addresses the module needs, found in client.dll (the offline image tests check them).
struct Resolved {
    uintptr_t key_input = 0;    // HandleObserverKeyInput
    uintptr_t client_cmd = 0;   // SpectatorClientCmd
    uintptr_t override_view = 0;
    bool ok() const { return key_input && client_cmd && override_view; }
};
Resolved resolve();

// ---- the choice of the next player (pure: tested offline) --------------------------------------------------------------------------
struct Candidate {
    int index = 0;      // the controller's entity index (what spec_player takes)
    uintptr_t pawn = 0;
    int team = 0;
};
// The player after (`next`) or before `current` among `alive` (sorted by index here); `current` not among them: the first or the last.
// -1 when there is nobody.
int pick(std::vector<Candidate> alive, uintptr_t current_pawn, bool next, Candidate* out);

} // namespace spectate
