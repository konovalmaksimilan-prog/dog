#include "config.hpp"

#include "core/log.hpp"
#include "input.hpp"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace cfg {
namespace {

constexpr const char* kDefaultPath = "C:\\doliprane_cs2\\config.txt";
const char* g_path = kDefaultPath; // tests point this somewhere else so they never overwrite the real config

// named configs: where they live, which one is in use (g_path points at its file once init_configs() ran)
std::string g_root = "C:\\doliprane_cs2";
std::string g_current = "default";
std::string g_current_path;

Settings g;

struct Item {
    const char* name;
    enum Kind { Bool, Int, Float } kind;
    void* ptr;
    int lo = INT_MIN, hi = INT_MAX; // an int's range: what a file or a code puts in is kept inside it
};

std::vector<Item> g_items;
std::vector<Feature*> g_features;
std::vector<int64_t> g_defaults; // every setting's default value, in registry order
int64_t value_of(const Item& it); // below

// Text settings: saved and loaded with the others, left out of exported codes (they are your own texts).
struct TextItem {
    const char* name;
    char* buf;
    size_t cap;
};
std::vector<TextItem> g_texts;
template <size_t N>
void add_text(const char* n, char (&buf)[N]) {
    g_texts.push_back({n, buf, N});
}

void add_bool(const char* n, bool& v) { g_items.push_back({n, Item::Bool, &v}); }
void add_int(const char* n, int& v, int lo = INT_MIN, int hi = INT_MAX) { g_items.push_back({n, Item::Int, &v, lo, hi}); }
void add_float(const char* n, float& v) { g_items.push_back({n, Item::Float, &v}); }

// A colour is four ints. Names must be string literals (kept by pointer).
void add_rgba(const char* nr, const char* ng, const char* nb, const char* na, Rgba& c) {
    add_int(nr, c.r, 0, 255);
    add_int(ng, c.g, 0, 255);
    add_int(nb, c.b, 0, 255);
    add_int(na, c.a, 0, 255);
}

// The colours the menu starts with, and "Reset all settings" goes back to (src/default_colors.inc, written by tools/gen_default_colors.py from
// a saved config). Each is one registry key and its value; the rest of the defaults are the member initialisers in config.hpp.
struct DefaultValue {
    const char* key;
    int value;
};
constexpr DefaultValue kDefaultColors[] = {
#include "default_colors.inc"
};

// Each feature stores "<name>.enabled / .key / .mode". Names must be string literals (kept by pointer).
void add_feature(const char* en, const char* key, const char* mode, Feature& f) {
    add_bool(en, f.enabled);
    add_int(key, f.bind.key, 0, 255);
    add_int(mode, f.bind.mode, 0, 2);
    g_features.push_back(&f);
}

// A colour under a prefix: Q.r Q.g Q.b Q.a. The prefix has to be a string literal (the names are kept by pointer).
#define RGBA_KEYS(Q, c) add_rgba(Q ".r", Q ".g", Q ".b", Q ".a", c);

// Puts the default colours into the settings (the registry has to be built: the keys are looked up in it).
void apply_default_colors() {
    for (const DefaultValue& d : kDefaultColors) {
        for (const Item& it : g_items) {
            if (it.kind == Item::Int && std::strcmp(it.name, d.key) == 0) {
                *static_cast<int*>(it.ptr) = d.value;
                break;
            }
        }
    }
}

void build_registry() {
    if (!g_items.empty())
        return;
    add_bool("master", g.master);
    add_int("menu_key", g.menu_key, 0, 255);
    add_int("unload_key", g.unload_key, 0, 255);
    add_feature("bhop.enabled", "bhop.key", "bhop.mode", g.bhop);
    add_int("menu.color", g.menu_color, 0, 32);
    add_int("menu.scale", g.menu_scale, 100, 200);
    add_bool("paranoid", g.paranoid);
    apply_default_colors();
    for (const Item& it : g_items)
        g_defaults.push_back(value_of(it));
}

} // namespace

