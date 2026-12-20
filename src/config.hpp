#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace cfg {

enum class BindMode : int { Always = 0, Hold = 1, Toggle = 2 };

struct Bind {
    int key = 0; // virtual-key code, 0 = unbound
    int mode = static_cast<int>(BindMode::Always);
    bool toggled = false; // runtime state of Toggle binds, not saved
};

struct Feature {
    bool enabled = false;
    Bind bind{};
    bool live = false; // runtime: enabled AND its bind is currently satisfied. Refreshed once per tick by update_binds().
};

// A colour as the menu edits it (0..255 per channel).
struct Rgba {
    int r = 255, g = 255, b = 255, a = 255;
};

// One side of the ESP (enemies or teammates). Types are what the menu's multi-selects pick.
struct EspPlayers {
    bool box = false;
    float corner = 0.5f; // the corners' length, 0.5 = a full box
    Rgba box_color{255, 255, 255, 255};
    bool name = false;
    Rgba name_color{255, 255, 255, 255};
    bool weapon = false;
    bool weapon_text = false, weapon_icon = true;
    Rgba weapon_color{255, 255, 255, 255};
    bool health = false;
    bool health_text = true, health_bar = true, health_gradient = false;
    Rgba health_low{120, 220, 90, 255}, health_high{120, 220, 90, 255};
    bool skeleton = false;
    Rgba skeleton_color{255, 255, 255, 255};
    bool ammo = false;
    bool ammo_text = false, ammo_bar = true, ammo_gradient = false;
    Rgba ammo_low{89, 166, 255, 255}, ammo_high{89, 166, 255, 255};
    bool flags = false;
    bool flag_distance = false, flag_cash = false, flag_armor = false, flag_scoped = false, flag_bomb = false;
    Rgba flags_color{255, 255, 255, 255};
};

// A chams target: a visible look and one drawn through walls.
struct ChamsLayer {
    bool visible = false;
    int visible_material = 1;
    Rgba visible_color{255, 255, 255, 255};
    bool occluded = false;
    int occluded_material = 0;
    Rgba occluded_color{255, 0, 0, 255};
};

struct Settings {
    // ---- general ---------------------------------------------------------------------------------------------
    bool master = true;
    int menu_key = 0x2D; // VK_INSERT
    int unload_key = 0;  // optional extra unload key (0 = menu button only)

    // ---- movement --------------------------------------------------------------------------------------------
    Feature bhop;       // the subtick bunnyhop: the user's subtick bhop.txt (features/bhop_core.hpp); hold jump
    Feature autostrafe; // the sub-tick auto strafe: the user's autostrafe.txt (features/strafe_core.hpp); a movement key held in the air

    Feature edgejump; // jump when all four corners of the footprint are over a drop (4-ray scan, 14 units out); trace based
    bool edgejump_safety = false; // the scan 13 units out instead of 14 (the user's edgejump.txt: "14 is just too high sometimes")

