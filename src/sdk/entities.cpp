#include "entities.hpp"

#include "../core/memory.hpp"
#include "game.hpp"
#include "offsets.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

namespace ents {
namespace {

// Layout of the entity system (verified in client.dll's own lookup code: mov rdx,[rcx+rax*8+10h] ; imul rax,rcx,70h ;
// cmp [rax+10h], handle): chunk table at +0x10 (one pointer per 512 entities), 0x70-byte identities, the entity pointer first
// and the handle at +0x10.
constexpr uintptr_t kChunkTable = 0x10;
constexpr uintptr_t kIdentitySize = 0x70;
constexpr uintptr_t kIdentityHandle = 0x10;

template <class T>
T rd(uintptr_t addr, T fallback = T{}) {
    return mem::read_or<T>(addr, fallback);
}

// Class and designer names are strings the game keeps once: their text is cached by the string's address (the ESP, chams and glow read
// them for every entity, every frame). A hit is checked against the string's first 8 bytes (a freed and reused address reads again).
// Writers take the lock (a miss); readers copy and check the key again.
struct NameSlot {
    std::atomic<uintptr_t> key{0};
    uint64_t head = 0;
    char text[64] = {};
};
NameSlot g_names[512];
std::mutex g_names_lock;

bool read_text_raw(uintptr_t addr, char* out, size_t cap);

bool cached_text(uintptr_t addr, char* out, size_t cap) {
    if (cap > sizeof(NameSlot::text))
        return read_text_raw(addr, out, cap);
    out[0] = 0;
    if (addr < 0x10000)
        return false;
    uint64_t head = 0;
    if (!mem::read_raw(addr, &head, sizeof(head)) && !mem::read_raw(addr, &head, 1))
        return false;
    NameSlot& s = g_names[((addr >> 3) * 0x9E3779B97F4A7C15ull) >> 55];
    if (s.key.load(std::memory_order_acquire) == addr) {
        char tmp[sizeof(NameSlot::text)];
        const uint64_t h = s.head;
        std::memcpy(tmp, s.text, sizeof(tmp));
        std::atomic_thread_fence(std::memory_order_acquire);
        if (s.key.load(std::memory_order_relaxed) == addr && (h == head || std::strlen(tmp) < 8)) {
            const size_t n = std::min(std::strlen(tmp), cap - 1);
            std::memcpy(out, tmp, n);
            out[n] = 0;
            return n > 0;
        }
    }
    char buf[sizeof(NameSlot::text)];
    if (!read_text_raw(addr, buf, sizeof(buf)))
        return false;
    {
        std::lock_guard<std::mutex> l(g_names_lock);
        s.key.store(0, std::memory_order_release);
        s.head = head;
        std::memcpy(s.text, buf, sizeof(buf));
        s.key.store(addr, std::memory_order_release);
    }
    const size_t n = std::min(std::strlen(buf), cap - 1);
    std::memcpy(out, buf, n);
    out[n] = 0;
    return n > 0;
}

} // namespace

bool read_text(uintptr_t addr, char* out, size_t cap) { return read_text_raw(addr, out, cap); }

namespace {
bool read_text_raw(uintptr_t addr, char* out, size_t cap) {
    if (!out || cap == 0)
        return false;
    out[0] = 0;
    if (addr < 0x10000)
        return false;
    size_t n = 0;
    while (n + 1 < cap) {
        char chunk[8];
        if (!mem::read_raw(addr + n, chunk, sizeof(chunk))) {
            char c = 0; // near a page end: single bytes
            if (!mem::read_raw(addr + n, &c, 1) || c == 0)
                break;
            out[n++] = c;
            continue;
        }
        bool ended = false;
        for (size_t i = 0; i < sizeof(chunk) && n + 1 < cap; ++i) {
            if (chunk[i] == 0) {
                ended = true;
                break;
            }
            out[n++] = chunk[i];
        }
        if (ended)
            break;
    }
    out[n] = 0;
    return n > 0;
}
} // namespace

uintptr_t entity_system() {
    const uintptr_t list = game::addr(game::Sig::EntityList);
    const uintptr_t es = list ? rd<uintptr_t>(list) : 0;
    return es < 0x10000 ? 0 : es;
}

uintptr_t entity_at(uintptr_t es, int index) {
    if (es < 0x10000 || index < 0 || index > 0x7FFF)
        return 0;
    const uintptr_t chunk = rd<uintptr_t>(es + kChunkTable + 8 * static_cast<uintptr_t>(index >> 9));
    if (chunk < 0x10000)
        return 0;
    const uintptr_t slot = chunk + kIdentitySize * static_cast<uintptr_t>(index & 0x1FF);
    const uintptr_t entity = rd<uintptr_t>(slot);
    if (entity < 0x10000)
        return 0;
    if ((rd<uint32_t>(slot + kIdentityHandle) & 0x7FFF) != static_cast<uint32_t>(index))
        return 0; // an empty or reused slot
    return entity;
}

uintptr_t entity_from_handle(uintptr_t es, uint32_t handle) {
    if (handle == 0 || handle == 0xFFFFFFFFu)
        return 0;
    return entity_at(es, static_cast<int>(handle & 0x7FFF));
}

void for_each(uintptr_t es, void (*visit)(uintptr_t entity, void* user), void* user) {
    if (es < 0x10000 || !visit)
        return;
    uintptr_t chunks[64];
    if (!mem::read_raw(es + kChunkTable, chunks, sizeof(chunks)))
        return;
    // the identities read 64 at a time (7 KB), not one guarded read each
    constexpr uintptr_t kBlock = 64;
    uint8_t block[kBlock * kIdentitySize];
    for (uintptr_t c = 0; c < 64; ++c) {
        const uintptr_t chunk = chunks[c];
        if (chunk < 0x10000)
            continue;
        for (uintptr_t b = 0; b < 512; b += kBlock) {
            const bool whole = mem::read_raw(chunk + kIdentitySize * b, block, sizeof(block));
            for (uintptr_t i = 0; i < kBlock; ++i) {
                const uintptr_t slot = chunk + kIdentitySize * (b + i);
                uintptr_t entity = 0;
                uint32_t handle = 0;
                if (whole) {
                    std::memcpy(&entity, block + kIdentitySize * i, sizeof(entity));
                    std::memcpy(&handle, block + kIdentitySize * i + kIdentityHandle, sizeof(handle));
                } else {
                    entity = rd<uintptr_t>(slot);
                    handle = rd<uint32_t>(slot + kIdentityHandle);
                }
                if (entity >= 0x10000 && (handle & 0x7FFF) == ((c << 9) | (b + i)))
                    visit(entity, user);
            }
        }
    }
}

uintptr_t designer_name_ptr(uintptr_t entity) {
    const uintptr_t identity = rd<uintptr_t>(entity + off::CEntityInstance_m_pEntity);
    if (identity < 0x10000)
        return 0;
    const uintptr_t name = rd<uintptr_t>(identity + off::CEntityIdentity_m_designerName);
    return name < 0x10000 ? 0 : name;
}

bool designer_name(uintptr_t entity, char* out, size_t cap) {
    const uintptr_t name = designer_name_ptr(entity);
    if (!name) {
        if (out && cap)
            out[0] = 0;
        return false;
    }
    return cached_text(name, out, cap);
}

bool schema_class_name(uintptr_t entity, char* out, size_t cap) {
    // CEntityInstance::m_pEntity (identity) -> +0x8 CEntityClass -> +0x58 schema class info -> +0x8 name
    const uintptr_t identity = rd<uintptr_t>(entity + off::CEntityInstance_m_pEntity);
    if (identity < 0x10000)
        return false;
    const uintptr_t entity_class = rd<uintptr_t>(identity + 0x8);
    if (entity_class < 0x10000)
        return false;
    const uintptr_t info = rd<uintptr_t>(entity_class + 0x58);
    if (info < 0x10000)
        return false;
    return cached_text(rd<uintptr_t>(info + 0x8), out, cap);
}

bool is_player_pawn(uintptr_t entity) {
    char name[40];
    if (schema_class_name(entity, name, sizeof(name)) && std::strcmp(name, "C_CSPlayerPawn") == 0)
        return true;
    return designer_name(entity, name, sizeof(name)) && std::strcmp(name, "player") == 0;
}

uintptr_t observer_target(uintptr_t es, uintptr_t observer_pawn) {
    if (!observer_pawn)
        return 0;
    const uintptr_t services = rd<uintptr_t>(observer_pawn + off::C_BasePlayerPawn_m_pObserverServices);
    if (services < 0x10000 || (services >> 48) != 0)
        return 0;
    return entity_from_handle(es, rd<uint32_t>(services + off::CPlayer_ObserverServices_m_hObserverTarget));
}

Local find_local(uintptr_t es) {
    Local l;
    for (int i = 1; i <= 64; ++i) {
        const uintptr_t ctrl = entity_at(es, i);
        if (!ctrl || !rd<uint8_t>(ctrl + off::CBasePlayerController_m_bIsLocalPlayerController))
            continue;
        l.controller = ctrl;
        const uintptr_t pawn = entity_from_handle(es, rd<uint32_t>(ctrl + off::CCSPlayerController_m_hPlayerPawn));
        if (pawn && rd<int>(pawn + off::C_BaseEntity_m_iHealth) > 0)
            l.pawn = pawn;
        l.viewed = l.pawn ? l.pawn : observer_target(es, entity_from_handle(es, rd<uint32_t>(ctrl + off::CCSPlayerController_m_hObserverPawn)));
        l.team = l.viewed ? rd<int>(l.viewed + off::C_BaseEntity_m_iTeamNum) : rd<int>(ctrl + off::C_BaseEntity_m_iTeamNum);
        break;
    }
    return l;
}

} // namespace ents