// ---- values -------------------------------------------------------------------------------------------------------------------------
namespace {

constexpr double kFloatLimit = 1.0e6; // no setting is anywhere near; a value past it is junk

// A setting's value as one integer: a bool 0 / 1, an int itself, a float to four decimals (what config files keep).
int64_t value_of(const Item& it) {
    switch (it.kind) {
    case Item::Bool: return *static_cast<bool*>(it.ptr) ? 1 : 0;
    case Item::Int: return *static_cast<int*>(it.ptr);
    default: {
        const double v = static_cast<double>(*static_cast<float*>(it.ptr)) * 10000.0;
        return static_cast<int64_t>(v < 0 ? v - 0.5 : v + 0.5);
    }
    }
}

// Puts a value in, kept inside the setting's range (a colour 0 ... 255, a key 0 ... 255, a bind mode 0 ... 2).
void set_value(const Item& it, int64_t v) {
    switch (it.kind) {
    case Item::Bool: *static_cast<bool*>(it.ptr) = v != 0; break;
    case Item::Int: *static_cast<int*>(it.ptr) = static_cast<int>(std::clamp<int64_t>(v, it.lo, it.hi)); break;
    default: *static_cast<float*>(it.ptr) = static_cast<float>(std::clamp(static_cast<double>(v) / 10000.0, -kFloatLimit, kFloatLimit)); break;
    }
}

// A value as a config file writes it ("1", "-42", "12.5000"). False (nothing changed) when it is not a number.
bool set_text_value(const Item& it, const char* text) {
    char* end = nullptr;
    const double d = std::strtod(text, &end);
    if (end == text || !std::isfinite(d))
        return false;
    switch (it.kind) {
    case Item::Bool: *static_cast<bool*>(it.ptr) = d != 0.0; break;
    case Item::Int: *static_cast<int*>(it.ptr) = static_cast<int>(std::clamp(std::trunc(d), static_cast<double>(it.lo), static_cast<double>(it.hi))); break;
    default: *static_cast<float*>(it.ptr) = static_cast<float>(std::clamp(d, -kFloatLimit, kFloatLimit)); break;
    }
    return true;
}

uint32_t fnv(const void* data, size_t n, uint32_t h = 2166136261u) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i)
        h = (h ^ p[i]) * 16777619u;
    return h;
}

const Item* find_item(const std::string& key) {
    for (const Item& it : g_items)
        if (key == it.name)
            return &it;
    return nullptr;
}

TextItem* find_text(const std::string& key) {
    for (TextItem& t : g_texts)
        if (key == t.name)
            return &t;
    return nullptr;
}

// What stays as it is on the PC that imports a code: the menu and unload keys, the menu size, where the boxes sit, the rich presence
// switch, and every text setting (your own texts).
bool personal(const char* name) {
    static const char* const kKeep[] = {"menu_key", "unload_key", "menu.scale", "graph.x", "graph.y", "keys.x", "keys.y", "media.x", "media.y", "media.zoom", "watermark.x", "watermark.y", "watermark.zoom", "bomb.x", "bomb.y", "radar.x", "radar.y", "discord.enabled"};
    for (const char* k : kKeep)
        if (std::strcmp(k, name) == 0)
            return true;
    return false;
}

// "key=value" lines (a config file, or a config pasted into Import). Lines without '=' (the "#" header, blank ones) are skipped.
struct Lines {
    std::vector<std::pair<const Item*, std::string>> values;
    std::vector<std::pair<TextItem*, std::string>> texts;
    std::vector<std::pair<std::string, std::string>> extras;
    int unknown = 0;
};

// ---- the extras (config.hpp: kExtraNames) --------------------------------------------------------------------------------------------
std::mutex g_extras_lock;
std::vector<std::pair<std::string, std::string>> g_extras; // name, its line of text
std::atomic<unsigned> g_extras_gen{0};

bool is_extra(const std::string& key) {
    for (int i = 0; i < kExtraCount; ++i)
        if (kExtraNames[i] && key == kExtraNames[i])
            return true;
    return false;
}

// A name from an earlier version that lives on under another one.
std::string current_key(std::string key) {
    if (key == "esp.spectators") // the spectator list, from when it was part of the ESP
        return "hud.spectators";
    return key;
}

Lines parse_lines(const std::string& text) {
    Lines out;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
            line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos || line[0] == '#')
            continue;
        std::string key = line.substr(0, eq);
        while (!key.empty() && key.back() == ' ')
            key.pop_back();
        while (!key.empty() && key.front() == ' ')
            key.erase(key.begin());
        key = current_key(key);
        const std::string val = line.substr(eq + 1);
        if (TextItem* t = find_text(key))
            out.texts.emplace_back(t, val);
        else if (const Item* it = find_item(key))
            out.values.emplace_back(it, val);
        else if (is_extra(key))
            out.extras.emplace_back(key, val);
        else
            ++out.unknown;
    }
    return out;
}