    Feature jumpbug;  // the user's jumpbug.cpp (features/jumpbug.hpp)
    Feature pixelsurf;              // features/pixelsurf.cpp: the port of ps.txt, as on 2026-10-13
    int pixelsurf_method = 0;       // 0 doliprane's (the port with fov, hold, assist, acceleration), 1 the second (the user's source as given)
    bool pixelsurf_silent = false;  // the camera is not turned to the routine's yaw (the 2026-10-13 option)
    bool pixelsurf_fast_fall = false; // the surf starts only once the fall is under -28 u/s
    bool pixelsurf_free_yaw = false; // the camera stays with the mouse: only the command turns (held there while the pixel surf writes)
    bool pixelsurf_assist = false;   // goes to a wall within 32 units, pressing toward it along it, until the routine catches it
    int pixelsurf_fov = 90;          // a wall is taken only when its run is within this of the view (degrees; 90: any in front)
    bool pixelsurf_accel = false;    // on the pixel: the push angled so the air adds speed along the wall
    bool chat_pixelsurf = false;    // a line in the game's chat when a pixel surf catches
    bool pixelsurf_finder = false;  // features/pixelfinder.cpp: the pixels around you, found and marked
    Rgba pixelsurf_finder_color{120, 220, 255, 255};
    Feature edgebug;  // experimental: the user's edgebug.txt, its look-ahead run on the DLL's own movement simulation (features/edgebug.hpp)
    int edgebug_method = 0; // 0 assisted (features/edgebug.hpp), 1 classic (features/strafe_one.hpp)
    int edgebug_ticks = 64;           // how far ahead the fall is followed (both methods)
    bool edgebug_only_velocity = false; // only a fall cut to nothing counts (else any fall slowed in the air, the hackvshack DLL's)
    bool edgebug_lock_camera = false; // the view held while an edge bug is planned
    bool edgebug_draw_path = false;   // the path to the coming edge bug drawn in the world
    Rgba edgebug_path_color{255, 255, 255, 255};
    // kill effects and hit sounds (world tab, "effects"; features/hitfx.cpp)
    bool fx_victim = false, fx_local = false;
    int fx_victim_effect = 0;
    bool hitsound = false, ebsound = false;
    int hitsound_type = 0, hitsound_volume = 25, ebsound_type = 0, ebsound_volume = 25;
    char hitsound_custom[128] = ""; // a sound under csgo\sounds ("sounds\\mysound"), the "custom" choice
    bool autoaccept = false;      // accepts a found match (hud tab, misc; ui/autoaccept.cpp)
    Feature fastladder; // climbs ladders at twice the speed (features/fastladder.cpp)
    bool chat_edgebug = false;   // a line in the game's chat (only on this PC) when an edge bug hits
    int edgebug_assist_chance = 70; // percent

    Feature quickstop; // the keys against the speed on the axes no movement key is held on (features/quickstop.cpp)
    Feature moonwalk;  // the move turned half backwards at the end of every tick on the ground (features/moonwalk.cpp)
    Feature blockbot;      // blockbot.lua's (features/blockbot.hpp), on the movement tab, behind the aim tab's lock
    int blockbot_mode = 0;         // 0 view angles, 1 front block
    bool blockbot_autojump = false;
    bool blockbot_draw = false;    // the target's circles and the line to it
    Rgba blockbot_color{0, 255, 255, 255};
    Rgba blockbot_head_color{255, 255, 0, 255}; // standing on their head
    Feature minijump;  // jump + duck on takeoff, both released next tick
    Feature longjump;  // botox's: the crouch on the takeoff tick and the next (features/jump_styles.cpp)
    bool longjump_adaptive = false; // adaptive key cancelling: the key moved along let go from the takeoff
    bool longjump_stop_let_go = true, longjump_stop_landed = true, longjump_stop_time = true; // when it ends
    float longjump_adaptive_time = 0.3f; // seconds after the jump (the "time" stop)
    Feature crouchhop; // hold duck in the air while jumping

