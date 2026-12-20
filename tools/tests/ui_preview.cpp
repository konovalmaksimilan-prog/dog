// Standalone preview of the overlay: renders the REAL menu + HUD through the REAL DX11 backend into an ordinary window
// with synthetic data, and saves screenshots. Verifies the shader compile, buffers, fonts and layout without the game.
#include "ui/skin.hpp" // first: <Windows.h> defines "small", a member name in it
#include "config.hpp"
#include "features/graph.hpp"
#include "features/movement.hpp"
#include "input.hpp"
#include "inventory/inventory.hpp"
#include "ui/dx11_backend.hpp"
#include "ui/icons.hpp"
#include "ui/media.hpp"
#include "ui/buddy.hpp"
#include "ui/clipboard.hpp"
#include "ui/radio.hpp"
#include "ui/discord.hpp"
#include "ui/menu.hpp"
#include "ui/watermark.hpp"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <imgui.h>
#include <imgui_impl_win32.h>
#include <imgui_internal.h> // FindWindowByName (where the dragged menu went)

#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (ImGui_ImplWin32_WndProcHandler(h, m, w, l))
        return 1;
    if (m == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

static bool save_bmp(ID3D11Device* dev, ID3D11DeviceContext* ctx, IDXGISwapChain* sc, const char* path) {
    ID3D11Texture2D* back = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))))
        return false;
    D3D11_TEXTURE2D_DESC d{};
    back->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d.MiscFlags = 0;
    ID3D11Texture2D* stage = nullptr;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &stage))) {
        back->Release();
        return false;
    }
    ctx->CopyResource(stage, back);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m))) {
        stage->Release();
        back->Release();
        return false;
    }

    const int w = static_cast<int>(d.Width), h = static_cast<int>(d.Height);
    std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        const unsigned char* src = static_cast<const unsigned char*>(m.pData) + static_cast<size_t>(y) * m.RowPitch;
        unsigned char* dst = &px[static_cast<size_t>(y) * w * 4];
        for (int x = 0; x < w; ++x) { // RGBA -> BGRA
            dst[x * 4 + 0] = src[x * 4 + 2];
            dst[x * 4 + 1] = src[x * 4 + 1];
            dst[x * 4 + 2] = src[x * 4 + 0];
            dst[x * 4 + 3] = 255;
        }
    }
    ctx->Unmap(stage, 0);
    stage->Release();
    back->Release();

    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    ih.biSize = sizeof(ih);
    ih.biWidth = w;
    ih.biHeight = -h; // top-down
    ih.biPlanes = 1;
    ih.biBitCount = 32;
    ih.biCompression = BI_RGB;
    ih.biSizeImage = static_cast<DWORD>(px.size());
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + ih.biSizeImage;
    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") != 0 || !f)
        return false;
    fwrite(&fh, sizeof(fh), 1, f);
    fwrite(&ih, sizeof(ih), 1, f);
    fwrite(px.data(), 1, px.size(), f);
    fclose(f);
    return true;
}