// Every value and text in one number: the autosave saves when it changed.
uint32_t state_signature() {
    uint32_t h = 2166136261u;
    for (const Item& it : g_items) {
        const int64_t v = value_of(it);
        h = fnv(&v, sizeof(v), h);
    }
    for (const TextItem& t : g_texts)
        h = fnv(t.buf, strnlen(t.buf, t.cap), h);
    std::lock_guard<std::mutex> l(g_extras_lock);
    for (const auto& [name, value] : g_extras)
        h = fnv(value.data(), value.size(), fnv(name.data(), name.size(), h));
    return h;
}

uint32_t g_saved_sig = 0; // the state the config file holds (after a load or a save)
bool g_saved_sig_valid = false;
bool g_pending = false;   // the settings differ from the file since g_pending_since
uint32_t g_pending_sig = 0;
uint64_t g_pending_since = 0;

void mark_saved() {
    g_saved_sig = state_signature();
    g_saved_sig_valid = true;
    g_pending = false;
}

} // namespace

Settings& get() {
    build_registry();
    return g;
}

void set_path(const char* path) { g_path = path ? path : kDefaultPath; }

void reset_defaults() {
    build_registry();
    g = Settings{};
    apply_default_colors();
    {
        std::lock_guard<std::mutex> l(g_extras_lock);
        g_extras.clear();
    }
    g_extras_gen.fetch_add(1);
}

void set_extra(const char* name, const std::string& value) {
    std::lock_guard<std::mutex> l(g_extras_lock);
    for (auto& e : g_extras)
        if (e.first == name) {
            e.second = value;
            return;
        }
    g_extras.emplace_back(name, value);
}

std::string extra(const char* name) {
    std::lock_guard<std::mutex> l(g_extras_lock);
    for (const auto& e : g_extras)
        if (e.first == name)
            return e.second;
    return {};
}

unsigned extras_generation() { return g_extras_gen.load(); }

bool save() {
    build_registry();
    if (g_path == kDefaultPath)
        CreateDirectoryA("C:\\doliprane_cs2", nullptr);
    if (g_path == g_current_path.c_str()) { // a named config: its folders
        CreateDirectoryA(g_root.c_str(), nullptr);
        CreateDirectoryA((g_root + "\\configs").c_str(), nullptr);
    }
    FILE* f = nullptr;
    if (fopen_s(&f, g_path, "w") != 0 || !f)
        return false;
    fprintf(f, "# doliprane config\n");
    for (const Item& it : g_items) {
        switch (it.kind) {
        case Item::Bool: fprintf(f, "%s=%d\n", it.name, *static_cast<bool*>(it.ptr) ? 1 : 0); break;
        case Item::Int: fprintf(f, "%s=%d\n", it.name, *static_cast<int*>(it.ptr)); break;
        case Item::Float: fprintf(f, "%s=%.4f\n", it.name, *static_cast<float*>(it.ptr)); break;
        }
    }
    for (const TextItem& t : g_texts) {
        std::string v(t.buf, strnlen(t.buf, t.cap));
        for (char& ch : v)
            if (ch == '\n' || ch == '\r')
                ch = ' ';
        fprintf(f, "%s=%s\n", t.name, v.c_str());
    }
    {
        std::lock_guard<std::mutex> l(g_extras_lock);
        for (const auto& [name, value] : g_extras)
            if (!value.empty())
                fprintf(f, "%s=%s\n", name.c_str(), value.c_str());
    }
    const bool ok = fflush(f) == 0;
    fclose(f);
    if (ok)
        mark_saved();
    return ok;
}

void load() {
    reset_defaults();
    std::string text;
    FILE* f = nullptr;
    if (fopen_s(&f, g_path, "rb") != 0 || !f) {
        LOGI("no config file yet (%s), using defaults", g_path);
        mark_saved(); // nothing to write until something changes
        return;
    }
    char buf[4096];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        text.append(buf, n);
    fclose(f);
    const Lines lines = parse_lines(text);
    int applied = 0;
    for (const auto& [it, val] : lines.values)
        applied += set_text_value(*it, val.c_str()) ? 1 : 0;
    for (const auto& [t, val] : lines.texts) {
        strncpy_s(t->buf, t->cap, val.c_str(), _TRUNCATE);
        ++applied;
    }
    for (const auto& [name, val] : lines.extras) {
        set_extra(name.c_str(), val);
        ++applied;
    }
    g_extras_gen.fetch_add(1);
    mark_saved();
    LOGI("config loaded (%d values%s)", applied, lines.unknown ? ", some names this version does not have were skipped" : "");
}