    // ---- aim (features/aim.hpp, features/legitbot.cpp) -------------------------------------------------------------------------------
    // Aim tab (features/aim.hpp): the legitbot (legitbot.cpp, this DLL's own), the triggerbot (from celerity's, with the spread seed of its ragebot: the
    // game's own GetTickViewAngles / CalcSpread). For practice against bots only: all of it stays off unless the game was started with
    // Runs only behind the lock (-insecure and only bots).
    Feature triggerbot;
    bool trigger_seed = false; // the bullet spread by the shot's seed (else the crosshair)
    bool trigger_head = true, trigger_chest = true, trigger_stomach = true, trigger_legs = false;
    int trigger_delay = 0; // ms a new target is waited for
    bool trigger_smoke = true, trigger_flash = true; // not through a smoke / not while flashed
    // legitbot (features/legitbot.cpp), per weapon group (0 general: the groups that do not override it use it)
    struct LegitGroup {
        bool override_general = false;
        float fov = 4.f;       // degrees from the crosshair (where the bullets go)
        float smooth = 8.f;    // 1: straight there; n: a 1/n of the way a tick
        float max_speed = 0.f; // degrees a tick at most (0: no cap)
        int reaction = 80;     // ms before a new target is aimed at
        int switch_delay = 150; // ms after a target is lost before another one is taken
        bool head = true, neck = false, chest = true, stomach = false, pelvis = false, legs = false;
        bool nearest = true; // the hitbox nearest the crosshair (else the first in head ... legs order)
        bool rcs = true;
        int rcs_x = 100, rcs_y = 100; // percent of the recoil taken out (pitch / yaw)
        int rcs_start = 1;            // from this bullet of a spray
        bool rcs_standalone = true;   // the recoil taken out with no target too
        // mouse movement & humanization
        bool mouse_move = true;        // use subtick mouse deltas instead of writing view angles
        int humanize = 2;              // 0: off, 1: low, 2: medium, 3: high
        float mouse_sens = 1.0f;       // eDPI / 1000 multiplier
    };
    static constexpr int kLegitGroups = 7; // general, pistol, rifle, sniper, smg, shotgun, machine gun
    Feature legitbot;
    LegitGroup legit[kLegitGroups];
    int legit_target = 0; // 0 nearest the crosshair, 1 nearest, 2 lowest health
    bool legit_on_shot = false, legit_sticky = true, legit_smoke = true, legit_flash = true, legit_jump = true, legit_scope = true;
    bool legit_draw_fov = false;
    Rgba legit_fov_color{255, 255, 255, 90};
    int legit_edit_group = 0; // the weapon group the menu shows

    // ---- ESP (visuals tab; the port of celerity's, everything off until switched on) -------------------------------------------------
    EspPlayers esp_enemy; // enemies: box, name, weapon, health, skeleton, ammo, flags
    EspPlayers esp_team;  // teammates: box, name, weapon, health, skeleton
    // grenades in flight and burning / smoking: icon, name, distance, the time left
    bool esp_grenades = false;
    bool esp_grenades_icon = true, esp_grenades_text = false, esp_grenades_distance = false, esp_grenades_timer = false;
    Rgba esp_grenades_color{255, 255, 255, 255};
    bool esp_grenade_trails = false;     // the path each grenade flew
    bool esp_grenade_trajectory = false; // where the grenade in your hand lands (pin pulled)
    Rgba esp_trajectory_color{89, 217, 255, 255}, esp_trajectory_end_color{255, 89, 89, 255};
    // the bomb (planted, or lying on the ground)
    bool esp_bomb = false;
    bool esp_bomb_icon = true, esp_bomb_text = false, esp_bomb_time = false, esp_bomb_distance = false, esp_bomb_glow = false;
    Rgba esp_bomb_color{255, 77, 77, 255};
    // weapons lying on the ground
    bool esp_drops = false;
    bool esp_drops_icon = true, esp_drops_text = false, esp_drops_ammo = false, esp_drops_distance = false, esp_drops_glow = false;
    Rgba esp_drops_color{255, 255, 255, 255};
    // smokes by team
    bool esp_smoke_color = false;
    Rgba esp_smoke_t{255, 89, 64, 255}, esp_smoke_ct{64, 140, 255, 255};

    // ---- chams and glow (visuals tab) -----------------------------------------------------------------------------------------------
    ChamsLayer chams_enemy, chams_team, chams_weapon, chams_arms; // material: see esp::kChamsMaterials
    bool glow = false; // enemies glow through walls
    Rgba glow_color{255, 255, 255, 255};
    bool custom_model = false;          // your player model (visuals/model_changer.cpp)
    bool weapon_models = false;         // custom weapon models (visuals/weapon_models.cpp)
    bool weapon_models_all = false;     // the models page lists every model for any weapon
    char weapon_models_map[2048] = "";  // "ak47=weapons/.../x.vmdl;awp=..." (the model kept for each kind of weapon)
    bool nade_helper = false;           // the grenade helper (features/nades.cpp, drawn by esp_draw.cpp)
    bool nade_held_only = true;         // only the lineups of the grenade in hand
    bool nade_save_jump = false;        // a lineup saved from the menu is a jump throw
    bool clantag = false;               // the clan tag: a text typed out before your name (ui/clantag.cpp, sent by ui/namechanger.cpp)
    char clantag_text[32] = "doliprane"; // its text
    int clantag_speed = 400;            // milliseconds a step
    int clantag_anim = 1;               // ui::clantag::kAnimations
    char custom_model_path[160] = "";   // "characters/models/.../x.vmdl"

