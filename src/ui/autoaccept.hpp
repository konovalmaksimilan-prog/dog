#pragma once
// Auto accept (hud tab, "misc"), the port of autoaccept.lua. On the game's main thread (the shared panorama per-frame hook) it
// reads the matchmaking session (client.dll "48 8B 05 ? ? ? ? 48 85 C0 74 ? 83 B8 A8 00 00 00 03", its global): state at +0xA8
// (0 idle, 1 match found, 2 accepted, 3 connecting), "the async work is done" at +0xA4. On a found match it accepts with the game's own
// SetPlayerReady(nullptr, "accept") (client.dll "40 53 48 83 EC ? 48 8B DA 48 8D 15 ? ? ? ? 48 8B CB FF 15"), and ten frames later
// dispatches MatchAssistedAccept in the main menu so the accept popup shows it pressed (and plays its sound).
namespace ui::autoaccept {
// Render thread, every frame: puts the main-thread callback in while the option is on.
void tick();
} // namespace ui::autoaccept
