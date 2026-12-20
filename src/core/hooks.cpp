#include "hooks.hpp"

#include "log.hpp"

#include <MinHook.h>
#include <Windows.h>
#include <mutex>
#include <vector>

namespace hooks {
namespace {
struct VtableHook {
    void** slot;
    void* original;
};

std::mutex g_lock;
std::vector<VtableHook> g_vtable_hooks;
std::vector<void*> g_inline_targets;
bool g_mh_ready = false;
std::atomic<int> g_in_flight{0};
std::atomic<bool> g_unloading{false};
} // namespace

Scope::Scope() { g_in_flight.fetch_add(1, std::memory_order_acq_rel); }
Scope::~Scope() { g_in_flight.fetch_sub(1, std::memory_order_acq_rel); }
bool unloading() { return g_unloading.load(std::memory_order_acquire); }

bool init() {
    if (g_mh_ready)
        return true;
    const MH_STATUS st = MH_Initialize();
    if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) {
        LOGE("MH_Initialize failed: %s", MH_StatusToString(st));
        return false;
    }
    g_mh_ready = true;
    return true;
}

bool create_inline(void* target, void* detour, void** original) {
    if (!g_mh_ready && !init())
        return false;
    MH_STATUS st = MH_CreateHook(target, detour, original);
    if (st != MH_OK) {
        LOGE("MH_CreateHook(%p) failed: %s", target, MH_StatusToString(st));
        return false;
    }
    st = MH_EnableHook(target);
    if (st != MH_OK) {
        LOGE("MH_EnableHook(%p) failed: %s", target, MH_StatusToString(st));
        MH_RemoveHook(target);
        return false;
    }
    std::lock_guard<std::mutex> l(g_lock);
    g_inline_targets.push_back(target);
    return true;
}

bool hook_vtable_slot(void** slot, void* detour, void** original) {
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) {
        LOGE("VirtualProtect(vtable slot %p) failed: %lu", static_cast<void*>(slot), GetLastError());
        return false;
    }
    void* prev = *slot;
    if (original)
        *original = prev;
    InterlockedExchangePointer(reinterpret_cast<void* volatile*>(slot), detour);
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof(void*), old, &ignored);

    std::lock_guard<std::mutex> l(g_lock);
    g_vtable_hooks.push_back({slot, prev});
    return true;
}

void shutdown() {
    g_unloading.store(true, std::memory_order_release);

    {
        std::lock_guard<std::mutex> l(g_lock);
        for (auto it = g_vtable_hooks.rbegin(); it != g_vtable_hooks.rend(); ++it) {
            DWORD old = 0;
            if (VirtualProtect(it->slot, sizeof(void*), PAGE_READWRITE, &old)) {
                InterlockedExchangePointer(reinterpret_cast<void* volatile*>(it->slot), it->original);
                DWORD ignored = 0;
                VirtualProtect(it->slot, sizeof(void*), old, &ignored);
            }
        }
        g_vtable_hooks.clear();

        if (g_mh_ready) {
            for (void* t : g_inline_targets)
                MH_DisableHook(t);
        }
    }

    // Give threads that were already inside a detour time to leave before the DLL is unmapped.
    for (int i = 0; i < 200 && g_in_flight.load(std::memory_order_acquire) > 0; ++i)
        Sleep(10);
    Sleep(50);

    if (g_mh_ready) {
        std::lock_guard<std::mutex> l(g_lock);
        for (void* t : g_inline_targets)
            MH_RemoveHook(t);
        g_inline_targets.clear();
        MH_Uninitialize();
        g_mh_ready = false;
    }
}

} // namespace hooks