bool autosave(uint64_t now_ms) {
    build_registry();
    static uint64_t last_check = 0;
    if (now_ms - last_check < 500)
        return false;
    last_check = now_ms;
    const uint32_t sig = state_signature();
    if (!g_saved_sig_valid) { // nothing was loaded or saved yet: this is the starting point
        g_saved_sig = sig;
        g_saved_sig_valid = true;
        return false;
    }
    if (sig == g_saved_sig) {
        g_pending = false;
        return false;
    }
    if (!g_pending || sig != g_pending_sig) { // still being changed (a slider dragged): wait until it rests
        g_pending = true;
        g_pending_sig = sig;
        g_pending_since = now_ms;
        return false;
    }
    if (now_ms - g_pending_since < 1000)
        return false;
    if (save())
        return true;
    static bool warned = false;
    if (!warned) {
        warned = true;
        LOGW("config: the autosave could not write %s", g_path);
    }
    mark_saved(); // not again and again
    return false;
}

// ---- named configs -------------------------------------------------------------------------------------------------------------------
namespace {

std::string configs_dir() { return g_root + "\\configs"; }
std::string config_file(const std::string& name) { return configs_dir() + "\\" + name + ".txt"; }
std::string current_file() { return g_root + "\\current_config.txt"; }

bool file_exists(const std::string& path) {
    const DWORD a = GetFileAttributesA(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::string lowered(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// The config in use: save() / load() go to its file, and it is remembered for the next start.
void use_config(const std::string& name) {
    g_current = name;
    g_current_path = config_file(name);
    g_path = g_current_path.c_str();
    CreateDirectoryA(g_root.c_str(), nullptr);
    FILE* f = nullptr;
    if (fopen_s(&f, current_file().c_str(), "w") == 0 && f) {
        fprintf(f, "%s\n", name.c_str());
        fclose(f);
    }
}

bool name_taken(const std::string& name) {
    for (const std::string& n : configs())
        if (lowered(n) == lowered(name))
            return true;
    return false;
}

// `base` if it is free, else "base 2", "base 3" ... (a base that already ends in a number counts on from it: "legit 2" -> "legit 3";
// shortened to fit 32 characters). An invalid base becomes "imported".
std::string unique_name(std::string base) {
    if (!valid_config_name(base))
        base = "imported";
    if (!name_taken(base))
        return base;
    int first = 2;
    const size_t space = base.find_last_of(' ');
    if (space != std::string::npos && space + 1 < base.size() && space + 4 >= base.size() &&
        base.find_first_not_of("0123456789", space + 1) == std::string::npos) {
        first = std::atoi(base.c_str() + space + 1) + 1;
        base.resize(space);
    }
    for (int i = first; i < first + 1000; ++i) {
        const std::string tail = " " + std::to_string(i);
        std::string stem = base.substr(0, 32 - tail.size());
        while (!stem.empty() && stem.back() == ' ')
            stem.pop_back();
        const std::string name = stem + tail;
        if (valid_config_name(name) && !name_taken(name))
            return name;
    }
    return base;
}

} // namespace

void set_config_root(const char* folder) { g_root = folder ? folder : "C:\\doliprane_cs2"; }

bool valid_config_name(const std::string& name) {
    if (name.empty() || name.size() > 32 || name.front() == ' ' || name.back() == ' ')
        return false;
    for (const char c : name)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != ' ' && c != '-' && c != '_')
            return false;
    return true;
}

std::vector<std::string> configs() {
    std::vector<std::string> out;
    WIN32_FIND_DATAA fd{};
    const HANDLE h = FindFirstFileA((configs_dir() + "\\*.txt").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            std::string name = fd.cFileName;
            if (name.size() > 4)
                name.resize(name.size() - 4); // ".txt"
            if (valid_config_name(name))
                out.push_back(name);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return lowered(a) < lowered(b); });
    return out;
}

const std::string& current_config() { return g_current; }

void init_configs() {
    CreateDirectoryA(g_root.c_str(), nullptr);
    CreateDirectoryA(configs_dir().c_str(), nullptr);
    // the first time: the single config of before becomes "default" (copied: the old file stays where it was)
    const std::string old = g_root + "\\config.txt";
    if (configs().empty() && file_exists(old)) {
        if (CopyFileA(old.c_str(), config_file("default").c_str(), TRUE))
            LOGI("config: your config.txt is now the config \"default\" (configs\\default.txt; config.txt is kept)");
    }
    // the one in use: remembered, else the first there is, else "default" (written at the first save)
    std::string name;
    FILE* f = nullptr;
    if (fopen_s(&f, current_file().c_str(), "r") == 0 && f) {
        char line[64] = {};
        if (fgets(line, sizeof(line), f)) {
            name = line;
            while (!name.empty() && (name.back() == '\n' || name.back() == '\r'))
                name.pop_back();
        }
        fclose(f);
    }
    if (!valid_config_name(name) || !file_exists(config_file(name))) {
        const std::vector<std::string> all = configs();
        name = all.empty() ? "default" : all.front();
    }
    use_config(name);
    LOGI("config: using \"%s\"", name.c_str());
}

ConfigResult create_config(const std::string& name) {
    if (!valid_config_name(name))
        return ConfigResult::BadName;
    if (name_taken(name))
        return ConfigResult::Exists;
    return save_config(name);
}

ConfigResult save_config(const std::string& name) {
    if (!valid_config_name(name))
        return ConfigResult::BadName;
    use_config(name);
    if (!save())
        return ConfigResult::Failed;
    LOGI("config: saved \"%s\"", name.c_str());
    return ConfigResult::Ok;
}

ConfigResult load_config(const std::string& name) {
    if (!valid_config_name(name))
        return ConfigResult::BadName;
    if (!file_exists(config_file(name)))
        return ConfigResult::Missing;
    use_config(name);
    load();
    LOGI("config: loaded \"%s\"", name.c_str());
    return ConfigResult::Ok;
}

ConfigResult rename_config(const std::string& from, const std::string& to) {
    if (!valid_config_name(from) || !valid_config_name(to))
        return ConfigResult::BadName;
    if (!file_exists(config_file(from)))
        return ConfigResult::Missing;
    if (from == to)
        return ConfigResult::Ok;
    if (lowered(from) != lowered(to) && name_taken(to)) // only the case changes: the same file
        return ConfigResult::Exists;
    if (!MoveFileA(config_file(from).c_str(), config_file(to).c_str()))
        return ConfigResult::Failed;
    if (from == g_current)
        use_config(to);
    LOGI("config: \"%s\" renamed to \"%s\"", from.c_str(), to.c_str());
    return ConfigResult::Ok;
}

ConfigResult delete_config(const std::string& name) {
    if (!valid_config_name(name))
        return ConfigResult::BadName;
    if (!file_exists(config_file(name)))
        return ConfigResult::Missing;
    if (!DeleteFileA(config_file(name).c_str()))
        return ConfigResult::Failed;
    LOGI("config: deleted \"%s\"", name.c_str());
    if (name == g_current) {
        // The one in use went: the first one left is loaded (so the autosave never writes these settings over it); with none left,
        // these settings become "default".
        const std::vector<std::string> all = configs();
        if (!all.empty()) {
            load_config(all.front());
        } else {
            use_config("default");
            save();
        }
    }
    return ConfigResult::Ok;
}

// ---- export / import -------------------------------------------------------------------------------------------------------------------
namespace {

// What Export writes: "dlp3." and Crockford's base32 (digits and capitals without I L O U). Chat apps format nothing in it (the "dlp2."
// codes were base64url, and Discord / WhatsApp take the text between two "_" for italics and drop them: the code arrived "damaged").
// It reads in any case, O / I / L as 0 / 1 / 1, and anything else in it (spaces, line breaks, invisible characters a chat added, the
// backticks of a code block) is skipped: the code says how long it is, so text after it is left alone too.
constexpr const char* kCodePrefix = "dlp3.";
constexpr const char* kV2Prefix = "dlp2.";  // the first codes of this kind (base64url): still read when they arrive whole
constexpr const char* kOldPrefix = "dlp1."; // the share codes of before: tied to the build that made them, they cannot be read
constexpr uint8_t kCodeVersion = 3;
constexpr uint8_t kV2Version = 2;
constexpr char kB32[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

// A setting in a code: the FNV-1a of its name with the kind in the two low bits. A build reads what it knows and skips the rest,
// so codes work between versions (the tests check that no two settings of this build share an id).
uint32_t code_id(const char* name, int kind) { return (fnv(name, std::strlen(name)) & ~3u) | static_cast<uint32_t>(kind & 3); }

void put_varint(std::vector<uint8_t>& out, uint64_t v) {
    while (v >= 0x80) {
        out.push_back(static_cast<uint8_t>(v | 0x80));
        v >>= 7;
    }
    out.push_back(static_cast<uint8_t>(v));
}

bool get_varint(const std::vector<uint8_t>& in, size_t& at, uint64_t& v) {
    v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (at >= in.size())
            return false;
        const uint8_t b = in[at++];
        v |= static_cast<uint64_t>(b & 0x7F) << shift;
        if (!(b & 0x80))
            return true;
    }
    return false;
}

void put_u32(std::vector<uint8_t>& out, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<uint8_t>(v >> (8 * i)));
}

bool get_u32(const std::vector<uint8_t>& in, size_t& at, uint32_t& v) {
    if (at + 4 > in.size())
        return false;
    v = 0;
    for (int i = 0; i < 4; ++i)
        v |= static_cast<uint32_t>(in[at + i]) << (8 * i);
    at += 4;
    return true;
}

uint64_t zigzag(int64_t v) { return (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63); }
int64_t unzigzag(uint64_t v) { return static_cast<int64_t>(v >> 1) ^ -static_cast<int64_t>(v & 1); }

const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

std::string base64url(const std::vector<uint8_t>& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); i += 3) {
        const uint32_t n = (static_cast<uint32_t>(in[i]) << 16) | (i + 1 < in.size() ? static_cast<uint32_t>(in[i + 1]) << 8 : 0u) |
                           (i + 2 < in.size() ? static_cast<uint32_t>(in[i + 2]) : 0u);
        out += kB64[(n >> 18) & 63];
        out += kB64[(n >> 12) & 63];
        if (i + 1 < in.size())
            out += kB64[(n >> 6) & 63];
        if (i + 2 < in.size())
            out += kB64[n & 63];
    }
    return out;
}

