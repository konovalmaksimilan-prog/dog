// Chams (visuals tab, "chams" page): the port of celerity's (features/chams). scenesystem's CSceneAnimatableObject::GeneratePrimitives
// is hooked: for a player pawn, the preview player, your viewmodel arms or weapon, the original is run once per layer and the
// primitives it adds get our material and colour (the through-walls layer first, then the visible one). SortPrimitives is hooked
// after the original to move the primitives of the overlay materials last, so they draw over the model.
//
//   GeneratePrimitives  scenesystem.dll "48 8B C4 48 89 58 20 4C 89 40 18 ... 44 0F 29 40"   (unique on 1.41.9.1, +0x7D7C0)
//   SortPrimitives      scenesystem.dll "45 85 C9 0F 84 ? ? ? ? 55 56 57 48 83 EC 30"        (unique on 1.41.9.1, +0xED4C0)
//   scene object +0x78 flags, +0xC0 the owner's handle; a primitive is 0x70 bytes: +0x20 / +0x28 material, +0x50 colour (rgba)
// The materials (celerity's seven, then doliprane's animated ones) are made from KV3 text once, on the game thread. Nothing is hooked until a chams option is on.
#include "esp.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/game.hpp"
#include "../sdk/offsets.hpp"
#include "../visuals/visuals_internal.hpp"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <vector>

namespace esp {
namespace {

constexpr const char* k_metallic = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_character.vfx"
	F_IRIDESCENCE = 1
	F_CLOTH_SHADING = 1
	F_RENDER_BACKFACES = 1
	F_DISABLE_Z_PREPASS = 1
	F_TRANSLUCENT = 1
	F_ADDITIVE_BLEND = 1
	g_vColorTint = [1.0, 1.0, 1.0]
	g_flModelTintAmount = 1.0
	g_flOpacityScale = 1.0
	g_vTexCoordScrollSpeed = [0.05, 0.02]
	g_vTexCoordScale = [1.2, 1.2]
	g_flIridescentStrength = 2.0
	g_flIridescentFresnelStrength = 15.0
	g_flIridescentHueShift = 0.5
	g_flSheenScale = 10.0
	g_flSheenTintColor = [1.0, 1.0, 1.0]
	g_fContrast = 0.5
	g_fBrightness = 1.5
	g_fSaturation = 1.5
	g_flAmbientOcclusionMasking = 0.0
	g_bFogEnabled = 0
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tNormal = resource:"materials/dev/water_waves.vtex"
	g_tMetalness = resource:"materials/dev/water_waves.vtex"
	g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tIridescentThickness_Mask = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
})";

constexpr const char* k_matte = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "generic.vfx"
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
})";

constexpr const char* k_flat = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_unlitgeneric.vfx"
	F_RENDER_BACKFACES = 0
	F_DISABLE_Z_BUFFERING = 0
	F_PAINT_VERTEX_COLORS = 1
	F_TRANSLUCENT = 1
	F_BLEND_MODE = 1
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
})";

constexpr const char* k_flat_ignorez = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_unlitgeneric.vfx"
	F_RENDER_BACKFACES = 0
	F_DISABLE_Z_BUFFERING = 1
	F_DISABLE_Z_WRITE = 1
	F_PAINT_VERTEX_COLORS = 1
	F_TRANSLUCENT = 1
	F_BLEND_MODE = 1
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
})";

constexpr const char* k_bloom = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "solidcolor.vfx"
	F_DISABLE_Z_WRITE = 0
	g_vColorTint = [8.0, 8.0, 8.0]
})";

constexpr const char* k_bloom_ignorez = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "solidcolor.vfx"
	F_IGNOREZ = 1
	F_DISABLE_Z_WRITE = 1
	g_vColorTint = [5.0, 5.0, 5.0]
})";

