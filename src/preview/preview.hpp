#pragma once
// Live agent-model preview for the visuals tab: celerity's model_preview. A hidden Panorama player
// panel is created and its composition texture captured; the tab draws the live agent model with
// the ESP of the page's settings over it.
//
// Status machine: Unavailable (hooks/contracts missing: a dark panel with the reason) ->
// AwaitingPanorama (waiting for a Panorama context) -> AwaitingTexture (panel created, texture
// not captured yet) -> Ready (live model). draw() self-primes creation while the tab is open.
#include "../config.hpp"

#include <imgui.h>

namespace preview {

enum class Status : unsigned char { Unavailable, AwaitingPanorama, AwaitingTexture, Ready };

bool init();     // installs the hooks; false = preview stays Unavailable (never fatal)
void shutdown(); // removes them, cleans the panel up

Status status();
const char* status_text();

// Draws the model with the ESP of `esp_cfg` over it (or the status) into [min, max) on the current window's draw list.
void draw(const ImVec2& min, const ImVec2& max, const cfg::EspPlayers& esp_cfg, bool enemy);

} // namespace preview