bool unbase64url(const std::string& in, std::vector<uint8_t>& out) {
    out.clear();
    uint32_t acc = 0;
    int bits = 0;
    for (const char c : in) {
        const char* at = c ? std::strchr(kB64, c) : nullptr;
        if (!at)
            return false;
        acc = (acc << 6) | static_cast<uint32_t>(at - kB64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((acc >> bits) & 0xFF));
        }
    }
    return true;
}

// A base32 symbol's value, or -1 for anything that is not one (skipped when reading).
int b32_value(char c) {
    if (c >= 'a' && c <= 'z')
        c = static_cast<char>(c - 'a' + 'A');
    if (c == 'O')
        return 0;
    if (c == 'I' || c == 'L')
        return 1;
    const char* at = c ? std::strchr(kB32, c) : nullptr;
    return at ? static_cast<int>(at - kB32) : -1;
}

std::string base32(const std::vector<uint8_t>& in) {
    std::string out;
    uint32_t acc = 0;
    int bits = 0;
    for (const uint8_t b : in) {
        acc = (acc << 8) | b;
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            out += kB32[(acc >> bits) & 31];
        }
        acc &= (1u << bits) - 1;
    }
    if (bits > 0)
        out += kB32[(acc << (5 - bits)) & 31];
    return out;
}