constexpr const char* k_outlines = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	g_vColorTint = [1.0, 1.0, 1.0, 0.0]
	g_flOpacityScale = 0.45
	g_flFresnelExponent = 0.75
	g_flFresnelFalloff = 1.0
	g_flFresnelMax = 0.0
	g_flFresnelMin = 1.0
	g_flColorBoost = 2.25
	g_flToolsVisCubemapReflectionRoughness = 1.0
	g_flBeginMixingRoughness = 1.0
	g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tMask1 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
})";

constexpr const char* k_outlines_ignorez = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_DISABLE_Z_BUFFERING = 1
	F_DISABLE_Z_WRITE = 1
	g_vColorTint = [1.0, 1.0, 1.0, 0.0]
	g_flOpacityScale = 0.45
	g_flFresnelExponent = 0.75
	g_flFresnelFalloff = 1.0
	g_flFresnelMax = 0.0
	g_flFresnelMin = 1.0
	g_flColorBoost = 2.25
	g_flToolsVisCubemapReflectionRoughness = 1.0
	g_flBeginMixingRoughness = 1.0
	g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tMask1 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
})";

constexpr const char* k_glow = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_IGNOREZ = 0
	F_DISABLE_Z_BUFFERING = 0
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 1.5
	g_flFresnelFalloff = 5.0
	g_flFresnelMax = 0.0
	g_flFresnelMin = 1.0
	g_flColorBoost = 20.0
	g_flOpacityScale = 0.6
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
})";

constexpr const char* k_glow_ignorez = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_IGNOREZ = 1
	F_DISABLE_Z_BUFFERING = 1
	F_DISABLE_Z_WRITE = 1
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 1.5
	g_flFresnelFalloff = 5.0
	g_flFresnelMax = 0.0
	g_flFresnelMin = 1.0
	g_flColorBoost = 20.0
	g_flOpacityScale = 0.6
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
})";

constexpr const char* k_pearl = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_character.vfx"
	F_IRIDESCENCE = 1
	F_CLOTH_SHADING = 1
	F_RENDER_BACKFACES = 1
	F_DISABLE_Z_PREPASS = 1
	g_vColorTint = [1.0, 1.0, 1.0]
	g_flModelTintAmount = 1.0
	g_flOpacityScale = 1.0
	g_vTexCoordScale = [1.0, 1.0]
	g_flIridescentStrength = 3.5
	g_flIridescentFresnelStrength = 4.0
	g_flIridescentHueShift = 1.0
	g_flSheenScale = 6.0
	g_flSheenTintColor = [1.0, 1.0, 1.0]
	g_fContrast = 0.35
	g_fBrightness = 1.25
	g_fSaturation = 1.6
	g_flAmbientOcclusionMasking = 0.0
	g_bFogEnabled = 0
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
	g_tMetalness = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tIridescentThickness_Mask = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
})";


// ---- the custom looks (2026-10-24): animated, from the game's own textures ------------------------------------------------------------
// galaxy, rainbow and glitter are the character shader (as metallic / pearl: lit, solid) with a texture scrolling over it; electric, fire
// and plasma are added over the model like glow (the model drawn first, the effect added on top); hologram and ghost replace it, see-through.
constexpr const char* k_galaxy = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_character.vfx"
	F_IRIDESCENCE = 1
	F_RENDER_BACKFACES = 1
	F_DISABLE_Z_PREPASS = 1
	g_vColorTint = [1.0, 1.0, 1.0]
	g_flModelTintAmount = 1.0
	g_flOpacityScale = 1.0
	g_vTexCoordScrollSpeed = [0.015, 0.035]
	g_vTexCoordScale = [2.5, 2.5]
	g_flIridescentStrength = 1.6
	g_flIridescentFresnelStrength = 6.0
	g_flIridescentHueShift = 0.75
	g_fContrast = 1.4
	g_fBrightness = 1.8
	g_fSaturation = 1.8
	g_flAmbientOcclusionMasking = 0.0
	g_bFogEnabled = 0
	g_tColor = resource:"materials/particle/tile/tile_starfield.vtex"
	g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
	g_tMetalness = resource:"materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex"
	g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tIridescentThickness_Mask = resource:"materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex"
})";