int main(int argc, char** argv) {
    const char* out_dir = argc > 1 ? argv[1] : ".";

    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "doliprane_ui_preview";
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    RegisterClassExA(&wc);
    const int W = 1280, H = 720;
    RECT r{0, 0, W, H};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "ui preview", WS_OVERLAPPEDWINDOW, 40, 40, r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = W;
    sd.BufferDesc.Height = H;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    const D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fl, 2, D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &ctx);
    if (FAILED(hr))
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, fl, 2, D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &ctx);
    if (FAILED(hr)) {
        std::printf("D3D11 device creation failed: 0x%08lX\n", static_cast<unsigned long>(hr));
        return 2;
    }
    ID3D11Texture2D* back = nullptr;
    sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back));
    ID3D11RenderTargetView* rtv = nullptr;
    dev->CreateRenderTargetView(back, nullptr, &rtv);
    back->Release();

    // "--start-150": the game's order with a config saved at 150 %: the menu size is known before the fonts are made
    const bool start_150 = argc > 2 && std::strcmp(argv[2], "--start-150") == 0;
    if (start_150)
        cfg::get().menu_scale = 150;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ui::init_fonts();
    ui::apply_style();
    if (!ImGui_ImplWin32_Init(hwnd) || !dx11::init(dev, ctx)) {
        std::printf("backend init failed\n");
        return 3;
    }
    // the inventory page's pictures come from the installed game's files (read only)
    ui::icons::set_game_dir(L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Counter-Strike Global Offensive\\game\\csgo");
    ui::icons::set_device(dev);

    // named configs in a scratch folder (never C:\doliprane_cs2), with a few to list on the settings tab
    cfg::set_config_root("bin\\tests\\preview_configs");
    // the radio page: made-up directory data and a station playing (no network, no sound)
    {
        namespace r = ui::radio;
        r::Lists l;
        l.ready = true;
        for (const auto& c : {r::Choice{"Belgium", "BE", 412}, r::Choice{"Brazil", "BR", 1530}, r::Choice{"Canada", "CA", 980}, r::Choice{"France", "FR", 3695},
                              r::Choice{"Germany", "DE", 6230}, r::Choice{"Japan", "JP", 310}, r::Choice{"Spain", "ES", 1720}, r::Choice{"United Kingdom", "GB", 2400}})
            l.countries.push_back(c);
        for (const char* g : {"pop", "music", "rock", "news", "jazz", "classical", "dance", "electronic", "hip hop", "80s", "talk", "country"})
            l.genres.push_back({g, g, 900});
        r::Results res;
        const auto st = [](const char* uuid, const char* name, const char* country, const char* tags, const char* codec, int kbps) {
            r::Station x;
            x.uuid = uuid;
            x.name = name;
            x.url = "http://radio.example/stream.mp3";
            x.country = country;
            x.tags = tags;
            x.codec = codec;
            x.bitrate = kbps;
            return x;
        };
        res.stations = {st("1", "Jazz Radio Blues", "France", "blues,jazz", "MP3", 128), st("2", "Jazz Radio", "France", "jazz", "MP3", 192),
                        st("3", "FIP Jazz", "France", "jazz,public radio", "AAC", 192), st("4", "TSF Jazz", "France", "jazz", "MP3", 128),
                        st("5", "Jazz Radio Classic Jazz", "France", "classic jazz", "MP3", 128), st("6", "Radio Swiss Jazz", "France", "jazz,smooth", "AAC", 96),
                        st("7", "Jazz Radio Lounge", "France", "lounge,jazz", "MP3", 128), st("8", "Latina Jazz", "France", "latin,jazz", "MP3", 128)};
        r::Player pl;
        pl.status = r::Status::Playing;
        pl.station = res.stations[1];
        pl.title = "Miles Davis - So What";
        r::set_for_tests(l, res, pl);
        CreateDirectoryA("bin\\tests\\radio_preview", nullptr);
        DeleteFileA("bin\\tests\\radio_preview\\radio_favorites.txt");
        r::set_folder("bin\\tests\\radio_preview");
        r::toggle_favorite(res.stations[1]);
        r::toggle_favorite(res.stations[2]);
    }
    cfg::init_configs();
    for (const char* n : {"legit", "hvh", "movement only", "default"})
        cfg::save_config(n);
    cfg::load_config("default");

    if (start_150) {
        // every tab at 150 % from the first frame, the mouse written into io.MousePos as the game's backend does, moving over the menu;
        // each frame timed (a frame that never ends is the freeze)
        cfg::get().menu_scale = 150;
        for (int frame = 0; frame < 120; ++frame) {
            const ULONGLONG t0 = GetTickCount64();
            input::set_menu_open(true);
            MSG msg;
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
            }
            if (ui::skin::fonts_dirty()) {
                std::printf("frame %d: fonts dirty (rebuilding)\n", frame);
                ui::skin::rebuild_fonts();
                dx11::recreate_font_texture();
            }
            ImGui_ImplWin32_NewFrame();
            io.DeltaTime = 0.016f;
            if (frame % 20 == 0)
                ui::preview_select_tab(frame / 20);
            io.MousePos = ImVec2(150.f + static_cast<float>((frame * 37) % 1000), 60.f + static_cast<float>((frame * 23) % 640));
            ui::skin::remap_mouse_events();
            ImGui::NewFrame();
            bool open = true;
            ui::draw_menu(open);
            ImGui::Render();
            const float clear[4] = {0.10f, 0.12f, 0.16f, 1.f};
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ctx->ClearRenderTargetView(rtv, clear);
            dx11::render(ImGui::GetDrawData(), rtv);
            if (frame % 20 == 10) {
                char path[512];
                snprintf(path, sizeof(path), "%s\\preview_start150_tab%d.bmp", out_dir, frame / 20);
                std::printf("saving %s: %s\n", path, save_bmp(dev, ctx, sc, path) ? "ok" : "FAILED");
            }
            sc->Present(0, 0);
            const ULONGLONG ms = GetTickCount64() - t0;
            if (ms > 200)
                std::printf("frame %d (tab %d): %llu ms\n", frame, frame / 20, ms);
        }
        std::printf("start-150 done\n");
        ui::icons::shutdown();
        dx11::shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return 0;
    }

    // the watermark's Steam name, from the text of Steam's loginusers.vdf (no Steam API call): the MostRecent account's PersonaName
    // (escaped quotes kept), else the one with the latest Timestamp, "" without any
    {
        const std::string vdf = R"("users"
{
	"76561190000000001"
	{
		"AccountName"		"first_login"
		"PersonaName"		"first"
		"MostRecent"		"0"
		"Timestamp"		"1700000500"
	}
	"76561190000000002"
	{
		"AccountName"		"second_login"
		"PersonaName"		"doli \"the\" prane"
		"MostRecent"		"1"
		"Timestamp"		"1700000000"
	}
}
)";
        std::string no_recent = vdf;
        no_recent.replace(no_recent.find("\"1\"", no_recent.rfind("MostRecent")), 3, "\"0\"");
        const std::string a = ui::steam_persona_from_vdf(vdf), b = ui::steam_persona_from_vdf(no_recent), c = ui::steam_persona_from_vdf("");
        const std::string d = ui::steam_persona_from_vdf(vdf, 76561190000000001ull); // the signed-in account wins over MostRecent
        const bool ok = a == "doli \"the\" prane" && b == "first" && c.empty() && d == "first";
        std::printf("steam name from loginusers.vdf: %s (\"%s\", \"%s\", \"%s\", \"%s\")\n", ok ? "ok" : "FAILED", a.c_str(), b.c_str(), c.c_str(), d.c_str());
        if (!ok)
            return 4;
    }

    // synthetic game state
    auto& S = cfg::get();
    cfg::reset_defaults();
    S.edgejump.enabled = S.quickstop.enabled = false;   // off: shows the unchecked look
    S.minijump.enabled = true;                          // on, Toggle bind
    S.minijump.bind.key = 'X';
    S.minijump.bind.mode = 2;
    S.edgejump.live = true;
    S.jumpbug.bind.key = VK_SPACE;
    S.jumpbug.bind.mode = 1;
    S.jumpbug.enabled = true;
    S.graph = true;
    S.graph_x = 900.f; // away from the menu so both are visible in one shot
    S.graph_y = 120.f;
    S.keys = true;
    S.keys_x = 900.f;
    S.keys_y = 330.f;
    S.wm = true; // the watermark, top right (no Steam and no match here: "doliprane" and the time)
    // the bomb panel (sample values) and the radar (empty: no match)
    S.bomb_timer = S.radar = true;
    S.bomb_x = 940.f;
    S.bomb_y = 470.f;
    S.radar_x = 940.f;
    S.radar_y = 520.f;
    S.radar_size = 150;

    // A few seconds of jumping: two ground ticks, a long strafed air phase, a small loss on every landing.
    feat::graph_clear();
    {
        float v = 250.f;
        for (int hop = 0; hop < 9; ++hop) {
            for (int t = 0; t < 2; ++t) {
                if (t == 1)
                    v *= 0.985f; // one tick of ground friction before the jump goes out
                feat::graph_push({v, 0.f, true});
            }
            for (int t = 0; t < 30; ++t) {
                v += 0.9f - 0.06f * static_cast<float>(hop); // air gains, tapering off
                feat::graph_push({v, 260.f - 18.f * static_cast<float>(t), false});
            }
        }
        for (int t = 0; t < 22; ++t) { // landed and stopped hopping: friction bleeds the speed off
            v *= 0.975f;
            feat::graph_push({v, 0.f, true});
        }
    }

    const int kTabOfShot[5] = {1, 2, 3, 4, 5}; // movement, world, hud, inventory, settings
    int shot = 0;
    const char* names[] = {"movement", "world", "hud", "inventory", "settings", "hudbox", "snap"};
    const int shot_frames[] = {4, 10, 16, 22, 28, 40, 67};
    constexpr int kShots = 7;
    for (int frame = 0; frame < 70; ++frame) {
        const bool menu_visible = frame < 34 || frame >= 44; // frames 34..43 are the HUD alone
        input::set_menu_open(menu_visible);
        S.menu_color = (frame >= 34 && frame < 44) ? 6 : 0; // the HUD-only shot uses blue to show the accent colour

        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }

        feat::Hud hud;
        hud.in_game = true;
        hud.speed = 287.4f;
        hud.on_ground = false;
        hud.user_buttons = (1ull << 1) | (1ull << 3) | (1ull << 9);
        feat::hud_set_for_preview(hud);

        if (shot < 5 && frame == shot_frames[shot] - 4)
            ui::preview_select_tab(kTabOfShot[shot]);

        ImGui_ImplWin32_NewFrame();
        // Scripted mouse (frames 44+): the graph dragged next to the screen centre.
        const auto mouse = [&](float x, float y, bool down) {
            io.AddMousePosEvent(x, y);
            io.AddMouseButtonEvent(0, down);
        };
        switch (frame) {
        case 44: ui::preview_select_tab(1); break; // movement tab: the graph drag
        // drag the graph (left edge at 900, 360 wide) so its centre ends up one pixel left of the screen centre; the snap pulls it in
        case 63: mouse(1060.f, 180.f, false); break;
        case 64: mouse(1060.f, 180.f, true); break;
        case 65: mouse(621.f, 180.f, true); break;
        case 66: mouse(621.f, 180.f, true); break;
        case 67: mouse(621.f, 180.f, true); break;
        case 68: mouse(621.f, 180.f, false); break;
        default: break;
        }
        ImGui::NewFrame();
        ui::draw_hud();
        bool open = true;
        if (menu_visible)
            ui::draw_menu(open);
        ImGui::Render();

        const float clear[4] = {0.10f, 0.12f, 0.16f, 1.f};
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->ClearRenderTargetView(rtv, clear);
        dx11::render(ImGui::GetDrawData(), rtv);

        if (shot < kShots && frame == shot_frames[shot]) {
            char path[512];
            snprintf(path, sizeof(path), "%s\\preview_%s.bmp", out_dir, names[shot]);
            std::printf("saving %s: %s\n", path, save_bmp(dev, ctx, sc, path) ? "ok" : "FAILED");
            ++shot;
        }
        sc->Present(1, 0);
    }

    // ---- the inventory page (sample data from inventory_stub.cpp) ------------------------------------------------------------------
    {
        S.graph = S.keys = S.hud_speed = false;
        S.menu_color = 0;
        inv::start();
        {
            inv::Item a;
            a.definition = 7;
            a.paintKit = 100;
            a.stat_trak = true;
            a.wear = 0.2f;
            inv::add(a, 1, inv::kEquipBoth);
            a.stat_trak = false;
            a.paintKit = 103;
            a.wear = 0.01f;
            inv::add(a, 1, 0);
            inv::Item k;
            k.definition = 507;
            k.paintKit = 211;
            k.wear = 0.05f;
            inv::add(k, 1, inv::kEquipT);
            inv::Item g;
            g.definition = 5030;
            g.paintKit = 0;
            inv::add(g, 1, 0);
            inv::Item ag;
            ag.definition = 4727;
            inv::add(ag, 1, inv::kEquipCT);
            inv::Item w;
            w.definition = 9;
            w.paintKit = 101;
            w.wear = 0.42f;
            w.custom_name = "Sandy";
            inv::add(w, 2, 0);
        }
        // Scripted input table: a frame can select the menu tab, move/press the mouse, type characters and/or save a shot.
        struct Ev {
            int frame;
            int tab;           // -1 = leave
            float x, y;        // < 0 = no mouse event
            bool down;
            const char* chars; // typed text, or null
            const char* shot;  // screenshot name after this frame, or null
        };
        const Ev script[] = {
            {1, 3, -1, -1, false, nullptr, nullptr},
            {8, -1, -1, -1, false, nullptr, "inv_items"},
            // click the list's 2nd row
            {10, -1, 300, 140, false, nullptr, nullptr}, {11, -1, 300, 140, true, nullptr, nullptr}, {12, -1, 300, 140, false, nullptr, nullptr},
            {16, -1, -1, -1, false, nullptr, "inv_items_selected"},
            // add tab (four tabs of ~194 px: add at 383, pros at 577, stickers at 771)
            {18, -1, 383, 84, false, nullptr, nullptr}, {19, -1, 383, 84, true, nullptr, nullptr}, {20, -1, 383, 84, false, nullptr, nullptr},
            {26, -1, -1, -1, false, nullptr, "inv_add"},
            // type into the weapon search box
            {28, -1, 120, 187, false, nullptr, nullptr}, {29, -1, 120, 187, true, nullptr, nullptr}, {30, -1, 120, 187, false, nullptr, nullptr},
            {32, -1, -1, -1, false, "a", nullptr}, {33, -1, -1, -1, false, "w", nullptr},
            {38, -1, -1, -1, false, nullptr, "inv_add_search"},
            // stickers tab
            {40, -1, 771, 84, false, nullptr, nullptr}, {41, -1, 771, 84, true, nullptr, nullptr}, {42, -1, 771, 84, false, nullptr, nullptr},
            {48, -1, -1, -1, false, nullptr, "inv_stickers"},
            // world tab: scene, then weather
            {60, 1, -1, -1, false, nullptr, nullptr},
            {66, -1, -1, -1, false, nullptr, "world_scene"},
            {68, -1, 324, 84, false, nullptr, nullptr}, {69, -1, 324, 84, true, nullptr, nullptr}, {70, -1, 324, 84, false, nullptr, nullptr},
            {76, -1, -1, -1, false, nullptr, "world_weather"},
            // back to scene, open the clouds colour popup and drag its first slider
            {78, -1, 168, 84, false, nullptr, nullptr}, {79, -1, 168, 84, true, nullptr, nullptr}, {80, -1, 168, 84, false, nullptr, nullptr},
            {84, -1, 314, 306, false, nullptr, nullptr}, {85, -1, 314, 306, true, nullptr, nullptr}, {86, -1, 314, 306, false, nullptr, nullptr},
            {92, -1, 140, 330, false, nullptr, "world_popup"},
            // inventory, add tab: the type dropdown -> agent, then -> knife (the preview card and the pictures of each)
            {94, 3, -1, -1, false, nullptr, nullptr},
            {98, -1, 383, 84, false, nullptr, nullptr}, {99, -1, 383, 84, true, nullptr, nullptr}, {100, -1, 383, 84, false, nullptr, nullptr},
            {104, -1, 189, 146, false, nullptr, nullptr}, {105, -1, 189, 146, true, nullptr, nullptr}, {106, -1, 189, 146, false, nullptr, nullptr},
            {110, -1, 189, 219, false, nullptr, nullptr}, {111, -1, 189, 219, true, nullptr, nullptr}, {112, -1, 189, 219, false, nullptr, nullptr},
            {118, -1, -1, -1, false, nullptr, "inv_add_agent"},
            {120, -1, 189, 146, false, nullptr, nullptr}, {121, -1, 189, 146, true, nullptr, nullptr}, {122, -1, 189, 146, false, nullptr, nullptr},
            {126, -1, 189, 183, false, nullptr, nullptr}, {127, -1, 189, 183, true, nullptr, nullptr}, {128, -1, 189, 183, false, nullptr, nullptr},
            {134, -1, -1, -1, false, nullptr, "inv_add_knife"},
            // world tab, camera page then removals page (five tabs of 156 px: middles at 168, 324, 480, 636, 792)
            {136, 1, -1, -1, false, nullptr, nullptr},
            {140, -1, 480, 84, false, nullptr, nullptr}, {141, -1, 480, 84, true, nullptr, nullptr}, {142, -1, 480, 84, false, nullptr, nullptr},
            {144, -1, -1, -1, false, nullptr, "world_camera"},
            {145, -1, 636, 84, false, nullptr, nullptr}, {146, -1, 636, 84, true, nullptr, nullptr}, {147, -1, 636, 84, false, nullptr, nullptr},
            {149, -1, -1, -1, false, nullptr, "world_removals"},
            // inventory, pros page: the list, then ZywOo (its second row, 30 px each, from y 153)
            {150, 3, -1, -1, false, nullptr, nullptr},
            {154, -1, 577, 84, false, nullptr, nullptr}, {155, -1, 577, 84, true, nullptr, nullptr}, {156, -1, 577, 84, false, nullptr, nullptr},
            {164, -1, -1, -1, false, nullptr, "inv_pros"},
            {166, -1, 190, 168, false, nullptr, nullptr}, {167, -1, 190, 168, true, nullptr, nullptr}, {168, -1, 190, 168, false, nullptr, nullptr},
            {176, -1, -1, -1, false, nullptr, "inv_pros_selected"},
            // back to the items: "Remove all" (the sixth of seven buttons along y 453), once (it asks again), twice (the list is empty)
            {178, -1, 168, 84, false, nullptr, nullptr}, {179, -1, 168, 84, true, nullptr, nullptr}, {180, -1, 168, 84, false, nullptr, nullptr},
            {186, -1, 696, 453, false, nullptr, nullptr}, {187, -1, 696, 453, true, nullptr, nullptr}, {188, -1, 696, 453, false, nullptr, nullptr},
            {192, -1, -1, -1, false, nullptr, "inv_items_remove_armed"},
            {194, -1, 696, 453, false, nullptr, nullptr}, {195, -1, 696, 453, true, nullptr, nullptr}, {196, -1, 696, 453, false, nullptr, nullptr},
            {202, -1, -1, -1, false, nullptr, "inv_items_removed_all"},
            // world tab, bomb & radar page
            {204, 1, -1, -1, false, nullptr, nullptr},
            {208, -1, 792, 84, false, nullptr, nullptr}, {209, -1, 792, 84, true, nullptr, nullptr}, {210, -1, 792, 84, false, nullptr, nullptr},
            {214, -1, -1, -1, false, nullptr, "world_intel"},
        };
        constexpr int kFrames = 218;
        for (int frame = 0; frame < kFrames; ++frame) {
            ui::icons::wait_idle(5000); // the pictures asked for last frame are read before this one is drawn
            input::set_menu_open(true);
            MSG msg;
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
            }
            const char* want_shot = nullptr;
            ImGui_ImplWin32_NewFrame();
            for (const Ev& e : script) {
                if (e.frame != frame)
                    continue;
                if (e.tab >= 0)
                    ui::preview_select_tab(e.tab);
                if (e.x >= 0.f) {
                    io.AddMousePosEvent(e.x, e.y);
                    io.AddMouseButtonEvent(0, e.down);
                }
                if (e.chars)
                    io.AddInputCharactersUTF8(e.chars);
                if (e.shot)
                    want_shot = e.shot;
            }
            ImGui::NewFrame();
            inv::tick_render();
            bool open = true;
            ui::draw_menu(open);
            ImGui::Render();

            const float clear[4] = {0.10f, 0.12f, 0.16f, 1.f};
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ctx->ClearRenderTargetView(rtv, clear);
            dx11::render(ImGui::GetDrawData(), rtv);
            if (want_shot) {
                char path[512];
                snprintf(path, sizeof(path), "%s\\preview_%s.bmp", out_dir, want_shot);
                std::printf("saving %s: %s\n", path, save_bmp(dev, ctx, sc, path) ? "ok" : "FAILED");
            }
            sc->Present(1, 0);
        }
    }

    // ---- the settings tab (export / import) and the hud tab's two pages, scripted ------------------------------------------------------
    {
        cfg::reset_defaults();
        struct Ev2 {
            int frame;
            int tab;
            float x, y;
            bool down;
            const char* shot;
        };
        // The menu window sits at (80, 40); the strip of a page runs along y 84.
        std::vector<Ev2> script2;
        int cur = 1;
        const auto select_tab = [&](int tab) {
            script2.push_back({cur, tab, -1.f, -1.f, false, nullptr});
            cur += 4;
        };
        const auto click = [&](float x, float y) {
            script2.push_back({cur, -1, x, y, false, nullptr});
            script2.push_back({cur + 1, -1, x, y, true, nullptr});
            script2.push_back({cur + 2, -1, x, y, false, nullptr});
            cur += 5;
        };
        const auto drag = [&](float x0, float y0, float x1, float y1) {
            script2.push_back({cur, -1, x0, y0, false, nullptr});
            script2.push_back({cur + 1, -1, x0, y0, true, nullptr});
            script2.push_back({cur + 2, -1, x1, y1, true, nullptr});
            script2.push_back({cur + 3, -1, x1, y1, true, nullptr});
            script2.push_back({cur + 4, -1, x1, y1, false, nullptr});
            cur += 7;
        };
        const auto snap = [&](const char* name) {
            script2.push_back({cur, -1, -1.f, -1.f, false, name});
            cur += 2;
        };
        select_tab(5); // settings
        snap("settings");
        click(421.f, 285.f); // Export: the code goes to the clipboard (what was there is put back after the run)
        snap("settings_export");
        click(539.f, 285.f); // Import: it comes back as a new config, "default 2"
        snap("settings_import");
        select_tab(3); // hud
        snap("hud_page");
        click(674.f, 84.f); // the hud tab's second page: the radio
        snap("hud_radio");
        click(187.f, 84.f); // back to the screen page
        const int total_frames = cur + 4;
        const std::string clipboard_before = ui::clipboard::get_text();
        for (int frame = 0; frame < total_frames; ++frame) {
            input::set_menu_open(true);
            MSG msg;
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
            }
            const char* want_shot = nullptr;
            ImGui_ImplWin32_NewFrame();
            io.DeltaTime = 0.1f;
            for (const Ev2& e : script2) {
                if (e.frame != frame)
                    continue;
                if (e.tab >= 0)
                    ui::preview_select_tab(e.tab);
                if (e.x >= 0.f) {
                    io.AddMousePosEvent(e.x, e.y);
                    io.AddMouseButtonEvent(0, e.down);
                }
                if (e.shot)
                    want_shot = e.shot;
            }
            ImGui::NewFrame();
            bool open = true;
            ui::draw_menu(open);
            ImGui::Render();
            const float clear[4] = {0.10f, 0.12f, 0.16f, 1.f};
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ctx->ClearRenderTargetView(rtv, clear);
            dx11::render(ImGui::GetDrawData(), rtv);
            if (want_shot) {
                char path[512];
                snprintf(path, sizeof(path), "%s\\preview_%s.bmp", out_dir, want_shot);
                std::printf("saving %s: %s\n", path, save_bmp(dev, ctx, sc, path) ? "ok" : "FAILED");
            }
            sc->Present(1, 0);
        }
        {
            const std::string exported = ui::clipboard::get_text();
            std::printf("clipboard after Export / Import: %s (%zu characters)\n", exported.rfind("dlp2.", 0) == 0 ? "a dlp2 code" : "NOT a code",
                        exported.size());
            ui::clipboard::set_text(clipboard_before);
        }
    }

    // ---- the menu at 150 % (settings tab, "menu size"): drawn scaled, and clicked where it is on screen -----------------------------
    // The window sits at (80, 40). The "menu size" dropdown is at (138, 142) in the menu's own layout, so (287, 253) on screen at 150 %;
    // its first entry ("100%") is at layout y 161 below the window's top, so screen y 281.
    {
        cfg::get().menu_scale = 150;
        struct Ev3 {
            int frame;
            float x, y;
            bool down;
            const char* shot;
        };
        const Ev3 script3[] = {
            {1, -1, -1, false, nullptr},
            {6, -1, -1, false, "settings_150"},
            {8, 287, 253, false, nullptr}, {9, 287, 253, true, nullptr}, {10, 287, 253, false, nullptr},
            {14, -1, -1, false, "settings_150_dropdown"},
            {16, 287, 281, false, nullptr}, {17, 287, 281, true, nullptr}, {18, 287, 281, false, nullptr},
            {24, -1, -1, false, "settings_back_to_100"},
        };
        for (int frame = 0; frame < 26; ++frame) {
            input::set_menu_open(true);
            MSG msg;
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
            }
            if (ui::skin::fonts_dirty()) { // what the overlay does between frames
                ui::skin::rebuild_fonts();
                dx11::recreate_font_texture();
            }
            const char* want_shot = nullptr;
            ImGui_ImplWin32_NewFrame();
            io.DeltaTime = 0.1f;
            if (frame == 0)
                ui::preview_select_tab(5); // settings
            for (const Ev3& e : script3) {
                if (e.frame != frame)
                    continue;
                if (e.x >= 0.f) {
                    io.AddMousePosEvent(e.x, e.y);
                    io.AddMouseButtonEvent(0, e.down);
                }
                if (e.shot)
                    want_shot = e.shot;
            }
            ui::skin::remap_mouse_events();
            ImGui::NewFrame();
            bool open = true;
            ui::draw_menu(open);
            ImGui::Render();
            const float clear[4] = {0.10f, 0.12f, 0.16f, 1.f};
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ctx->ClearRenderTargetView(rtv, clear);
            dx11::render(ImGui::GetDrawData(), rtv);
            if (want_shot) {
                char path[512];
                snprintf(path, sizeof(path), "%s\\preview_%s.bmp", out_dir, want_shot);
                std::printf("saving %s: %s\n", path, save_bmp(dev, ctx, sc, path) ? "ok" : "FAILED");
            }
            sc->Present(1, 0);
        }
        std::printf("menu size after the click on 100%%: %d\n", cfg::get().menu_scale);
    }

    // ---- the same as the game feeds the mouse: this build's Win32 backend writes io.MousePos itself every frame (no queued event) --
    // At 150 %: open "menu size" and pick 125 % (layout y 179 below the top: screen 40 + 179 * 1.5 = 308). Then at 125 %, drag the menu
    // by its title from (300, 50) to (400, 150): it follows the mouse, so it ends at (80, 40) + (100, 100) = (180, 140).
    {
        cfg::get().menu_scale = 150;
        ImVec2 cur(-FLT_MAX, -FLT_MAX);
        bool down = false;
        for (int frame = 0; frame < 44; ++frame) {
            input::set_menu_open(true);
            MSG msg;
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
            }
            if (ui::skin::fonts_dirty()) {
                ui::skin::rebuild_fonts();
                dx11::recreate_font_texture();
            }
            const char* want_shot = nullptr;
            ImGui_ImplWin32_NewFrame();
            io.DeltaTime = 0.1f;
            if (frame == 0)
                ui::preview_select_tab(5); // settings
            const bool was_down = down;
            switch (frame) {
            case 6: cur = ImVec2(287.f, 253.f); break;
            case 7: down = true; break;
            case 8: down = false; break;
            case 12: want_shot = "settings_150_game_mouse"; break;
            case 14: cur = ImVec2(287.f, 308.f); break;
            case 15: down = true; break;
            case 16: down = false; break;
            case 22:
                std::printf("game mouse: menu size after the click on 125%%: %d\n", cfg::get().menu_scale);
                cur = ImVec2(300.f, 50.f);
                break;
            case 23: down = true; break;
            case 36: down = false; break;
            case 40: want_shot = "settings_125_dragged"; break;
            default: break;
            }
            if (frame >= 24 && frame <= 33) { // the drag, in ten steps
                const float t = static_cast<float>(frame - 23) / 10.f;
                cur = ImVec2(300.f + 100.f * t, 50.f + 100.f * t);
            }
            io.MousePos = cur; // what ImGui_ImplWin32_NewFrame does in the game (here the window is not under the real mouse)
            if (down != was_down)
                io.AddMouseButtonEvent(0, down);
            ui::skin::remap_mouse_events();
            ImGui::NewFrame();
            bool open = true;
            ui::draw_menu(open);
            ImGui::Render();
            const float clear[4] = {0.10f, 0.12f, 0.16f, 1.f};
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ctx->ClearRenderTargetView(rtv, clear);
            dx11::render(ImGui::GetDrawData(), rtv);
            if (want_shot) {
                char path[512];
                snprintf(path, sizeof(path), "%s\\preview_%s.bmp", out_dir, want_shot);
                std::printf("saving %s: %s\n", path, save_bmp(dev, ctx, sc, path) ? "ok" : "FAILED");
            }
            sc->Present(1, 0);
        }
        if (const ImGuiWindow* w = ImGui::FindWindowByName("##cs2movement"))
            std::printf("game mouse: menu dragged to (%.1f, %.1f)\n", w->Pos.x, w->Pos.y);
        cfg::get().menu_scale = 100;
    }

    // ---- the media player (hud tab): a fixed snapshot (no Windows session is read here) with a cover made here. The menu open on the hud
    // tab with the player at (900, 560) beside it; then its play button (1070, 615) and its bar at 70 % (1117.6, 637) are clicked; then the
    // HUD alone, the menu closed.
    {
        auto& S = cfg::get();
        S.media = true;
        S.media_x = 900.f;
        S.media_y = 560.f;
        {
            constexpr int kS = 300; // a 24-bit BMP, bottom-up: stripes and a circle
            const int row = kS * 3, size = 54 + row * kS;
            std::vector<uint8_t> bmp(static_cast<size_t>(size));
            const auto put32 = [&](int at, uint32_t v) { std::memcpy(bmp.data() + at, &v, 4); };
            bmp[0] = 'B';
            bmp[1] = 'M';
            put32(2, static_cast<uint32_t>(size));
            put32(10, 54);
            put32(14, 40);
            put32(18, kS);
            put32(22, kS);
            bmp[26] = 1;
            bmp[28] = 24;
            for (int y = 0; y < kS; ++y)
                for (int x = 0; x < kS; ++x) {
                    uint8_t* p = bmp.data() + 54 + y * row + x * 3;
                    const int dx = x - 150, dy = y - 150;
                    const bool disc = dx * dx + dy * dy < 90 * 90;
                    p[0] = static_cast<uint8_t>(disc ? 40 : 60 + (x + y) / 3);         // blue
                    p[1] = static_cast<uint8_t>(disc ? 160 : ((x / 30) % 2 ? 90 : 30)); // green
                    p[2] = static_cast<uint8_t>(disc ? 230 : 120 + y / 4);              // red
                }
            ui::icons::set_image("media/cover/test", std::move(bmp));
        }
        ui::media::Info mi;
        mi.session = true;
        mi.title = "brace";
        mi.artist = "ee";
        mi.app = "Spotify.exe";
        mi.playing = true;
        mi.position = 61.0;
        mi.duration = 184.0;
        mi.at_ms = GetTickCount64();
        mi.can_toggle = mi.can_prev = mi.can_next = mi.can_seek = mi.can_shuffle = mi.can_repeat = true;
        mi.shuffle = true;
        mi.repeat = ui::media::Repeat::List;
        mi.cover = "media/cover/test";
        ui::media::set_for_tests(mi);

        ImVec2 cur(-FLT_MAX, -FLT_MAX);
        bool down = false;
        for (int frame = 0; frame < 40; ++frame) {
            const bool menu = frame < 30;
            input::set_menu_open(menu);
            MSG msg;
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
            }
            const char* want_shot = nullptr;
            ImGui_ImplWin32_NewFrame();
            io.DeltaTime = 0.1f;
            if (frame == 0)
                ui::preview_select_tab(3); // hud: the media player snapshot
            const bool was_down = down;
            switch (frame) {
            case 4: ui::icons::wait_idle(3000); break; // the cover decoded (pumped by the menu next frame)
            case 8: want_shot = "media_menu"; break;
            case 10: cur = ImVec2(1070.f, 615.f); break;
            case 11: down = true; break;
            case 12: down = false; break;
            case 14: want_shot = "media_paused"; break;
            case 16: cur = ImVec2(1117.6f, 637.f); break;
            case 17: down = true; break;
            case 18: down = false; break;
            case 19: want_shot = "media_seek_hover"; break;
            case 20: {
                const ui::media::Info now = ui::media::snapshot();
                std::printf("media: after the clicks %s at %.1f s of %.1f\n", now.playing ? "playing" : "paused", ui::media::position_now(now, GetTickCount64()), now.duration);
                break;
            }
            case 22: cur = ImVec2(600.f, 650.f); break;
            case 36: want_shot = "media_hud"; break;
            default: break;
            }
            io.MousePos = cur;
            if (down != was_down)
                io.AddMouseButtonEvent(0, down);
            ui::skin::remap_mouse_events();
            ImGui::NewFrame();
            ImGui::SetWindowPos("##cs2movement", ImVec2(80.f, 40.f));
            ui::draw_hud();
            if (menu) {
                bool open = true;
                ui::draw_menu(open);
            }
            ImGui::Render();
            const float clear[4] = {0.10f, 0.12f, 0.16f, 1.f};
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ctx->ClearRenderTargetView(rtv, clear);
            dx11::render(ImGui::GetDrawData(), rtv);
            if (want_shot) {
                char path[512];
                snprintf(path, sizeof(path), "%s\\preview_%s.bmp", out_dir, want_shot);
                std::printf("saving %s: %s\n", path, save_bmp(dev, ctx, sc, path) ? "ok" : "FAILED");
            }
            sc->Present(1, 0);
        }
        S.media = false;
        ui::media::shutdown();
    }

    // ---- the settings tab with the buddy (each activity) and the Discord group switched on (the preview never calls discord_tick: nothing is contacted)
    {
        auto& S = cfg::get();
        S.buddy = true;
        S.discord = true;
        static const char* shots[] = {"buddy_pc", "buddy_coffee", "buddy_read", "buddy_music", "buddy_game", "buddy_nap"};
        for (int shot = 0; shot < 6; ++shot) {
            S.buddy_species = shot % 5;
            ui::buddy::set_activity_for_tests(shot + 2);
            for (int frame = 0; frame < 6; ++frame) {
                input::set_menu_open(true);
                MSG msg;
                while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessageA(&msg);
                }
                ImGui_ImplWin32_NewFrame();
                io.DeltaTime = 0.1f;
                if (frame == 0)
                    ui::preview_select_tab(5); // settings with buddy + discord
                ui::buddy::set_time_for_tests(10.0 + shot * 7.3 + frame * 0.1);
                io.MousePos = ImVec2(600.f, 600.f);
                ui::skin::remap_mouse_events();
                ImGui::NewFrame();
                ImGui::SetWindowPos("##cs2movement", ImVec2(80.f, 40.f));
                bool open = true;
                ui::draw_menu(open);
                ImGui::Render();
                const float clear[4] = {0.10f, 0.12f, 0.16f, 1.f};
                ctx->OMSetRenderTargets(1, &rtv, nullptr);
                ctx->ClearRenderTargetView(rtv, clear);
                dx11::render(ImGui::GetDrawData(), rtv);
                if (frame == 5) {
                    char path[512];
                    snprintf(path, sizeof(path), "%s\\preview_%s.bmp", out_dir, shots[shot]);
                    std::printf("saving %s: %s\n", path, save_bmp(dev, ctx, sc, path) ? "ok" : "FAILED");
                }
                sc->Present(1, 0);
            }
        }
        S.buddy = false;
        S.discord = false;
        ui::discord::shutdown();
    }

    // ---- showcase: every tab with its main features switched on (screenshots for a release post) -----------------------------------
    {
        auto& C = cfg::get();
        C.menu_scale = 100;
        C.master = true;
        C.edgejump.enabled = C.jumpbug.enabled = C.quickstop.enabled = C.longjump.enabled = true;
        C.jumpbug.bind.key = VK_SPACE;
        C.jumpbug.bind.mode = 1;
        C.edgejump.bind.key = 'C';
        C.edgejump.bind.mode = 1;
        C.spectator_list = true;
        C.vis_sky = C.vis_world = C.vis_lighting = C.vis_bloom = true;
        C.cam_fov = C.cam_vm = true;
        C.cam_fov_value = 110.f;
        C.thirdperson.enabled = true;
        C.thirdperson.bind.key = VK_MBUTTON;
        C.thirdperson.bind.mode = 2;
        C.rem_scope = C.rem_legs = C.rem_3dsky = C.rem_postprocess = true;
        C.scope_overlay = true;
        C.scope_style = 1;
        C.keys = C.graph = C.wm = C.media = C.keybinds = true;
        C.radio_button = true;
        C.buddy = true;
        C.esp_enemy.box = C.esp_enemy.health = C.esp_enemy.name = C.esp_enemy.weapon = true; // showcase: the visuals tab
        C.esp_enemy.skeleton = C.esp_enemy.flags = C.esp_enemy.flag_scoped = true;
        { // the inventory was emptied by the run above: a few items again
            inv::Item a;
            a.definition = 7;
            a.paintKit = 100;
            a.stat_trak = true;
            a.wear = 0.2f;
            inv::add(a, 1, inv::kEquipBoth);
            a.stat_trak = false;
            a.paintKit = 103;
            a.wear = 0.01f;
            inv::add(a, 1, 0);
            inv::Item k;
            k.definition = 507;
            k.paintKit = 211;
            k.wear = 0.05f;
            inv::add(k, 1, inv::kEquipT);
            inv::Item g;
            g.definition = 5030;
            inv::add(g, 1, inv::kEquipBoth);
            inv::Item ag;
            ag.definition = 4727;
            inv::add(ag, 1, inv::kEquipCT);
        }

        struct Ev4 {
            int frame;
            int tab;
            float x, y;
            bool down;
            const char* shot;
        };
        std::vector<Ev4> sc4;
        int at = 1;
        const auto tab = [&](int t) {
            sc4.push_back({at, t, -1.f, -1.f, false, nullptr});
            at += 4;
        };
        const auto press = [&](float x, float y) {
            sc4.push_back({at, -1, x, y, false, nullptr});
            sc4.push_back({at + 1, -1, x, y, true, nullptr});
            sc4.push_back({at + 2, -1, x, y, false, nullptr});
            at += 5;
        };
        const auto shoot = [&](const char* name) { // the mouse off the menu first, so nothing is hovered
            sc4.push_back({at, -1, 1200.f, 690.f, false, nullptr});
            sc4.push_back({at + 3, -1, -1.f, -1.f, false, name});
            at += 5;
        };
        tab(0);
        shoot("showcase_visuals");
        tab(1);
        shoot("showcase_movement");
        tab(2);
        press(187.f, 84.f);
        shoot("showcase_world");
        press(577.f, 84.f);
        shoot("showcase_camera");
        press(772.f, 84.f);
        shoot("showcase_removals");
        tab(3);
        press(187.f, 84.f);
        shoot("showcase_hud");
        press(674.f, 84.f);
        shoot("showcase_radio");
        tab(4);
        press(189.f, 84.f);
        shoot("showcase_inventory");
        press(577.f, 84.f);
        press(190.f, 168.f);
        shoot("showcase_pros");
        tab(5);
        shoot("showcase_settings");
        const int frames = at + 4;
        for (int frame = 0; frame < frames; ++frame) {
            ui::icons::wait_idle(5000);
            input::set_menu_open(true);
            MSG msg;
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
            }
            const char* want_shot = nullptr;
            ImGui_ImplWin32_NewFrame();
            io.DeltaTime = 0.1f;
            for (const Ev4& e : sc4) {
                if (e.frame != frame)
                    continue;
                if (e.tab >= 0)
                    ui::preview_select_tab(e.tab);
                if (e.x >= 0.f) {
                    io.AddMousePosEvent(e.x, e.y);
                    io.AddMouseButtonEvent(0, e.down);
                }
                if (e.shot)
                    want_shot = e.shot;
            }
            ImGui::NewFrame();
            bool open = true;
            ui::draw_menu(open);
            ImGui::Render();
            const float clear[4] = {0.10f, 0.12f, 0.16f, 1.f};
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ctx->ClearRenderTargetView(rtv, clear);
            dx11::render(ImGui::GetDrawData(), rtv);
            if (want_shot) {
                char path[512];
                snprintf(path, sizeof(path), "%s\\preview_%s.bmp", out_dir, want_shot);
                std::printf("saving %s: %s\n", path, save_bmp(dev, ctx, sc, path) ? "ok" : "FAILED");
            }
            sc->Present(1, 0);
        }
        C.buddy = false;
    }

    std::printf("pictures: %d ready, %d missing\n", ui::icons::ready_count(), ui::icons::failed_count());
    ui::icons::shutdown();
    dx11::shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    if (rtv) rtv->Release();
    sc->Release();
    ctx->Release();
    dev->Release();
    DestroyWindow(hwnd);
    std::printf("done\n");
    return 0;
}