// A version 3 code's bytes from the text after its prefix: the first two bytes say how many follow; symbols are read until that many
// came, everything that is not a symbol is skipped. Empty when the text runs out first.
std::vector<uint8_t> read_v3(const std::string& text, size_t from) {
    std::vector<uint8_t> out;
    size_t need = 2;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = from; i < text.size() && out.size() < need; ++i) {
        const int v = b32_value(text[i]);
        if (v < 0)
            continue;
        acc = (acc << 5) | static_cast<uint32_t>(v);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((acc >> bits) & 0xFF));
            acc &= (1u << bits) - 1;
            if (out.size() == 2)
                need = 2 + (static_cast<size_t>(out[0]) | (static_cast<size_t>(out[1]) << 8));
        }
    }
    if (out.size() < 2 || out.size() != need)
        return {};
    return out;
}

// The bytes both versions share: version, name, the settings, a checksum.
std::vector<uint8_t> payload(uint8_t version, const std::string& name, const std::vector<std::pair<uint32_t, int64_t>>& entries) {
    std::vector<uint8_t> body;
    body.push_back(version);
    const std::string n = name.substr(0, 32);
    body.push_back(static_cast<uint8_t>(n.size()));
    body.insert(body.end(), n.begin(), n.end());
    put_varint(body, entries.size());
    for (const auto& [id, v] : entries) {
        put_u32(body, id);
        put_varint(body, zigzag(v));
    }
    put_u32(body, fnv(body.data(), body.size()));
    return body;
}

