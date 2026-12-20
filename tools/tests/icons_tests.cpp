// The inventory page's item pictures (src/ui/icons.cpp) against the installed game's own files: one picture of each kind and format
// the page shows, read, decoded and made into a texture, then read back from the GPU to check the pixels make sense. Reads the game's
// files only; the game does not have to run.
#include "ui/icons.hpp"

#include <Windows.h>
#include <d3d11.h>

#include <cstdio>
#include <string>

namespace {

int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                                                                                                                 \
    do {                                                                                                                                 \
        if (cond) {                                                                                                                      \
            ++g_pass;                                                                                                                    \
        } else {                                                                                                                         \
            ++g_fail;                                                                                                                    \
            std::printf("  FAIL %s:%d  ", __FILE__, __LINE__);                                                                         \
            std::printf(__VA_ARGS__);                                                                                                    \
            std::printf("\n");                                                                                                           \
        }                                                                                                                                \
    } while (0)

ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
const char* g_dump = nullptr; // --dump <folder>: each picture checked is written there as a .bmp, to look at

void save_bmp(const char* name, const unsigned char* rgba, int w, int h, unsigned pitch) {
    if (!g_dump)
        return;
    std::string path = std::string(g_dump) + "/" + name + ".bmp";
    for (char& c : path)
        if (c == '|' || c == ' ' || c == '(' || c == ')' || c == ',' || c == ':')
            c = '_';
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f)
        return;
    const unsigned size = 54u + static_cast<unsigned>(w * h * 4);
    unsigned char hdr[54] = {'B', 'M'};
    const auto put = [&](int at, unsigned v) { for (int i = 0; i < 4; ++i) hdr[at + i] = static_cast<unsigned char>(v >> (8 * i)); };
    put(2, size);
    put(10, 54);
    put(14, 40);
    put(18, static_cast<unsigned>(w));
    put(22, static_cast<unsigned>(-h)); // top-down
    hdr[26] = 1;
    hdr[28] = 32;
    std::fwrite(hdr, 1, 54, f);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const unsigned char* p = rgba + y * pitch + x * 4;
            // over a mid grey, so the transparent parts show
            const unsigned a = p[3];
            const unsigned char px[4] = {static_cast<unsigned char>((p[2] * a + 64 * (255 - a)) / 255), static_cast<unsigned char>((p[1] * a + 64 * (255 - a)) / 255),
                                         static_cast<unsigned char>((p[0] * a + 64 * (255 - a)) / 255), 255};
            std::fwrite(px, 1, 4, f);
        }
    std::fclose(f);
}

// Asks for the picture until it is ready or known missing (the helper thread reads it, pump() makes the texture).
// (A Large one that is not ready yet would show the Small one: asking first and waiting for the helper thread before asking again
// gets the real thing.)
const ui::icons::Icon* load(const std::string& path, ui::icons::Size size = ui::icons::Size::Small) {
    ui::icons::get(path, size);
    for (int i = 0; i < 20; ++i) {
        ui::icons::wait_idle(5000);
        ui::icons::pump();
        if (ui::icons::missing(path, size))
            return nullptr;
        if (const ui::icons::Icon* ic = ui::icons::get(path, size))
            return ic;
    }
    return nullptr;
}

struct Pixels {
    int w = 0, h = 0, opaque = 0, clear = 0;
    unsigned corner_alpha = 255;
};

// Level 0 of the picture's texture, back from the GPU.
Pixels read_back(const ui::icons::Icon* ic, const char* name) {
    Pixels px;
    auto* srv = reinterpret_cast<ID3D11ShaderResourceView*>(ic->id);
    ID3D11Resource* res = nullptr;
    srv->GetResource(&res);
    ID3D11Texture2D* tex = nullptr;
    res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex));
    res->Release();
    D3D11_TEXTURE2D_DESC d{};
    tex->GetDesc(&d);
    D3D11_TEXTURE2D_DESC sd = d;
    sd.MipLevels = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    if (SUCCEEDED(g_dev->CreateTexture2D(&sd, nullptr, &staging))) {
        g_ctx->CopySubresourceRegion(staging, 0, 0, 0, 0, tex, 0, nullptr);
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(g_ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m))) {
            px.w = static_cast<int>(d.Width);
            px.h = static_cast<int>(d.Height);
            for (int y = 0; y < px.h; ++y)
                for (int x = 0; x < px.w; ++x) {
                    const unsigned a = static_cast<const unsigned char*>(m.pData)[y * m.RowPitch + x * 4 + 3];
                    px.opaque += a > 200 ? 1 : 0;
                    px.clear += a < 10 ? 1 : 0;
                }
            px.corner_alpha = static_cast<const unsigned char*>(m.pData)[3];
            save_bmp(name, static_cast<const unsigned char*>(m.pData), px.w, px.h, m.RowPitch);
            g_ctx->Unmap(staging, 0);
        }
        staging->Release();
    }
    tex->Release();
    return px;
}

