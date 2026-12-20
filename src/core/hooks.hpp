#pragma once
#include <atomic>
#include <cstdint>

namespace hooks {

bool init();
void shutdown(); // removes every hook, then waits for in-flight hook calls to drain

// Inline detour via MinHook. `original` receives the trampoline.
bool create_inline(void* target, void* detour, void** original);

// Replaces one 8-byte vtable slot (changes page protection around the write). `original` receives the old pointer.
bool hook_vtable_slot(void** slot, void* detour, void** original);

// Hooks call enter()/leave() so shutdown() can wait until no thread is still inside our code.
struct Scope {
    Scope();
    ~Scope();
};
bool unloading();

} // namespace hooks