    // ---- overlay ---------------------------------------------------------------------------------------------
    bool hud_speed = false;      // big speed number + (below) the feature indicators: off by default, the graph and keys carry the screen
    bool hud_indicators = false;
    // The velocity and the indicators (hud tab, "velocity" / "indicators"; ui/indicators.cpp, the port of BetterIndicators.lua).
    Rgba velo_color{255, 255, 255, 255};
    bool velo_3color = true, velo_3color_custom = false;
    Rgba velo_up{28, 190, 84, 255}, velo_down{210, 103, 112, 255}, velo_stable{209, 170, 80, 255};
    bool velo_2color = false, velo_2color_custom = false;
    Rgba velo_low{90, 90, 90, 255}, velo_high{255, 255, 255, 255};
    int velo_threshold = 250;
    bool velo_fade = true;
    bool velo_takeoff = true;
    float velo_x = -1.f, velo_y = -1.f; // the velocity's box (-1: centred, 85 % down the screen)
    int vi_text_size = 28;
    bool vi_shadow = true, vi_outline = false, vi_bold = false;
    float ind_x = -1.f, ind_y = -1.f; // the indicators' box (-1: centred, under the velocity)
    int ind_spacing = 28, ind_fade = 10, ind_layout = 0; // layout: 0 a row, 1 stacked by priority
    bool ind_detected = true;
    Rgba ind_detected_color{0, 255, 120, 255};
    int ind_detected_cs = 35; // hundredths of a second
    bool ind_particles = true;
    int ind_particle_amount = 12, ind_particle_spread = 18, ind_particle_life = 35;
    // one per tag, in ui::indicators::kNames' order (jb lj eb mj lej bh as ch qs fl mw ps)
    bool ind_on[12] = {true, true, true, true, true, true, true, true, true, true, true, true};
    Rgba ind_color[12] = {{255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255},
                          {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255},
                          {255, 255, 255, 255}};
    bool spectator_list = false; // the players watching you (menu style, right edge of the screen)
    bool keybinds = false;       // the features whose key is held / toggled on, in a box
    float keybinds_x = -1.f, keybinds_y = -1.f;
    bool hitlog = false;         // your hits, top left of the screen
    bool hitlog_chat = false;    // the same in the game's chat (only on this PC)
    bool snap = true;            // while dragging the graph / keystrokes: stick to the screen centre, the edges and each other (alt = free)

    // ---- velocity graph --------------------------------------------------------------------------------------
    bool graph = false;          // draw the graph
    int graph_w = 360;           // size in pixels
    int graph_h = 120;
    int graph_seconds = 5;       // history shown
    int graph_scale = 0;         // 0 = auto (range follows the data), 1 = fixed (0 .. graph_max)
    int graph_max = 600;         // fixed top speed
    int graph_alpha = 75;        // background opacity, percent
    bool graph_fill = true;      // gradient under the line
    bool graph_value = true;     // current speed in the corner
    float graph_x = -1.f;        // top-left in pixels; negative = default spot, set by dragging
    float graph_y = -1.f;

    // ---- keystroke indicator ---------------------------------------------------------------------------------
    bool keys = false;           // W A S D + space
    int keys_size = 30;          // key size in pixels
    int keys_alpha = 70;         // how visible a released key is, percent
    float keys_x = -1.f;         // top-left in pixels; negative = default spot, set by dragging
    float keys_y = -1.f;