constexpr const char* k_rainbow = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_character.vfx"
	F_IRIDESCENCE = 1
	F_RENDER_BACKFACES = 1
	F_DISABLE_Z_PREPASS = 1
	g_vColorTint = [1.0, 1.0, 1.0]
	g_flModelTintAmount = 0.35
	g_flOpacityScale = 1.0
	g_vTexCoordScrollSpeed = [0.25, 0.0]
	g_vTexCoordScale = [1.0, 1.0]
	g_flIridescentStrength = 4.0
	g_flIridescentFresnelStrength = 3.0
	g_flIridescentHueShift = 1.0
	g_flSheenScale = 4.0
	g_flSheenTintColor = [1.0, 1.0, 1.0]
	g_fContrast = 0.6
	g_fBrightness = 1.6
	g_fSaturation = 2.0
	g_flAmbientOcclusionMasking = 0.0
	g_bFogEnabled = 0
	g_tColor = resource:"materials/default/stickers/default_holospectrum_tga_e12c79bd.vtex"
	g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
	g_tMetalness = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
	g_tIridescentThickness_Mask = resource:"materials/default/stickers/default_holospectrum_tga_e12c79bd.vtex"
})";

constexpr const char* k_glitter = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_character.vfx"
	F_RENDER_BACKFACES = 1
	F_DISABLE_Z_PREPASS = 1
	g_vColorTint = [1.0, 1.0, 1.0]
	g_flModelTintAmount = 1.0
	g_flOpacityScale = 1.0
	g_vTexCoordScrollSpeed = [0.01, 0.01]
	g_vTexCoordScale = [6.0, 6.0]
	g_flSheenScale = 12.0
	g_flSheenTintColor = [1.0, 1.0, 1.0]
	g_fContrast = 0.8
	g_fBrightness = 1.7
	g_fSaturation = 1.3
	g_flAmbientOcclusionMasking = 0.0
	g_bFogEnabled = 0
	g_tColor = resource:"materials/effects/squares_glitter_color_psd_8d090324.vtex"
	g_tNormal = resource:"materials/effects/squares_glitter_normal_tga_d78920fb.vtex"
	g_tMetalness = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
})";

constexpr const char* k_electric = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_IGNOREZ = 0
	F_DISABLE_Z_BUFFERING = 0
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 1.0
	g_flFresnelFalloff = 2.0
	g_flFresnelMax = 0.0
	g_flFresnelMin = 1.0
	g_flColorBoost = 14.0
	g_flOpacityScale = 0.9
	g_vTexCoordScrollSpeed = [0.6, 1.3]
	g_vMask1PanSpeed = [-0.9, 0.4]
	g_tColor = resource:"materials/effects/lightcookies/electrical.vtex"
	g_tMask1 = resource:"materials/particle/beam_crack_06.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
})";

constexpr const char* k_electric_ignorez = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_IGNOREZ = 1
	F_DISABLE_Z_BUFFERING = 1
	F_DISABLE_Z_WRITE = 1
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 1.0
	g_flFresnelFalloff = 2.0
	g_flFresnelMax = 0.0
	g_flFresnelMin = 1.0
	g_flColorBoost = 14.0
	g_flOpacityScale = 0.9
	g_vTexCoordScrollSpeed = [0.6, 1.3]
	g_vMask1PanSpeed = [-0.9, 0.4]
	g_tColor = resource:"materials/effects/lightcookies/electrical.vtex"
	g_tMask1 = resource:"materials/particle/beam_crack_06.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
})";

constexpr const char* k_fire = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_IGNOREZ = 0
	F_DISABLE_Z_BUFFERING = 0
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 1.2
	g_flFresnelFalloff = 3.0
	g_flFresnelMax = 0.0
	g_flFresnelMin = 1.0
	g_flColorBoost = 9.0
	g_flOpacityScale = 0.85
	g_vTexCoordScrollSpeed = [0.05, -0.7]
	g_vMask1PanSpeed = [0.0, -1.1]
	g_tColor = resource:"materials/effects/fire_cloud1_color_tga_d783e8ef.vtex"
	g_tMask1 = resource:"materials/effects/ember_swirling001_color_tga_6627fc35.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
})";

