// The addresses unlock spectating needs, and its choice of the next player: no game state, so the offline image tests run them
// against the real client.dll mapped from disk.
#include "spectate.hpp"

#include "../core/memory.hpp"

#include <algorithm>

namespace spectate {
namespace {

// The snippet's signatures; the OverrideView one finds the client mode's vtable (lea rax, [vtable] right after "test al, 0xA8").
// The registers wildcarded: 1.41.9.1 swapped them (mov edi, r8d / mov rsi, rcx). The function maps +attack to spec_next, +attack2 to spec_prev.
constexpr const char* kKeyInputSig = "48 89 5C 24 ? 55 56 57 41 56 41 57 48 8B EC 48 83 EC ? 48 8B 01 41 8B ? 48 8B DA 48 8B ? FF 90 ? ? ? ? 85 C0 0F";
constexpr const char* kClientCmdSig = "48 89 5C 24 ? 48 89 74 24 ? 57 48 81 EC ? ? ? ? 8B F1 48 8B FA 33 C9 E8 ? ? ? ? 48 8B D8 48 85 C0 0F 84";
constexpr const char* kClientModeVtableSig = "A8 00 00 00 48 8D 05 ? ? ? ? 4C 89 74 24 20";
constexpr uintptr_t kOverrideViewSlot = 15;

} // namespace

Resolved resolve() {
    Resolved r;
    mem::Module client;
    if (!mem::get_module("client.dll", client))
        return r;
    size_t n = 0;
    uintptr_t a = mem::find_pattern(client, kKeyInputSig, &n);
    if (n == 1)
        r.key_input = a;
    a = mem::find_pattern(client, kClientCmdSig, &n);
    if (n == 1)
        r.client_cmd = a;
    a = mem::find_pattern(client, kClientModeVtableSig, &n);
    if (n == 1) {
        const uintptr_t vtable = mem::rel32(a + 7);
        const uintptr_t fn = mem::read_or<uintptr_t>(vtable + kOverrideViewSlot * sizeof(void*));
        if (fn >= client.text && fn < client.text + client.text_size)
            r.override_view = fn;
    }
    return r;
}

int pick(std::vector<Candidate> alive, uintptr_t current_pawn, bool next, Candidate* out) {
    if (alive.empty())
        return -1;
    std::sort(alive.begin(), alive.end(), [](const Candidate& a, const Candidate& b) { return a.index < b.index; });
    const int count = static_cast<int>(alive.size());
    int at = -1;
    for (int i = 0; i < count; ++i)
        if (alive[static_cast<size_t>(i)].pawn == current_pawn)
            at = i;
    const int index = at < 0 ? (next ? 0 : count - 1) : (at + (next ? 1 : count - 1)) % count;
    if (out)
        *out = alive[static_cast<size_t>(index)];
    return index;
}

} // namespace spectate