    // ---- media player (hud tab) ------------------------------------------------------------------------------
    bool csgo_hud = false;       // scaleform-hud-cs2's CS:GO hud in CS2's own HUD panel (visuals/scaleform.cpp)
    bool media = false;          // what Windows says plays (Spotify, a browser...): cover, title, artist, time, the controls
    int media_alpha = 90;        // background opacity, percent
    bool radio_button = false;   // the radio's button in CS2's own main menu, next to "quit" (it opens the hud tab's radio page)
    int radio_volume = 50;       // percent
    float media_zoom = 1.f;      // the mouse wheel over the box while the menu is open, 0.5 ... 3
    float media_x = -1.f;        // top-left in pixels; negative = default spot, set by dragging
    float media_y = -1.f;

    // ---- inventory changer -----------------------------------------------------------------------------------

    // ---- world tab: world modulation (the config keys still start with "vis."). Everything is off until switched on; the
    //      engine hooks behind it are only installed the first time one of these is on. -------------------------------
    bool vis_sky = false;     // replace the map's sky texture
    int vis_sky_index = 0;    // index into visuals::skyboxes()
    bool vis_sky_color = false; // tint the sky, the clouds and the sun
    Rgba vis_sky_tint{255, 255, 255, 255};
    Rgba vis_cloud{255, 255, 255, 255}; // alpha counts: 0 hides the clouds
    Rgba vis_sun{255, 255, 255, 255};   // alpha counts: 0 hides the sun
    bool vis_world = false;   // tint the world (alpha is left as the engine has it: nothing becomes see-through)
    Rgba vis_world_color{115, 125, 160, 255};
    bool vis_lighting = false;
    Rgba vis_light_color{173, 192, 255, 255};
    float vis_light_intensity = 0.85f;
    bool vis_bloom = false;
    float vis_bloom_value = 1.0f;
    bool vis_gamma = false;
    float vis_gamma_value = 2.2f;
    bool vis_dof = false; // depth of field
    float vis_dof_near_blurry = 0.f;
    float vis_dof_near_crisp = 5.f;
    float vis_dof_far_crisp = 600.f;
    float vis_dof_far_blurry = 1400.f;
    bool vis_weather = false; // snow / rain / stars falling around you
    int vis_weather_type = 0; // 0 snow, 1 rain, 2 stars
    Rgba vis_weather_color{117, 120, 142, 255};
    bool vis_fog = false;     // replaces the map's fog with this one
    float vis_fog_density = 0.5f;
    float vis_fog_anisotropy = 0.5f;
    float vis_fog_distance = 8000.f;
    Rgba vis_fog_color{160, 175, 210, 255};
    bool vis_wetness = false; // wet-looking surfaces
    float vis_wet_density = 1.8f;
    float vis_wet_speed = 0.8f;
    bool vis_wind = false;    // foliage sway (and the slant of rain)
    float vis_wind_strength = 3.f;
    float vis_wind_direction = 0.f;
    float vis_wind_turbulence = 1.f;

