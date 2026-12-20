// Live agent-model preview for the visuals tab: celerity's model_preview (its panel, its drawing with the ESP over the model), on the
// hooks this project verified for TempleWare's earlier one (MinHook, mem::, logging).
//
// A hidden Panorama MapPlayerPreviewPanel is created in the main menu through the UI engine's own
// RunScript (hooked), with a named composition texture; the rendersystem's texture lookup
// (hooked) captures that texture the first time the game resolves it, and the tab draws it.
//
// Only contracts verified unique against the installed build are hooked (RunScript,
// CTextureManagerDx11::GetResourceView). As in celerity, the ESP drawn over the model is laid out
// by fixed proportions of the picture (no bones are read); the panel renders only while the tab
// shows it (ready / pause scripts, asserted again every 60 scripts the game runs).
#include "preview.hpp"

#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../esp/esp.hpp"

#include <Windows.h>
#include <d3d11.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string_view>
#include <vector>

namespace preview {
namespace {

using RunScriptFn = void(__fastcall*)(void*, void*, const char*, const char*, std::uint64_t, bool);
using GetResourceViewFn = ID3D11ShaderResourceView*(__fastcall*)(void*, void*, std::int8_t, bool, const char*);

constexpr char kTextureMarker[] = "doliprane_model_preview";

// celerity's panel: its agent with an SSG 08, the AWP look-at animation played again every 8 s, the opacity flipped twice a second so
// panorama keeps drawing it; whether it renders at all is switched by the ready / pause scripts below.
constexpr char kCreateScript[] = R"JS((function () {
var root = $.GetContextPanel();
while (root && root.GetParent()) root = root.GetParent();
if (!root) return;
var old = root.FindChildTraverse('DolipraneModelPreviewRoot');
if (old) { try { old.DeleteAsync(0.0); } catch (e) {} }
var host = $.CreatePanel('Panel', root, 'DolipraneModelPreviewRoot', {
    hittest: false,
    style: 'width: 1024px; height: 1024px; opacity: 0.01; brightness: 0.0; wash-color: #00000000; position: 0px 0px 0px; z-index: -99999;'
});
if (!host) return;
var sequence = 't_main_menu_rifle_awp_lookat';
var panel = $.CreatePanel('MapPlayerPreviewPanel', host, 'DolipraneModelPreview', {
    map: 'ui/buy_menu', camera: 'cam_loadoutmenu_ct',
    'require-composition-layer': true,
    'composition-layer-texture-name': 'doliprane_model_preview',
    playermodel: 'agents/models/tm_professional/tm_professional_varj.vmdl',
    playername: 'vanity_character', animgraphcharactermode: 'main-menu',
    pose_sequence: sequence, player: true, mouse_rotate: true,
    sync_spawn_addons: true, 'transparent-background': true,
    'pin-fov': 'vertical', csm_split_plane0_distance_override: '120.0', hittest: false,
    style: 'width: 100%; height: 100%;'
});
if (!panel) return;
try {
    if (panel.EquipPlayerWithItem && typeof BigInt === 'function')
        panel.EquipPlayerWithItem(BigInt('0xF000000000000000') | BigInt(40));
} catch (e) {}
var replay = function () {
    try {
        if (!panel || (panel.IsValid && !panel.IsValid())) return;
        if (panel.PlaySequence) panel.PlaySequence(sequence);
        $.Schedule(8.0, replay);
    } catch (e) {}
};
var keepAliveFlip = false;
var keepAlive = function () {
    try {
        if (!panel || (panel.IsValid && !panel.IsValid())) return;
        keepAliveFlip = !keepAliveFlip;
        panel.style.opacity = keepAliveFlip ? '1.0' : '0.999';
        $.Schedule(0.5, keepAlive);
    } catch (e) {}
};
$.Schedule(0.20, replay);
$.Schedule(0.5, keepAlive);
})();)JS";

constexpr char kReadyScript[] = R"JS((function () {
var root = $.GetContextPanel();
while (root && root.GetParent()) root = root.GetParent();
var p = root ? root.FindChildTraverse('DolipraneModelPreview') : null;
if (p && p.SetReadyForDisplay) p.SetReadyForDisplay(true);
})();)JS";

constexpr char kKickScript[] = R"JS((function () {
var root = $.GetContextPanel();
while (root && root.GetParent()) root = root.GetParent();
var p = root ? root.FindChildTraverse('DolipraneModelPreview') : null;
if (!p) return;
if (p.SetReadyForDisplay) p.SetReadyForDisplay(true);
if (p.PlaySequence) p.PlaySequence('t_main_menu_rifle_awp_lookat');
})();)JS";