constexpr const char* k_fire_ignorez = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_IGNOREZ = 1
	F_DISABLE_Z_BUFFERING = 1
	F_DISABLE_Z_WRITE = 1
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 1.2
	g_flFresnelFalloff = 3.0
	g_flFresnelMax = 0.0
	g_flFresnelMin = 1.0
	g_flColorBoost = 9.0
	g_flOpacityScale = 0.85
	g_vTexCoordScrollSpeed = [0.05, -0.7]
	g_vMask1PanSpeed = [0.0, -1.1]
	g_tColor = resource:"materials/effects/fire_cloud1_color_tga_d783e8ef.vtex"
	g_tMask1 = resource:"materials/effects/ember_swirling001_color_tga_6627fc35.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
})";

constexpr const char* k_plasma = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_IGNOREZ = 0
	F_DISABLE_Z_BUFFERING = 0
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 0.8
	g_flFresnelFalloff = 2.5
	g_flFresnelMax = 0.0
	g_flFresnelMin = 1.0
	g_flColorBoost = 12.0
	g_flOpacityScale = 0.8
	g_vTexCoordScrollSpeed = [0.35, 0.2]
	g_vMask1PanSpeed = [-0.25, 0.45]
	g_tColor = resource:"materials/effects/energyball_color_tga_5069772b.vtex"
	g_tMask1 = resource:"materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
})";

constexpr const char* k_plasma_ignorez = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_IGNOREZ = 1
	F_DISABLE_Z_BUFFERING = 1
	F_DISABLE_Z_WRITE = 1
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 0.8
	g_flFresnelFalloff = 2.5
	g_flFresnelMax = 0.0
	g_flFresnelMin = 1.0
	g_flColorBoost = 12.0
	g_flOpacityScale = 0.8
	g_vTexCoordScrollSpeed = [0.35, 0.2]
	g_vMask1PanSpeed = [-0.25, 0.45]
	g_tColor = resource:"materials/effects/energyball_color_tga_5069772b.vtex"
	g_tMask1 = resource:"materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
})";

constexpr const char* k_hologram = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_IGNOREZ = 0
	F_DISABLE_Z_BUFFERING = 0
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 2.0
	g_flFresnelFalloff = 4.0
	g_flFresnelMax = 0.2
	g_flFresnelMin = 1.0
	g_flColorBoost = 4.0
	g_flOpacityScale = 0.75
	g_vTexCoordScrollSpeed = [0.0, 0.45]
	g_vMask1PanSpeed = [0.1, 0.0]
	g_tColor = resource:"materials/particle/scan_lines.vtex"
	g_tMask1 = resource:"materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
})";

constexpr const char* k_hologram_ignorez = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_IGNOREZ = 1
	F_DISABLE_Z_BUFFERING = 1
	F_DISABLE_Z_WRITE = 1
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 2.0
	g_flFresnelFalloff = 4.0
	g_flFresnelMax = 0.2
	g_flFresnelMin = 1.0
	g_flColorBoost = 4.0
	g_flOpacityScale = 0.75
	g_vTexCoordScrollSpeed = [0.0, 0.45]
	g_vMask1PanSpeed = [0.1, 0.0]
	g_tColor = resource:"materials/particle/scan_lines.vtex"
	g_tMask1 = resource:"materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
})";

constexpr const char* k_ghost = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_IGNOREZ = 0
	F_DISABLE_Z_BUFFERING = 0
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 1.5
	g_flFresnelFalloff = 5.0
	g_flFresnelMax = 0.1
	g_flFresnelMin = 1.0
	g_flColorBoost = 2.5
	g_flOpacityScale = 0.55
	g_vTexCoordScrollSpeed = [0.08, 0.12]
	g_vMask1PanSpeed = [-0.05, 0.1]
	g_tColor = resource:"materials/particle/particle_smoke_swirl.vtex"
	g_tMask1 = resource:"materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
})";

