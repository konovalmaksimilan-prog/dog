#pragma once
#include <cstddef>
#include <cstdint>

namespace mem {

struct Module {
    const char* name = "";
    uintptr_t base = 0;
    size_t size = 0;
    uintptr_t text = 0;
    size_t text_size = 0;
    uintptr_t rdata = 0;
    size_t rdata_size = 0;
    uintptr_t data = 0;
    size_t data_size = 0;

    bool valid() const { return base != 0; }
    bool contains(uintptr_t a) const { return a >= base && a < base + size; }
};

// Looks up an already-loaded module and parses its section table.
bool get_module(const char* name, Module& out);

// Test hook: makes get_module(name) return `m` instead of querying the process. The offline image tests use it to run
// the real signature/schema code against a client.dll that was mapped from disk (never executed).
void set_module_override(const char* name, const Module& m);
// Same, but waits for the module to be loaded (the DLL may be injected before client.dll is up).
bool wait_module(const char* name, Module& out, unsigned timeout_ms);

// IDA-style pattern ("48 8B ? 05 ?? ??"). Scans .text. Returns the first match (0 if none) and, when `count` is
// non-null, the total number of matches so callers can insist on uniqueness.
uintptr_t find_pattern(const Module& m, const char* pattern, size_t* count = nullptr);

// Finds an 8-byte value in [begin, begin+size) on 8-byte boundaries, starting `start_from` bytes in.
uintptr_t find_qword(uintptr_t begin, size_t size, uint64_t value, size_t start_from = 0);

// SEH-guarded memory access. A bad pointer returns false instead of crashing the game.
bool read_raw(uintptr_t addr, void* out, size_t size);
bool write_raw(uintptr_t addr, const void* data, size_t size);

template <class T>
inline bool read(uintptr_t addr, T& out) {
    return read_raw(addr, &out, sizeof(T));
}

template <class T>
inline T read_or(uintptr_t addr, T fallback = T{}) {
    T v{};
    return read_raw(addr, &v, sizeof(T)) ? v : fallback;
}

// disp_addr points at a 4-byte rip-relative displacement that is the LAST thing in its instruction.
inline uintptr_t rel32(uintptr_t disp_addr) {
    int32_t d = 0;
    read_raw(disp_addr, &d, sizeof(d));
    return disp_addr + 4 + static_cast<intptr_t>(d);
}

// Copies a NUL-terminated string (printable ASCII only) from game memory. False if unreadable or not text.
bool read_cstr(uintptr_t addr, char* out, size_t cap);

// CreateInterface(name) exported by `module`; returns the interface pointer or null.
void* get_interface(const char* module, const char* interface_name);

// Quick "is this plausibly a user-mode pointer we can read" check.
bool is_readable(uintptr_t addr, size_t size = 8);

} // namespace mem