// A picture of an item on a transparent background: some of it solid, much of it clear, the corner clear.
void check_picture(const char* what, const std::string& path, int want_w, int want_h, ui::icons::Size size = ui::icons::Size::Small, bool transparent_bg = true) {
    const ui::icons::Icon* ic = load(path, size);
    CHECK(ic != nullptr, "%s (%s) is read", what, path.c_str());
    if (!ic)
        return;
    CHECK(ic->w == want_w && ic->h == want_h, "%s: its size is the file's, %dx%d (%dx%d)", what, want_w, want_h, ic->w, ic->h);
    const Pixels px = read_back(ic, what);
    const int total = px.w * px.h;
    std::printf("  %-34s texture %dx%d, %d%% solid, %d%% clear\n", what, px.w, px.h, total ? px.opaque * 100 / total : 0, total ? px.clear * 100 / total : 0);
    if (size == ui::icons::Size::Small)
        CHECK(px.w >= 100 && px.w <= 160, "%s: a list-row texture is about 128 px wide (%d)", what, px.w);
    else
        CHECK(px.w == want_w, "%s: the preview texture is full size (%d)", what, px.w);
    CHECK(total > 0 && px.opaque > total / 50, "%s: the item is there (solid pixels: %d of %d)", what, px.opaque, total);
    if (transparent_bg) {
        CHECK(px.clear > total / 5, "%s: the background is transparent (%d of %d clear)", what, px.clear, total);
        CHECK(px.corner_alpha < 10, "%s: the top-left corner is clear (alpha %u)", what, px.corner_alpha);
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 2 && std::string(argv[1]) == "--dump")
        g_dump = argv[2];
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)) &&
        FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx))) {
        std::printf("no D3D11 device\n");
        return 2;
    }
    ui::icons::set_game_dir(L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Counter-Strike Global Offensive\\game\\csgo");
    ui::icons::set_device(g_dev);

    std::printf("[pictures from the game's files]\n");
    check_picture("AK-47 (plain, BGRA + LZ4)", "econ/weapons/base_weapons/weapon_ak47", 512, 384);
    check_picture("AK-47 | Redline (a finish)", "econ/default_generated/weapon_ak47_cu_ak47_cobra_light", 512, 384);
    check_picture("Karambit | Doppler", "econ/default_generated/weapon_knife_karambit_am_doppler_phase2_light", 512, 384);
    check_picture("Sport Gloves (a finish)", "econ/default_generated/sporty_gloves_glove_sport_camo_winter_light", 512, 384);
    check_picture("agent (BGRA)", "econ/characters/customplayer_ctm_fbi_variantb", 512, 384);
    check_picture("agent (DXT5, YCoCg: opaque)", "econ/characters/customplayer_gign", 512, 384, ui::icons::Size::Small, false);
    check_picture("sticker (PNG)", "econ/stickers/alyx/art_vort", 256, 192);
    check_picture("music kit (PNG)", "econ/music_kits/3kliksphilip_01", 256, 198, ui::icons::Size::Small, false);
    check_picture("AK-47 | Redline, preview size", "econ/default_generated/weapon_ak47_cu_ak47_cobra_light", 512, 384, ui::icons::Size::Large);

    std::printf("[what cannot be read]\n");
    CHECK(load("econ/weapons/base_weapons/weapon_does_not_exist") == nullptr && ui::icons::missing("econ/weapons/base_weapons/weapon_does_not_exist"),
          "a picture that is not in the game's files is missing (the menu leaves the slot empty)");
    CHECK(ui::icons::get("") == nullptr && !ui::icons::missing(""), "no path: nothing, and nothing is asked for");

    std::printf("[the cache]\n");
    const int ready = ui::icons::ready_count();
    CHECK(ready >= 9, "the pictures stay in the cache (%d)", ready);
    CHECK(load("econ/weapons/base_weapons/weapon_ak47") != nullptr && ui::icons::ready_count() == ready, "asking again reads nothing new");
    ui::icons::shutdown();
    CHECK(ui::icons::ready_count() == 0, "shutdown lets go of every texture");

    g_ctx->Release();
    g_dev->Release();
    std::printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