constexpr const char* k_ghost_ignorez = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_IGNOREZ = 1
	F_DISABLE_Z_BUFFERING = 1
	F_DISABLE_Z_WRITE = 1
	F_RENDER_BACKFACES = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 1.5
	g_flFresnelFalloff = 5.0
	g_flFresnelMax = 0.1
	g_flFresnelMin = 1.0
	g_flColorBoost = 2.5
	g_flOpacityScale = 0.55
	g_vTexCoordScrollSpeed = [0.08, 0.12]
	g_vMask1PanSpeed = [-0.05, 0.1]
	g_tColor = resource:"materials/particle/particle_smoke_swirl.vtex"
	g_tMask1 = resource:"materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex"
	g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
	g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
})";

enum Style { metallic, matte, flat, bloom, outlines, glow, pearl, galaxy, electric, fire, hologram, rainbow, glitter, ghost, plasma, style_count };
// the looks added over the model (it is drawn first): glow's way
bool over_model(int m) { return m == glow || m == electric || m == fire || m == plasma; }

// ---- layouts (celerity's c_scene_object.hpp) -------------------------------------------------------------------------------------
constexpr uintptr_t kObjFlags = 0x78, kObjOwner = 0xC0;
struct Prim {
    uint8_t pad0[0x18];
    uintptr_t scene_object;
    uintptr_t material;
    uintptr_t material2;
    uint8_t pad1[32];
    uint8_t r, g, b, a;
    uint8_t pad2[24];
};
static_assert(sizeof(Prim) == 0x70);
struct OutBuf {
    Prim* fixed;
    int fixed_capacity;
    int fixed_count;
    int overflow_count;
    int reserved;
    Prim* overflow;
    int overflow_capacity;
    int overflow_flags;
    int count() const {
        if (fixed_count < 0 || overflow_count < 0 || fixed_capacity < 0 || overflow_capacity < 0 || fixed_count > fixed_capacity ||
            overflow_count > overflow_capacity || (fixed_count && !fixed) || (overflow_count && !overflow))
            return -1;
        if (fixed_count > (1 << 20) - overflow_count)
            return -1;
        return fixed_count + overflow_count;
    }
    Prim* at(int i) const {
        const int n = count();
        if (i < 0 || n < 0 || i >= n)
            return nullptr;
        return i < fixed_count ? &fixed[i] : &overflow[i - fixed_count];
    }
};
static_assert(sizeof(OutBuf) == 0x28);

using GenerateFn = void* (*)(void*, uintptr_t, void*, OutBuf*);
using SortFn = void (*)(void*, void*, void*, unsigned int);
GenerateFn g_generate = nullptr;
SortFn g_sort = nullptr;

std::atomic<uintptr_t> g_visible[style_count] = {};
std::atomic<uintptr_t> g_occluded[style_count] = {};
std::atomic<bool> g_materials_wanted{false}, g_materials_tried{false};

constexpr int kMaxOverlay = 16;
std::atomic<uintptr_t> g_overlay[kMaxOverlay] = {};
std::atomic<int> g_overlay_count{0};

// What the detours read: the settings and who you are, copied on the render thread each frame (double buffered).
struct Snap {
    cfg::ChamsLayer enemy, team, weapon, arms;
    bool any = false;
    uintptr_t local_pawn = 0;
    int local_team = 0;
};
Snap g_snap[2];
std::atomic<int> g_snap_cur{0};

bool is_overlay(uintptr_t m) {
    const int n = g_overlay_count.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i)
        if (g_overlay[i].load(std::memory_order_relaxed) == m)
            return true;
    return false;
}

void add_overlay(uintptr_t m) {
    if (!m || is_overlay(m))
        return;
    const int n = g_overlay_count.load(std::memory_order_acquire);
    if (n >= kMaxOverlay)
        return;
    g_overlay[n].store(m, std::memory_order_relaxed);
    g_overlay_count.store(n + 1, std::memory_order_release);
}

