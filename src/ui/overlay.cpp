#include "overlay.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../core/watchdog.hpp"
#include "../features/spectate.hpp"
#include "../input.hpp"
#include "../inventory/inventory.hpp"
#include "../visuals/removals.hpp"
#include "../visuals/visuals.hpp"
#include "../lua/lua_api.hpp"
#include "chat.hpp"
#include "namechanger.hpp"
#include "autoaccept.hpp"
#include "clantag.hpp"
#include "../features/hitfx.hpp"
#include "clipboard.hpp"
#include "dx11_backend.hpp"
#include "discord.hpp"
#include "icons.hpp"
#include "media.hpp"
#include "radio.hpp"
#include "radio_button.hpp"
#include "menu.hpp"
#include "skin.hpp"

#include <cfloat>
#include <cmath>
#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <imgui.h>
#include <imgui_impl_win32.h>

#include <atomic>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace overlay {
namespace {

using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
using ResizeFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

PresentFn g_present = nullptr;
ResizeFn g_resize = nullptr;
WNDPROC g_wndproc = nullptr;
HWND g_hwnd = nullptr;

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
bool g_ready = false;
bool g_failed = false;

std::atomic<bool> g_open{false};
std::atomic<bool> g_unload{false};
void* g_input_system = nullptr;
bool g_saved_relative = false;
float g_mouse_sx = 1.f, g_mouse_sy = 1.f; // window pixels to back buffer pixels (stretched resolutions)

// --- engine input system: release/restore relative mouse mode so the cursor can move ----------------------------
// CInputSystem vtable (verified in inputsystem.dll): [76] SetRelativeMouseMode(bool), [77] GetRelativeMouseMode().
constexpr int kVtSetRelative = 76;
constexpr int kVtGetRelative = 77;

bool call_get_relative(void* is) {
    __try {
        auto** vt = *reinterpret_cast<void***>(is);
        return reinterpret_cast<bool (*)(void*)>(vt[kVtGetRelative])(is);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void call_set_relative(void* is, bool on) {
    __try {
        auto** vt = *reinterpret_cast<void***>(is);
        reinterpret_cast<void (*)(void*, bool)>(vt[kVtSetRelative])(is, on);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void release_rtv() {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
}

bool make_rtv(IDXGISwapChain* sc) {
    release_rtv();
    ID3D11Texture2D* back = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) || !back)
        return false;
    const HRESULT hr = g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
    back->Release();
    return SUCCEEDED(hr) && g_rtv;
}

bool is_blocked_message(UINT m) {
    switch (m) {
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK:
    case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK:
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
    case WM_INPUT:
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
    case WM_CHAR: case WM_SYSCHAR: case WM_UNICHAR:
        return true;
    default:
        return false; // key/button RELEASES still reach the game so nothing sticks down
    }
}

LRESULT CALLBACK hk_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    hooks::Scope scope;
    if (hooks::unloading() || !g_wndproc)
        return g_wndproc ? CallWindowProcW(g_wndproc, hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == WM_KEYDOWN && static_cast<int>(wp) == cfg::get().menu_key && !(lp & (1 << 30))) {
        set_menu_open(!g_open.load());
        return 0;
    }

    if (g_open.load() && ImGui::GetCurrentContext()) {
        ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp);
        if (is_blocked_message(msg))
            return 0;
    } else if (ImGui::GetCurrentContext()) {
        // The game's own cursor is out (its main menu, the Escape menu): a left click on the media player goes to it, not to the game,
        // and so does that button's release (only that one: the backend releases the mouse capture on it).
        static bool pressed_on_player = false;
        if ((msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) && input::game_cursor() &&
            ui::media_player_at(static_cast<int>(static_cast<short>(LOWORD(lp)) * g_mouse_sx), static_cast<int>(static_cast<short>(HIWORD(lp)) * g_mouse_sy))) {
            pressed_on_player = true;
            ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp);
            return 0;
        }
        if (msg == WM_LBUTTONUP && pressed_on_player) {
            pressed_on_player = false;
            ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp);
            return 0;
        }
    }
    return CallWindowProcW(g_wndproc, hwnd, msg, wp, lp);
}