    // ---- menu look -------------------------------------------------------------------------------------------
    int menu_color = 0; // accent preset (see ui::skin::accent_names)
    // the watermark (hud tab): a panel in a top corner with the parts switched on
    bool wm = false;
    bool wm_name = true, wm_ping = true, wm_velocity = true, wm_tick = true, wm_time = true, wm_fps = false;
    int wm_position = 0; // 0 top right, 1 top left (where it starts; dragging puts it anywhere)
    float wm_x = -1.f, wm_y = -1.f; // top-left in pixels; negative = the corner above
    float wm_zoom = 1.f;
    // unlock spectating (world tab): while dead on a server that only lets you watch your team (mp_forcecamera), watch anyone
    bool spec_unlock = false;
    // camera (world tab, camera page)
    bool cam_fov = false;
    float cam_fov_value = 100.f;   // 60 ... 140, not while scoped
    bool cam_vm = false;           // viewmodel
    float cam_vm_fov = 68.f;       // 40 ... 130
    float cam_vm_x = 1.f, cam_vm_y = 1.f, cam_vm_z = -1.f; // -10 ... 10 (past the game's own limits the viewmodel itself is moved)
    Feature thirdperson;              // velocity's third person (its key works without the movement master switch)
    float thirdperson_distance = 85.f; // 35 ... 200
    float thirdperson_hull = 12.f;     // 0 ... 20: the box swept from the eyes to the camera, which stops at walls
    // removals (world tab, removals page)
    bool rem_crosshair = false, rem_scope = false, rem_legs = false, rem_decals = false;
    bool rem_3dsky = false, rem_postprocess = false, rem_particles = false, rem_hud = false, rem_viewmodel = false;
    bool rem_viewpunch = false;   // the camera keeps the mouse's pitch / yaw (recoil and hit punch not shown)
    bool rem_flash = false, rem_smoke = false, rem_shadows = false, rem_skyfog = false, rem_overhead = false;
    bool cam_aspect = false;       // stretch the picture
    float cam_aspect_value = 1.333f; // 0.5 ... 4
    // bomb and radar (world tab, "bomb & radar" page)
    Rgba bomb_color{255, 90, 70, 255}; // the bomb on the radar
    bool bomb_timer = false;      // the planted bomb's panel: time left, defuse
    bool bomb_site = true;        // the site letter on the label and the panel
    float bomb_x = -1.f, bomb_y = -1.f; // the panel's top-left; negative = top centre
    bool radar_reveal = false;    // every enemy shows on the game's radar
    bool radar = false;           // a radar of our own on screen
    bool radar_team = true;       // teammates on it too
    bool radar_bomb = true;       // the bomb on it
    int radar_size = 200;         // px, 120 ... 400
    int radar_range = 2500;       // units from the centre to the edge, 500 ... 6000
    int radar_alpha = 90;         // background opacity, percent
    Rgba radar_enemy{235, 85, 70, 255};
    Rgba radar_teammate{90, 170, 255, 255};
    float radar_x = -1.f, radar_y = -1.f; // top-left; negative = left edge, upper third
    // the scope overlay (world tab, removals page): drawn while you are scoped
    bool scope_overlay = false;
    bool force_crosshair = false; // the game's own crosshair with a sniper rifle out, not scoped (visuals / world)
    int scope_style = 0;          // 0 lines, 1 circle, 2 corners
    Rgba scope_color{0, 0, 0, 255};
    int scope_thickness = 2;      // 1 ... 8 px
    int scope_gap = 0;            // 0 ... 80 px around the middle
    int menu_scale = 100; // the menu's size in percent (100 ... 200, for high resolution screens); the HUD keeps its own

    // ---- discord rich presence (settings tab): "Playing CS2", two lines of your own and the doliprane logo -----------------------------
    bool discord = false;
    char namechanger_name[32] = "";    // the name changer's text box
    char namechanger_applied[32] = ""; // the name kept (set with "Set name": sent again on every game until reset)
    bool namechanger_on = false;
    char discord_details[64] = "with doliprane movement cheat"; // the first line under "Playing CS2" ({status}, {speed}, {name} work)
    char discord_state[64] = "";                               // the second line ("" = none)

    // ---- the menu's buddy (settings tab): a little creature sitting on the menu ------------------------------------------------------
    bool buddy = false;
    int buddy_species = 0; // see ui::buddy::kSpeciesNames
    char buddy_name[20] = "byte";

    // ---- advanced --------------------------------------------------------------------------------------------
    bool paranoid = true; // after an exception, sit a feature out for a while instead of retrying every tick
};

Settings& get();

// Where load() / save() read and write. The default is C:\doliprane_cs2\config.txt until init_configs() points them at the config in
// use; the offline tests point it at a scratch file so running them can never overwrite a real config. nullptr: back to the default.
void set_path(const char* path);
// Resets to defaults, then applies the file load() reads (if present). A file from another version loads: names it does not know are
// skipped, settings it does not have stay at their defaults, numbers are kept inside each setting's range.
void load();
bool save();
void reset_defaults();
// Saves the config in use about a second after the settings stopped changing (call every frame; it looks every half second). True
// when it saved.
bool autosave(uint64_t now_ms);