// The original once more, its new primitives painted with `material` in `color`.
void layer(void* desc, uintptr_t obj, void* view, OutBuf* buf, const cfg::Rgba& color, uintptr_t material, bool overlay) {
    if (!material)
        return;
    const int before = buf->count();
    if (before < 0)
        return;
    g_generate(desc, obj, view, buf);
    const int after = buf->count();
    for (int i = before; i < after; ++i) {
        Prim* p = buf->at(i);
        if (!p)
            continue;
        p->material = p->material2 = material;
        p->r = static_cast<uint8_t>(std::clamp(color.r, 0, 255));
        p->g = static_cast<uint8_t>(std::clamp(color.g, 0, 255));
        p->b = static_cast<uint8_t>(std::clamp(color.b, 0, 255));
        p->a = static_cast<uint8_t>(std::clamp(color.a, 0, 255));
    }
    if (overlay)
        add_overlay(material);
}

int pick(int i) { return std::clamp(i, 0, style_count - 1); }

// celerity's draw_layers: true = the model was drawn by us (the original is not run again).
bool draw_layers(void* desc, uintptr_t obj, void* view, OutBuf* buf, const cfg::ChamsLayer& c, bool use_overlay) {
    if (!c.visible && !c.occluded)
        return false;
    const bool both = c.visible && c.occluded;
    const bool force_vis = over_model(c.visible_material), force_occ = over_model(c.occluded_material);
    if (force_occ && c.occluded && buf->count() >= 0)
        g_generate(desc, obj, view, buf);
    if (force_vis && c.visible && buf->count() >= 0)
        g_generate(desc, obj, view, buf);
    if (c.occluded)
        layer(desc, obj, view, buf, c.occluded_color, g_occluded[pick(c.occluded_material)].load(std::memory_order_relaxed), force_occ);
    if (c.visible)
        layer(desc, obj, view, buf, c.visible_color, g_visible[pick(c.visible_material)].load(std::memory_order_relaxed), use_overlay || both || force_vis);
    return true;
}

