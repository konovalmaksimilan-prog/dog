#include "schema.hpp"

#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "offsets.hpp"

#include <cstring>
#include <string>
#include <unordered_map>

namespace schema {
namespace {

// Layout verified offline against client.dll's static schema data (C_BaseEntity, CCSPlayer_MovementServices,
// C_CSPlayerPawn: every field offset matched the dumper):
//   class info: +0x08 name* | +0x24 u16 field count | +0x30 field array
//   field (0x20 bytes): +0x00 name* | +0x10 i32 offset
constexpr uintptr_t kInfoNameOff = 0x08;
constexpr uintptr_t kInfoCountOff = 0x24;
constexpr uintptr_t kInfoFieldsOff = 0x30;
constexpr uintptr_t kFieldStride = 0x20;
constexpr uintptr_t kFieldOffsetOff = 0x10;

mem::Module g_client;
std::unordered_map<std::string, uintptr_t> g_class_cache;

bool plausible_info(uintptr_t info) {
    uint16_t count = 0;
    uintptr_t fields = 0;
    if (!mem::read(info + kInfoCountOff, count) || !mem::read(info + kInfoFieldsOff, fields))
        return false;
    if (count == 0 || count > 4096 || !g_client.contains(fields))
        return false;
    uintptr_t first_name = 0;
    char buf[96];
    return mem::read(fields, first_name) && mem::read_cstr(first_name, buf, sizeof(buf));
}

// Finds the class-info struct for `cls` by locating its name string and the static pointer to it.
uintptr_t find_class(const char* cls) {
    const auto cached = g_class_cache.find(cls);
    if (cached != g_class_cache.end())
        return cached->second;

    uintptr_t result = 0;
    const size_t len = strlen(cls);
    const auto* rd = reinterpret_cast<const uint8_t*>(g_client.rdata);

    // the name on its own: not the end of a longer one (the byte before it is no name character; most are 0, C_EconEntity's is 0xFF)
    const auto name_char = [](uint8_t ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_'; };
    for (size_t i = 1; i + len + 1 <= g_client.rdata_size && !result; ++i) {
        if (rd[i] != static_cast<uint8_t>(cls[0]) || name_char(rd[i - 1]) || memcmp(rd + i, cls, len) != 0 || rd[i + len] != 0)
            continue;
        const uintptr_t str = g_client.rdata + i;

        size_t pos = 0;
        for (int guard = 0; guard < 16 && !result; ++guard) {
            const uintptr_t ptr_loc = mem::find_qword(g_client.data, g_client.data_size, str, pos);
            if (!ptr_loc)
                break;
            pos = static_cast<size_t>(ptr_loc - g_client.data) + 8;
            const uintptr_t info = ptr_loc - kInfoNameOff;
            if (plausible_info(info))
                result = info;
        }
    }
    g_class_cache[cls] = result;
    return result;
}

} // namespace

int find_offset(const char* class_name, const char* field_name) {
    if (!g_client.valid() && !mem::get_module("client.dll", g_client))
        return -1;
    const uintptr_t info = find_class(class_name);
    if (!info)
        return -1;

    uint16_t count = 0;
    uintptr_t fields = 0;
    mem::read(info + kInfoCountOff, count);
    mem::read(info + kInfoFieldsOff, fields);

    for (uint16_t i = 0; i < count; ++i) {
        const uintptr_t entry = fields + static_cast<uintptr_t>(i) * kFieldStride;
        uintptr_t name_ptr = 0;
        if (!mem::read(entry, name_ptr))
            continue;
        char buf[96];
        if (!mem::read_cstr(name_ptr, buf, sizeof(buf)))
            continue;
        if (strcmp(buf, field_name) == 0) {
            int32_t off = 0;
            if (mem::read(entry + kFieldOffsetOff, off) && off >= 0 && off < 0x100000)
                return off;
            return -1;
        }
    }
    return -1;
}

int validate() {
    struct Entry {
        const char* cls;
        const char* field;
        int* target;
        int fallback;
    };
    static Entry entries[] = {
#define X(cls, field, def) {#cls, #field, &off::cls##_##field, def},
        SCHEMA_FIELDS(X)
#undef X
    };

    int corrected = 0, confirmed = 0, unknown = 0;
    for (auto& e : entries) {
        const int found = find_offset(e.cls, e.field);
        if (found < 0) {
            ++unknown;
            LOGW("schema: %s::%s not found in the class tables, keeping generated 0x%X", e.cls, e.field, e.fallback);
        } else if (found != *e.target) {
            LOGW("schema: %s::%s generated 0x%X but the game says 0x%X -> using the game value", e.cls, e.field, *e.target, found);
            *e.target = found;
            ++corrected;
        } else {
            ++confirmed;
        }
    }
    LOGI("schema: %d offsets confirmed, %d corrected, %d not verifiable", confirmed, corrected, unknown);
    return corrected;
}

} // namespace schema
