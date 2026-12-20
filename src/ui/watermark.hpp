#pragma once
// The watermark (hud tab): a panel in the menu's style in a top corner of the screen. "doliprane", then the parts that are switched
// on: your Steam name, your ping, your speed, the server's tick rate (measured: ticks per second of the game's own tick counter) and
// the time of day. Parts that mean nothing outside a match (ping, speed, tick rate) are left out there.
#include <string>

struct ImDrawList;
struct ImVec2;

namespace feat {
struct Hud;
}

namespace ui {

struct WatermarkInfo {
    std::string name; // empty = unknown
    int ping = -1;    // ms, -1 = not in a match
    int speed = -1;   // u/s, -1 = not in a match
    int tick_rate = 0; // ticks a second, 0 = not measured (yet)
    int fps = -1;      // frames a second (celerity's), -1 = not shown
    char time[16] = "";
};

// Counts the game's ticks against the wall clock: ticks a second over each full second (0 while the tick does not run).
struct TickMeter {
    int tick0 = -1;
    unsigned long long t0 = 0;
    int rate = 0;
    void update(int tick, unsigned long long now_ms);
};

// The watermark's text, the parts in order: what is drawn (tests use it).
std::string watermark_text(const WatermarkInfo& info);

// The Steam name in the text of Steam's config\loginusers.vdf: the PersonaName of the account `steam_id` (the one signed in now;
// 0 = unknown), else of the one marked MostRecent (older Steam versions), else of the one with the latest Timestamp; "" when there is
// none (tests use it).
std::string steam_persona_from_vdf(const std::string& text, unsigned long long steam_id = 0);

// The panel's size for what it shows now, and the panel drawn with its top-left at `pos`.
ImVec2 watermark_size(const feat::Hud& h);
void draw_watermark(ImDrawList* dl, const feat::Hud& h, ImVec2 pos);

// Your Steam name (Steam's loginusers.vdf, read again each minute; "" when unknown). Render thread.
std::string current_steam_name();

} // namespace ui
