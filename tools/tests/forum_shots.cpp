// Renders the menu offline for the forum post's screenshots (BMP files; tools\tests\build_forum_shots.bat turns them into PNG).
// Never touches C:\doliprane_cs2: configs and Lua scripts come from scratch folders under bin\tests.
#include "ui/skin.hpp" // first: <Windows.h> defines "small", a member name in it
#include "config.hpp"
#include "esp/esp.hpp"
#include "core/log.hpp"
#include "features/movement.hpp"
#include "input.hpp"
#include "lua/lua_api.hpp"
#include "ui/dx11_backend.hpp"
#include "ui/icons.hpp"
#include "ui/media.hpp"
#include "ui/menu.hpp"
#include "ui/visuals_page.hpp"
#include "ui/inventory_page.hpp"
#include "visuals/weapon_models.hpp"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <imgui.h>
#include <imgui_impl_win32.h>

#include <cfloat>
#include <cstdio>
#include <cstring>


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


// What the real overlay, inventory changer and console provide in the DLL: the menu's open state; no game main thread here.
namespace overlay {
bool menu_open() { return input::menu_open(); }
void set_menu_open(bool open) { input::set_menu_open(open); }
} // namespace overlay
namespace inv {
bool on_main_thread(void (*)(void*)) { return false; }
} // namespace inv
namespace ui::namechanger {
bool run_command(const char*) { return false; }
} // namespace ui::namechanger

