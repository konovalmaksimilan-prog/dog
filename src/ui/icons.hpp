#pragma once
// The pictures of the game's items (weapons, knives, gloves, agents, skins) for the menu, read from the game's own files: the
// compiled textures (.vtex_c) in csgo/pak01_dir.vpk under panorama/images/econ. Reading, decompressing and shrinking happen on a
// helper thread; the textures themselves are made on the render thread (the menu's) a few per frame, so asking for a picture is
// free: get() returns nothing until it is ready and the menu draws a grey placeholder meanwhile.
//
// A picture is named by its path in the game's art without "panorama/images/" and "_png.vtex_c", e.g.
//   econ/weapons/base_weapons/weapon_ak47                     the plain weapon
//   econ/default_generated/weapon_ak47_cu_ak47_cobra_light    that weapon with a finish
//   econ/characters/customplayer_ctm_fbi_variantb             an agent
// Formats read: the game's uncompressed (BGRA / RGBA, LZ4-packed) and DXT1 / DXT5 textures, and the PNG some are stored as (most
// stickers, the music kits; decoded by Windows' WIC). Anything else is reported missing() and the menu leaves the slot empty.
#include <imgui.h>

#include <cstdint>
#include <string>
#include <vector>

struct ID3D11Device;

namespace ui::icons {

struct Icon {
    ImTextureID id = nullptr; // what ImDrawList::AddImage takes
    int w = 0, h = 0;         // the picture's own size (its aspect is what matters)
};

enum class Size {
    Small, // for list rows: about 128 px wide, with its mip levels
    Large, // for a preview: the full size (512 x 384 for most)
};

// Where the game's csgo folder is (the one with pak01_dir.vpk). Default: found from client.dll's path. Before the first get().
void set_game_dir(const wchar_t* csgo_dir);
// The device the textures are made on (the one the menu is drawn with). Null: no pictures.
void set_device(ID3D11Device* device);
// Every frame on the render thread, before the pictures are drawn (the menu while it is open, the HUD's media player otherwise): turns
// what the helper thread finished into textures and lets go of old ones.
void pump();
// The picture, or null while it is being read / when there is none. A Large one that is not ready yet shows the Small one if that is.
const Icon* get(const std::string& path, Size size = Size::Small);
// The picture was asked for and cannot be read (no such file, a format this does not decode): draw nothing instead of a placeholder.
bool missing(const std::string& path, Size size = Size::Small);
// A picture that is not in the game's files: the bytes of a PNG / JPEG / BMP (whatever Windows' WIC reads) under a name of one's own
// ("media/cover/3", "pros/donk"), asked for with get() like the others. Any thread. Giving a name new bytes does not change a picture
// already made from it: a new picture takes a new name.
void set_image(const std::string& path, std::vector<uint8_t> bytes);
// Forgets those bytes (the picture made of them goes once nobody asks for it).
void drop_image(const std::string& path);
// Tests: waits (up to `milliseconds`) until the helper thread has nothing left to read.
void wait_idle(unsigned milliseconds);
// How many pictures are in the cache, ready / failed (tests and logging).
int ready_count();
int failed_count();
// Stops the helper thread and lets go of every texture. Before the device goes away and before the DLL unloads.
void shutdown();

} // namespace ui::icons
