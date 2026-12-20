#pragma once

namespace ui {

// The "visuals" tab of the menu, its pages along a strip at the top: the players (enemy, friendly: celerity's ESP; chams and glow, with
// the live agent-model preview on the right), the world (grenades, smokes, the bomb, weapon drops, the radars), the scene (sky, light),
// the weather, the camera (fov, third person, viewmodel, scope overlay) and the removals. Draws into the current menu window.
void page_visuals();
constexpr int kVisualsPageCount = 8;
extern const char* const kVisualsPages[kVisualsPageCount];
// One of its pages at `top` (the search draws them all) and the page shown (a click on a result opens one).
void visuals_page(int sub, float top);
int& visuals_sub();
// The "world" page (grenades, smokes, the bomb, weapon drops, the radars).
void world_esp_page(float top);
// The screenshot tool: which page shows (kVisualsPages' order).
void preview_select_visuals_page(int page);

} // namespace ui