std::string encode(const std::string& name, const std::vector<std::pair<uint32_t, int64_t>>& entries, int version = kCodeVersion) {
    std::vector<uint8_t> body = payload(static_cast<uint8_t>(version), name, entries);
    if (version == kV2Version)
        return std::string(kV2Prefix) + base64url(body);
    std::vector<uint8_t> framed{static_cast<uint8_t>(body.size() & 0xFF), static_cast<uint8_t>((body.size() >> 8) & 0xFF)};
    framed.insert(framed.end(), body.begin(), body.end());
    return std::string(kCodePrefix) + base32(framed);
}

// What a code or a pasted config holds, read without touching the settings.
struct Parsed {
    ImportStatus status = ImportStatus::NotACode;
    std::string name;
    std::vector<std::pair<const Item*, int64_t>> values; // from a code
    Lines lines;                                         // from pasted "key=value" lines
    bool from_lines = false;
    int unknown = 0;
};

Parsed parse(const std::string& text) {
    Parsed p;
    std::string squeezed; // a code with spaces or line breaks in it (a chat wrapped it) still reads
    for (const char c : text)
        if (!std::isspace(static_cast<unsigned char>(c)))
            squeezed += c;
    if (squeezed.empty()) {
        p.status = ImportStatus::Empty;
        return p;
    }
    std::string lower = text;
    for (char& c : lower)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const size_t v3 = lower.find(kCodePrefix);
    const size_t start = v3 != std::string::npos ? v3 : squeezed.find(kV2Prefix);
    if (start == std::string::npos) {
        if (lower.find(kOldPrefix) != std::string::npos) {
            p.status = ImportStatus::OldCode;
            return p;
        }
        // not a code: maybe a config file's text ("key=value" lines)
        p.lines = parse_lines(text);
        p.unknown = p.lines.unknown;
        p.from_lines = true;
        p.status = p.lines.values.empty() ? ImportStatus::NotACode : ImportStatus::Ok;
        return p;
    }
    std::vector<uint8_t> body;
    p.status = ImportStatus::Damaged;
    uint8_t version = kCodeVersion;
    if (v3 != std::string::npos) {
        body = read_v3(text, v3 + std::strlen(kCodePrefix));
        if (body.size() < 2)
            return p;
        body.erase(body.begin(), body.begin() + 2); // the length
    } else {
        version = kV2Version;
        std::string b64; // (invisible characters a chat put in are skipped; a "_" it took away cannot come back)
        for (size_t i = start + std::strlen(kV2Prefix); i < squeezed.size() && squeezed[i]; ++i) {
            if (static_cast<unsigned char>(squeezed[i]) >= 0x80)
                continue;
            if (!std::strchr(kB64, squeezed[i]))
                break;
            b64 += squeezed[i];
        }
        if (!unbase64url(b64, body))
            return p;
    }
    if (body.size() < 7)
        return p;
    size_t tail = body.size() - 4;
    uint32_t sum = 0;
    if (!get_u32(body, tail, sum) || sum != fnv(body.data(), body.size() - 4))
        return p;
    body.resize(body.size() - 4);
    if (body[0] != version)
        return p;
    size_t at = 1;
    const size_t name_len = body[at++];
    if (at + name_len > body.size())
        return p;
    p.name.assign(reinterpret_cast<const char*>(body.data() + at), name_len);
    at += name_len;
    uint64_t count = 0;
    if (!get_varint(body, at, count) || count > 100000)
        return p;
    std::unordered_map<uint32_t, const Item*> ids;
    for (const Item& it : g_items)
        ids.emplace(code_id(it.name, it.kind), &it);
    for (uint64_t i = 0; i < count; ++i) {
        uint32_t id = 0;
        uint64_t z = 0;
        if (!get_u32(body, at, id) || !get_varint(body, at, z))
            return p;
        const auto found = ids.find(id);
        if (found == ids.end() || personal(found->second->name))
            ++p.unknown; // a setting this version does not have (or one that stays this PC's)
        else
            p.values.emplace_back(found->second, unzigzag(z));
    }
    if (at != body.size())
        return p;
    p.status = ImportStatus::Ok;
    return p;
}

} // namespace

std::string export_code() {
    build_registry();
    const std::vector<int64_t>& defaults = g_defaults;
    std::vector<std::pair<uint32_t, int64_t>> entries;
    for (size_t i = 0; i < g_items.size(); ++i) {
        const Item& it = g_items[i];
        const int64_t v = value_of(it);
        if (!personal(it.name) && v != defaults[i]) // only what differs from the defaults: short codes
            entries.emplace_back(code_id(it.name, it.kind), v);
    }
    return encode(g_current, entries);
}