bool init_render(IDXGISwapChain* sc) {
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_device))) || !g_device) {
        LOGE("overlay: swap chain has no D3D11 device (is the game running Vulkan?)");
        return false;
    }
    g_device->GetImmediateContext(&g_context);

    DXGI_SWAP_CHAIN_DESC desc{};
    sc->GetDesc(&desc);
    g_hwnd = desc.OutputWindow;
    input::set_game_window(g_hwnd);
    if (!make_rtv(sc))
        return false;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ui::clipboard::install_for_imgui(); // the clipboard owned by the game's window (ImGui's own version can fail to copy in the game)
    ui::init_fonts(); // before the backend below builds the font atlas
    ui::apply_style();

    if (!ImGui_ImplWin32_Init(g_hwnd) || !dx11::init(g_device, g_context)) {
        LOGE("overlay: ImGui backend init failed");
        return false;
    }
    ui::icons::set_device(g_device); // the inventory page's item pictures are made on the menu's device

    g_wndproc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&hk_wndproc)));
    g_input_system = mem::get_interface("inputsystem.dll", "InputSystemVersion001");
    LOGI("overlay ready (hwnd %p, input system %p)", static_cast<void*>(g_hwnd), g_input_system);
    return true;
}

void render_frame(IDXGISwapChain* sc) {
    if (g_failed)
        return;
    watchdog::Frame watch(watchdog::kRender, "overlay: setting up");
    if (!g_ready) {
        if (!init_render(sc)) {
            g_failed = true;
            return;
        }
        g_ready = true;
    }
    if (!g_rtv && !make_rtv(sc))
        return;

    {
        // The inventory changer is always on: started once, on the first frame (a start that failed is not retried: its reason is on
        // the inventory tab). It runs every frame, menu open or not (skins, saving, hook retries).
        watchdog::stage(watchdog::kRender, "inventory changer (render thread)");
        static bool inv_started = false;
        if (!inv_started) {
            inv_started = true;
            inv::start();
        }
        inv::tick_render();
        watchdog::stage(watchdog::kRender, "world options");
        visuals::tick(); // world options: installs the rendering hooks the first time one is on
        watchdog::stage(watchdog::kRender, "unlock spectating");
        spectate::tick();   // unlock spectating and the camera options: their hooks, the first time one is on
        watchdog::stage(watchdog::kRender, "removals");
        removals::tick();   // removals: their hooks the first time, their convars
        watchdog::stage(watchdog::kRender, "csgo hud");
    }

    watchdog::stage(watchdog::kRender, "menu fonts");
    if (ui::skin::fonts_dirty()) { // the menu size changed in the settings: its fonts at the new size
        ui::skin::rebuild_fonts();
        dx11::recreate_font_texture();
    }
    watchdog::stage(watchdog::kRender, "imgui frame");
    ImGui_ImplWin32_NewFrame();
    {
        // Stretched resolutions (4:3 on a 16:9 screen): the back buffer is smaller than the window. Draw in the back buffer's pixels
        // and map the mouse (the window's pixels) onto them.
        DXGI_SWAP_CHAIN_DESC desc{};
        ImGuiIO& io = ImGui::GetIO();
        g_mouse_sx = g_mouse_sy = 1.f;
        if (SUCCEEDED(sc->GetDesc(&desc)) && desc.BufferDesc.Width > 0 && desc.BufferDesc.Height > 0 && io.DisplaySize.x > 0.f && io.DisplaySize.y > 0.f) {
            const float bw = static_cast<float>(desc.BufferDesc.Width), bh = static_cast<float>(desc.BufferDesc.Height);
            if (std::fabs(bw - io.DisplaySize.x) > 0.5f || std::fabs(bh - io.DisplaySize.y) > 0.5f) {
                g_mouse_sx = bw / io.DisplaySize.x;
                g_mouse_sy = bh / io.DisplaySize.y;
                if (io.MousePos.x > -FLT_MAX && io.MousePos.y > -FLT_MAX)
                    io.MousePos = ImVec2(io.MousePos.x * g_mouse_sx, io.MousePos.y * g_mouse_sy);
                io.DisplaySize = ImVec2(bw, bh);
            }
        }
    }
    ui::skin::remap_mouse_events(); // the mouse over a scaled menu, into the menu's layout
    ImGui::NewFrame();

    {
        // Menu open: the game's own cursor is out (its relative mouse mode off), so ImGui does not draw a second one. Closed: never
        // touch the game's cursor handling.
        ImGuiIO& io = ImGui::GetIO();
        const bool open = g_open.load();
        io.MouseDrawCursor = false;
        if (open)
            io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        else
            io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    }
    watchdog::stage(watchdog::kRender, "radio button");
    ui::radio_button::tick(); // the radio's button in CS2's main menu
    ui::chat::tick();         // the edge bug chat lines
    ui::namechanger::tick();  // the kept name and the clan tag (the setinfo hook), console commands for the main thread
    ui::autoaccept::tick();   // the auto accept's main-thread callback
    hitfx::tick();            // the edge bug sound, the hit sounds' volume put back
    if (ui::radio_button::take_click()) {
        ui::show_radio_page();
        if (!g_open.load())
            set_menu_open(true);
    }
    watchdog::stage(watchdog::kRender, "discord rich presence");
    ui::discord_tick();
    watchdog::stage(watchdog::kRender, "hud and watermark");
    // the game's own cursor out (not in relative mouse mode) while our menu is closed and the game has focus
    input::set_game_cursor(!g_open.load() && g_input_system && GetForegroundWindow() == g_hwnd && !call_get_relative(g_input_system));
    ui::draw_hud();
    watchdog::stage(watchdog::kRender, "lua paint");
    luaapi::on_paint();
    watchdog::stage(watchdog::kRender, "menu");
    if (g_open.load()) {
        bool open = true;
        if (ui::draw_menu(open))
            g_unload = true;
        if (!open)
            set_menu_open(false);
        watchdog::stage(watchdog::kRender, "lua menu");
        luaapi::on_menu(); // the scripts' imgui windows, over the menu
    }
    watchdog::stage(watchdog::kRender, "config autosave");
    cfg::autosave(GetTickCount64()); // the config in use, a second after the settings stopped changing

    watchdog::stage(watchdog::kRender, "drawing");
    ImGui::Render();
    dx11::render(ImGui::GetDrawData(), g_rtv);
}

