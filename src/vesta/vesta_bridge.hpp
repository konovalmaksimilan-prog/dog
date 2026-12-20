#pragma once
// The aim tab: doliprane's legitbot (features/legitbot.cpp) and triggerbot (features/aim.cpp),
// Runs only behind the lock (-insecure and only bots).
#include <string>

struct ImDrawList;

namespace vesta_port {

// Main thread, after doliprane's own start: reads settings from config.
bool start();
// Unload: reset aimbot state.
void stop();
bool running();

// Render thread, every frame in a match: FOV ring drawn by legitbot.
void render(ImDrawList* dl);

// Called by the page after drawing it: changed settings published and written into config.
void settings_changed();

// The aim tab's page (ui/menu.cpp: page_aim).
void page();

} // namespace vesta_port