std::string encode_code_for_tests(const std::string& name, const std::vector<CodeEntryForTests>& entries, int version) {
    std::vector<std::pair<uint32_t, int64_t>> raw;
    for (const CodeEntryForTests& e : entries)
        raw.emplace_back(code_id(e.key.c_str(), e.kind), e.value);
    return encode(name, raw, version);
}

bool code_ids_unique() {
    build_registry();
    std::unordered_map<uint32_t, const char*> seen;
    for (const Item& it : g_items)
        if (!seen.emplace(code_id(it.name, it.kind), it.name).second) {
            LOGW("config: \"%s\" and \"%s\" share a code id", it.name, seen[code_id(it.name, it.kind)]);
            return false;
        }
    return true;
}

ImportResult import_code(const std::string& text) {
    build_registry();
    const Parsed p = parse(text);
    ImportResult r;
    r.status = p.status;
    r.name = p.name;
    r.unknown = p.unknown;
    if (p.status != ImportStatus::Ok)
        return r; // nothing changed

    // the defaults, then what the code says; what belongs to this PC stays
    std::vector<int64_t> mine;
    mine.reserve(g_items.size());
    for (const Item& it : g_items)
        mine.push_back(value_of(it));
    std::vector<std::string> my_texts;
    for (const TextItem& t : g_texts)
        my_texts.emplace_back(t.buf, strnlen(t.buf, t.cap));
    reset_defaults();
    for (size_t i = 0; i < g_items.size(); ++i)
        if (personal(g_items[i].name))
            set_value(g_items[i], mine[i]);
    for (size_t i = 0; i < g_texts.size(); ++i)
        strncpy_s(g_texts[i].buf, g_texts[i].cap, my_texts[i].c_str(), _TRUNCATE);
    if (p.from_lines) {
        for (const auto& [it, val] : p.lines.values)
            if (!personal(it->name) && set_text_value(*it, val.c_str()))
                ++r.applied;
    } else {
        for (const auto& [it, v] : p.values) {
            set_value(*it, v);
            ++r.applied;
        }
    }
    LOGI("config: imported %d settings (%d skipped)", r.applied, r.unknown);
    return r;
}

ImportResult import_as_config(const std::string& text) {
    ImportResult r = import_code(text);
    if (r.status != ImportStatus::Ok)
        return r;
    r.name = unique_name(r.name);
    if (save_config(r.name) != ConfigResult::Ok)
        r.status = ImportStatus::SaveFailed;
    return r;
}

bool get_setting(const std::string& name, double& out) {
    for (const Item& it : g_items) {
        if (name != it.name)
            continue;
        switch (it.kind) {
        case Item::Bool: out = *static_cast<bool*>(it.ptr) ? 1.0 : 0.0; break;
        case Item::Int: out = *static_cast<int*>(it.ptr); break;
        case Item::Float: out = *static_cast<float*>(it.ptr); break;
        }
        return true;
    }
    return false;
}

int setting_kind(const std::string& name) {
    for (const Item& it : g_items)
        if (name == it.name)
            return it.kind == Item::Bool ? 1 : it.kind == Item::Int ? 2 : 3;
    return 0;
}

bool set_setting(const std::string& name, double value) {
    if (!std::isfinite(value))
        return false;
    for (const Item& it : g_items) {
        if (name != it.name)
            continue;
        switch (it.kind) {
        case Item::Bool: *static_cast<bool*>(it.ptr) = value != 0.0; break;
        case Item::Int: *static_cast<int*>(it.ptr) = static_cast<int>(std::clamp(std::round(value), static_cast<double>(it.lo), static_cast<double>(it.hi))); break;
        case Item::Float: *static_cast<float*>(it.ptr) = static_cast<float>(value); break;
        }
        return true;
    }
    return false;
}

std::vector<std::string> setting_names() {
    std::vector<std::string> out;
    out.reserve(g_items.size());
    for (const Item& it : g_items)
        out.emplace_back(it.name);
    return out;
}

void update_binds() {
    build_registry();
    for (Feature* f : g_features) {
        if (!g.master || !f->enabled) {
            f->live = false;
            continue;
        }
        const Bind& b = f->bind;
        if (b.key == 0 || b.mode == static_cast<int>(BindMode::Always)) {
            f->live = true;
        } else if (b.mode == static_cast<int>(BindMode::Hold)) {
            f->live = input::down(b.key);
        } else { // Toggle
            if (input::pressed(b.key))
                f->bind.toggled = !f->bind.toggled;
            f->live = f->bind.toggled;
        }
    }
}

} // namespace cfg
