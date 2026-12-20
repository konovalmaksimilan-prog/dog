#include "memory.hpp"

#include <Windows.h>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace mem {

bool read_raw(uintptr_t addr, void* out, size_t size) {
    if (addr < 0x10000)
        return false;
    __try {
        memcpy(out, reinterpret_cast<const void*>(addr), size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool write_raw(uintptr_t addr, const void* data, size_t size) {
    if (addr < 0x10000)
        return false;
    __try {
        memcpy(reinterpret_cast<void*>(addr), data, size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool read_cstr(uintptr_t addr, char* out, size_t cap) {
    for (size_t i = 0; i < cap; ++i) {
        char c = 0;
        if (!read_raw(addr + i, &c, 1))
            return false;
        out[i] = c;
        if (c == 0)
            return true;
        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E)
            return false;
    }
    out[cap - 1] = 0;
    return false;
}

bool is_readable(uintptr_t addr, size_t size) {
    if (addr < 0x10000)
        return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi)))
        return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    return addr + size <= reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
}

namespace {
std::vector<std::pair<std::string, Module>>& overrides() {
    static std::vector<std::pair<std::string, Module>> v;
    return v;
}
} // namespace

void set_module_override(const char* name, const Module& m) {
    for (auto& o : overrides()) {
        if (_stricmp(o.first.c_str(), name) == 0) {
            o.second = m;
            return;
        }
    }
    overrides().emplace_back(name, m);
}

bool get_module(const char* name, Module& out) {
    for (const auto& o : overrides()) {
        if (_stricmp(o.first.c_str(), name) == 0) {
            out = o.second;
            return true;
        }
    }
    HMODULE h = GetModuleHandleA(name);
    if (!h)
        return false;

    const auto base = reinterpret_cast<uintptr_t>(h);
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return false;
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return false;

    out = Module{};
    out.name = name;
    out.base = base;
    out.size = nt->OptionalHeader.SizeOfImage;

    const auto sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        char n[9] = {};
        memcpy(n, sec[i].Name, 8);
        const uintptr_t start = base + sec[i].VirtualAddress;
        const size_t sz = sec[i].Misc.VirtualSize;
        if (!strcmp(n, ".text")) {
            out.text = start;
            out.text_size = sz;
        } else if (!strcmp(n, ".rdata")) {
            out.rdata = start;
            out.rdata_size = sz;
        } else if (!strcmp(n, ".data")) {
            out.data = start;
            out.data_size = sz;
        }
    }
    return out.text != 0;
}

bool wait_module(const char* name, Module& out, unsigned timeout_ms) {
    const ULONGLONG start = GetTickCount64();
    while (GetTickCount64() - start < timeout_ms) {
        if (get_module(name, out))
            return true;
        Sleep(250);
    }
    return false;
}

namespace {
struct Pattern {
    std::vector<int> bytes; // -1 = wildcard
};

bool parse_pattern(const char* s, Pattern& out) {
    out.bytes.clear();
    while (*s) {
        while (*s == ' ')
            ++s;
        if (!*s)
            break;
        if (*s == '?') {
            out.bytes.push_back(-1);
            while (*s == '?')
                ++s;
        } else {
            char* end = nullptr;
            const long v = strtol(s, &end, 16);
            if (end == s || v < 0 || v > 255)
                return false;
            out.bytes.push_back(static_cast<int>(v));
            s = end;
        }
    }
    return !out.bytes.empty() && out.bytes.front() != -1;
}
} // namespace

uintptr_t find_pattern(const Module& m, const char* pattern, size_t* count) {
    if (count)
        *count = 0;
    Pattern p;
    if (!m.valid() || !m.text || !parse_pattern(pattern, p))
        return 0;

    const auto* hay = reinterpret_cast<const uint8_t*>(m.text);
    const size_t n = m.text_size;
    const size_t plen = p.bytes.size();
    if (n < plen)
        return 0;

    const uint8_t first = static_cast<uint8_t>(p.bytes[0]);
    uintptr_t result = 0;
    size_t matches = 0;

    for (size_t i = 0; i + plen <= n; ++i) {
        const void* hit = memchr(hay + i, first, n - plen - i + 1);
        if (!hit)
            break;
        i = static_cast<size_t>(static_cast<const uint8_t*>(hit) - hay);

        bool ok = true;
        for (size_t k = 1; k < plen; ++k) {
            if (p.bytes[k] != -1 && hay[i + k] != static_cast<uint8_t>(p.bytes[k])) {
                ok = false;
                break;
            }
        }
        if (ok) {
            if (!result)
                result = m.text + i;
            ++matches;
            if (!count)
                break; // caller doesn't care about uniqueness
        }
    }
    if (count)
        *count = matches;
    return result;
}

uintptr_t find_qword(uintptr_t begin, size_t size, uint64_t value, size_t start_from) {
    start_from = (start_from + 7) & ~size_t(7);
    for (size_t off = start_from; off + 8 <= size; off += 8) {
        uint64_t v;
        if (!read_raw(begin + off, &v, 8))
            return 0;
        if (v == value)
            return begin + off;
    }
    return 0;
}

void* get_interface(const char* module, const char* interface_name) {
    HMODULE h = GetModuleHandleA(module);
    if (!h)
        return nullptr;
    using CreateInterfaceFn = void*(__cdecl*)(const char*, int*);
    const auto fn = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(h, "CreateInterface"));
    if (!fn)
        return nullptr;
    int rc = 0;
    return fn(interface_name, &rc);
}

} // namespace mem
