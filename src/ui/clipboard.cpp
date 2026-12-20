#include "clipboard.hpp"

#include "../input.hpp"

#include <imgui.h>

#include <Windows.h>

namespace ui::clipboard {
namespace {

bool open() {
    const HWND owner = input::game_window(); // null outside the game (the tests): the clipboard still opens
    for (int attempt = 0; attempt < 8; ++attempt) {
        if (OpenClipboard(owner))
            return true;
        Sleep(4);
    }
    return false;
}

std::string g_imgui_text; // what ImGui's getter hands out (it keeps the pointer until the next call)

const char* imgui_get(void*) {
    g_imgui_text = get_text();
    return g_imgui_text.c_str();
}

void imgui_set(void*, const char* text) { set_text(text ? text : ""); }

} // namespace

bool set_text(const std::string& utf8) {
    const int wide = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (wide <= 0)
        return false;
    const HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(wide) * sizeof(wchar_t));
    if (!mem)
        return false;
    auto* dst = static_cast<wchar_t*>(GlobalLock(mem));
    if (!dst) {
        GlobalFree(mem);
        return false;
    }
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, dst, wide);
    GlobalUnlock(mem);
    if (!open()) {
        GlobalFree(mem);
        return false;
    }
    EmptyClipboard();
    const bool ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
    CloseClipboard();
    if (!ok)
        GlobalFree(mem); // on success the clipboard owns it
    return ok;
}

std::string get_text() {
    if (!open())
        return {};
    std::string out;
    if (const HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* src = static_cast<const wchar_t*>(GlobalLock(h))) {
            const int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, nullptr, 0, nullptr, nullptr);
            if (n > 1) {
                out.resize(static_cast<size_t>(n));
                WideCharToMultiByte(CP_UTF8, 0, src, -1, out.data(), n, nullptr, nullptr);
                out.resize(static_cast<size_t>(n - 1)); // the terminator
            }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}

void install_for_imgui() {
    ImGuiIO& io = ImGui::GetIO();
    io.GetClipboardTextFn = &imgui_get;
    io.SetClipboardTextFn = &imgui_set;
    io.ClipboardUserData = nullptr;
}

} // namespace ui::clipboard
