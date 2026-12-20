#include "input.hpp"

#include <cstdio>
#include <cstring>

namespace input {
namespace {
HWND g_wnd = nullptr;
bool g_cur[256] = {};
bool g_prev[256] = {};
bool g_cap_ignore[256] = {};
bool g_cap_prev[256] = {};

struct FindCtx {
    DWORD pid;
    HWND best;
    int best_area;
};

BOOL CALLBACK enum_proc(HWND h, LPARAM lp) {
    auto* ctx = reinterpret_cast<FindCtx*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != ctx->pid || !IsWindowVisible(h) || GetWindow(h, GW_OWNER))
        return TRUE;
    RECT r{};
    GetClientRect(h, &r);
    const int area = (r.right - r.left) * (r.bottom - r.top);

    char cls[64] = {};
    GetClassNameA(h, cls, sizeof(cls));
    const bool sdl = strcmp(cls, "SDL_app") == 0;
    if (sdl || area > ctx->best_area) {
        ctx->best = h;
        ctx->best_area = sdl ? 0x7FFFFFFF : area;
    }
    return TRUE;
}
} // namespace

HWND game_window() {
    if (g_wnd && IsWindow(g_wnd))
        return g_wnd;
    FindCtx ctx{GetCurrentProcessId(), nullptr, 0};
    EnumWindows(enum_proc, reinterpret_cast<LPARAM>(&ctx));
    g_wnd = ctx.best;
    return g_wnd;
}

void set_game_window(HWND w) { g_wnd = w; }

namespace {
volatile bool g_menu_open = false;
}
void set_menu_open(bool open) { g_menu_open = open; }
bool menu_open() { return g_menu_open; }
namespace {
volatile bool g_game_cursor = false;
}
void set_game_cursor(bool free) { g_game_cursor = free; }
bool game_cursor() { return g_game_cursor; }

void update(bool menu_open) {
    memcpy(g_prev, g_cur, sizeof(g_cur));
    const bool focused = game_window() && GetForegroundWindow() == game_window();
    for (int vk = 1; vk < 255; ++vk)
        g_cur[vk] = focused && !menu_open && (GetAsyncKeyState(vk) & 0x8000) != 0;
}

bool down(int vk) { return vk > 0 && vk < 256 && g_cur[vk]; }
bool pressed(int vk) { return vk > 0 && vk < 256 && g_cur[vk] && !g_prev[vk]; }

const char* key_name(int vk) {
    static char buf[64];
    switch (vk) {
    case 0: return "none";
    case VK_LBUTTON: return "Mouse 1";
    case VK_RBUTTON: return "Mouse 2";
    case VK_MBUTTON: return "Mouse 3";
    case VK_XBUTTON1: return "Mouse 4";
    case VK_XBUTTON2: return "Mouse 5";
    case VK_SPACE: return "Space";
    case VK_SHIFT: return "Shift";
    case VK_LSHIFT: return "LShift";
    case VK_RSHIFT: return "RShift";
    case VK_CONTROL: return "Ctrl";
    case VK_LCONTROL: return "LCtrl";
    case VK_RCONTROL: return "RCtrl";
    case VK_MENU: return "Alt";
    case VK_CAPITAL: return "Caps";
    case VK_TAB: return "Tab";
    case VK_INSERT: return "Insert";
    case VK_DELETE: return "Delete";
    case VK_HOME: return "Home";
    case VK_END: return "End";
    case VK_PRIOR: return "PageUp";
    case VK_NEXT: return "PageDown";
    default: break;
    }
    const UINT scan = MapVirtualKeyA(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
    LONG lparam = static_cast<LONG>(scan << 16);
    if (vk >= VK_PRIOR && vk <= VK_DOWN)
        lparam |= 1 << 24; // extended-key bit for navigation block
    if (GetKeyNameTextA(lparam, buf, sizeof(buf)) > 0)
        return buf;
    _snprintf_s(buf, sizeof(buf), _TRUNCATE, "VK_%02X", vk);
    return buf;
}

void capture_begin() {
    for (int vk = 1; vk < 255; ++vk) {
        const bool d = (GetAsyncKeyState(vk) & 0x8000) != 0;
        g_cap_ignore[vk] = d; // keys held right now (e.g. the mouse click that started the capture) don't count
        g_cap_prev[vk] = d;
    }
}

int capture_poll() {
    for (int vk = 1; vk < 255; ++vk) {
        const bool d = (GetAsyncKeyState(vk) & 0x8000) != 0;
        if (!d)
            g_cap_ignore[vk] = false;
        const bool edge = d && !g_cap_prev[vk] && !g_cap_ignore[vk];
        g_cap_prev[vk] = d;
        if (edge)
            return vk == VK_ESCAPE ? -1 : vk;
    }
    return 0;
}

} // namespace input