constexpr char kPauseScript[] = R"JS((function () {
var root = $.GetContextPanel();
while (root && root.GetParent()) root = root.GetParent();
var p = root ? root.FindChildTraverse('DolipraneModelPreview') : null;
if (p && p.SetReadyForDisplay) p.SetReadyForDisplay(false);
})();)JS";

constexpr char kCleanupScript[] = R"JS((function () {
var root = $.GetContextPanel();
while (root && root.GetParent()) root = root.GetParent();
if (!root) return;
var panel = root.FindChildTraverse('DolipraneModelPreviewRoot');
if (panel) panel.DeleteAsync(0.0);
})();)JS";

// This project's RunPanoramaScript pattern (also used by the inventory changer).
constexpr char kRunScriptPattern[] = "4C 89 4C 24 ? 4C 89 44 24 ? 48 89 54 24 ? 55 53 56 57 41 54 41 56";

constexpr unsigned char kResourceViewPrologue[] = {
    0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7C, 0x24, 0x20,
    0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48,
    0x8D, 0x6C, 0x24, 0xE0, 0x48, 0x81, 0xEC, 0x20, 0x01, 0x00, 0x00, 0x33, 0xFF, 0x4D, 0x0F,
    0xBE, 0xF8, 0x89, 0x7D, 0x50, 0x45, 0x0F, 0xB6, 0xE1, 0x4C, 0x8B, 0x2D,
};

RunScriptFn g_run_script_original = nullptr;
GetResourceViewFn g_resource_view_original = nullptr;
bool g_hooked_run = false, g_hooked_tex = false;

std::atomic<Status> g_status{Status::Unavailable};
std::atomic_bool g_cleanup_complete{true};
std::mutex g_state_mutex;
bool g_creation_requested = false, g_cleanup_requested = false, g_panel_submitted = false;
ULONGLONG g_last_submission = 0;
std::mutex g_texture_mutex;
ID3D11ShaderResourceView* g_texture = nullptr;
std::vector<ID3D11ShaderResourceView*> g_retired;
std::atomic<ULONGLONG> g_last_draw{0};
int g_ready = -1;       // what the panel was last told (-1 nothing yet); RunScript's thread only
int g_assert_count = 0;

bool resolve_resource_view(const mem::Module& m, uintptr_t& out) {
    // The prologue above, then within 0x600 bytes a rip-relative reference to the
    // "CTextureManagerDx11::GetResourceView" diagnostic string (but not the mip variant).
    if (m.base == 0 || m.size == 0)
        return false;
    const size_t n = sizeof(kResourceViewPrologue);
    int found = 0;
    uintptr_t hit = 0;
    for (size_t off = 0; off + n < m.size; ++off) {
        uint8_t buf[sizeof(kResourceViewPrologue)];
        if (!mem::read_raw(m.base + off, buf, sizeof(buf)))
            break;
        if (std::memcmp(buf, kResourceViewPrologue, n) != 0)
            continue;
        // The first diagnostic message it references that names the texture manager decides (on 1.41.9.1 they are 179 / 190
        // characters long and end in a newline: read up to 512, newlines allowed). The window reaches into the mip-level variant
        // that follows, so only the first such message counts.
        bool names_whole = false;
        const size_t span = off + 0x600 < m.size ? 0x600 : m.size - off;
        for (size_t k = 0; k + 4 <= span; ++k) {
            int32_t disp = 0;
            if (!mem::read_raw(m.base + off + k, &disp, sizeof(disp)))
                break;
            const uintptr_t tgt = m.base + off + k + 4 + static_cast<intptr_t>(disp);
            if (!m.contains(tgt))
                continue;
            char s[512];
            size_t len = 0;
            bool text = true;
            for (; len + 1 < sizeof(s); ++len) {
                char c = 0;
                if (!mem::read_raw(tgt + len, &c, 1)) {
                    text = false;
                    break;
                }
                if (c == 0)
                    break;
                const unsigned char u = static_cast<unsigned char>(c);
                if ((u < 0x20 && c != '\n' && c != '\t') || u > 0x7E) {
                    text = false;
                    break;
                }
                s[len] = c;
            }
            if (!text || len < 8)
                continue;
            s[len] = 0;
            const std::string_view v(s, len);
            if (v.find("CTextureManagerDx11::") == std::string_view::npos)
                continue;
            names_whole = v.find("CTextureManagerDx11::GetResourceView") != std::string_view::npos &&
                          v.find("GetResourceViewForMipLevel") == std::string_view::npos;
            break;
        }
        if (names_whole) {
            hit = m.base + off;
            ++found;
        }
    }
    if (found != 1) {
        LOGW("preview: GetResourceView prologue matched %d functions (need exactly 1)", found);
        return false;
    }
    out = hit;
    return true;
}

