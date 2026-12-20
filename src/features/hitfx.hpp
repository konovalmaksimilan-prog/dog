#pragma once
// Kill effects and hit sounds (world tab, "effects" page), the ports of effect.lua and hitsound.lua.
//   kill effects  your kill (player_death with you as the attacker): a particle effect where the victim is (molotov / C4 explosion /
//                 incendiary burst / splash) and / or the taser's body effect where you are. effect.lua's PlayEffect signature no longer
//                 finds that function on 1.41.9.1 (it matches two other ones), so the effect goes through the particle manager the weather
//                 uses (visuals::queue_effect): made at the spot, taken out after 3 seconds.
//   hit sounds    each hit you deal (player_hurt) and each edge bug: "play <sound>" at its own volume (snd_toolvolume, put back 5 seconds
//                 after the last sound), from the script's list or a custom sound under csgo\sounds.
namespace hitfx {

// The script's sounds (index 5 is the custom path from the menu), then celerity's.
inline constexpr const char* kSoundNames[] = {"beep",          "bell",        "blip",       "skeet",      "night vision",
                                              "custom",        "shop click",  "home click", "timer bell", "killcard",
                                              "bullet casing", "coin pickup", "item drop",  "popcan",     "key press"};
inline constexpr const char* kSoundPaths[] = {"sounds\\ui\\beep07",
                                              "sounds\\buttons\\bell1",
                                              "sounds\\buttons\\blip1",
                                              "sounds\\buttons\\light_power_on_switch_01",
                                              "sounds\\items\\nvg_on",
                                              nullptr,
                                              "sounds\\ui\\panorama\\mainmenu_press_shop_01",
                                              "sounds\\ui\\panorama\\mainmenu_press_home_01",
                                              "sounds\\training\\timer_bell",
                                              "sounds\\ui\\killcard_1",
                                              "sounds\\weapons\\fx\\tink\\bullet_casing_07",
                                              "sounds\\ui\\coin_pickup_01",
                                              "sounds\\ui\\item_drop",
                                              "sounds\\physics\\metal\\metal_popcan_impact_hard3",
                                              "sounds\\weapons\\c4\\key_press7"};
inline constexpr int kSoundCount = 15;
inline constexpr int kSoundCustom = 5; // the custom path
// effect.lua's victim effects.
inline constexpr const char* kEffectNames[] = {"molotov", "c4 explosion", "incendiary burst", "incendiary splash"};
inline constexpr const char* kEffectPaths[] = {"particles/inferno_fx/molotov_explosion.vpcf", "particles/explosions_fx/explosion_c4_500.vpcf",
                                               "particles/inferno_fx/explosion_incend_air_falling.vpcf",
                                               "particles/inferno_fx/explosion_incend_air_splash07a.vpcf"};
inline constexpr int kEffectCount = 4;

// Start-up (after game_events::init): listens to the game's events.
void init();
// Render thread, every frame: the edge bug sound and putting the volume back.
void tick();

} // namespace hitfx