int main(int argc, char** argv) {
    const char* out_dir = argc > 1 ? argv[1] : ".";
    logger::init("bin\\tests\\forum_shots_log.txt"); // the scripts' console lines land here
    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "doliprane_forum_shots";
    RegisterClassExA(&wc);
    const int W = 1280, H = 720;
    RECT r{0, 0, W, H};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "forum shots", WS_OVERLAPPEDWINDOW, 40, 40, r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, nullptr);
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
    if (FAILED(hr))
        return 2;
    ID3D11Texture2D* back = nullptr;
    sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back));
    ID3D11RenderTargetView* rtv = nullptr;
    dev->CreateRenderTargetView(back, nullptr, &rtv);
    back->Release();

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ui::init_fonts();
    ui::apply_style();
    if (!ImGui_ImplWin32_Init(hwnd) || !dx11::init(dev, ctx))
        return 3;
    ui::icons::set_game_dir(L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Counter-Strike Global Offensive\\game\\csgo");
    ui::icons::set_device(dev);

    cfg::set_config_root("bin\\tests\\forum_configs");
    cfg::init_configs();
    cfg::load_config("default");
    auto& S = cfg::get();
    // what the shots show switched on (the user's own Steam name stays out of the watermark)
    S.bhop.enabled = S.autostrafe.enabled = S.edgebug.enabled = S.jumpbug.enabled = S.fastladder.enabled = true;
    S.edgejump.enabled = S.quickstop.enabled = true;
    S.hud_speed = S.hud_indicators = S.keys = true;
    S.wm = true;
    S.wm_name = false;
    S.menu_color = 6;

    luaapi::set_folder("bin\\tests\\forum_lua");
    luaapi::init();

    feat::Hud h;
    h.in_game = true;
    h.speed = 287.f;
    h.land_speed = 279.f;
    h.on_ground = false;
    h.user_buttons = (1ull << 3) | (1ull << 9);

    // fake planted bombs for a look at the bomb ESP (a matrix that maps x, y straight to the screen: -1 ... 1)
    esp::Frame bombs;
    bool show_bombs = false;
    {
        bombs.match = true;
        bombs.have_matrix = true;
        bombs.m[0] = 1.f;
        bombs.m[5] = 1.f;
        bombs.m[6] = 0.01f; // height goes up the screen
        bombs.m[15] = 1.f;
        esp::Player p; // an enemy for a look at the player ESP
        p.index = 2;
        p.pos = sdk::Vec3{-0.75f, -0.6f, 0.f};
        p.health = 64;
        p.armor = 100;
        p.helmet = true;
        p.money = 4500;
        p.has_c4 = true;
        std::snprintf(p.name, sizeof(p.name), "Enemy");
        std::snprintf(p.weapon, sizeof(p.weapon), "ak47");
        p.clip = 17;
        p.max_clip = 30;
        bombs.players.push_back(p);
        const struct {
            const char* key;
            float x, left, total;
            esp::PropKind kind;
        } world[] = {{"hegrenade", -0.4f, 0.8f, 1.5f, esp::PropKind::grenade}, {"smokegrenade", -0.25f, 12.f, 22.f, esp::PropKind::grenade},
                     {"awp", 0.f, -1.f, 0.f, esp::PropKind::drop}};
        for (const auto& w : world) {
            esp::Prop pr;
            pr.kind = w.kind;
            pr.pos = sdk::Vec3{w.x, -0.6f, 0.f};
            std::snprintf(pr.key, sizeof(pr.key), "%s", w.key);
            pr.time_left = w.left;
            pr.time_total = w.total;
            pr.dist_m = 18.f;
            pr.clip = 3;
            pr.max_clip = 5;
            bombs.props.push_back(pr);
        }
        const struct {
            float x;
            char site;
            float left;
            bool exploded;
            float dist;
        } demo[] = {{-0.6f, 'A', 25.4f, false, 12.f}, {-0.2f, 'B', 8.1f, false, 31.f}, {0.2f, 'A', 3.2f, false, 7.f}, {0.6f, 'B', 0.f, true, 44.f}};
        for (const auto& d : demo) {
            esp::Prop pr;
            pr.kind = esp::PropKind::bomb;
            pr.pos = sdk::Vec3{d.x, 0.1f, 0.f};
            pr.site = d.site;
            pr.time_left = d.left;
            pr.time_total = 40.f;
            pr.planted = !d.exploded;
            pr.dist_m = d.dist;
            bombs.props.push_back(pr);
        }
    }

    const auto frame = [&](int tab, bool menu, int count) {
        for (int i = 0; i < count; ++i) {
            MSG msg;
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
            }
            input::set_menu_open(menu);
            h.now_ms = GetTickCount64();
            h.t_edgebug = h.t_jumpbug = h.now_ms - 100; // two tags lit green
            feat::hud_set_for_preview(h);
            S.bhop.live = S.autostrafe.live = S.edgebug.live = S.jumpbug.live = true;
            ImGui_ImplWin32_NewFrame();
            io.DeltaTime = 0.016f;
            io.MousePos = ImVec2(-FLT_MAX, -FLT_MAX);
            if (i == 0 && tab >= 0)
                ui::preview_select_tab(tab);
            ui::skin::remap_mouse_events();
            ImGui::NewFrame();
            ui::draw_hud();
            if (show_bombs)
                esp::draw_frame(ImGui::GetBackgroundDrawList(), bombs);
            luaapi::on_paint();
            if (menu) {
                bool open = true;
                ui::draw_menu(open);
                luaapi::on_menu();
            }
            ImGui::Render();
            const float clear[4] = {0.11f, 0.13f, 0.17f, 1.f};
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ctx->ClearRenderTargetView(rtv, clear);
            dx11::render(ImGui::GetDrawData(), rtv);
            sc->Present(0, 0);
            Sleep(16);
        }
    };
    const auto shot = [&](const char* name) {
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\%s.bmp", out_dir, name);
        std::printf("%s: %s\n", path, save_bmp(dev, ctx, sc, path) ? "ok" : "FAILED");
    };

    frame(ui::kTabMovement, true, 40);
    shot("forum_movement");
    frame(ui::kTabAim, true, 30);
    shot("forum_aim");
    luaapi::select_script("teamkills");
    frame(ui::kTabLua, true, 60);
    shot("forum_lua");
    frame(ui::kTabHud, true, 40);
    shot("forum_hud");
    ui::preview_select_hud_page(1);
    frame(ui::kTabHud, true, 30);
    shot("forum_hud_velocity");
    ui::preview_select_hud_page(2);
    frame(ui::kTabHud, true, 30);
    shot("forum_hud_indicators");
    ui::preview_select_hud_page(0);
    frame(ui::kTabVisuals, true, 40);
    shot("forum_visuals");
    ui::preview_select_visuals_page(1);
    frame(ui::kTabVisuals, true, 30);
    shot("forum_visuals_friendly");
    ui::preview_select_visuals_page(2);
    frame(ui::kTabVisuals, true, 30);
    shot("forum_visuals_chams");
    ui::preview_select_visuals_page(3);
    frame(ui::kTabVisuals, true, 40);
    shot("forum_world");
    ui::preview_select_visuals_page(4);
    frame(ui::kTabVisuals, true, 40);
    shot("forum_scene");
    ui::preview_select_visuals_page(6);
    frame(ui::kTabVisuals, true, 40);
    shot("forum_view");
    ui::preview_select_visuals_page(7);
    frame(ui::kTabVisuals, true, 40);
    shot("forum_removals");
    ui::preview_select_visuals_page(0);
    frame(ui::kTabMisc, true, 40);
    shot("forum_misc");
    ui::preview_select_hud_page(4);
    frame(ui::kTabMisc, true, 40);
    shot("forum_misc_other");
    weapon_models::set_root_for_tests("C:\\Program Files (x86)\\Steam\\steamapps\\common\\Counter-Strike Global Offensive\\game\\csgo");
    weapon_models::rescan();
    ui::preview_select_inventory_page(4);
    frame(ui::kTabInventory, true, 40);
    ui::icons::wait_idle(5000); // the weapons' pictures
    frame(ui::kTabInventory, true, 10);
    shot("forum_inventory_models");
    frame(ui::kTabSettings, true, 40);
    shot("forum_settings");
    ui::skin::search_set("edge");
    frame(-1, true, 40);
    shot("forum_search_edge");
    ui::skin::search_set("sound");
    frame(-1, true, 40);
    shot("forum_search_sound");
    ui::skin::search_set("color");
    frame(-1, true, 40);
    shot("forum_search_color");
    ui::skin::search_set("");
    frame(-1, false, 40);
    shot("forum_ingame");
    { // the HUD's panels: the keybinds (two keys bound, one held) and the media player
        S.keybinds = true;
        S.keybinds_x = 20.f;
        S.keybinds_y = 260.f;
        S.bhop.bind.key = VK_XBUTTON1;
        S.bhop.bind.mode = 1;
        S.edgebug.bind.key = VK_SHIFT;
        S.edgebug.bind.mode = 1;
        S.jumpbug.bind.key = VK_XBUTTON2;
        S.jumpbug.bind.mode = 1;
        S.fastladder.bind.key = 'C';
        S.fastladder.bind.mode = 1;
        S.fastladder.live = false;
        S.media = true;
        S.media_x = 900.f;
        S.media_y = 300.f;
        ui::media::Info mi;
        mi.session = true;
        mi.title = "Nu 2002";
        mi.artist = "Eden FM - Endless";
        mi.playing = true;
        mi.position = 119.0;
        mi.duration = 177.0;
        mi.at_ms = GetTickCount64();
        mi.can_toggle = mi.can_prev = mi.can_next = mi.can_seek = mi.can_shuffle = mi.can_repeat = true;
        ui::media::set_for_tests(mi);
        frame(-1, false, 40);
        shot("forum_widgets");
        S.keybinds = S.media = false;
        S.bhop.bind = S.edgebug.bind = S.jumpbug.bind = S.fastladder.bind = cfg::Bind{};
    }
    // the motion, part of the way: the menu opening, then a tab picked
    frame(ui::kTabMovement, true, 4);
    shot("forum_anim_open");
    frame(ui::kTabAim, true, 3);
    shot("forum_anim_tab");
    show_bombs = true;
    S.esp_bomb = S.esp_bomb_text = S.esp_bomb_time = S.esp_bomb_distance = true;
    S.esp_enemy.box = S.esp_enemy.name = S.esp_enemy.weapon = S.esp_enemy.health = S.esp_enemy.ammo = S.esp_enemy.flags = true;
    S.esp_enemy.weapon_text = S.esp_enemy.flag_distance = S.esp_enemy.flag_cash = S.esp_enemy.flag_armor = S.esp_enemy.flag_bomb = true;
    S.esp_grenades = S.esp_grenades_text = S.esp_grenades_distance = S.esp_grenades_timer = true;
    S.esp_drops = S.esp_drops_text = S.esp_drops_ammo = S.esp_drops_distance = true;
    frame(-1, false, 40);
    shot("forum_bomb");

    luaapi::shutdown();
    ui::icons::shutdown(); // the picture thread (a script's renderer.load_image starts it)
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    return 0;
}