bool binding_is_preview(void* binding) {
    bool match = false;
    __try {
        if (binding) {
            const char* const* holder = *reinterpret_cast<const char* const**>(reinterpret_cast<uintptr_t>(binding) + 0x08);
            if (holder && *holder && std::strstr(*holder, kTextureMarker))
                match = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        match = false;
    }
    return match;
}

bool valid_preview_texture(ID3D11ShaderResourceView* view) {
    if (!view)
        return false;
    __try {
        D3D11_SHADER_RESOURCE_VIEW_DESC d{};
        view->GetDesc(&d);
        if (d.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
            return false;
        ID3D11Resource* res = nullptr;
        view->GetResource(&res);
        if (!res)
            return false;
        ID3D11Texture2D* tex = nullptr;
        const HRESULT hr = res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex));
        res->Release();
        if (FAILED(hr) || !tex)
            return false;
        D3D11_TEXTURE2D_DESC td{};
        tex->GetDesc(&td);
        tex->Release();
        return td.Width >= 128 && td.Height >= 128;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void __fastcall hk_run_script(void* engine, void* panel, const char* script, const char* name, std::uint64_t pos, bool flag) {
    hooks::Scope scope;
    if (g_run_script_original)
        g_run_script_original(engine, panel, script, name, pos, flag);
    if (hooks::unloading() || !engine || !panel)
        return;
    bool cleanup = false, create = false;
    {
        std::lock_guard<std::mutex> l(g_state_mutex);
        if (g_cleanup_requested) {
            g_cleanup_requested = false;
            cleanup = g_panel_submitted;
            g_panel_submitted = false;
            g_creation_requested = false;
        } else if (g_creation_requested) {
            g_creation_requested = false;
            create = !g_panel_submitted || GetTickCount64() - g_last_submission >= 5000;
            if (create) {
                g_panel_submitted = true;
                g_last_submission = GetTickCount64();
            }
        }
    }
    if (cleanup) {
        g_run_script_original(engine, panel, kCleanupScript, "DolipraneModelPreviewCleanup", 0, true);
        g_cleanup_complete.store(true, std::memory_order_release);
        return;
    }
    if (create) {
        g_run_script_original(engine, panel, kCreateScript, "DolipraneModelPreview", 0, true);
        g_status.store(Status::AwaitingTexture, std::memory_order_release);
        g_ready = -1;
    }
    bool submitted;
    {
        std::lock_guard<std::mutex> l(g_state_mutex);
        submitted = g_panel_submitted;
    }
    if (!submitted)
        return;
    // celerity's: rendering only while it is looked at (the visuals tab drew it in the last half second), the animation restarted then
    const int want = GetTickCount64() - g_last_draw.load(std::memory_order_acquire) < 500 ? 1 : 0;
    if (want != g_ready) {
        g_ready = want;
        g_run_script_original(engine, panel, want ? kKickScript : kPauseScript, "DolipraneModelPreviewState", 0, true);
    } else if (++g_assert_count % 60 == 0) {
        g_run_script_original(engine, panel, want ? kReadyScript : kPauseScript, "DolipraneModelPreviewState", 0, true);
    }
}

ID3D11ShaderResourceView* __fastcall hk_get_resource_view(void* mgr, void* binding, std::int8_t dim, bool srgb, const char* param) {
    hooks::Scope scope;
    ID3D11ShaderResourceView* result = g_resource_view_original ? g_resource_view_original(mgr, binding, dim, srgb, param) : nullptr;
    if (hooks::unloading() || srgb || !result)
        return result;
    if (!binding_is_preview(binding) || !valid_preview_texture(result))
        return result;
    {
        std::lock_guard<std::mutex> l(g_texture_mutex);
        if (g_texture != result) {
            const auto it = std::find(g_retired.begin(), g_retired.end(), result);
            if (it != g_retired.end())
                g_retired.erase(it);
            else
                result->AddRef();
            if (g_texture && std::find(g_retired.begin(), g_retired.end(), g_texture) == g_retired.end())
                g_retired.push_back(g_texture);
            g_texture = result;
            g_status.store(Status::Ready, std::memory_order_release);
            LOGI("preview: live agent texture captured");
        }
    }
    return result;
}

void request_creation() {
    const Status cur = g_status.load(std::memory_order_acquire);
    if (cur != Status::AwaitingPanorama && cur != Status::AwaitingTexture)
        return;
    std::lock_guard<std::mutex> l(g_state_mutex);
    if (!g_panel_submitted || GetTickCount64() - g_last_submission >= 5000)
        g_creation_requested = true;
}

} // namespace

bool init() {
    g_status.store(Status::Unavailable, std::memory_order_release);
    g_cleanup_complete.store(true, std::memory_order_release);
    mem::Module panorama, rs;
    if (!mem::wait_module("panorama.dll", panorama, 30000) || !mem::wait_module("rendersystemdx11.dll", rs, 30000)) {
        LOGW("preview: panorama.dll or rendersystemdx11.dll not loaded");
        return false;
    }
    size_t run_count = 0;
    const uintptr_t run = mem::find_pattern(panorama, kRunScriptPattern, &run_count);
    if (!run || run_count != 1) {
        LOGW("preview: RunScript matched %zu functions (need exactly 1)", run_count);
        return false;
    }
    uintptr_t tex = 0;
    if (!resolve_resource_view(rs, tex))
        return false;
    if (!hooks::create_inline(reinterpret_cast<void*>(run), reinterpret_cast<void*>(&hk_run_script),
                              reinterpret_cast<void**>(&g_run_script_original)) ||
        !hooks::create_inline(reinterpret_cast<void*>(tex), reinterpret_cast<void*>(&hk_get_resource_view),
                              reinterpret_cast<void**>(&g_resource_view_original))) {
        LOGW("preview: hooking RunScript / GetResourceView failed");
        return false;
    }
    g_hooked_run = g_hooked_tex = true;
    g_status.store(Status::AwaitingPanorama, std::memory_order_release);
    LOGI("preview: hooks installed (RunScript + texture lookup)");
    return true;
}

void shutdown() {
    // Ask for the panel's removal on the next RunScript call (hooks still in: global shutdown
    // removes them after this returns), then drop our texture references.
    {
        std::lock_guard<std::mutex> l(g_state_mutex);
        g_creation_requested = false;
        if (g_panel_submitted) {
            g_cleanup_complete.store(false, std::memory_order_release);
            g_cleanup_requested = true;
        }
    }
    const ULONGLONG deadline = GetTickCount64() + 800;
    while (!g_cleanup_complete.load(std::memory_order_acquire) && GetTickCount64() < deadline)
        Sleep(10);
    std::lock_guard<std::mutex> l(g_texture_mutex);
    if (g_texture) {
        g_texture->Release();
        g_texture = nullptr;
    }
    for (ID3D11ShaderResourceView* t : g_retired)
        t->Release();
    g_retired.clear();
    g_status.store(Status::Unavailable, std::memory_order_release);
}

Status status() { return g_status.load(std::memory_order_acquire); }

const char* status_text() {
    switch (status()) {
    case Status::AwaitingPanorama: return "Waiting for an active Panorama context";
    case Status::AwaitingTexture: return "Loading preview composition";
    case Status::Ready: return "Live Panorama preview";
    default: break;
    }
    return "Preview unavailable for this game build";
}

void draw(const ImVec2& min, const ImVec2& max, const cfg::EspPlayers& esp_cfg, bool enemy) {
    if (g_hooked_run && g_hooked_tex)
        request_creation();
    g_last_draw.store(GetTickCount64(), std::memory_order_release);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float w = max.x - min.x, h = max.y - min.y;
    if (w < 40.f || h < 40.f)
        return;
    // celerity's look: a rounded dark panel, the square picture in it, the ESP over the model
    dl->AddRectFilled(min, max, IM_COL32(14, 14, 18, 200), 8.f);
    dl->AddRect(min, max, IM_COL32(40, 40, 50, 180), 8.f);
    ID3D11ShaderResourceView* tex = nullptr;
    {
        std::lock_guard<std::mutex> l(g_texture_mutex);
        tex = g_texture;
    }
    if (!tex) {
        esp::preview_message(dl, min.x, min.y, max.x, max.y, status() == Status::Unavailable ? "preview unavailable" : "loading preview...");
        return;
    }
    dl->PushClipRect(min, max, true);
    const float side = std::min(w, h) * 0.95f;
    const ImVec2 img(min.x + (w - side) * 0.5f, min.y + (h - side) * 0.5f);
    dl->AddImage(reinterpret_cast<ImTextureID>(tex), img, ImVec2(img.x + side, img.y + side));
    esp::draw_preview(dl, img.x, img.y, side, esp_cfg, enemy);
    dl->PopClipRect();
}

} // namespace preview
