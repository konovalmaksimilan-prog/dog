#include "game.hpp"

#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "offsets.hpp"

#include <Windows.h>
#include <cmath>
#include <cstring>

namespace game {
namespace {

enum class Mode { DIRECT, CALL, RIP };

struct SigDef {
    const char* name;
    const char* module;
    const char* pattern;
    Mode mode;
    int off;
};

constexpr SigDef kSigs[] = {
#define SIG(name, module, pattern, mode, off) {#name, module, pattern, Mode::mode, off},
#include "signatures.inc"
#undef SIG
};
static_assert(sizeof(kSigs) / sizeof(kSigs[0]) == static_cast<size_t>(Sig::Count));

uintptr_t g_addr[static_cast<size_t>(Sig::Count)] = {};
mem::Module g_client;
void** g_cmd_slot = nullptr;
uintptr_t g_crc_fn = 0;

bool resolve_one(const SigDef& d, uintptr_t& out) {
    mem::Module m;
    if (!mem::get_module(d.module, m)) {
        LOGE("sig %-18s module %s not loaded", d.name, d.module);
        return false;
    }
    size_t count = 0;
    const uintptr_t hit = mem::find_pattern(m, d.pattern, &count);
    if (count != 1) {
        LOGE("sig %-18s %zu matches (need exactly 1) - the game was probably updated", d.name, count);
        return false;
    }

    switch (d.mode) {
    case Mode::DIRECT:
        out = hit + d.off;
        break;
    case Mode::CALL: {
        const uintptr_t at = hit + d.off;
        if (mem::read_or<uint8_t>(at) != 0xE8) {
            LOGE("sig %-18s expected E8 at +%d", d.name, d.off);
            return false;
        }
        out = mem::rel32(at + 1);
        break;
    }
    case Mode::RIP:
        out = mem::rel32(hit + d.off);
        break;
    }
    LOGI("sig %-18s -> %s+0x%llX", d.name, d.module, static_cast<unsigned long long>(out - m.base));
    return true;
}

bool find_input_vtable() {
    const uintptr_t fn = g_addr[static_cast<size_t>(Sig::CreateMoveCmd)];
    if (!fn || !g_client.rdata)
        return false;

    size_t pos = 0;
    for (int guard = 0; guard < 8; ++guard) {
        const uintptr_t slot = mem::find_qword(g_client.rdata, g_client.rdata_size, fn, pos);
        if (!slot)
            break;
        pos = static_cast<size_t>(slot - g_client.rdata) + 8;

        if (slot < g_client.rdata + kVtSlotCmdStage * 8)
            continue;
        const uintptr_t vt = slot - kVtSlotCmdStage * 8;

        uint64_t create_move = 0, crc = 0, rtti = 0;
        if (!mem::read(vt + kVtSlotCreateMove * 8, create_move) || !mem::read(vt + kVtSlotCrc * 8, crc) || !mem::read(vt - 8, rtti))
            continue;
        const auto in_text = [](uint64_t a) { return a >= g_client.text && a < g_client.text + g_client.text_size; };
        if (!in_text(create_move) || !in_text(crc) || rtti < g_client.rdata || rtti >= g_client.rdata + g_client.rdata_size)
            continue;

        g_cmd_slot = reinterpret_cast<void**>(slot);
        g_crc_fn = static_cast<uintptr_t>(crc);
        LOGI("CCSGOInput vtable @ client+0x%llX (cmd stage slot[%d], crc fn client+0x%llX)", static_cast<unsigned long long>(vt - g_client.base), kVtSlotCmdStage,
             static_cast<unsigned long long>(g_crc_fn - g_client.base));
        return true;
    }
    LOGE("could not locate the CCSGOInput vtable");
    return false;
}

// --- SEH-guarded engine calls (no C++ objects with destructors in these frames) ---------------------------------
uintptr_t call_local_pawn(uintptr_t fn, int slot) {
    __try {
        return reinterpret_cast<uintptr_t (*)(int)>(fn)(slot);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void* call_subtick_alloc(uintptr_t fn, void* arena) {
    __try {
        return reinterpret_cast<void* (*)(void*)>(fn)(arena);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool call_repeated_add(uintptr_t fn, void* field, void* elem) {
    __try {
        reinterpret_cast<void* (*)(void*, void*)>(fn)(field, elem);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool call_crc(uintptr_t fn, void* input, void* cmd) {
    __try {
        reinterpret_cast<void (*)(void*, void*)>(fn)(input, cmd);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool call_set_view(uintptr_t fn, void* input, const Vec3* angles) {
    __try {
        reinterpret_cast<void (*)(void*, int, const Vec3*)>(fn)(input, 0, angles);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uintptr_t call_get_view(uintptr_t fn, void* input) {
    __try {
        return reinterpret_cast<uintptr_t (*)(void*, int)>(fn)(input, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

bool call_filter_init(uintptr_t fn, void* filter, void* entity, uint64_t mask, int group) {
    __try {
        reinterpret_cast<void (*)(void*, void*, uint64_t, int)>(fn)(filter, entity, mask, group);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool call_trace_hull(uintptr_t fn, void* ctx, void* result, const Vec3* start, const Vec3* end, const void* bbox, void* filter) {
    __try {
        reinterpret_cast<void (*)(void*, void*, const Vec3*, const Vec3*, const void*, void*)>(fn)(ctx, result, start, end, bbox, filter);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool call_filter_shot(uintptr_t fn, void* filter, uintptr_t skip, uint64_t mask, uint8_t layer, int type) {
    __try {
        reinterpret_cast<void (*)(void*, uintptr_t, uint64_t, uint8_t, int)>(fn)(filter, skip, mask, layer, type);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool call_trace_shape(uintptr_t fn, void* manager, void* ray, const Vec3* start, const Vec3* end, void* filter, void* result) {
    __try {
        reinterpret_cast<bool (*)(void*, void*, const Vec3*, const Vec3*, void*, void*)>(fn)(manager, ray, start, end, filter, result);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

bool init() {
    if (!mem::get_module("client.dll", g_client)) {
        LOGE("client.dll not loaded");
        return false;
    }

    bool required_ok = true;
    for (size_t i = 0; i < static_cast<size_t>(Sig::Count); ++i) {
        if (!resolve_one(kSigs[i], g_addr[i])) {
            g_addr[i] = 0;
            // Everything else degrades gracefully; the command hook, pawn lookup and subtick storage do not.
            const Sig s = static_cast<Sig>(i);
            if (s == Sig::CreateMoveCmd || s == Sig::GetLocalPawn)
                required_ok = false;
        }
    }
    if (!required_ok)
        return false;

    return find_input_vtable();
}

uintptr_t addr(Sig s) { return g_addr[static_cast<size_t>(s)]; }
void** cmd_stage_slot() { return g_cmd_slot; }
void** input_slot(int index) { return g_cmd_slot ? g_cmd_slot - kVtSlotCmdStage + index : nullptr; }

void refresh_move_crc(void* input, void* cmd) {
    if (g_crc_fn)
        call_crc(g_crc_fn, input, cmd);
}

bool plausible_cmd(const void* cmd) {
    const uintptr_t p = reinterpret_cast<uintptr_t>(cmd);
    if (p < 0x10000 || (p & 7))
        return false;
    // cmd+0x00 is a vtable pointer (the engine's own reset routine does `call [[cmd]+0x18]`), cmd+0x40 the base message.
    const uintptr_t vtable = mem::read_or<uintptr_t>(p);
    if (!g_client.contains(vtable))
        return false;
    const uintptr_t base = mem::read_or<uintptr_t>(p + 0x40);
    uint8_t probe[0x70]; // a guarded read, not VirtualQuery (this runs on every command call)
    return base >= 0x10000 && mem::read_raw(base, probe, sizeof(probe));
}

uintptr_t local_pawn(int slot) {
    const uintptr_t fn = addr(Sig::GetLocalPawn);
    return fn ? call_local_pawn(fn, slot) : 0;
}

void* subtick_alloc(void* arena) {
    const uintptr_t fn = addr(Sig::SubtickStepAlloc);
    return fn ? call_subtick_alloc(fn, arena) : nullptr;
}

void repeated_add(void* field, void* element) {
    const uintptr_t fn = addr(Sig::RepeatedAddAlloc);
    if (fn)
        call_repeated_add(fn, field, element);
}

int tick_count() {
    const uintptr_t pp = addr(Sig::GlobalVars);
    if (!pp)
        return -1;
    const uintptr_t globals = mem::read_or<uintptr_t>(pp);
    return globals ? mem::read_or<int>(globals + 0x44, -1) : -1;
}

float cur_time() {
    const uintptr_t pp = addr(Sig::GlobalVars);
    const uintptr_t globals = pp ? mem::read_or<uintptr_t>(pp) : 0;
    if (!globals)
        return -1.f;
    const int tick = mem::read_or<int>(globals + 0x44, -1);
    const float t = mem::read_or<float>(globals + 0x30, -1.f);
    const float by_tick = tick >= 0 ? static_cast<float>(tick) / 64.f : -1.f;
    if (std::isfinite(t) && t >= 0.f && (by_tick < 0.f || std::fabs(t - by_tick) < 2.f))
        return t;
    return by_tick;
}

bool view_angles(Vec3& out) {
    const uintptr_t fn = addr(Sig::GetViewAngles), input = addr(Sig::CSGOInput);
    if (!fn || !input)
        return false;
    const uintptr_t at = call_get_view(fn, reinterpret_cast<void*>(input));
    return at && mem::read(at, out) && out.finite() && std::fabs(out.x) <= 90.f && std::fabs(out.y) <= 360.f;
}

bool set_view_angles(void* input, const Vec3& angles) {
    const uintptr_t fn = addr(Sig::SetViewAngles);
    if (!fn || !input || !std::isfinite(angles.x) || !std::isfinite(angles.y))
        return false;
    const Vec3 a{sdk::clampf(angles.x, -89.f, 89.f), sdk::normalize_yaw(angles.y), 0.f};
    return call_set_view(fn, input, &a);
}

bool trace_available() { return ok(Sig::TraceHull) && ok(Sig::TraceFilterInit); }

bool trace_hull(uintptr_t pawn, uintptr_t ms, const Vec3& start, const Vec3& end, const Vec3& mins, const Vec3& maxs, TraceOut& out) {
    if (!trace_available() || !pawn || !ms)
        return false;

    // Same filter the movement code builds: interacts-with mask of the pawn's collision attribute, +0x20 when
    // (m_fFlags & 0x10) - mirrors the engine's GetMovementTraceMask() - collision group 11 (player movement).
    const uintptr_t attr = pawn + off::C_BaseModelEntity_m_Collision + off::CCollisionProperty_m_collisionAttribute;
    uint64_t mask = mem::read_or<uint64_t>(attr + off::VPhysicsCollisionAttribute_t_m_nInteractsWith);
    const uint32_t flags = mem::read_or<uint32_t>(pawn + off::C_BaseEntity_m_fFlags);
    if (flags & 0x10)
        mask |= 0x20;

    alignas(16) uint8_t filter[0x80] = {};
    alignas(16) uint8_t result[0x400] = {};
    struct {
        Vec3 mins, maxs;
    } bbox{mins, maxs};
    const Vec3 s = start, e = end;

    if (!call_filter_init(addr(Sig::TraceFilterInit), filter, reinterpret_cast<void*>(pawn), mask, 11))
        return false;
    if (!call_trace_hull(addr(Sig::TraceHull), reinterpret_cast<void*>(ms + off::kMovementTraceContext), result, &s, &e, &bbox, filter))
        return false;

    // CGameTrace layout (verified against the engine's own readers): hit entity +8, end +0x84, normal +0x90,
    // hit point +0x9C, fraction +0xAC. The "stuck in solid" flag is the byte at +0xBB in 1.41.9.0: the engine tests it right after
    // its TraceHull calls (`cmp byte [result+0xBB], 0 / jne bail`) and never reads +0xB6, where the previous build's notes had it.
    memcpy(&out.hit_entity, result + 0x08, sizeof(uintptr_t));
    memcpy(&out.end_pos, result + 0x84, sizeof(Vec3));
    memcpy(&out.normal, result + 0x90, sizeof(Vec3));
    memcpy(&out.hit_pos, result + 0x9C, sizeof(Vec3));
    memcpy(&out.fraction, result + 0xAC, sizeof(float));
    out.all_solid = result[0xBB] != 0;
    out.started = true;

    // Reject garbage rather than steering the player with it.
    if (!std::isfinite(out.fraction) || out.fraction < -0.01f || out.fraction > 1.01f)
        return false;
    if (out.fraction < 1.f) {
        const float n2 = out.normal.dot(out.normal);
        if (!(n2 > 0.8f && n2 < 1.2f))
            return false;
    }
    return true;
}

bool shot_trace_available() { return ok(Sig::TraceShape) && ok(Sig::TraceFilterShot) && ok(Sig::GameTraceManager); }

bool trace_shot(uintptr_t skip, const Vec3& start, const Vec3& end, TraceOut& out) {
    if (!shot_trace_available())
        return false;
    void* const manager = reinterpret_cast<void*>(mem::read_or<uintptr_t>(addr(Sig::GameTraceManager)));
    if (!manager)
        return false;
    // the filter (layer 4, type 7) and a line (Ray_t 0x30 bytes, type 0), as the reference builds them; the result is a CGameTrace
    alignas(16) uint8_t filter[0x80] = {};
    alignas(16) uint8_t ray[0x30] = {};
    alignas(16) uint8_t result[0x400] = {};
    const Vec3 s = start, e = end;
    if (!call_filter_shot(addr(Sig::TraceFilterShot), filter, skip, 0x1C3003ull, 4, 7))
        return false;
    if (!call_trace_shape(addr(Sig::TraceShape), manager, ray, &s, &e, filter, result))
        return false;
    memcpy(&out.hit_entity, result + 0x08, sizeof(uintptr_t));
    memcpy(&out.end_pos, result + 0x84, sizeof(Vec3));
    memcpy(&out.normal, result + 0x90, sizeof(Vec3));
    memcpy(&out.hit_pos, result + 0x9C, sizeof(Vec3));
    memcpy(&out.fraction, result + 0xAC, sizeof(float));
    out.all_solid = false;
    out.started = true;
    return std::isfinite(out.fraction) && out.fraction >= -0.01f && out.fraction <= 1.01f;
}

} // namespace game
