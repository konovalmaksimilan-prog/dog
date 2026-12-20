#pragma once

namespace ui {

// The visuals tab's pages that are not about players (visuals_page.cpp puts the tab together). Each draws into the current menu window
// at `top`. The engine side lives in src\visuals.
void scene_page(float top);    // the sky, the world's colour and light, bloom, gamma, depth of field
void weather_page(float top);  // snow / rain / stars, wind, fog, wetness
void camera_page(float top);   // field of view, aspect ratio, third person, viewmodel, spectating, the scope overlay
void removals_page(float top); // what is taken off the world and off the screen
// The misc tab's "effects" page: kill effects and hit sounds.
void effects_page(float top);

} // namespace ui