HRESULT __stdcall hk_present(IDXGISwapChain* sc, UINT sync, UINT flags) {
    hooks::Scope scope;
    if (!hooks::unloading() && !(flags & DXGI_PRESENT_TEST))
        render_frame(sc);
    return g_present(sc, sync, flags);
}

HRESULT __stdcall hk_resize(IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    hooks::Scope scope;
    release_rtv(); // must not hold a back buffer reference across ResizeBuffers
    return g_resize(sc, count, w, h, fmt, flags);
}

// Builds a 64x64 swap chain on a hidden window purely to read the (shared) IDXGISwapChain vtable.
bool find_swapchain_functions(void*& present, void*& resize) {
    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "doliprane_cs2_dummy";
    RegisterClassExA(&wc);
    HWND wnd = CreateWindowExA(0, wc.lpszClassName, "", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!wnd) {
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
        return false;
    }

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = 64;
    sd.BufferDesc.Height = 64;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = wnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    const HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &ctx);
    if (SUCCEEDED(hr) && sc) {
        auto** vt = *reinterpret_cast<void***>(sc);
        present = vt[8];
        resize = vt[13];
    } else {
        LOGE("overlay: dummy D3D11 swap chain failed (0x%08lX)", static_cast<unsigned long>(hr));
    }
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    if (sc) sc->Release();
    DestroyWindow(wnd);
    UnregisterClassA(wc.lpszClassName, wc.hInstance);
    return present && resize;
}

} // namespace

bool menu_open() { return g_open.load(); }

void set_menu_open(bool open) {
    if (g_open.exchange(open) == open)
        return;
    input::set_menu_open(open);
    if (!g_input_system)
        return;
    if (open) {
        g_saved_relative = call_get_relative(g_input_system);
        call_set_relative(g_input_system, false); // CS2 pins the cursor in relative mode; free it for the menu
    } else {
        call_set_relative(g_input_system, g_saved_relative);
    }
}

bool unload_requested() { return g_unload.load(); }

bool init() {
    void *present = nullptr, *resize = nullptr;
    if (!find_swapchain_functions(present, resize))
        return false;
    if (!hooks::create_inline(present, reinterpret_cast<void*>(&hk_present), reinterpret_cast<void**>(&g_present)))
        return false;
    if (!hooks::create_inline(resize, reinterpret_cast<void*>(&hk_resize), reinterpret_cast<void**>(&g_resize)))
        return false;
    LOGI("overlay hooks installed (Present %p, ResizeBuffers %p)", present, resize);
    return true;
}

void begin_shutdown() {
    if (g_open.load())
        set_menu_open(false);
    if (g_hwnd && g_wndproc) {
        SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_wndproc));
        // g_wndproc stays set: a message already inside hk_wndproc still needs it to forward to the game
    }
}

void shutdown() {
    g_wndproc = nullptr;
    if (g_ready) {
        ui::media::shutdown(); // the media player's helper thread (it hands the icons its covers)
        ui::radio::shutdown(); // the stream stops, its helper threads end
        ui::discord::shutdown(); // clears the rich presence, stops its helper thread
        removals::shutdown();    // the convars as they were
        ui::icons::shutdown(); // its helper thread and textures, before the device goes
        dx11::shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        g_ready = false;
    }
    release_rtv();
    if (g_context) { g_context->Release(); g_context = nullptr; }
    if (g_device) { g_device->Release(); g_device = nullptr; }
}

} // namespace overlay