bool generate_guarded(void* desc, uintptr_t obj, void* view, OutBuf* buf, bool& handled) {
    __try {
        handled = false;
        const Snap& s = g_snap[g_snap_cur.load(std::memory_order_acquire)];
        if (!s.any || !obj || !buf || !g_materials_tried.load(std::memory_order_relaxed))
            return true;
        const uint32_t handle = *reinterpret_cast<const uint32_t*>(obj + kObjOwner);
        if (handle == 0 || handle == 0xFFFFFFFFu)
            return true;
        const uintptr_t es = ents::entity_system();
        const uintptr_t owner = es ? ents::entity_from_handle(es, handle) : 0;
        if (!owner)
            return true;
        char cls[48];
        if (!ents::schema_class_name(owner, cls, sizeof(cls)))
            return true;
        const bool player = !std::strcmp(cls, "C_CSPlayerPawn"), preview = !std::strcmp(cls, "C_CSGO_PreviewPlayer");
        const bool arms = !std::strcmp(cls, "C_CS2HudModelArms"), weapon = !std::strcmp(cls, "C_CS2HudModelWeapon");
        if (!player && !preview && !arms && !weapon)
            return true;
        if (arms || weapon) {
            const cfg::ChamsLayer& c = arms ? s.arms : s.weapon;
            const auto special = [](int m) { return m == outlines || m == bloom || m == hologram || m == ghost || over_model(m); };
            handled = draw_layers(desc, obj, view, buf, c, weapon && (special(c.visible_material) || special(c.occluded_material)));
            return true;
        }
        if (preview) {
            handled = draw_layers(desc, obj, view, buf, s.enemy, false);
            return true;
        }
        if (*reinterpret_cast<const int*>(owner + off::C_BaseEntity_m_iHealth) <= 0 || !s.local_pawn)
            return true;
        const bool local = owner == s.local_pawn;
        const bool other = !local && *reinterpret_cast<const uint8_t*>(owner + off::C_BaseEntity_m_iTeamNum) != s.local_team;
        *reinterpret_cast<uint32_t*>(obj + kObjFlags) &= ~(1u << 3);
        handled = draw_layers(desc, obj, view, buf, local ? s.arms : (other ? s.enemy : s.team), false);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void* hk_generate(void* desc, uintptr_t obj, void* view, OutBuf* buf) {
    hooks::Scope scope;
    bool handled = false;
    if (!hooks::unloading() && generate_guarded(desc, obj, view, buf, handled) && handled)
        return nullptr;
    return g_generate(desc, obj, view, buf);
}

void sort_overlays_last(Prim* prims, unsigned count) {
    // nothing to move (no overlay, or every overlay already after the rest): no copy (this runs for every sort the game makes)
    unsigned first_overlay = count;
    bool out_of_order = false;
    for (unsigned i = 0; i < count; ++i) {
        if (is_overlay(prims[i].material)) {
            if (first_overlay == count)
                first_overlay = i;
        } else if (first_overlay != count) {
            out_of_order = true;
            break;
        }
    }
    if (!out_of_order)
        return;
    std::vector<Prim> sorted(prims, prims + count); // (no thread_local: the DLL is mapped without TLS)
    const auto mid = std::stable_partition(sorted.begin(), sorted.end(), [](const Prim& p) { return !is_overlay(p.material); });
    const auto overlays = std::distance(mid, sorted.end());
    if (overlays <= 0 || overlays >= static_cast<std::ptrdiff_t>(count))
        return;
    std::memcpy(prims, sorted.data(), sizeof(Prim) * count);
}

void sort_guarded(void* entries, unsigned count) {
    if (!entries || count <= 1 || count > (1u << 20) || g_overlay_count.load(std::memory_order_acquire) <= 0)
        return;
    __try {
        sort_overlays_last(static_cast<Prim*>(entries), count);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void hk_sort(void* a1, void* a2, void* entries, unsigned int count) {
    hooks::Scope scope;
    g_sort(a1, a2, entries, count);
    if (!hooks::unloading())
        sort_guarded(entries, count);
}

bool g_hook_tried = false;

void install() {
    if (g_hook_tried)
        return;
    g_hook_tried = true;
    const uintptr_t gen = visuals::detail::scan("scenesystem.dll",
                                                "48 8B C4 48 89 58 ? 4C 89 40 ? 48 89 50",
                                                "GeneratePrimitives");
    const uintptr_t sort = visuals::detail::scan("scenesystem.dll", "45 85 C9 0F 84 ? ? ? ? 55 56 57 48 83 EC 30", "SortPrimitives");
    if (!gen || !sort) {
        LOGW("chams: a scene function was not found: chams stay off");
        return;
    }
    if (!hooks::create_inline(reinterpret_cast<void*>(sort), reinterpret_cast<void*>(&hk_sort), reinterpret_cast<void**>(&g_sort)))
        return;
    if (hooks::create_inline(reinterpret_cast<void*>(gen), reinterpret_cast<void*>(&hk_generate), reinterpret_cast<void**>(&g_generate)))
        LOGI("chams: GeneratePrimitives / SortPrimitives hooked");
}

bool any_on(const cfg::Settings& S) {
    const auto on = [](const cfg::ChamsLayer& c) { return c.visible || c.occluded; };
    return on(S.chams_enemy) || on(S.chams_team) || on(S.chams_weapon) || on(S.chams_arms);
}

} // namespace

void chams_tick() {
    if (hooks::unloading())
        return;
    const auto& S = cfg::get();
    const int next = 1 - g_snap_cur.load(std::memory_order_relaxed);
    Snap& s = g_snap[next];
    s.enemy = S.chams_enemy;
    s.team = S.chams_team;
    s.weapon = S.chams_weapon;
    s.arms = S.chams_arms;
    s.any = any_on(S);
    s.local_pawn = game::local_pawn(0);
    const uintptr_t es = ents::entity_system();
    s.local_team = es ? ents::find_local(es).team : 0; // alive or watching someone
    g_snap_cur.store(next, std::memory_order_release);
    if (!s.any)
        return;
    g_materials_wanted.store(true, std::memory_order_relaxed);
    if (g_materials_tried.load(std::memory_order_acquire))
        install();
}

// Game thread (cmd_hook.cpp, every command): the materials, once the first chams option was switched on.
void chams_game_tick() {
    if (!g_materials_wanted.load(std::memory_order_relaxed) || g_materials_tried.load(std::memory_order_relaxed) || hooks::unloading())
        return;
    using visuals::detail::make_text_material;
    const auto make = [](const char* name, const char* text) { return make_text_material(text, name); };
    g_visible[metallic] = make("materials/doliprane/chams_metallic.vmat", k_metallic);
    g_occluded[metallic] = g_visible[metallic].load();
    g_visible[matte] = make("materials/doliprane/chams_matte.vmat", k_matte);
    g_occluded[matte] = make("materials/doliprane/chams_matte_ignorez.vmat", k_matte);
    g_visible[flat] = make("materials/doliprane/chams_flat.vmat", k_flat);
    g_occluded[flat] = make("materials/doliprane/chams_flat_ignorez.vmat", k_flat_ignorez);
    g_visible[bloom] = make("materials/doliprane/chams_bloom.vmat", k_bloom);
    g_occluded[bloom] = make("materials/doliprane/chams_bloom_ignorez.vmat", k_bloom_ignorez);
    g_visible[outlines] = make("materials/doliprane/chams_outlines.vmat", k_outlines);
    g_occluded[outlines] = make("materials/doliprane/chams_outlines_ignorez.vmat", k_outlines_ignorez);
    g_visible[glow] = make("materials/doliprane/chams_glow.vmat", k_glow);
    g_occluded[glow] = make("materials/doliprane/chams_glow_ignorez.vmat", k_glow_ignorez);
    g_visible[pearl] = make("materials/doliprane/chams_pearl.vmat", k_pearl);
    g_occluded[pearl] = g_visible[pearl].load();
    g_visible[galaxy] = make("materials/doliprane/chams_galaxy.vmat", k_galaxy);
    g_occluded[galaxy] = g_visible[galaxy].load();
    g_visible[rainbow] = make("materials/doliprane/chams_rainbow.vmat", k_rainbow);
    g_occluded[rainbow] = g_visible[rainbow].load();
    g_visible[glitter] = make("materials/doliprane/chams_glitter.vmat", k_glitter);
    g_occluded[glitter] = g_visible[glitter].load();
    g_visible[electric] = make("materials/doliprane/chams_electric.vmat", k_electric);
    g_occluded[electric] = make("materials/doliprane/chams_electric_ignorez.vmat", k_electric_ignorez);
    g_visible[fire] = make("materials/doliprane/chams_fire.vmat", k_fire);
    g_occluded[fire] = make("materials/doliprane/chams_fire_ignorez.vmat", k_fire_ignorez);
    g_visible[plasma] = make("materials/doliprane/chams_plasma.vmat", k_plasma);
    g_occluded[plasma] = make("materials/doliprane/chams_plasma_ignorez.vmat", k_plasma_ignorez);
    g_visible[hologram] = make("materials/doliprane/chams_hologram.vmat", k_hologram);
    g_occluded[hologram] = make("materials/doliprane/chams_hologram_ignorez.vmat", k_hologram_ignorez);
    g_visible[ghost] = make("materials/doliprane/chams_ghost.vmat", k_ghost);
    g_occluded[ghost] = make("materials/doliprane/chams_ghost_ignorez.vmat", k_ghost_ignorez);
    int made = 0;
    for (int i = 0; i < style_count; ++i)
        made += (g_visible[i].load() != 0) + (g_occluded[i].load() != 0);
    LOGI("chams: %d of %d materials made", made, style_count * 2);
    g_materials_tried.store(true, std::memory_order_release);
}

} // namespace esp