// A setting another module keeps as one line of text in the config file (kExtraNames: the aim tab's vesta settings as JSON): saved and
// loaded with the config in use, cleared by reset_defaults(). extras_generation() moves on every load and reset (the module reads its
// text again then).
inline constexpr const char* kExtraNames[] = {"vesta.aim"};
void set_extra(const char* name, const std::string& value);
std::string extra(const char* name);
unsigned extras_generation();

// ---- named configs (settings tab) --------------------------------------------------------------------------------------------------
// Every config is <root>\configs\<name>.txt; the one in use is remembered in <root>\current_config.txt and loaded at start. The root
// is C:\doliprane_cs2 (the tests use a scratch folder). A name is 1..32 letters, digits, spaces, '-' or '_'.
void set_config_root(const char* folder); // tests, before init_configs()
// At start, before load(): the first time, the old single config.txt is copied as "default" (and kept); then save() / load() use the
// config in use (the remembered one, else the first there is, else "default").
void init_configs();
[[nodiscard]] std::vector<std::string> configs(); // the names there are, sorted (case-insensitive)
[[nodiscard]] const std::string& current_config();
[[nodiscard]] bool valid_config_name(const std::string& name);
enum class ConfigResult { Ok, BadName, Exists, Missing, Failed };
ConfigResult create_config(const std::string& name); // the settings as they are, as a new config, which is now the one in use
ConfigResult save_config(const std::string& name);   // the settings as they are into that config (made if missing), now in use
ConfigResult load_config(const std::string& name);   // that config's settings; now in use
ConfigResult rename_config(const std::string& from, const std::string& to); // the file is renamed; still in use if it was
// The file goes. If it was in use, the first one left is loaded (none left: the settings as they are become "default").
ConfigResult delete_config(const std::string& name);

// ---- export / import (settings tab): a config as one line of text ------------------------------------------------------------------
// "dlp3." and Crockford base32 (no character a chat app formats; any case reads, anything else in it is skipped) of: the length, the
// config's name, then every setting that differs from the defaults as (id, value), and a checksum ("dlp2." codes, base64url, still
// read when they arrive whole). A
// setting's id is a hash of its name, so codes work between versions: a setting the reader does not have is skipped, one the code does
// not hold stays at its default. What belongs to one PC is left out and kept as it is on importing: the menu and unload keys, the menu
// size, where the boxes sit, the rich presence switch, the text settings.
[[nodiscard]] std::string export_code();
enum class ImportStatus { Ok, Empty, NotACode, OldCode, Damaged, SaveFailed };
struct ImportResult {
    ImportStatus status = ImportStatus::NotACode;
    std::string name; // the code's config name (import_as_config: the config it was saved as)
    int applied = 0;  // settings set from it
    int unknown = 0;  // settings in it this version does not have
};
// Applies a code (spaces and line breaks in it are ignored), or a config file's "key=value" lines: the defaults, then what it holds.
// Nothing is saved. A text that is not a working code changes nothing.
ImportResult import_code(const std::string& text);
// import_code(), then the result saved as a new config (the code's name; " 2", " 3"... when taken), which is now in use.
ImportResult import_as_config(const std::string& text);
// Tests: a code made from raw entries (kind 0 bool, 1 int, 2 float x10000), and whether every setting has its own id.
struct CodeEntryForTests {
    std::string key;
    int kind;
    int64_t value;
};
[[nodiscard]] std::string encode_code_for_tests(const std::string& name, const std::vector<CodeEntryForTests>& entries, int version = 3);
[[nodiscard]] bool code_ids_unique();

// Re-evaluates every feature's bind exactly once (call once per tick, after input::update()).
void update_binds();

// A setting by its config name (bool / int / float settings; a bool reads 0 or 1). False: no such setting.
bool get_setting(const std::string& name, double& out);
bool set_setting(const std::string& name, double value);
// 1 bool, 2 int, 3 float; 0 when there is no such setting (Lua's config.get / config.list).
int setting_kind(const std::string& name);
std::vector<std::string> setting_names();

inline bool active(const Feature& f) { return f.live; }

} // namespace cfg
