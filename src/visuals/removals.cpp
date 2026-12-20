#include "removals.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/cvars.hpp"
#include "../sdk/game.hpp"
#include "../sdk/offsets.hpp"
#include "../sdk/schema.hpp"

#include <Windows.h>

#include <algorithm>
#include <cmath>

namespace removals {
namespace {

// ---- hooks ---------------------------------------------------------------------------------------------------------------------------
constexpr const char* kCrosshairSig = "48 89 5C 24 ? 57 48 83 EC ? 48 8B D9 E8 ? ? ? ? 48 85 C0";
constexpr const char* kScopeSig = "48 8B C4 53 57 48 83 EC ? 48 8B FA";
constexpr const char* kLegsSig = "4C 8B DC 55 53 56 57 41 56"; // 1.41.9.1: push r14 (was r15)
constexpr const char* kDecalsSig = "44 88 4C 24 ? 55 53 41 54";
// CalcViewModel (cspatterns.dev CALCVIEWMODEL_PATTERN, the reference's): (pawn, float offsets[3], float* fov). It reads the convars for
// your own pawn (the networked m_flViewmodelOffset* for a player you watch), then clamps x to -2 ... 2.5, y and z to -2 ... 2, the fov
// to 60 ... 68 (checked on 1.41.9.0).
constexpr const char* kViewmodelSig = "40 55 53 56 41 56 41 57 48 8B EC";

using CrosshairFn = bool(__fastcall*)(uintptr_t);
using ScopeFn = void(__fastcall*)(uintptr_t, uintptr_t);
using LegsFn = uintptr_t(__fastcall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
using DecalsFn = uintptr_t(__fastcall*)(uintptr_t, uintptr_t, bool, bool);

CrosshairFn g_crosshair = nullptr;
ScopeFn g_scope = nullptr;
LegsFn g_legs = nullptr;
DecalsFn g_decals = nullptr;
using ViewmodelFn = void(__fastcall*)(uintptr_t, float*, float*);
ViewmodelFn g_viewmodel = nullptr;
// celerity's removals: the smoke volumes, your own overhead info, the sky's exposure (its fog)
constexpr const char* kSmokeSig = "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 41 56 41 57 48 83 EC ? 48 8B 9C 24 ? ? ? ? 4D 8B F8";
constexpr const char* kOverheadSig = "40 53 48 83 EC ? 48 8B D9 83 FA ? 75";
constexpr const char* kPrepareMaterialSig = "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 48 8B 59 20"; // materialsystem2.dll
using SmokeFn = void*(__fastcall*)(void*, void*, int, int, void*, void*, void*, void*, void*, void*);
using OverheadFn = bool(__fastcall*)(uintptr_t, uint32_t);
using PrepareMaterialFn = float(__fastcall*)(uintptr_t, void*, float);
SmokeFn g_smoke = nullptr;
OverheadFn g_overhead = nullptr;
PrepareMaterialFn g_prepare_material = nullptr;

// Your own pawn alive, not scoped, a sniper rifle out (its weapon data's m_WeaponType 5).
bool sniper_unscoped() {
    const uintptr_t es = ents::entity_system();
    const ents::Local loc = es ? ents::find_local(es) : ents::Local{};
    if (!loc.pawn || mem::read_or<int>(loc.pawn + off::C_BaseEntity_m_iHealth, 0) <= 0 || mem::read_or<uint8_t>(loc.pawn + off::C_CSPlayerPawn_m_bIsScoped) != 0)
        return false;
    static const int type_off = schema::find_offset("CCSWeaponBaseVData", "m_WeaponType");
    const uintptr_t ws = mem::read_or<uintptr_t>(loc.pawn + off::C_BasePlayerPawn_m_pWeaponServices);
    if (type_off < 0 || ws < 0x10000)
        return false;
    const uintptr_t weapon = ents::entity_from_handle(es, mem::read_or<uint32_t>(ws + off::CPlayer_WeaponServices_m_hActiveWeapon));
    const uintptr_t vdata = weapon ? mem::read_or<uintptr_t>(weapon + off::C_BaseEntity_m_nSubclassID + 8) : 0;
    return vdata >= 0x10000 && mem::read_or<int>(vdata + static_cast<uintptr_t>(type_off), -1) == 5;
}

// The game's "draw the crosshair" decision (cspatterns.dev DRAWCROSSHAIR_PATTERN): no crosshair at all for the removal, the game's
// own crosshair with a sniper rifle unscoped for force crosshair.
bool __fastcall hk_crosshair(uintptr_t a1) {
    hooks::Scope scope;
    if (!hooks::unloading()) {
        const auto& S = cfg::get();
        if (S.rem_crosshair)
            return false;
        if (S.force_crosshair && sniper_unscoped())
            return true;
    }
    return g_crosshair(a1);
}

void __fastcall hk_scope(uintptr_t a1, uintptr_t a2) {
    hooks::Scope scope;
    g_scope(a1, a2);
    if (!hooks::unloading() && cfg::get().rem_scope && a2) {
        const uint8_t off = 0;
        mem::write_raw(a2 + 4, &off, 1); // the scope overlay's "draw" flag (the reference's removal)
    }
}

uintptr_t __fastcall hk_legs(uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4, uintptr_t a5) {
    hooks::Scope scope;
    if (!hooks::unloading() && cfg::get().rem_legs)
        return 0;
    return g_legs(a1, a2, a3, a4, a5);
}

uintptr_t __fastcall hk_decals(uintptr_t ctx, uintptr_t view, bool a, bool b) {
    hooks::Scope scope;
    if (!hooks::unloading() && cfg::get().rem_decals)
        return 0;
    return g_decals(ctx, view, a, b);
}

void* __fastcall hk_smoke(void* a1, void* a2, int a3, int a4, void* a5, void* a6, void* a7, void* a8, void* a9, void* a10) {
    hooks::Scope scope;
    if (!hooks::unloading() && cfg::get().rem_smoke)
        return nullptr;
    return g_smoke(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10);
}

bool __fastcall hk_overhead(uintptr_t pawn, uint32_t slot) {
    hooks::Scope scope;
    if (!hooks::unloading() && cfg::get().rem_overhead && pawn && pawn == game::local_pawn(0))
        return false;
    return g_overhead(pawn, slot);
}

constexpr uint32_t fnv1a32(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; ++s)
        h = (h ^ static_cast<uint8_t>(*s)) * 16777619u;
    return h;
}
constexpr uint32_t kBrightnessBias = fnv1a32("g_flBrightnessExposureBias"), kRenderOnlyBias = fnv1a32("g_flRenderOnlyExposureBias");

// The material's parameters (+0x18 count, +0x20 array of 0x40-byte entries: value at +0, name at +0x28): the two exposure biases
// set to -6, celerity's sky fog removal.
void sky_fog_guarded(uintptr_t material) {
    __try {
        const uintptr_t params = *reinterpret_cast<const uintptr_t*>(material + 0x20);
        if (params < 0x10000)
            return;
        const uint32_t count = std::min(*reinterpret_cast<const uint32_t*>(material + 0x18), 512u);
        for (uint32_t i = 0; i < count; ++i) {
            const uintptr_t p = params + static_cast<uintptr_t>(i) * 0x40;
            const char* name = *reinterpret_cast<const char* const*>(p + 0x28);
            if (reinterpret_cast<uintptr_t>(name) < 0x10000)
                continue;
            const uint32_t h = fnv1a32(name);
            if (h == kBrightnessBias || h == kRenderOnlyBias)
                *reinterpret_cast<float*>(p) = -6.f;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

float __fastcall hk_prepare_material(uintptr_t material, void* a2, float a3) {
    hooks::Scope scope;
    if (!hooks::unloading() && cfg::get().rem_skyfog && material)
        sky_fog_guarded(material);
    return g_prepare_material(material, a2, a3);
}

// After the game's clamp: your own pawn's viewmodel gets the menu's offsets (-10 ... 10) and fov (40 ... 130).
void __fastcall hk_viewmodel(uintptr_t pawn, float* offsets, float* fov) {
    hooks::Scope scope;
    g_viewmodel(pawn, offsets, fov);
    const auto& S = cfg::get();
    if (hooks::unloading() || !S.cam_vm || !pawn || pawn != game::local_pawn(0))
        return;
    if (offsets) {
        offsets[0] = std::clamp(S.cam_vm_x, -10.f, 10.f);
        offsets[1] = std::clamp(S.cam_vm_y, -10.f, 10.f);
        offsets[2] = std::clamp(S.cam_vm_z, -10.f, 10.f);
    }
    if (fov)
        *fov = std::clamp(S.cam_vm_fov, 40.f, 130.f);
}

struct Hook {
    const char* name;
    const char* sig;
    void* detour;
    void** original;
    const char* module = "client.dll";
    bool tried = false;
};
Hook g_hooks[] = {
    {"crosshair", kCrosshairSig, reinterpret_cast<void*>(&hk_crosshair), reinterpret_cast<void**>(&g_crosshair)},
    {"scope", kScopeSig, reinterpret_cast<void*>(&hk_scope), reinterpret_cast<void**>(&g_scope)},
    {"legs", kLegsSig, reinterpret_cast<void*>(&hk_legs), reinterpret_cast<void**>(&g_legs)},
    {"decals", kDecalsSig, reinterpret_cast<void*>(&hk_decals), reinterpret_cast<void**>(&g_decals)},
    {"viewmodel", kViewmodelSig, reinterpret_cast<void*>(&hk_viewmodel), reinterpret_cast<void**>(&g_viewmodel)},
    {"smoke", kSmokeSig, reinterpret_cast<void*>(&hk_smoke), reinterpret_cast<void**>(&g_smoke)},
    {"overhead", kOverheadSig, reinterpret_cast<void*>(&hk_overhead), reinterpret_cast<void**>(&g_overhead)},
    {"sky fog", kPrepareMaterialSig, reinterpret_cast<void*>(&hk_prepare_material), reinterpret_cast<void**>(&g_prepare_material), "materialsystem2.dll"},
};

void install(Hook& h) {
    if (h.tried)
        return;
    h.tried = true;
    mem::Module client;
    size_t n = 0;
    const uintptr_t at = mem::get_module(h.module, client) ? mem::find_pattern(client, h.sig, &n) : 0;
    if (n != 1 || !at) {
        LOGW("removals: %s - the function was not found (%zu matches): that removal does nothing", h.name, n);
        return;
    }
    if (hooks::create_inline(reinterpret_cast<void*>(at), h.detour, h.original))
        LOGI("removals: %s hooked (%s+0x%llX)", h.name, h.module, static_cast<unsigned long long>(at - client.base));
    else
        LOGW("removals: %s - hooking failed", h.name);
}

// ---- convars ------------------------------------------------------------------------------------------------------------------------
// A bool convar held at `on` while the option is on, and put back to what it was when the option goes off (or on unload).
struct BoolVar {
    const char* name;
    bool on;
    bool applied = false;
    bool saved = false;
};
BoolVar g_bools[] = {{"r_draw3dskybox", false}, {"r_csgo_postprocess_enable", false}, {"r_drawparticles", false}, {"cl_draw_only_deathnotices", true},
                     {"r_drawviewmodel", false}, {"mat_fullbright", true}};
constexpr int kBoolCount = static_cast<int>(sizeof(g_bools) / sizeof(g_bools[0]));

bool wants(int i) {
    const auto& S = cfg::get();
    switch (i) {
    case 0: return S.rem_3dsky;
    case 1: return S.rem_postprocess;
    case 2: return S.rem_particles;
    case 3: return S.rem_hud;
    case 5: return S.rem_shadows; // celerity's "shadows": full bright
    default: return S.rem_viewmodel || S.thirdperson.live; // third person: the arms would float in front of the camera
    }
}

// The viewmodel offsets: the game's own limits, the values found before the first change (put back when switched off).
struct FloatVar {
    const char* name;
    float lo, hi;
    float saved = 0.f;
    bool have_saved = false;
};
FloatVar g_offsets[] = {{"viewmodel_offset_x", -2.f, 2.5f}, {"viewmodel_offset_y", -2.f, 2.f}, {"viewmodel_offset_z", -2.f, 2.f}};
bool g_offsets_applied = false;

void update_convars() {
    for (int i = 0; i < kBoolCount; ++i) {
        BoolVar& v = g_bools[i];
        const bool want = wants(i);
        if (!want && !v.applied)
            continue;
        if (want) {
            if (!v.applied) {
                v.saved = cvars::get_bool(v.name, !v.on);
                v.applied = true;
            }
            cvars::set_bool(v.name, v.on); // again and again: the game or the server can put it back
        } else {
            cvars::set_bool(v.name, v.saved);
            v.applied = false;
        }
    }
    const auto& S = cfg::get();
    const float want[3] = {S.cam_vm_x, S.cam_vm_y, S.cam_vm_z};
    if (S.cam_vm) {
        for (int i = 0; i < 3; ++i) {
            FloatVar& f = g_offsets[i];
            if (!f.have_saved) {
                f.saved = cvars::get_float(f.name, 0.f);
                f.have_saved = true;
            }
            cvars::set_float(f.name, std::clamp(want[i], f.lo, f.hi));
        }
        g_offsets_applied = true;
    } else if (g_offsets_applied) {
        for (FloatVar& f : g_offsets)
            if (f.have_saved)
                cvars::set_float(f.name, f.saved);
        g_offsets_applied = false;
    }
}

// ---- flash (celerity's): every frame your pawn's flash state is cleared; what it was is put back when the option goes off --------------
struct FlashBackup {
    bool active = false;
    float bang_time = 0.f, screenshot_alpha = 0.f, overlay_alpha = 0.f, max_alpha = 0.f, duration = 0.f;
    bool build_up = false, dsp_cleared = false, screenshot_grabbed = false;
} g_flash;
uintptr_t g_flash_pawn = 0;

void flash_tick(bool on) {
    const uintptr_t pawn = game::local_pawn(0);
    if (!pawn) {
        g_flash = FlashBackup{};
        return;
    }
    const auto f = [&](int o) { return pawn + static_cast<uintptr_t>(o); };
    if (!on) {
        if (g_flash.active && pawn == g_flash_pawn) {
            mem::write_raw(f(off::C_CSPlayerPawnBase_m_flFlashBangTime), &g_flash.bang_time, 4);
            mem::write_raw(f(off::C_CSPlayerPawnBase_m_flFlashScreenshotAlpha), &g_flash.screenshot_alpha, 4);
            mem::write_raw(f(off::C_CSPlayerPawnBase_m_flFlashOverlayAlpha), &g_flash.overlay_alpha, 4);
            mem::write_raw(f(off::C_CSPlayerPawnBase_m_flFlashMaxAlpha), &g_flash.max_alpha, 4);
            mem::write_raw(f(off::C_CSPlayerPawnBase_m_flFlashDuration), &g_flash.duration, 4);
            mem::write_raw(f(off::C_CSPlayerPawnBase_m_bFlashBuildUp), &g_flash.build_up, 1);
            mem::write_raw(f(off::C_CSPlayerPawnBase_m_bFlashDspHasBeenCleared), &g_flash.dsp_cleared, 1);
            mem::write_raw(f(off::C_CSPlayerPawnBase_m_bFlashScreenshotHasBeenGrabbed), &g_flash.screenshot_grabbed, 1);
        }
        g_flash.active = false;
        return;
    }
    const float bang = mem::read_or<float>(f(off::C_CSPlayerPawnBase_m_flFlashBangTime));
    const float shot = mem::read_or<float>(f(off::C_CSPlayerPawnBase_m_flFlashScreenshotAlpha));
    const float over = mem::read_or<float>(f(off::C_CSPlayerPawnBase_m_flFlashOverlayAlpha));
    const float maxa = mem::read_or<float>(f(off::C_CSPlayerPawnBase_m_flFlashMaxAlpha));
    const float dur = mem::read_or<float>(f(off::C_CSPlayerPawnBase_m_flFlashDuration));
    if (bang > 0.f || shot > 0.f || over > 0.f || maxa > 0.f || dur > 0.f) {
        g_flash.active = true;
        g_flash_pawn = pawn;
        g_flash.bang_time = bang;
        g_flash.screenshot_alpha = shot;
        g_flash.overlay_alpha = over;
        g_flash.max_alpha = maxa > 0.f ? maxa : 255.f;
        g_flash.duration = dur;
        g_flash.build_up = mem::read_or<uint8_t>(f(off::C_CSPlayerPawnBase_m_bFlashBuildUp)) != 0;
        g_flash.dsp_cleared = mem::read_or<uint8_t>(f(off::C_CSPlayerPawnBase_m_bFlashDspHasBeenCleared)) != 0;
        g_flash.screenshot_grabbed = mem::read_or<uint8_t>(f(off::C_CSPlayerPawnBase_m_bFlashScreenshotHasBeenGrabbed)) != 0;
    }
    const float zero = 0.f;
    const bool yes = true, no = false;
    for (int o : {off::C_CSPlayerPawnBase_m_flFlashBangTime, off::C_CSPlayerPawnBase_m_flFlashScreenshotAlpha, off::C_CSPlayerPawnBase_m_flFlashOverlayAlpha,
                  off::C_CSPlayerPawnBase_m_flFlashMaxAlpha, off::C_CSPlayerPawnBase_m_flFlashDuration})
        mem::write_raw(f(o), &zero, 4);
    mem::write_raw(f(off::C_CSPlayerPawnBase_m_bFlashBuildUp), &no, 1);
    mem::write_raw(f(off::C_CSPlayerPawnBase_m_bFlashDspHasBeenCleared), &yes, 1);
    mem::write_raw(f(off::C_CSPlayerPawnBase_m_bFlashScreenshotHasBeenGrabbed), &yes, 1);
}

constexpr uintptr_t kViewFov = 0x498, kViewModelFov = 0x49C, kViewOrigin = 0x4A0, kViewAngles = 0x4B8; // CViewSetup (the reference's offsets)
constexpr uintptr_t kViewAspect = 0x4D4, kViewFlags = 0x551; // celerity's: the aspect ratio and the flags byte (bit 1: use it)
bool g_aspect_set = false;

bool plausible(const sdk::Vec3& v) { return v.finite() && std::fabs(v.x) < 65536.f && std::fabs(v.y) < 65536.f && std::fabs(v.z) < 65536.f; }

// The camera's forward direction from its angles (degrees).
sdk::Vec3 forward(const sdk::Vec3& ang) {
    const float sp = std::sin(ang.x * sdk::kDeg2Rad), cp = std::cos(ang.x * sdk::kDeg2Rad);
    const float sy = std::sin(ang.y * sdk::kDeg2Rad), cy = std::cos(ang.y * sdk::kDeg2Rad);
    return {cp * cy, cp * sy, -sp};
}

// Third person (the reference's): the camera `distance` behind the eyes, along the view. A box `hull` wide is swept from the eyes to
// there and the camera stops where it hits, so it never sits inside or behind a wall. Without the trace it stays in the eyes.
void third_person(uintptr_t view_setup, uintptr_t pawn) {
    const auto& S = cfg::get();
    const uintptr_t ms = mem::read_or<uintptr_t>(pawn + off::C_BasePlayerPawn_m_pMovementServices);
    if (!ms || !game::trace_available())
        return;
    const sdk::Vec3 eye = mem::read_or<sdk::Vec3>(view_setup + kViewOrigin);
    const sdk::Vec3 ang = mem::read_or<sdk::Vec3>(view_setup + kViewAngles);
    if (!plausible(eye) || !plausible(ang))
        return;
    const sdk::Vec3 fwd = forward(ang);
    const float dist = std::clamp(S.thirdperson_distance, 35.f, 200.f);
    const float h = std::clamp(S.thirdperson_hull, 0.f, 20.f);
    sdk::Vec3 cam = eye - fwd * dist;
    game::TraceOut t;
    if (!game::trace_hull(pawn, ms, eye, cam, sdk::Vec3{-h, -h, -h}, sdk::Vec3{h, h, h}, t) || t.all_solid)
        return;
    if (t.fraction < 1.f)
        cam = eye + (cam - eye) * std::clamp(t.fraction, 0.f, 1.f);
    mem::write_raw(view_setup + kViewOrigin, &cam, sizeof(cam));
}

} // namespace

void tick() {
    if (hooks::unloading())
        return;
    const auto& S = cfg::get();
    const bool want[8] = {S.rem_crosshair || S.force_crosshair, S.rem_scope, S.rem_legs, S.rem_decals, S.cam_vm, S.rem_smoke, S.rem_overhead, S.rem_skyfog};
    for (int i = 0; i < 8; ++i)
        if (want[i])
            install(g_hooks[i]);
    flash_tick(S.rem_flash);
    static unsigned long long next = 0;
    const unsigned long long now = GetTickCount64();
    if (now >= next) {
        next = now + 100;
        update_convars();
    }
}

void shutdown() {
    for (BoolVar& v : g_bools)
        if (v.applied) {
            cvars::set_bool(v.name, v.saved);
            v.applied = false;
        }
    if (g_offsets_applied)
        for (FloatVar& f : g_offsets)
            if (f.have_saved)
                cvars::set_float(f.name, f.saved);
    g_offsets_applied = false;
}

bool camera_wanted() {
    const auto& S = cfg::get();
    return S.cam_fov || S.cam_vm || S.thirdperson.enabled || S.rem_viewpunch || S.cam_aspect;
}

namespace {

// The aspect ratio (celerity's), after every other camera option: the horizontal field of view widened to match, the ratio written,
// its flag set (cleared once when switched off).
void aspect_ratio(uintptr_t view_setup) {
    const auto& S = cfg::get();
    if (!S.cam_aspect && !g_aspect_set)
        return;
    uint8_t flags = mem::read_or<uint8_t>(view_setup + kViewFlags);
    if (S.cam_aspect) {
        const float ratio = std::clamp(S.cam_aspect_value, 0.5f, 4.f);
        const float fov = mem::read_or<float>(view_setup + kViewFov);
        if (fov < 20.f || fov > 170.f)
            return;
        const float wide = std::atan(std::tan(fov * sdk::kPi / 360.f) * ratio * 0.75f) * 360.f / sdk::kPi;
        mem::write_raw(view_setup + kViewFov, &wide, sizeof(wide));
        mem::write_raw(view_setup + kViewAspect, &ratio, sizeof(ratio));
        flags |= 2u;
        g_aspect_set = true;
    } else {
        flags &= static_cast<uint8_t>(~2u);
        g_aspect_set = false;
    }
    mem::write_raw(view_setup + kViewFlags, &flags, 1);
}

void camera_options(uintptr_t view_setup) {
    const auto& S = cfg::get();
    const bool punch = S.rem_viewpunch;
    if (!(S.cam_fov || S.cam_vm || S.thirdperson.live || punch))
        return;
    const uintptr_t es = ents::entity_system();
    const ents::Local loc = es ? ents::find_local(es) : ents::Local{};
    if (!loc.pawn) // dead or spectating: the game's own view
        return;
    // View punch (the reference's): the camera's pitch / yaw put back to the mouse's own angles, so neither the recoil kick nor the
    // punch of a hit moves it; the roll is left to the game. Before third person, which places the camera along these angles.
    if (punch) {
        sdk::Vec3 base{};
        sdk::Vec3 ang = mem::read_or<sdk::Vec3>(view_setup + kViewAngles);
        if (game::view_angles(base) && plausible(ang) && std::fabs(base.x) <= 89.5f) {
            ang.x = base.x;
            ang.y = base.y;
            mem::write_raw(view_setup + kViewAngles, &ang, sizeof(ang));
        }
    }
    if (S.cam_fov && mem::read_or<uint8_t>(loc.pawn + off::C_CSPlayerPawn_m_bIsScoped) == 0) {
        const float cur = mem::read_or<float>(view_setup + kViewFov);
        if (cur >= 20.f && cur <= 170.f) { // the field holds a field of view: the offset is right
            const float fov = std::clamp(S.cam_fov_value, 60.f, 140.f);
            mem::write_raw(view_setup + kViewFov, &fov, sizeof(fov));
        }
    }
    if (S.cam_vm) {
        const float cur = mem::read_or<float>(view_setup + kViewModelFov);
        if (cur >= 20.f && cur <= 170.f) {
            const float fov = std::clamp(S.cam_vm_fov, 40.f, 130.f);
            mem::write_raw(view_setup + kViewModelFov, &fov, sizeof(fov));
        }
    }
    if (S.thirdperson.live)
        third_person(view_setup, loc.pawn);
}

} // namespace

void on_override_view(uintptr_t view_setup) {
    if (!view_setup)
        return;
    camera_options(view_setup);
    aspect_ratio(view_setup);
}

} // namespace removals
