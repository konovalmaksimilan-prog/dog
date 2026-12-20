#include "lua_api.hpp"
#include "lua_prelude.inc"

// Lua is built as C++ (see the project file): its headers without extern "C", its errors are C++ exceptions.
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../features/movement.hpp"
#include "../input.hpp"
#include "../sdk/cvars.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/game.hpp"
#include "../sdk/game_events.hpp"
#include "../sdk/offsets.hpp"
#include "../sdk/schema.hpp"
#include "../ui/chat.hpp"
#include "../ui/clipboard.hpp"
#include "../ui/icons.hpp"
#include "../ui/layout.hpp"
#include "../ui/menu.hpp"
#include "../ui/namechanger.hpp"
#include "../ui/overlay.hpp"
#include "../ui/skin.hpp"

#include <Windows.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "winhttp.lib")

namespace luaapi {
namespace {

using namespace ui::skin;
using namespace ui::layout;

std::string g_folder = "C:\\doliprane_cs2\\lua"; // set_folder() moves it (the screenshot tool)
constexpr ULONGLONG kCallLimitMs = 250;  // a callback running longer than this is stopped
constexpr ULONGLONG kLoadLimitMs = 2000; // the script's own top level
constexpr size_t kConsoleLines = 300;
constexpr int kMaxGuiItems = 128;
constexpr int kMaxPendingCalls = 256;
constexpr size_t kMaxHttpBytes = 4u << 20;

// ---- the console ------------------------------------------------------------------------------------------------------------------
struct Line {
    std::string text;
    ImU32 color;
};
std::deque<Line> g_console;

void console(const std::string& text, ImU32 color = IM_COL32(210, 210, 210, 255)) {
    std::stringstream ss(text);
    std::string part;
    constexpr size_t kWrap = 40; // characters a console row holds
    while (std::getline(ss, part)) {
        for (size_t at = 0; at < part.size() || at == 0; at += kWrap) {
            g_console.push_back({part.substr(at, kWrap), color});
            if (g_console.size() > kConsoleLines)
                g_console.pop_front();
            if (part.empty())
                break;
        }
    }
    LOGI("lua: %s", text.c_str());
}
void console_error(const std::string& text) { console(text, IM_COL32(240, 90, 80, 255)); }

// ---- notifications (client.notify) ------------------------------------------------------------------------------------------------
struct Toast {
    std::string text;
    ImU32 color;
    ULONGLONG at;
};
std::deque<Toast> g_toasts;

void toast(const std::string& text, ImU32 color) {
    std::string clean;
    for (char ch : text)
        clean += static_cast<unsigned char>(ch) < 0x20 ? ' ' : ch;
    g_toasts.push_back({clean.substr(0, 160), color, GetTickCount64()});
    while (g_toasts.size() > 6)
        g_toasts.pop_front();
}

void draw_toasts() {
    if (g_toasts.empty() || !ImGui::GetCurrentContext())
        return;
    constexpr ULONGLONG kLife = 4500, kFade = 400;
    const ULONGLONG now = GetTickCount64();
    while (!g_toasts.empty() && now - g_toasts.front().at > kLife)
        g_toasts.pop_front();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImFont* f = fonts().regular;
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    float y = screen.y - 60.f;
    for (auto it = g_toasts.rbegin(); it != g_toasts.rend(); ++it) {
        const ULONGLONG age = now - it->at;
        const float a = age < kFade ? age / static_cast<float>(kFade) : (age > kLife - kFade ? (kLife - age) / static_cast<float>(kFade) : 1.f);
        const ImVec2 ts = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.f, it->text.c_str());
        const float w = ts.x + 24.f, h = ts.y + 14.f, x = screen.x - w - 20.f;
        y -= h + 6.f;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(14, 14, 18, static_cast<int>(235 * a)), 4.f);
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + 3.f, y + h), (it->color & 0x00FFFFFF) | (static_cast<ImU32>(255 * a) << 24), 4.f,
                          ImDrawFlags_RoundCornersLeft);
        dl->AddText(f, f->FontSize, ImVec2(x + 13.f, y + 7.f), IM_COL32(230, 232, 238, static_cast<int>(255 * a)), it->text.c_str());
    }
}

// ---- scripts --------------------------------------------------------------------------------------------------------------------------
struct GuiItem {
    enum Type { Checkbox, Slider, FloatSlider, Dropdown, Color, Keybind, Text, Divider, Button, Label } type = Label;
    std::string label;
    bool b = false;
    int i = 0, ilo = 0, ihi = 0;
    float f = 0.f, flo = 0.f, fhi = 0.f;
    std::vector<std::string> items;
    std::vector<const char*> item_ptrs;
    cfg::Rgba col{255, 255, 255, 255};
    char text[128] = {};
    int callback = LUA_NOREF; // a button's function, or gui.set_callback's (called with the item's id when it changes)
    bool visible = true;
};

struct Pending {
    ULONGLONG when;
    int fn;
    int args; // a table of the extra arguments, or LUA_NOREF
};

struct HttpJob {
    std::wstring method, url;
    std::string body;
    std::wstring headers;
    std::atomic<bool> done{false};
    bool ok = false;
    int status = 0;
    std::string response;
};
struct HttpCall {
    std::shared_ptr<HttpJob> job;
    int callback;
};
std::atomic<int> g_http_running{0};

struct ImguiState {
    std::string text;
    float col[4] = {1.f, 1.f, 1.f, 1.f};
};

struct Script {
    std::string name; // the file name without ".lua"
    std::string path;
    lua_State* L = nullptr;
    std::string error;
    std::map<std::string, std::vector<int>> callbacks;
    std::vector<std::unique_ptr<GuiItem>> items;
    std::map<std::string, std::string> saved; // gui values from <name>.values
    bool dirty = false;
    bool unload_requested = false;
    std::map<std::string, int> modules; // require() cache: name -> registry ref
    std::vector<Pending> pending;
    std::vector<HttpCall> http;
    std::string tab; // gui.tab()
    std::map<std::string, ImguiState> imgui;
};

std::recursive_mutex g_mx;
std::vector<std::unique_ptr<Script>> g_scripts;
std::vector<std::string> g_autoload;
int g_selected = 0;
ULONGLONG g_call_start = 0, g_call_limit = kCallLimitMs;
ULONGLONG g_started = 0;
ULONGLONG g_last_save = 0;
bool g_ready = false;
unsigned g_framecount = 0;

// While a callback runs: what it may draw on / change.
ImDrawList* g_dl = nullptr;
int g_clip_depth = 0;
feat::Ctx* g_ctx = nullptr;
bool g_imgui = false; // inside a "menu" callback
int g_imgui_depth = 0;

// The local player as of the last command (for scripts outside createmove).
std::mutex g_local_mx;
feat::PawnState g_local;
bool g_local_valid = false;
ULONGLONG g_local_at = 0;

// renderer.load_image / load_rgba: id -> the picture's name in ui::icons.
std::map<int, std::string> g_images;
int g_next_image = 1;

Script* script_of(lua_State* L) { return *static_cast<Script**>(lua_getextraspace(L)); }

std::string folder_path(const std::string& file) { return g_folder + "\\" + file; }

// A file name a script may use: letters, digits, "-_. " only, no "..".
bool safe_name(const std::string& n) {
    if (n.empty() || n.size() > 96 || n.find("..") != std::string::npos)
        return false;
    for (char ch : n)
        if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '-' || ch == '_' || ch == '.' || ch == ' '))
            return false;
    return true;
}

bool read_file(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f)
        return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

// ---- gui values on disk ---------------------------------------------------------------------------------------------------------------
std::string value_text(const GuiItem& e) {
    char buf[160];
    switch (e.type) {
    case GuiItem::Checkbox: return e.b ? "1" : "0";
    case GuiItem::Slider:
    case GuiItem::Dropdown:
    case GuiItem::Keybind: snprintf(buf, sizeof(buf), "%d", e.i); return buf;
    case GuiItem::FloatSlider: snprintf(buf, sizeof(buf), "%.6g", e.f); return buf;
    case GuiItem::Color: snprintf(buf, sizeof(buf), "%d %d %d %d", e.col.r, e.col.g, e.col.b, e.col.a); return buf;
    case GuiItem::Text: return e.text;
    default: return {};
    }
}

bool keeps_value(const GuiItem& e) { return e.type != GuiItem::Button && e.type != GuiItem::Label && e.type != GuiItem::Divider; }

void apply_text(GuiItem& e, const std::string& v) {
    switch (e.type) {
    case GuiItem::Checkbox: e.b = v == "1"; break;
    case GuiItem::Slider: e.i = std::clamp(std::atoi(v.c_str()), e.ilo, e.ihi); break;
    case GuiItem::Dropdown: e.i = std::clamp(std::atoi(v.c_str()), 0, std::max(0, static_cast<int>(e.items.size()) - 1)); break;
    case GuiItem::Keybind: e.i = std::clamp(std::atoi(v.c_str()), 0, 255); break;
    case GuiItem::FloatSlider: {
        const float x = static_cast<float>(std::atof(v.c_str()));
        if (std::isfinite(x))
            e.f = std::clamp(x, e.flo, e.fhi);
        break;
    }
    case GuiItem::Color: {
        int r = 255, g = 255, b = 255, a = 255;
        if (sscanf(v.c_str(), "%d %d %d %d", &r, &g, &b, &a) == 4)
            e.col = {std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255), std::clamp(a, 0, 255)};
        break;
    }
    case GuiItem::Text: snprintf(e.text, sizeof(e.text), "%s", v.c_str()); break;
    default: break;
    }
}

void load_values(Script& s) {
    s.saved.clear();
    std::string text;
    if (!read_file(folder_path(s.name + ".values"), text))
        return;
    std::stringstream ss(text);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const size_t eq = line.find('=');
        if (eq != std::string::npos)
            s.saved[line.substr(0, eq)] = line.substr(eq + 1);
    }
}

void save_values(Script& s) {
    if (s.items.empty() && s.saved.empty())
        return;
    for (const auto& e : s.items)
        if (keeps_value(*e))
            s.saved[e->label] = value_text(*e);
    std::ofstream f(folder_path(s.name + ".values"), std::ios::binary | std::ios::trunc);
    for (const auto& [k, v] : s.saved)
        f << k << '=' << v << '\n';
    s.dirty = false;
}

void save_autoload() {
    std::ofstream f(folder_path("autoload.txt"), std::ios::binary | std::ios::trunc);
    for (const auto& n : g_autoload)
        f << n << '\n';
}

bool autoloaded(const std::string& name) { return std::find(g_autoload.begin(), g_autoload.end(), name) != g_autoload.end(); }

// ---- running Lua code safely -------------------------------------------------------------------------------------------------------
void limit_hook(lua_State* L, lua_Debug*) {
    if (GetTickCount64() - g_call_start > g_call_limit)
        luaL_error(L, "the script took too long (over %d ms) and was stopped", static_cast<int>(g_call_limit));
}

int traceback(lua_State* L) {
    const char* msg = lua_tostring(L, 1);
    luaL_traceback(L, L, msg ? msg : "(error object is not a string)", 1);
    return 1;
}

// Calls the function under `nargs` arguments on the stack; false (and the error is in the console) on an error.
bool protected_call(Script& s, int nargs, int nresults, ULONGLONG limit = kCallLimitMs) {
    lua_State* L = s.L;
    const int base = lua_gettop(L) - nargs;
    lua_pushcfunction(L, traceback);
    lua_insert(L, base);
    g_call_start = GetTickCount64();
    g_call_limit = limit;
    const int rc = lua_pcall(L, nargs, nresults, base);
    lua_remove(L, base);
    if (rc != LUA_OK) {
        s.error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "unknown error";
        lua_pop(L, 1);
        console_error("[" + s.name + "] " + s.error);
        toast("script error [" + s.name + "]", IM_COL32(232, 96, 96, 255));
        return false;
    }
    return true;
}

void unload_script(Script& s, bool run_unload_callbacks = true);

// A call that failed: the script is unloaded and keeps its error (red in the list).
void fail(Script& s) {
    const std::string err = s.error;
    unload_script(s, false);
    s.error = err;
}

// Every callback of `event` in every loaded script; `push_args` pushes the arguments (returns how many).
template <class PushArgs>
void fire(const char* event, PushArgs push_args) {
    for (auto& sp : g_scripts) {
        Script& s = *sp;
        if (!s.L)
            continue;
        const auto it = s.callbacks.find(event);
        if (it == s.callbacks.end() || it->second.empty())
            continue;
        const std::vector<int> refs = it->second; // a callback may (un)register others
        for (int ref : refs) {
            if (!s.L)
                break;
            const int top = lua_gettop(s.L);
            lua_rawgeti(s.L, LUA_REGISTRYINDEX, ref);
            const int n = push_args(s.L);
            if (!protected_call(s, n, 0)) {
                fail(s);
                break;
            }
            lua_settop(s.L, top);
        }
        if (s.L && s.unload_requested)
            unload_script(s);
    }
}

bool any_callback(const char* event) {
    for (auto& sp : g_scripts)
        if (sp->L) {
            const auto it = sp->callbacks.find(event);
            if (it != sp->callbacks.end() && !it->second.empty())
                return true;
        }
    return false;
}

// ---- helpers for the API -------------------------------------------------------------------------------------------------------------
float num(lua_State* L, int idx) { return static_cast<float>(luaL_checknumber(L, idx)); }
float opt_num(lua_State* L, int idx, float def) { return lua_isnoneornil(L, idx) ? def : num(L, idx); }

// r, g, b, a at idx .. idx + 3 (0-255 each; a may be left out: 255).
ImU32 check_color(lua_State* L, int idx) {
    int c[4] = {255, 255, 255, 255};
    for (int k = 0; k < 4; ++k) {
        if (k == 3 && lua_isnoneornil(L, idx + k))
            break;
        const lua_Number v = luaL_checknumber(L, idx + k);
        if (v < 0.0 || v > 255.0)
            luaL_error(L, "color components must be in range 0-255");
        c[k] = static_cast<int>(v);
    }
    return IM_COL32(c[0], c[1], c[2], c[3]);
}

ImFont* font_for(bool bold) { return bold ? fonts().bold : fonts().regular; }

float check_size(lua_State* L, int idx, ImFont* f) {
    if (lua_isnoneornil(L, idx))
        return f->FontSize;
    const float size = num(L, idx);
    if (!(size >= 6.f) || size > 96.f)
        luaL_error(L, "text size must be 6-96");
    return size;
}

ImDrawList* need_dl(lua_State* L) {
    if (!g_dl)
        luaL_error(L, "renderer is only available inside the \"paint\" callback");
    return g_dl;
}

feat::Ctx& need_ctx(lua_State* L, const char* api) {
    if (!g_ctx)
        luaL_error(L, "%s is only available inside the \"createmove\" callback", api);
    return *g_ctx;
}

std::string join_args(lua_State* L, int from = 1) {
    std::string out;
    const int n = lua_gettop(L);
    for (int i = from; i <= n; ++i) {
        if (i > from)
            out += "  ";
        out += luaL_tolstring(L, i, nullptr);
        lua_pop(L, 1);
    }
    return out;
}

void push_vec_table(lua_State* L, const sdk::Vec3& v) {
    lua_createtable(L, 0, 3);
    lua_pushnumber(L, v.x);
    lua_setfield(L, -2, "x");
    lua_pushnumber(L, v.y);
    lua_setfield(L, -2, "y");
    lua_pushnumber(L, v.z);
    lua_setfield(L, -2, "z");
}

// The local player's pawn state: the command's while in createmove, else the last one (up to a second old).
bool local_state(feat::PawnState& s, float& view_yaw) {
    if (g_ctx) {
        s = g_ctx->s;
        view_yaw = g_ctx->view_yaw;
        return s.valid;
    }
    std::lock_guard<std::mutex> l(g_local_mx);
    s = g_local;
    view_yaw = feat::hud_snapshot().view_yaw;
    return g_local_valid && GetTickCount64() - g_local_at < 1000;
}

// ---- entities ------------------------------------------------------------------------------------------------------------------------
// Which entities a script may read. You: everything (your controller, your pawn, the weapon in your hands); your teammates: everything
// (they are on your radar anyway); the other players: what the scoreboard shows (controllers) and their team / life state (pawns). Other
// entities, and other players' positions or health, are not readable: no wallhack through Lua.
enum class Access { None, Scoreboard, EnemyPawn, Full };

constexpr const char* kScoreboardFields[] = {"m_iszPlayerName", "m_sSanitizedPlayerName", "m_iTeamNum",          "m_bPawnIsAlive",
                                              "m_iPing",          "m_iScore",               "m_iMVPs",              "m_steamID",
                                              "m_szClan",         "m_iCompetitiveRanking",  "m_iCompetitiveWins",   "m_iCompetitiveRankType",
                                              "m_bControllingBot", "m_iConnected",          "m_hPlayerPawn",        "m_bEverPlayedOnTeam",
                                              "m_bIsLocalPlayerController", "m_iPendingTeamNum", "m_szCrosshairCodes"};
constexpr const char* kEnemyPawnFields[] = {"m_iTeamNum", "m_lifeState"};

struct LocalInfo {
    uintptr_t es = 0;
    ents::Local me;
    int controller_index = 0;
    int team = 0; // your controller's
    uintptr_t weapon = 0;
};

LocalInfo local_info() {
    LocalInfo li;
    li.es = ents::entity_system();
    if (!li.es)
        return li;
    li.me = ents::find_local(li.es);
    for (int i = 1; i <= 64 && li.me.controller; ++i)
        if (ents::entity_at(li.es, i) == li.me.controller) {
            li.controller_index = i;
            break;
        }
    if (li.me.controller)
        li.team = mem::read_or<uint8_t>(li.me.controller + off::C_BaseEntity_m_iTeamNum);
    if (li.me.pawn) {
        const uintptr_t ws = mem::read_or<uintptr_t>(li.me.pawn + off::C_BasePlayerPawn_m_pWeaponServices);
        if (ws)
            li.weapon = ents::entity_from_handle(li.es, mem::read_or<uint32_t>(ws + off::CPlayer_WeaponServices_m_hActiveWeapon));
    }
    return li;
}

bool is_controller(uintptr_t ent) {
    char cls[96];
    return ents::schema_class_name(ent, cls, sizeof(cls)) && !std::strcmp(cls, "CCSPlayerController");
}

Access access_of(const LocalInfo& li, uintptr_t ent) {
    if (!ent || !li.es)
        return Access::None;
    if (ent == li.me.controller || (li.me.pawn && ent == li.me.pawn) || (li.weapon && ent == li.weapon))
        return Access::Full;
    const int team = mem::read_or<uint8_t>(ent + off::C_BaseEntity_m_iTeamNum);
    const bool mate = li.team > 1 && team == li.team;
    if (is_controller(ent))
        return mate ? Access::Full : Access::Scoreboard;
    if (ents::is_player_pawn(ent))
        return mate ? Access::Full : Access::EnemyPawn;
    return Access::None;
}

bool field_allowed(Access a, const char* field) {
    if (a == Access::Full)
        return true;
    if (a == Access::Scoreboard) {
        for (const char* f : kScoreboardFields)
            if (!std::strcmp(f, field))
                return true;
        return false;
    }
    if (a == Access::EnemyPawn) {
        for (const char* f : kEnemyPawnFields)
            if (!std::strcmp(f, field))
                return true;
    }
    return false;
}

// A field's offset: the class given, else the classes it usually comes from (the game's schema lists a field under the class that
// declares it: m_iszPlayerName is CBasePlayerController's, m_iHealth C_BaseEntity's).
int prop_offset(const char* cls, const char* field) {
    static std::map<std::string, int> cache;
    const std::string key = std::string(cls) + "::" + field;
    const auto it = cache.find(key);
    if (it != cache.end())
        return it->second;
    static const char* const bases[] = {"CCSPlayerController", "CBasePlayerController", "C_CSPlayerPawn", "C_CSPlayerPawnBase", "C_BasePlayerPawn",
                                        "C_BaseCombatCharacter", "C_BaseFlex", "C_BaseModelEntity", "C_BaseEntity", "C_CSWeaponBaseGun",
                                        "C_CSWeaponBase", "C_BasePlayerWeapon", "C_EconEntity"};
    int off = schema::find_offset(cls, field);
    for (const char* b : bases) {
        if (off >= 0)
            break;
        if (std::strcmp(b, cls) != 0)
            off = schema::find_offset(b, field);
    }
    cache[key] = off;
    return off;
}

uintptr_t entity_of(const LocalInfo& li, lua_State* L, int idx) {
    const lua_Integer index = luaL_checkinteger(L, idx);
    if (!li.es || index <= 0 || index > 0x7FFE)
        return 0;
    return ents::entity_at(li.es, static_cast<int>(index));
}

// The address of entity[index].field, when the script may read it (and `write`: change it - your own entities only); 0 otherwise.
uintptr_t prop_address(lua_State* L, int index_arg, const char* cls, const char* field, bool write) {
    if (!cls[0] || !field[0] || std::strlen(cls) > 96 || std::strlen(field) > 96)
        luaL_error(L, "invalid class or field name");
    const LocalInfo li = local_info();
    const uintptr_t ent = entity_of(li, L, index_arg);
    if (!ent)
        return 0;
    const Access a = access_of(li, ent);
    if (write ? !(ent == li.me.controller || ent == li.me.pawn || (li.weapon && ent == li.weapon)) : !field_allowed(a, field))
        return 0;
    const int off = prop_offset(cls, field);
    return off >= 0 ? ent + static_cast<uintptr_t>(off) : 0;
}

bool printable_text(const char* s, size_t cap, size_t& len) {
    len = 0;
    while (len < cap && s[len]) {
        if (static_cast<unsigned char>(s[len]) < 0x20)
            return false;
        ++len;
    }
    return len > 0 && len < cap;
}

// A string field: an inline char array, or a pointer to the text (CUtlString).
bool read_prop_string(uintptr_t addr, std::string& out) {
    char buf[129] = {};
    if (!mem::read_raw(addr, buf, 128))
        return false;
    size_t len = 0;
    if (printable_text(buf, 128, len)) {
        out.assign(buf, len);
        return true;
    }
    uintptr_t p = 0;
    std::memcpy(&p, buf, sizeof(p));
    char text[256];
    if (p && ents::read_text(p, text, sizeof(text)) && printable_text(text, sizeof(text), len)) {
        out.assign(text, len);
        return true;
    }
    return false;
}

bool write_bytes(uintptr_t addr, const void* data, size_t n) {
    __try {
        std::memcpy(reinterpret_cast<void*>(addr), data, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::string player_name(uintptr_t ctrl) {
    char name[64] = {};
    if (!ctrl || !ents::read_text(mem::read_or<uintptr_t>(ctrl + off::CCSPlayerController_m_sSanitizedPlayerName), name, sizeof(name)))
        return {};
    return name;
}

// ---- client ----------------------------------------------------------------------------------------------------------------------
int l_log(lua_State* L) {
    console("[" + script_of(L)->name + "] " + join_args(L));
    return 0;
}
int l_error_log(lua_State* L) {
    console_error("[" + script_of(L)->name + "] " + join_args(L));
    return 0;
}
int l_color_log(lua_State* L) {
    const ImU32 c = IM_COL32(static_cast<int>(luaL_checkinteger(L, 1)) & 255, static_cast<int>(luaL_checkinteger(L, 2)) & 255,
                             static_cast<int>(luaL_checkinteger(L, 3)) & 255, 255);
    console("[" + script_of(L)->name + "] " + join_args(L, 4), c);
    return 0;
}

const char* const kCoreEvents[] = {"paint", "createmove", "menu", "unload", "edgebug", "pixelsurf"};

std::string event_name(lua_State* L, int idx) {
    std::string ev = luaL_checkstring(L, idx);
    if (ev == "create_move" || ev == "setup_command" || ev == "run_command")
        ev = "createmove";
    return ev;
}

int l_set_event_callback(lua_State* L) {
    const std::string ev = event_name(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    bool known = false;
    for (const char* e : kCoreEvents)
        known |= ev == e;
    for (const char* e : game_events::names())
        known |= ev == e;
    if (!known)
        console_error("[" + script_of(L)->name + "] unknown event \"" + ev + "\": its callback never runs (see LUA.md for the list)");
    lua_pushvalue(L, 2);
    script_of(L)->callbacks[ev].push_back(luaL_ref(L, LUA_REGISTRYINDEX));
    return 0;
}

int l_unset_event_callback(lua_State* L) {
    const std::string ev = event_name(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    Script* s = script_of(L);
    auto it = s->callbacks.find(ev);
    if (it == s->callbacks.end())
        return 0;
    auto& refs = it->second;
    for (size_t i = 0; i < refs.size(); ++i) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
        const bool same = lua_rawequal(L, -1, 2);
        lua_pop(L, 1);
        if (same) {
            luaL_unref(L, LUA_REGISTRYINDEX, refs[i]);
            refs.erase(refs.begin() + static_cast<long>(i));
            break;
        }
    }
    return 0;
}

bool clean_command(const char* c) {
    const size_t n = std::strlen(c);
    if (n == 0 || n >= 256)
        return false;
    for (const char* p = c; *p; ++p)
        if (*p == '\n' || *p == '\r')
            return false;
    return true;
}

int l_exec(lua_State* L) {
    const char* cmd = luaL_checkstring(L, 1);
    if (!clean_command(cmd))
        return luaL_error(L, "client.exec: the command must be 1-255 characters, one line");
    lua_pushboolean(L, ui::namechanger::run_command(cmd));
    return 1;
}
int l_play_sound(lua_State* L) {
    const std::string path = luaL_checkstring(L, 1);
    if (path.empty() || path.size() >= 200 || path.find_first_of("\"';\n\r`") != std::string::npos)
        return luaL_error(L, "client.play_sound: bad sound path");
    lua_pushboolean(L, ui::namechanger::run_command(("play " + path).c_str()));
    return 1;
}
int l_chat(lua_State* L) {
    ui::chat::print(luaL_checkstring(L, 1));
    return 0;
}

int l_delay_call(lua_State* L) {
    const double sec = luaL_checknumber(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (!(sec >= 0.0) || sec > 3600.0)
        return luaL_error(L, "client.delay_call: seconds must be 0-3600");
    Script* s = script_of(L);
    if (static_cast<int>(s->pending.size()) >= kMaxPendingCalls)
        return luaL_error(L, "client.delay_call: too many pending calls (max %d)", kMaxPendingCalls);
    Pending p{};
    p.when = GetTickCount64() + static_cast<ULONGLONG>(sec * 1000.0);
    lua_pushvalue(L, 2);
    p.fn = luaL_ref(L, LUA_REGISTRYINDEX);
    p.args = LUA_NOREF;
    const int extra = lua_gettop(L) - 2;
    if (extra > 0) {
        lua_createtable(L, extra, 1);
        for (int i = 1; i <= extra; ++i) {
            lua_pushvalue(L, 2 + i);
            lua_rawseti(L, -2, i);
        }
        lua_pushinteger(L, extra);
        lua_setfield(L, -2, "n");
        p.args = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    s->pending.push_back(p);
    return 0;
}

int l_notify(lua_State* L) {
    const char* text = luaL_checkstring(L, 1);
    ImU32 c = accent();
    if (!lua_isnoneornil(L, 2))
        c = check_color(L, 2) | IM_COL32_A_MASK;
    toast(text, c);
    return 0;
}

int l_clipboard_get(lua_State* L) {
    lua_pushstring(L, ui::clipboard::get_text().c_str());
    return 1;
}
int l_clipboard_set(lua_State* L) {
    lua_pushboolean(L, ui::clipboard::set_text(luaL_checkstring(L, 1)));
    return 1;
}
int l_get_time(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(GetTickCount64()) / 1000.0);
    return 1;
}
int l_get_map_name(lua_State* L) {
    const std::string m = game_events::map_name();
    if (m.empty())
        lua_pushnil(L);
    else
        lua_pushstring(L, m.c_str());
    return 1;
}
int l_screen_size(lua_State* L) {
    const ImVec2 s = ImGui::GetCurrentContext() ? ImGui::GetIO().DisplaySize : ImVec2(0.f, 0.f);
    lua_pushnumber(L, s.x);
    lua_pushnumber(L, s.y);
    return 2;
}
int l_mouse_pos(lua_State* L) {
    const ImVec2 m = ImGui::GetCurrentContext() ? screen_mouse() : ImVec2(0.f, 0.f);
    lua_pushnumber(L, m.x);
    lua_pushnumber(L, m.y);
    return 2;
}
int l_mouse_down(lua_State* L) {
    const int b = static_cast<int>(luaL_optinteger(L, 1, 0));
    lua_pushboolean(L, ImGui::GetCurrentContext() && b >= 0 && b < 5 && ImGui::GetIO().MouseDown[b]);
    return 1;
}
int l_mouse_wheel(lua_State* L) {
    lua_pushnumber(L, ImGui::GetCurrentContext() ? ImGui::GetIO().MouseWheel : 0.f);
    return 1;
}
int l_menu_open(lua_State* L) {
    lua_pushboolean(L, overlay::menu_open());
    return 1;
}
int l_key_down(lua_State* L) {
    const int vk = static_cast<int>(luaL_checkinteger(L, 1));
    lua_pushboolean(L, vk > 0 && vk < 256 && input::down(vk));
    return 1;
}
int l_key_pressed(lua_State* L) {
    const int vk = static_cast<int>(luaL_checkinteger(L, 1));
    lua_pushboolean(L, vk > 0 && vk < 256 && input::pressed(vk));
    return 1;
}
int l_key_name(lua_State* L) {
    lua_pushstring(L, input::key_name(static_cast<int>(luaL_checkinteger(L, 1))));
    return 1;
}
int l_fps(lua_State* L) {
    lua_pushnumber(L, ImGui::GetCurrentContext() ? ImGui::GetIO().Framerate : 0.0);
    return 1;
}
int l_frametime(lua_State* L) {
    lua_pushnumber(L, ImGui::GetCurrentContext() ? ImGui::GetIO().DeltaTime : 0.0);
    return 1;
}
int l_tick_count(lua_State* L) {
    lua_pushinteger(L, game::tick_count());
    return 1;
}
int l_in_game(lua_State* L) {
    lua_pushboolean(L, feat::hud_snapshot().in_game);
    return 1;
}
int l_script_name(lua_State* L) {
    lua_pushstring(L, script_of(L)->name.c_str());
    return 1;
}
int l_unload(lua_State* L) {
    script_of(L)->unload_requested = true;
    return 0;
}
int l_userid_to_entindex(lua_State* L) {
    const lua_Integer slot = luaL_checkinteger(L, 1);
    if (slot < 0 || slot >= 64)
        lua_pushnil(L);
    else
        lua_pushinteger(L, slot + 1);
    return 1;
}

// client.trace_line / trace_hull: the movement code's own trace (it stops at the world and at players' hulls), from near you only (the
// start within 128 units, the trace at most 512 long): for movement scripts, not for finding anyone.
int trace_common(lua_State* L, bool hull) {
    feat::Ctx& c = need_ctx(L, hull ? "client.trace_hull" : "client.trace_line");
    const sdk::Vec3 from{num(L, 1), num(L, 2), num(L, 3)}, to{num(L, 4), num(L, 5), num(L, 6)};
    const sdk::Vec3 o = c.s.origin;
    const auto dist = [](const sdk::Vec3& a, const sdk::Vec3& b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); };
    if (dist(from, o) > 128.f || dist(from, to) > 512.f)
        return luaL_error(L, "client.%s: the start must be within 128 units of you and the trace at most 512 long", hull ? "trace_hull" : "trace_line");
    if (!game::trace_available() || !c.s.pawn)
        return 0;
    sdk::Vec3 mins{}, maxs{};
    if (hull) {
        mins = c.s.mins;
        maxs = c.s.maxs;
        if (!lua_isnoneornil(L, 7)) {
            mins = {num(L, 7), num(L, 8), num(L, 9)};
            maxs = {num(L, 10), num(L, 11), num(L, 12)};
        }
    }
    game::TraceOut t;
    if (!game::trace_hull(c.s.pawn, c.s.ms, from, to, mins, maxs, t))
        return 0;
    lua_pushnumber(L, t.fraction);
    lua_createtable(L, 0, 8);
    lua_pushnumber(L, t.end_pos.x);
    lua_setfield(L, -2, "x");
    lua_pushnumber(L, t.end_pos.y);
    lua_setfield(L, -2, "y");
    lua_pushnumber(L, t.end_pos.z);
    lua_setfield(L, -2, "z");
    push_vec_table(L, t.normal);
    lua_setfield(L, -2, "normal");
    lua_pushboolean(L, t.all_solid);
    lua_setfield(L, -2, "all_solid");
    lua_pushboolean(L, t.fraction < 1.f);
    lua_setfield(L, -2, "hit");
    return 2;
}
int l_trace_line(lua_State* L) { return trace_common(L, false); }
int l_trace_hull(lua_State* L) { return trace_common(L, true); }

// ---- globals -------------------------------------------------------------------------------------------------------------------------
int l_g_realtime(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(GetTickCount64() - g_started) / 1000.0);
    return 1;
}
int l_g_curtime(lua_State* L) {
    lua_pushnumber(L, game::cur_time());
    return 1;
}
int l_g_tickinterval(lua_State* L) {
    lua_pushnumber(L, 1.0 / 64.0);
    return 1;
}
int l_g_framecount(lua_State* L) {
    lua_pushinteger(L, g_framecount);
    return 1;
}
int l_g_maxplayers(lua_State* L) {
    lua_pushinteger(L, 64);
    return 1;
}

// ---- cvar --------------------------------------------------------------------------------------------------------------------------
int l_cvar_int(lua_State* L) {
    constexpr int kMissing = -2147483647;
    const int v = cvars::get_int(luaL_checkstring(L, 1), kMissing);
    if (v == kMissing)
        lua_pushnil(L);
    else
        lua_pushinteger(L, v);
    return 1;
}
int l_cvar_float(lua_State* L) {
    const float v = cvars::get_float(luaL_checkstring(L, 1), NAN);
    if (std::isnan(v))
        lua_pushnil(L);
    else
        lua_pushnumber(L, v);
    return 1;
}
int l_cvar_bool(lua_State* L) {
    lua_pushboolean(L, cvars::get_bool(luaL_checkstring(L, 1), lua_toboolean(L, 2)));
    return 1;
}
int l_cvar_set_float(lua_State* L) {
    lua_pushboolean(L, cvars::set_float(luaL_checkstring(L, 1), num(L, 2)));
    return 1;
}
int l_cvar_set_bool(lua_State* L) {
    lua_pushboolean(L, cvars::set_bool(luaL_checkstring(L, 1), lua_toboolean(L, 2)));
    return 1;
}

// ---- renderer ----------------------------------------------------------------------------------------------------------------------
int l_scale(lua_State* L) {
    lua_pushnumber(L, menu_scale());
    return 1;
}

// renderer.text(x, y, text, r, g, b, a, [size], [outline], [bold], [flags]); flags: "c" centred, "r" right-aligned, "m" vertically
// centred, "s" shadow.
int l_text(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    float x = num(L, 1), y = num(L, 2);
    const char* text = luaL_checkstring(L, 3);
    const ImU32 col = check_color(L, 4);
    ImFont* f = font_for(lua_toboolean(L, 10));
    const float size = check_size(L, 8, f);
    const bool outline = lua_toboolean(L, 9);
    const char* flags = luaL_optstring(L, 11, "");
    const ImVec2 ts = f->CalcTextSizeA(size, FLT_MAX, 0.f, text);
    if (std::strchr(flags, 'c'))
        x -= ts.x * 0.5f;
    if (std::strchr(flags, 'r'))
        x -= ts.x;
    if (std::strchr(flags, 'm'))
        y -= ts.y * 0.5f;
    x = std::floor(x);
    y = std::floor(y);
    const ImU32 dark = IM_COL32(0, 0, 0, (col >> IM_COL32_A_SHIFT) & 0xFF);
    if (outline) {
        const float o = size >= 20.f ? 2.f : 1.f;
        dl->AddText(f, size, ImVec2(x - o, y), dark, text);
        dl->AddText(f, size, ImVec2(x + o, y), dark, text);
        dl->AddText(f, size, ImVec2(x, y - o), dark, text);
        dl->AddText(f, size, ImVec2(x, y + o), dark, text);
    } else if (std::strchr(flags, 's')) {
        dl->AddText(f, size, ImVec2(x + 1.f, y + 1.f), dark, text);
    }
    dl->AddText(f, size, ImVec2(x, y), col, text);
    return 0;
}

int l_text_size(lua_State* L) {
    const char* text = luaL_checkstring(L, 1);
    ImFont* f = font_for(lua_toboolean(L, 3));
    const ImVec2 s = f->CalcTextSizeA(check_size(L, 2, f), FLT_MAX, 0.f, text);
    lua_pushnumber(L, s.x);
    lua_pushnumber(L, s.y);
    return 2;
}

int l_line(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    dl->AddLine(ImVec2(num(L, 1), num(L, 2)), ImVec2(num(L, 3), num(L, 4)), check_color(L, 5), opt_num(L, 9, 1.f));
    return 0;
}
int l_rect(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    const float x = num(L, 1), y = num(L, 2), w = num(L, 3), h = num(L, 4);
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), check_color(L, 5), 0.f, 0, opt_num(L, 9, 1.f));
    return 0;
}
int l_filled_rect(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    const float x = num(L, 1), y = num(L, 2), w = num(L, 3), h = num(L, 4);
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), check_color(L, 5));
    return 0;
}
int l_rounded_rect(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    const float x = num(L, 1), y = num(L, 2), w = num(L, 3), h = num(L, 4), r = num(L, 5);
    const ImU32 col = check_color(L, 6);
    if (lua_toboolean(L, 11))
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), col, r);
    else
        dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), col, r, 0, opt_num(L, 10, 1.f));
    return 0;
}
int l_gradient_rect(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    const float x = num(L, 1), y = num(L, 2), w = num(L, 3), h = num(L, 4);
    const ImU32 a = check_color(L, 5), b = check_color(L, 9);
    if (lua_toboolean(L, 13))
        dl->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + w, y + h), a, a, b, b);
    else
        dl->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + w, y + h), a, b, b, a);
    return 0;
}
int l_circle(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    const float thick = opt_num(L, 9, 1.f);
    if (!(thick >= 1.f) || thick > 64.f)
        return luaL_error(L, "renderer.circle: thickness must be 1-64");
    dl->AddCircle(ImVec2(num(L, 1), num(L, 2)), num(L, 3), check_color(L, 4), static_cast<int>(luaL_optinteger(L, 8, 0)), thick);
    return 0;
}
int l_circle_filled(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    dl->AddCircleFilled(ImVec2(num(L, 1), num(L, 2)), num(L, 3), check_color(L, 4), static_cast<int>(luaL_optinteger(L, 8, 0)));
    return 0;
}
int l_triangle(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    const ImVec2 a(num(L, 1), num(L, 2)), b(num(L, 3), num(L, 4)), c(num(L, 5), num(L, 6));
    const ImU32 col = check_color(L, 7);
    if (lua_toboolean(L, 11))
        dl->AddTriangleFilled(a, b, c, col);
    else
        dl->AddTriangle(a, b, c, col, opt_num(L, 12, 1.f));
    return 0;
}
int l_polygon(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    const ImU32 col = check_color(L, 2);
    const bool filled = lua_toboolean(L, 6);
    const float thick = opt_num(L, 7, 1.f);
    std::vector<ImVec2> pts;
    const lua_Integer n = luaL_len(L, 1);
    for (lua_Integer k = 1; k <= n && pts.size() < 256; ++k) {
        lua_rawgeti(L, 1, k);
        if (lua_istable(L, -1)) { // {{x, y}, {x, y}, ...}
            lua_rawgeti(L, -1, 1);
            lua_rawgeti(L, -2, 2);
            pts.emplace_back(static_cast<float>(lua_tonumber(L, -2)), static_cast<float>(lua_tonumber(L, -1)));
            lua_pop(L, 3);
        } else if (k + 1 <= n) { // {x, y, x, y, ...}
            const float px = static_cast<float>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            lua_rawgeti(L, 1, ++k);
            pts.emplace_back(px, static_cast<float>(lua_tonumber(L, -1)));
            lua_pop(L, 1);
        } else {
            lua_pop(L, 1);
        }
    }
    if (pts.size() < 3)
        return luaL_error(L, "renderer.polygon: at least 3 points required");
    if (filled)
        dl->AddConvexPolyFilled(pts.data(), static_cast<int>(pts.size()), col);
    else
        dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), col, ImDrawFlags_Closed, thick);
    return 0;
}
int l_arc(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    const float x = num(L, 1), y = num(L, 2), r = num(L, 3);
    const float a0 = num(L, 4) * 3.14159265f / 180.f, a1 = num(L, 5) * 3.14159265f / 180.f;
    const ImU32 col = check_color(L, 6);
    const int seg = static_cast<int>(luaL_optinteger(L, 11, 24));
    if (seg < 2)
        return luaL_error(L, "renderer.arc: segments must be >= 2");
    dl->PathArcTo(ImVec2(x, y), r, a0, a1, seg);
    dl->PathStroke(col, 0, opt_num(L, 10, 1.f));
    return 0;
}
int l_push_clip(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    const float x = num(L, 1), y = num(L, 2), w = num(L, 3), h = num(L, 4);
    if (w <= 0.f || h <= 0.f || w > 65536.f || h > 65536.f)
        return luaL_error(L, "renderer.push_clip: invalid size");
    dl->PushClipRect(ImVec2(x, y), ImVec2(x + w, y + h), true);
    ++g_clip_depth;
    return 0;
}
int l_pop_clip(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    if (g_clip_depth <= 0)
        return luaL_error(L, "renderer.pop_clip: the clip stack is empty");
    dl->PopClipRect();
    --g_clip_depth;
    return 0;
}
int l_panel(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    const float x = num(L, 1), y = num(L, 2), w = num(L, 3), h = num(L, 4);
    draw_panel(dl, ImVec2(x, y), ImVec2(x + w, y + h), static_cast<int>(luaL_optinteger(L, 5, 248)));
    return 0;
}
int l_world_to_screen(lua_State* L) {
    const float px = num(L, 1), py = num(L, 2), pz = num(L, 3);
    const uintptr_t vm = game::addr(game::Sig::ViewMatrix);
    float m[16];
    if (!vm || !mem::read_raw(vm, m, sizeof(m)) || !ImGui::GetCurrentContext())
        return 0;
    const ImVec2 s = ImGui::GetIO().DisplaySize;
    const float w = m[12] * px + m[13] * py + m[14] * pz + m[15];
    if (!(w > 0.01f))
        return 0;
    const float x = s.x * 0.5f * (1.f + (m[0] * px + m[1] * py + m[2] * pz + m[3]) / w);
    const float y = s.y * 0.5f * (1.f - (m[4] * px + m[5] * py + m[6] * pz + m[7]) / w);
    if (!std::isfinite(x) || !std::isfinite(y))
        return 0;
    lua_pushnumber(L, x);
    lua_pushnumber(L, y);
    return 2;
}

// ---- images ---------------------------------------------------------------------------------------------------------------------------
// RGBA pixels as a PNG (stored deflate blocks): what ui::icons reads.
uint32_t crc32(const uint8_t* p, size_t n, uint32_t c = 0xFFFFFFFFu) {
    static uint32_t table[256];
    static bool made = false;
    if (!made) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t v = i;
            for (int k = 0; k < 8; ++k)
                v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            table[i] = v;
        }
        made = true;
    }
    for (size_t i = 0; i < n; ++i)
        c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c;
}

std::vector<uint8_t> png_rgba(const uint8_t* rgba, int w, int h) {
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(h) * (static_cast<size_t>(w) * 4 + 1));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgba + static_cast<size_t>(y) * w * 4, rgba + static_cast<size_t>(y + 1) * w * 4);
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    for (size_t at = 0; at < raw.size() || raw.empty();) {
        const size_t n = std::min<size_t>(65535, raw.size() - at);
        const bool last = at + n >= raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(static_cast<uint8_t>(n & 0xFF));
        z.push_back(static_cast<uint8_t>(n >> 8));
        z.push_back(static_cast<uint8_t>(~n & 0xFF));
        z.push_back(static_cast<uint8_t>((~n >> 8) & 0xFF));
        z.insert(z.end(), raw.begin() + static_cast<long>(at), raw.begin() + static_cast<long>(at + n));
        at += n;
        if (last)
            break;
    }
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    const uint32_t adler = (b << 16) | a;
    for (int k = 3; k >= 0; --k)
        z.push_back(static_cast<uint8_t>(adler >> (k * 8)));

    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    const auto be32 = [&](std::vector<uint8_t>& v, uint32_t x) {
        for (int k = 3; k >= 0; --k)
            v.push_back(static_cast<uint8_t>(x >> (k * 8)));
    };
    const auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        be32(out, static_cast<uint32_t>(data.size()));
        std::vector<uint8_t> body(type, type + 4);
        body.insert(body.end(), data.begin(), data.end());
        out.insert(out.end(), body.begin(), body.end());
        be32(out, crc32(body.data(), body.size()) ^ 0xFFFFFFFFu);
    };
    std::vector<uint8_t> ihdr;
    be32(ihdr, static_cast<uint32_t>(w));
    be32(ihdr, static_cast<uint32_t>(h));
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});
    chunk("IHDR", ihdr);
    chunk("IDAT", z);
    chunk("IEND", {});
    return out;
}

int add_image(lua_State* L, std::vector<uint8_t> bytes) {
    const int id = g_next_image++;
    const std::string key = "lua/" + script_of(L)->name + "/" + std::to_string(id);
    ui::icons::set_image(key, std::move(bytes));
    g_images[id] = key;
    lua_pushinteger(L, id);
    return 1;
}

std::string checked_file(lua_State* L, int idx) {
    const std::string n = luaL_checkstring(L, idx);
    if (!safe_name(n))
        luaL_error(L, "bad file name \"%s\" (letters, digits, - _ . and spaces only; files live in the lua folder)", n.c_str());
    return folder_path(n);
}

int l_load_image(lua_State* L) {
    std::string data;
    if (!read_file(checked_file(L, 1), data) || data.empty())
        return 0;
    return add_image(L, std::vector<uint8_t>(data.begin(), data.end()));
}
int l_load_rgba(lua_State* L) {
    size_t n = 0;
    const char* data = luaL_checklstring(L, 1, &n);
    const lua_Integer w = luaL_checkinteger(L, 2), h = luaL_checkinteger(L, 3);
    if (w <= 0 || h <= 0 || w > 2048 || h > 2048 || n != static_cast<size_t>(w * h * 4))
        return luaL_error(L, "renderer.load_rgba: the data must be width * height * 4 bytes (up to 2048 x 2048)");
    return add_image(L, png_rgba(reinterpret_cast<const uint8_t*>(data), static_cast<int>(w), static_cast<int>(h)));
}
const ui::icons::Icon* image_of(lua_State* L, int idx) {
    const auto it = g_images.find(static_cast<int>(luaL_checkinteger(L, idx)));
    if (it == g_images.end() || (!g_dl && !g_imgui))
        return nullptr;
    return ui::icons::get(it->second, ui::icons::Size::Large);
}
int l_image_ready(lua_State* L) {
    lua_pushboolean(L, image_of(L, 1) != nullptr);
    return 1;
}
int l_image_size(lua_State* L) {
    const ui::icons::Icon* ic = image_of(L, 1);
    if (!ic)
        return 0;
    lua_pushinteger(L, ic->w);
    lua_pushinteger(L, ic->h);
    return 2;
}
int l_image(lua_State* L) {
    ImDrawList* dl = need_dl(L);
    const ui::icons::Icon* ic = image_of(L, 1);
    if (!ic)
        return 0;
    const float x = num(L, 2), y = num(L, 3), w = num(L, 4), h = num(L, 5);
    const ImU32 tint = lua_isnoneornil(L, 6) ? IM_COL32_WHITE : check_color(L, 6);
    dl->AddImage(ic->id, ImVec2(x, y), ImVec2(x + w, y + h), ImVec2(0, 0), ImVec2(1, 1), tint);
    return 0;
}

// ---- cmd (createmove) ---------------------------------------------------------------------------------------------------------------
uint64_t mask_arg(lua_State* L, int idx) { return static_cast<uint64_t>(luaL_checkinteger(L, idx)); }

void set_mask(feat::Ctx& c, uint64_t mask, bool on) {
    for (int bit = 0; bit < 64; ++bit)
        if (mask & (1ull << bit))
            feat::set_button(c, 1ull << bit, on);
}
int l_cmd_set_buttons(lua_State* L) {
    set_mask(need_ctx(L, "cmd.set_buttons"), mask_arg(L, 1), lua_isnoneornil(L, 2) || lua_toboolean(L, 2));
    return 0;
}
int l_cmd_press_buttons(lua_State* L) {
    set_mask(need_ctx(L, "cmd.press_buttons"), mask_arg(L, 1), true);
    return 0;
}
int l_cmd_release_buttons(lua_State* L) {
    set_mask(need_ctx(L, "cmd.release_buttons"), mask_arg(L, 1), false);
    return 0;
}
int l_cmd_get_buttons(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(need_ctx(L, "cmd.get_buttons").cmd.buttons()));
    return 1;
}
int l_cmd_is_button_down(lua_State* L) {
    lua_pushboolean(L, (need_ctx(L, "cmd.is_button_down").cmd.buttons() & mask_arg(L, 1)) != 0);
    return 1;
}
int l_cmd_user_buttons(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(need_ctx(L, "cmd.get_user_buttons").user_buttons));
    return 1;
}
int l_cmd_get_view(lua_State* L) {
    feat::Ctx& c = need_ctx(L, "cmd.get_view_angles");
    if (!c.base.has_view())
        return 0;
    lua_pushnumber(L, c.base.view_pitch());
    lua_pushnumber(L, c.base.view_yaw());
    return 2;
}
int l_cmd_set_view(lua_State* L) {
    feat::Ctx& c = need_ctx(L, "cmd.set_view_angles");
    const float pitch = num(L, 1), yaw = num(L, 2);
    if (!std::isfinite(pitch) || !std::isfinite(yaw))
        return luaL_error(L, "cmd.set_view_angles: angles must be finite");
    bool done = c.base.set_view_pitch(std::clamp(pitch, -89.f, 89.f));
    done = c.base.set_view_yaw(sdk::normalize_yaw(yaw)) || done;
    if (done)
        c.view_written = true;
    return 0;
}
int l_cmd_set_camera(lua_State* L) {
    feat::Ctx& c = need_ctx(L, "cmd.set_camera_angles");
    const float pitch = std::clamp(num(L, 1), -89.f, 89.f), yaw = sdk::normalize_yaw(num(L, 2));
    lua_pushboolean(L, c.input && game::set_view_angles(c.input, sdk::Vec3{pitch, yaw, 0.f}));
    return 1;
}
float move_value(lua_State* L, int idx) { return std::clamp(num(L, idx), -1.f, 1.f); }
int l_cmd_get_forward(lua_State* L) {
    feat::Ctx& c = need_ctx(L, "cmd.get_forward_move");
    lua_pushnumber(L, c.base.forward() * c.fwd_sign);
    return 1;
}
int l_cmd_get_left(lua_State* L) {
    feat::Ctx& c = need_ctx(L, "cmd.get_left_move");
    lua_pushnumber(L, c.base.left() * c.left_sign);
    return 1;
}
void write_move(feat::Ctx& c, float f, float l) {
    feat::set_move(c, f, l);
    feat::set_move_keys(c, f, l);
}
int l_cmd_set_forward(lua_State* L) {
    feat::Ctx& c = need_ctx(L, "cmd.set_forward_move");
    write_move(c, move_value(L, 1), c.base.left() * c.left_sign);
    return 0;
}
int l_cmd_set_left(lua_State* L) {
    feat::Ctx& c = need_ctx(L, "cmd.set_left_move");
    write_move(c, c.base.forward() * c.fwd_sign, move_value(L, 1));
    return 0;
}
int l_cmd_set_move(lua_State* L) {
    write_move(need_ctx(L, "cmd.set_move"), move_value(L, 1), move_value(L, 2));
    return 0;
}
int l_cmd_tick(lua_State* L) {
    lua_pushinteger(L, need_ctx(L, "cmd.get_tick").base.client_tick());
    return 1;
}

// ---- entity -------------------------------------------------------------------------------------------------------------------------
int l_ent_local_player(lua_State* L) {
    const LocalInfo li = local_info();
    if (li.controller_index > 0)
        lua_pushinteger(L, li.controller_index);
    else
        lua_pushnil(L);
    return 1;
}
int l_ent_local_pawn(lua_State* L) {
    const LocalInfo li = local_info();
    if (!li.me.controller)
        return 0;
    const uint32_t h = mem::read_or<uint32_t>(li.me.controller + off::CCSPlayerController_m_hPlayerPawn);
    if (!li.me.pawn || h == 0xFFFFFFFFu)
        return 0;
    lua_pushinteger(L, h & 0x7FFF);
    return 1;
}
int l_ent_players(lua_State* L) {
    const bool enemies = lua_toboolean(L, 1);
    const LocalInfo li = local_info();
    lua_newtable(L);
    int n = 0;
    for (int i = 1; i <= 64 && li.es; ++i) {
        const uintptr_t ctrl = ents::entity_at(li.es, i);
        if (!ctrl || player_name(ctrl).empty())
            continue;
        const int team = mem::read_or<uint8_t>(ctrl + off::C_BaseEntity_m_iTeamNum);
        if (team < 2 || (enemies && team == li.team))
            continue;
        lua_pushinteger(L, i);
        lua_rawseti(L, -2, ++n);
    }
    return 1;
}
int l_ent_player_pawn(lua_State* L) {
    const LocalInfo li = local_info();
    const uintptr_t ctrl = entity_of(li, L, 1);
    if (!ctrl || !is_controller(ctrl))
        return 0;
    const uint32_t h = mem::read_or<uint32_t>(ctrl + off::CCSPlayerController_m_hPlayerPawn);
    if (h == 0xFFFFFFFFu || !ents::entity_from_handle(li.es, h))
        return 0;
    lua_pushinteger(L, h & 0x7FFF);
    return 1;
}
int l_ent_player_weapon(lua_State* L) {
    const LocalInfo li = local_info();
    if (!li.weapon || !li.me.pawn)
        return 0;
    const uintptr_t ws = mem::read_or<uintptr_t>(li.me.pawn + off::C_BasePlayerPawn_m_pWeaponServices);
    const uint32_t h = mem::read_or<uint32_t>(ws + off::CPlayer_WeaponServices_m_hActiveWeapon);
    lua_pushinteger(L, h & 0x7FFF);
    return 1;
}
int l_ent_from_handle(lua_State* L) {
    const lua_Integer h = luaL_checkinteger(L, 1);
    if (h <= 0 || h == 0xFFFFFFFFll || (h & 0x7FFF) == 0x7FFF)
        return 0;
    lua_pushinteger(L, h & 0x7FFF);
    return 1;
}

int l_get_prop(lua_State* L) {
    const uintptr_t a = prop_address(L, 1, luaL_checkstring(L, 2), luaL_checkstring(L, 3), false);
    int32_t v = 0;
    if (!a || !mem::read_raw(a, &v, sizeof(v)))
        return 0;
    lua_pushinteger(L, v);
    return 1;
}
int l_get_prop_bool(lua_State* L) {
    const uintptr_t a = prop_address(L, 1, luaL_checkstring(L, 2), luaL_checkstring(L, 3), false);
    uint8_t v = 0;
    if (!a || !mem::read_raw(a, &v, sizeof(v)))
        return 0;
    lua_pushboolean(L, v != 0);
    return 1;
}
int l_get_prop_float(lua_State* L) {
    const uintptr_t a = prop_address(L, 1, luaL_checkstring(L, 2), luaL_checkstring(L, 3), false);
    float v = 0.f;
    if (!a || !mem::read_raw(a, &v, sizeof(v)))
        return 0;
    lua_pushnumber(L, v);
    return 1;
}
int l_get_prop_string(lua_State* L) {
    const uintptr_t a = prop_address(L, 1, luaL_checkstring(L, 2), luaL_checkstring(L, 3), false);
    std::string s;
    if (!a || !read_prop_string(a, s))
        return 0;
    lua_pushstring(L, s.c_str());
    return 1;
}
int l_get_prop_vector(lua_State* L) {
    const uintptr_t a = prop_address(L, 1, luaL_checkstring(L, 2), luaL_checkstring(L, 3), false);
    float v[3];
    if (!a || !mem::read_raw(a, v, sizeof(v)))
        return 0;
    lua_pushnumber(L, v[0]);
    lua_pushnumber(L, v[1]);
    lua_pushnumber(L, v[2]);
    return 3;
}

// entity.find_prop*(index, field, {classes...}): the first class the field is found under; returns the value and that class.
template <class Reader>
int find_prop_common(lua_State* L, Reader read) {
    const char* field = luaL_checkstring(L, 2);
    luaL_checktype(L, 3, LUA_TTABLE);
    const lua_Integer n = luaL_len(L, 3);
    if (n < 1 || n > 16)
        return luaL_error(L, "entity.find_prop: the class list must hold 1-16 names");
    for (lua_Integer k = 1; k <= n; ++k) {
        lua_rawgeti(L, 3, k);
        const std::string cls = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        if (cls.empty() || schema::find_offset(cls.c_str(), field) < 0)
            continue;
        const uintptr_t a = prop_address(L, 1, cls.c_str(), field, false);
        if (!a)
            return 0;
        const int pushed = read(a);
        if (!pushed)
            return 0;
        lua_pushstring(L, cls.c_str());
        return pushed + 1;
    }
    return 0;
}
int l_find_prop(lua_State* L) {
    return find_prop_common(L, [L](uintptr_t a) {
        int32_t v = 0;
        if (!mem::read_raw(a, &v, sizeof(v)))
            return 0;
        lua_pushinteger(L, v);
        return 1;
    });
}
int l_find_prop_float(lua_State* L) {
    return find_prop_common(L, [L](uintptr_t a) {
        float v = 0.f;
        if (!mem::read_raw(a, &v, sizeof(v)))
            return 0;
        lua_pushnumber(L, v);
        return 1;
    });
}
int l_find_prop_string(lua_State* L) {
    return find_prop_common(L, [L](uintptr_t a) {
        std::string s;
        if (!read_prop_string(a, s))
            return 0;
        lua_pushstring(L, s.c_str());
        return 1;
    });
}
int l_find_prop_vector(lua_State* L) {
    return find_prop_common(L, [L](uintptr_t a) {
        float v[3];
        if (!mem::read_raw(a, v, sizeof(v)))
            return 0;
        lua_pushnumber(L, v[0]);
        lua_pushnumber(L, v[1]);
        lua_pushnumber(L, v[2]);
        return 3;
    });
}

uintptr_t write_address(lua_State* L) {
    const uintptr_t a = prop_address(L, 1, luaL_checkstring(L, 2), luaL_checkstring(L, 3), true);
    if (!a)
        luaL_error(L, "entity.set_prop: only your own controller, pawn and weapon can be changed (and the field must exist)");
    return a;
}
int l_set_prop(lua_State* L) {
    const uintptr_t a = write_address(L);
    const int32_t v = static_cast<int32_t>(luaL_checkinteger(L, 4));
    lua_pushboolean(L, write_bytes(a, &v, sizeof(v)));
    return 1;
}
int l_set_prop_bool(lua_State* L) {
    const uintptr_t a = write_address(L);
    const uint8_t v = lua_toboolean(L, 4) ? 1 : 0;
    lua_pushboolean(L, write_bytes(a, &v, sizeof(v)));
    return 1;
}
int l_set_prop_float(lua_State* L) {
    const uintptr_t a = write_address(L);
    const float v = num(L, 4);
    if (!std::isfinite(v))
        return luaL_error(L, "entity.set_prop_float: the value must be finite");
    lua_pushboolean(L, write_bytes(a, &v, sizeof(v)));
    return 1;
}
int l_set_prop_vector(lua_State* L) {
    const uintptr_t a = write_address(L);
    const float v[3] = {num(L, 4), num(L, 5), num(L, 6)};
    if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]))
        return luaL_error(L, "entity.set_prop_vector: the values must be finite");
    lua_pushboolean(L, write_bytes(a, v, sizeof(v)));
    return 1;
}

int l_ent_class(lua_State* L) {
    const LocalInfo li = local_info();
    const uintptr_t ent = entity_of(li, L, 1);
    char cls[96];
    if (!ent || !ents::schema_class_name(ent, cls, sizeof(cls)))
        return 0;
    lua_pushstring(L, cls);
    return 1;
}
int l_ent_all(lua_State* L) {
    const std::string want = luaL_checkstring(L, 1);
    const LocalInfo li = local_info();
    lua_newtable(L);
    int n = 0;
    char cls[96];
    for (int i = 1; i < 4096 && li.es; ++i) {
        const uintptr_t ent = ents::entity_at(li.es, i);
        if (ent && ents::schema_class_name(ent, cls, sizeof(cls)) && want == cls) {
            lua_pushinteger(L, i);
            lua_rawseti(L, -2, ++n);
        }
    }
    return 1;
}
int l_ent_origin(lua_State* L) {
    const LocalInfo li = local_info();
    const uintptr_t ent = entity_of(li, L, 1);
    if (!ent || access_of(li, ent) != Access::Full)
        return 0;
    uintptr_t pawn = ent;
    if (ent == li.me.controller)
        pawn = li.me.pawn;
    if (!pawn || !ents::is_player_pawn(pawn))
        return 0;
    const uintptr_t node = mem::read_or<uintptr_t>(pawn + off::C_BaseEntity_m_pGameSceneNode);
    float v[3];
    if (!node || !mem::read_raw(node + off::CGameSceneNode_m_vecAbsOrigin, v, sizeof(v)))
        return 0;
    lua_pushnumber(L, v[0]);
    lua_pushnumber(L, v[1]);
    lua_pushnumber(L, v[2]);
    return 3;
}
int l_ent_spectators(lua_State* L) {
    const LocalInfo li = local_info();
    lua_newtable(L);
    if (!li.me.controller || !li.me.viewed)
        return 1;
    int n = 0;
    for (int i = 1; i <= 64; ++i) {
        const uintptr_t ctrl = ents::entity_at(li.es, i);
        if (!ctrl || ctrl == li.me.controller || mem::read_or<uint8_t>(ctrl + off::CCSPlayerController_m_bPawnIsAlive))
            continue;
        const uintptr_t observer = ents::entity_from_handle(li.es, mem::read_or<uint32_t>(ctrl + off::CCSPlayerController_m_hObserverPawn));
        if (ents::observer_target(li.es, observer) != li.me.viewed)
            continue;
        lua_pushinteger(L, i);
        lua_rawseti(L, -2, ++n);
    }
    return 1;
}

uintptr_t controller_arg(lua_State* L, const LocalInfo& li) {
    const uintptr_t ctrl = entity_of(li, L, 1);
    return ctrl && is_controller(ctrl) ? ctrl : 0;
}
int l_ent_name(lua_State* L) {
    const LocalInfo li = local_info();
    const std::string n = player_name(controller_arg(L, li));
    if (n.empty())
        return 0;
    lua_pushstring(L, n.c_str());
    return 1;
}
int l_ent_team(lua_State* L) {
    const LocalInfo li = local_info();
    const uintptr_t ent = entity_of(li, L, 1);
    if (!ent)
        return 0;
    lua_pushinteger(L, mem::read_or<uint8_t>(ent + off::C_BaseEntity_m_iTeamNum));
    return 1;
}
int l_ent_alive(lua_State* L) {
    const LocalInfo li = local_info();
    const uintptr_t ctrl = controller_arg(L, li);
    lua_pushboolean(L, ctrl && mem::read_or<uint8_t>(ctrl + off::CCSPlayerController_m_bPawnIsAlive) != 0);
    return 1;
}
int l_ent_enemy(lua_State* L) {
    const LocalInfo li = local_info();
    const uintptr_t ent = entity_of(li, L, 1);
    const int team = ent ? mem::read_or<uint8_t>(ent + off::C_BaseEntity_m_iTeamNum) : 0;
    lua_pushboolean(L, team > 1 && li.team > 1 && team != li.team);
    return 1;
}
int l_ent_teammate(lua_State* L) {
    const LocalInfo li = local_info();
    const uintptr_t ent = entity_of(li, L, 1);
    const int team = ent ? mem::read_or<uint8_t>(ent + off::C_BaseEntity_m_iTeamNum) : 0;
    lua_pushboolean(L, team > 1 && team == li.team);
    return 1;
}
// entity.get_player_info(controller): the scoreboard line.
int l_ent_info(lua_State* L) {
    const LocalInfo li = local_info();
    const uintptr_t ctrl = controller_arg(L, li);
    const std::string name = player_name(ctrl);
    if (name.empty())
        return 0;
    const uintptr_t ats = mem::read_or<uintptr_t>(ctrl + off::CCSPlayerController_m_pActionTrackingServices);
    const uintptr_t stats = ats ? ats + off::CCSPlayerController_ActionTrackingServices_m_matchStats : 0;
    const int team = mem::read_or<uint8_t>(ctrl + off::C_BaseEntity_m_iTeamNum);
    lua_createtable(L, 0, 13);
    lua_pushstring(L, name.c_str());
    lua_setfield(L, -2, "name");
    lua_pushinteger(L, team);
    lua_setfield(L, -2, "team");
    lua_pushboolean(L, mem::read_or<uint8_t>(ctrl + off::CCSPlayerController_m_bPawnIsAlive) != 0);
    lua_setfield(L, -2, "alive");
    lua_pushinteger(L, stats ? mem::read_or<int>(stats + off::CSPerRoundStats_t_m_iKills) : 0);
    lua_setfield(L, -2, "kills");
    lua_pushinteger(L, stats ? mem::read_or<int>(stats + off::CSPerRoundStats_t_m_iDeaths) : 0);
    lua_setfield(L, -2, "deaths");
    lua_pushinteger(L, stats ? mem::read_or<int>(stats + off::CSPerRoundStats_t_m_iAssists) : 0);
    lua_setfield(L, -2, "assists");
    lua_pushinteger(L, stats ? mem::read_or<int>(stats + off::CSPerRoundStats_t_m_iDamage) : 0);
    lua_setfield(L, -2, "damage");
    lua_pushinteger(L, mem::read_or<int>(ctrl + off::CCSPlayerController_m_iScore));
    lua_setfield(L, -2, "score");
    lua_pushinteger(L, static_cast<lua_Integer>(mem::read_or<uint32_t>(ctrl + off::CCSPlayerController_m_iPing)));
    lua_setfield(L, -2, "ping");
    lua_pushboolean(L, ctrl == li.me.controller);
    lua_setfield(L, -2, "is_local");
    lua_pushboolean(L, li.team > 1 && team == li.team);
    lua_setfield(L, -2, "is_teammate");
    return 1;
}

// ---- gui (the script's options in the lua tab) -------------------------------------------------------------------------------------
std::string check_label(lua_State* L, int idx) {
    const std::string label = luaL_checkstring(L, idx);
    if (label.empty() || label.size() > 63)
        luaL_error(L, "gui label must be 1-63 characters");
    for (char ch : label)
        if (static_cast<unsigned char>(ch) < 0x20 || ch == '=')
            luaL_error(L, "gui label contains a forbidden character");
    return label;
}

GuiItem& new_item(lua_State* L, GuiItem::Type t, const std::string& label) {
    Script* s = script_of(L);
    if (static_cast<int>(s->items.size()) >= kMaxGuiItems)
        luaL_error(L, "too many gui items (max %d)", kMaxGuiItems);
    if (t != GuiItem::Label && t != GuiItem::Divider)
        for (const auto& other : s->items)
            if (other->label == label && keeps_value(*other))
                luaL_error(L, "there is already a gui item called \"%s\"", label.c_str());
    auto e = std::make_unique<GuiItem>();
    e->type = t;
    e->label = label;
    s->items.push_back(std::move(e));
    return *s->items.back();
}

// The item's saved value (if any) over its default; returns its id.
int finish_item(lua_State* L, GuiItem& e) {
    Script* s = script_of(L);
    if (keeps_value(e)) {
        const auto saved = s->saved.find(e.label);
        if (saved != s->saved.end())
            apply_text(e, saved->second);
    }
    lua_pushinteger(L, static_cast<lua_Integer>(s->items.size()));
    return 1;
}

GuiItem& item_arg(lua_State* L, int idx) {
    Script* s = script_of(L);
    const lua_Integer id = luaL_checkinteger(L, idx);
    if (id < 1 || id > static_cast<lua_Integer>(s->items.size()))
        luaL_error(L, "invalid gui item id %d", static_cast<int>(id));
    return *s->items[static_cast<size_t>(id - 1)];
}

int l_gui_tab(lua_State* L) {
    script_of(L)->tab = check_label(L, 1);
    return 0;
}
int l_gui_page(lua_State*) { return 0; } // one options column per script here
int l_gui_checkbox(lua_State* L) {
    GuiItem& e = new_item(L, GuiItem::Checkbox, check_label(L, 1));
    e.b = lua_toboolean(L, 2);
    return finish_item(L, e);
}
int l_gui_slider(lua_State* L) {
    const std::string label = check_label(L, 1);
    const int lo = static_cast<int>(luaL_checkinteger(L, 2)), hi = static_cast<int>(luaL_checkinteger(L, 3));
    if (lo > hi)
        return luaL_error(L, "gui.slider: min must not be greater than max");
    GuiItem& e = new_item(L, GuiItem::Slider, label);
    e.ilo = lo;
    e.ihi = hi;
    e.i = std::clamp(static_cast<int>(luaL_optinteger(L, 4, lo)), lo, hi);
    return finish_item(L, e);
}
int l_gui_float_slider(lua_State* L) {
    const std::string label = check_label(L, 1);
    const float lo = num(L, 2), hi = num(L, 3);
    if (!std::isfinite(lo) || !std::isfinite(hi) || lo > hi)
        return luaL_error(L, "gui.float_slider: min/max must be finite and min <= max");
    GuiItem& e = new_item(L, GuiItem::FloatSlider, label);
    e.flo = lo;
    e.fhi = hi;
    e.f = std::clamp(opt_num(L, 4, lo), lo, hi);
    return finish_item(L, e);
}
int l_gui_dropdown(lua_State* L) {
    const std::string label = check_label(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    const lua_Integer n = luaL_len(L, 2);
    if (n < 1 || n > 64)
        return luaL_error(L, "gui.dropdown: 1-64 options");
    GuiItem& e = new_item(L, GuiItem::Dropdown, label);
    for (lua_Integer k = 1; k <= n; ++k) {
        lua_rawgeti(L, 2, k);
        e.items.emplace_back(luaL_tolstring(L, -1, nullptr));
        lua_pop(L, 2);
    }
    for (const auto& it : e.items)
        e.item_ptrs.push_back(it.c_str());
    e.i = std::clamp(static_cast<int>(luaL_optinteger(L, 3, 0)), 0, static_cast<int>(e.items.size()) - 1);
    return finish_item(L, e);
}
int l_gui_color(lua_State* L) {
    const std::string label = check_label(L, 1);
    GuiItem& e = new_item(L, GuiItem::Color, label);
    int c[4] = {255, 255, 255, 255};
    for (int k = 0; k < 4 && !lua_isnoneornil(L, 2 + k); ++k)
        c[k] = std::clamp(static_cast<int>(luaL_checknumber(L, 2 + k)), 0, 255);
    e.col = {c[0], c[1], c[2], c[3]};
    return finish_item(L, e);
}
int l_gui_keybind(lua_State* L) {
    GuiItem& e = new_item(L, GuiItem::Keybind, check_label(L, 1));
    e.i = std::clamp(static_cast<int>(luaL_optinteger(L, 2, 0)), 0, 255);
    return finish_item(L, e);
}
int l_gui_text_input(lua_State* L) {
    GuiItem& e = new_item(L, GuiItem::Text, check_label(L, 1));
    snprintf(e.text, sizeof(e.text), "%s", luaL_optstring(L, 2, ""));
    return finish_item(L, e);
}
int l_gui_divider(lua_State* L) {
    GuiItem& e = new_item(L, GuiItem::Divider, check_label(L, 1));
    return finish_item(L, e);
}
int l_gui_label(lua_State* L) {
    GuiItem& e = new_item(L, GuiItem::Label, check_label(L, 1));
    return finish_item(L, e);
}
int l_gui_button(lua_State* L) {
    const std::string label = check_label(L, 1);
    GuiItem& e = new_item(L, GuiItem::Button, label);
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TFUNCTION);
        lua_pushvalue(L, 2);
        e.callback = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    return finish_item(L, e);
}
int l_gui_get(lua_State* L) {
    GuiItem& e = item_arg(L, 1);
    switch (e.type) {
    case GuiItem::Checkbox: lua_pushboolean(L, e.b); return 1;
    case GuiItem::Slider: lua_pushinteger(L, e.i); return 1;
    case GuiItem::FloatSlider: lua_pushnumber(L, e.f); return 1;
    case GuiItem::Dropdown: lua_pushinteger(L, e.i); lua_pushstring(L, e.items[static_cast<size_t>(e.i)].c_str()); return 2;
    case GuiItem::Color:
        lua_pushinteger(L, e.col.r);
        lua_pushinteger(L, e.col.g);
        lua_pushinteger(L, e.col.b);
        lua_pushinteger(L, e.col.a);
        return 4;
    case GuiItem::Keybind: lua_pushinteger(L, e.i); lua_pushboolean(L, e.i > 0 && input::down(e.i)); return 2;
    case GuiItem::Text: lua_pushstring(L, e.text); return 1;
    default: lua_pushstring(L, e.label.c_str()); return 1;
    }
}
int l_gui_set(lua_State* L) {
    GuiItem& e = item_arg(L, 1);
    switch (e.type) {
    case GuiItem::Checkbox: e.b = lua_toboolean(L, 2); break;
    case GuiItem::Slider: e.i = std::clamp(static_cast<int>(luaL_checkinteger(L, 2)), e.ilo, e.ihi); break;
    case GuiItem::FloatSlider: e.f = std::clamp(num(L, 2), e.flo, e.fhi); break;
    case GuiItem::Dropdown: e.i = std::clamp(static_cast<int>(luaL_checkinteger(L, 2)), 0, static_cast<int>(e.items.size()) - 1); break;
    case GuiItem::Keybind: e.i = std::clamp(static_cast<int>(luaL_checkinteger(L, 2)), 0, 255); break;
    case GuiItem::Color: {
        const ImU32 c = check_color(L, 2);
        e.col = {static_cast<int>(c & 0xFF), static_cast<int>((c >> 8) & 0xFF), static_cast<int>((c >> 16) & 0xFF), static_cast<int>((c >> 24) & 0xFF)};
        break;
    }
    case GuiItem::Text: snprintf(e.text, sizeof(e.text), "%s", luaL_checkstring(L, 2)); break;
    default: e.label = check_label(L, 2); break;
    }
    script_of(L)->dirty = true;
    return 0;
}
int l_gui_set_visible(lua_State* L) {
    item_arg(L, 1).visible = lua_toboolean(L, 2);
    return 0;
}
int l_gui_set_callback(lua_State* L) {
    GuiItem& e = item_arg(L, 1);
    if (e.callback != LUA_NOREF)
        luaL_unref(L, LUA_REGISTRYINDEX, e.callback);
    e.callback = LUA_NOREF;
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TFUNCTION);
        lua_pushvalue(L, 2);
        e.callback = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    return 0;
}

// ---- config (doliprane's own settings) --------------------------------------------------------------------------------------------
int l_config_get(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    double v = 0.0;
    if (!cfg::get_setting(path, v))
        return 0;
    if (cfg::setting_kind(path) == 1)
        lua_pushboolean(L, v != 0.0);
    else
        lua_pushnumber(L, v);
    return 1;
}
int l_config_set(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    double v = 0.0;
    if (!cfg::get_setting(path, v))
        return luaL_error(L, "config.set: unknown path '%s' (see config.list())", path);
    const double nv = lua_isboolean(L, 2) ? (lua_toboolean(L, 2) ? 1.0 : 0.0) : luaL_checknumber(L, 2);
    lua_pushboolean(L, cfg::set_setting(path, nv));
    return 1;
}
int l_config_list(lua_State* L) {
    const std::vector<std::string> names = cfg::setting_names();
    lua_createtable(L, static_cast<int>(names.size()), 0);
    for (size_t i = 0; i < names.size(); ++i) {
        lua_createtable(L, 0, 2);
        lua_pushstring(L, names[i].c_str());
        lua_setfield(L, -2, "path");
        const int k = cfg::setting_kind(names[i]);
        lua_pushstring(L, k == 1 ? "bool" : k == 2 ? "int" : "float");
        lua_setfield(L, -2, "type");
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}
int l_config_save(lua_State* L) {
    lua_pushboolean(L, cfg::save());
    return 1;
}

// ---- imgui (only inside the "menu" callback) -------------------------------------------------------------------------------------
void need_menu(lua_State* L) {
    if (!g_imgui)
        luaL_error(L, "imgui is only available inside the \"menu\" callback");
}
void need_window(lua_State* L) {
    need_menu(L);
    if (g_imgui_depth <= 0)
        luaL_error(L, "imgui widget called outside imgui.begin()");
}
int l_im_begin(lua_State* L) {
    need_menu(L);
    const char* title = luaL_checkstring(L, 1);
    if (!title[0] || std::strlen(title) > 63)
        return luaL_error(L, "imgui.begin: title must be 1-63 characters");
    bool open = lua_isnoneornil(L, 2) || lua_toboolean(L, 2);
    if (!open) {
        lua_pushboolean(L, 0);
        lua_pushboolean(L, 0);
        return 2;
    }
    const float w = opt_num(L, 3, 340.f), h = opt_num(L, 4, 0.f);
    if (w > 0.f)
        ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);
    ++g_imgui_depth;
    const std::string id = std::string(title) + "##lua_" + script_of(L)->name;
    const bool visible = ImGui::Begin(id.c_str(), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
    lua_pushboolean(L, visible);
    lua_pushboolean(L, open);
    return 2;
}
int l_im_end(lua_State* L) {
    need_menu(L);
    if (g_imgui_depth <= 0)
        return luaL_error(L, "imgui.end_window() without a matching imgui.begin()");
    ImGui::End();
    --g_imgui_depth;
    return 0;
}
int l_im_next_pos(lua_State* L) {
    need_menu(L);
    ImGui::SetNextWindowPos(ImVec2(num(L, 1), num(L, 2)), ImGuiCond_FirstUseEver);
    return 0;
}
int l_im_next_size(lua_State* L) {
    need_menu(L);
    ImGui::SetNextWindowSize(ImVec2(num(L, 1), num(L, 2)), ImGuiCond_FirstUseEver);
    return 0;
}
int l_im_text(lua_State* L) {
    need_window(L);
    ImGui::TextUnformatted(luaL_checkstring(L, 1));
    return 0;
}
int l_im_text_colored(lua_State* L) {
    need_window(L);
    const char* t = luaL_checkstring(L, 1);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(check_color(L, 2)), "%s", t);
    return 0;
}
int l_im_checkbox(lua_State* L) {
    need_window(L);
    bool v = lua_toboolean(L, 2);
    const bool changed = ImGui::Checkbox(luaL_checkstring(L, 1), &v);
    lua_pushboolean(L, v);
    lua_pushboolean(L, changed);
    return 2;
}
int l_im_slider_float(lua_State* L) {
    need_window(L);
    float v = num(L, 2);
    const bool changed = ImGui::SliderFloat(luaL_checkstring(L, 1), &v, num(L, 3), num(L, 4), "%.2f");
    lua_pushnumber(L, v);
    lua_pushboolean(L, changed);
    return 2;
}
int l_im_slider_int(lua_State* L) {
    need_window(L);
    int v = static_cast<int>(luaL_checkinteger(L, 2));
    const bool changed = ImGui::SliderInt(luaL_checkstring(L, 1), &v, static_cast<int>(luaL_checkinteger(L, 3)), static_cast<int>(luaL_checkinteger(L, 4)));
    lua_pushinteger(L, v);
    lua_pushboolean(L, changed);
    return 2;
}
int l_im_input_text(lua_State* L) {
    need_window(L);
    const std::string label = luaL_checkstring(L, 1);
    auto& st = script_of(L)->imgui;
    auto it = st.find("t:" + label);
    if (it == st.end())
        it = st.emplace("t:" + label, ImguiState{luaL_optstring(L, 2, "")}).first;
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", it->second.text.c_str());
    const bool changed = ImGui::InputText(label.c_str(), buf, sizeof(buf));
    it->second.text = buf;
    lua_pushstring(L, buf);
    lua_pushboolean(L, changed);
    return 2;
}
int l_im_input_int(lua_State* L) {
    need_window(L);
    int v = static_cast<int>(luaL_checkinteger(L, 2));
    const bool changed = ImGui::InputInt(luaL_checkstring(L, 1), &v);
    lua_pushinteger(L, v);
    lua_pushboolean(L, changed);
    return 2;
}
int l_im_button(lua_State* L) {
    need_window(L);
    lua_pushboolean(L, ImGui::Button(luaL_checkstring(L, 1), ImVec2(opt_num(L, 2, 0.f), opt_num(L, 3, 0.f))));
    return 1;
}
int l_im_combo(lua_State* L) {
    need_window(L);
    const char* label = luaL_checkstring(L, 1);
    int sel = static_cast<int>(luaL_checkinteger(L, 2)) - 1;
    std::vector<std::string> items;
    if (lua_istable(L, 3)) {
        const lua_Integer n = luaL_len(L, 3);
        for (lua_Integer k = 1; k <= n && k <= 64; ++k) {
            lua_rawgeti(L, 3, k);
            items.emplace_back(luaL_tolstring(L, -1, nullptr));
            lua_pop(L, 2);
        }
    } else {
        for (int i = 3; i <= lua_gettop(L) && items.size() < 64; ++i)
            items.emplace_back(luaL_checkstring(L, i));
    }
    if (items.empty())
        return luaL_error(L, "imgui.combo: options must not be empty");
    std::vector<const char*> ptrs;
    for (const auto& s : items)
        ptrs.push_back(s.c_str());
    sel = std::clamp(sel, 0, static_cast<int>(items.size()) - 1);
    const bool changed = ImGui::Combo(label, &sel, ptrs.data(), static_cast<int>(ptrs.size()));
    lua_pushinteger(L, sel + 1);
    lua_pushboolean(L, changed);
    return 2;
}
int l_im_separator(lua_State* L) {
    need_window(L);
    ImGui::Separator();
    return 0;
}
int l_im_same_line(lua_State* L) {
    need_window(L);
    ImGui::SameLine();
    return 0;
}
int l_im_spacing(lua_State* L) {
    need_window(L);
    ImGui::Spacing();
    return 0;
}
int l_im_color_edit(lua_State* L) {
    need_window(L);
    const std::string label = luaL_checkstring(L, 1);
    auto& st = script_of(L)->imgui;
    auto it = st.find("c:" + label);
    if (it == st.end()) {
        ImguiState s;
        for (int k = 0; k < 4; ++k)
            s.col[k] = static_cast<float>(luaL_optnumber(L, 2 + k, 255.0)) / 255.f;
        it = st.emplace("c:" + label, s).first;
    }
    ImGui::ColorEdit4(label.c_str(), it->second.col, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_Uint8);
    for (int k = 0; k < 4; ++k)
        lua_pushinteger(L, static_cast<lua_Integer>(std::lround(it->second.col[k] * 255.f)));
    return 4;
}

// ---- database: <script>.db in the lua folder (key, type, value per line) ------------------------------------------------------------
std::map<std::string, std::string> db_load(const Script& s) {
    std::map<std::string, std::string> out;
    std::string text;
    if (!read_file(folder_path(s.name + ".db"), text))
        return out;
    std::stringstream ss(text);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const size_t tab = line.find('\t');
        if (tab != std::string::npos && tab > 0)
            out[line.substr(0, tab)] = line.substr(tab + 1);
    }
    return out;
}
int l_db_read(lua_State* L) {
    const std::string key = luaL_checkstring(L, 1);
    const auto db = db_load(*script_of(L));
    const auto it = db.find(key);
    if (it == db.end() || it->second.size() < 2) {
        lua_pushnil(L);
        return 1;
    }
    const std::string v = it->second.substr(2);
    switch (it->second[0]) {
    case 'n': lua_pushnumber(L, std::atof(v.c_str())); break;
    case 'b': lua_pushboolean(L, v == "1"); break;
    default: lua_pushstring(L, v.c_str()); break;
    }
    return 1;
}
int l_db_write(lua_State* L) {
    const std::string key = luaL_checkstring(L, 1);
    if (key.empty() || key.size() > 63 || key.find_first_of("\t\r\n") != std::string::npos)
        return luaL_error(L, "database.write: the key must be 1-63 characters, no tabs or line breaks");
    Script* s = script_of(L);
    auto db = db_load(*s);
    if (lua_isnoneornil(L, 2)) {
        db.erase(key);
    } else if (lua_isboolean(L, 2)) {
        db[key] = std::string("b\t") + (lua_toboolean(L, 2) ? "1" : "0");
    } else if (lua_type(L, 2) == LUA_TNUMBER) {
        char buf[64];
        snprintf(buf, sizeof(buf), "n\t%.17g", lua_tonumber(L, 2));
        db[key] = buf;
    } else if (lua_type(L, 2) == LUA_TSTRING) {
        std::string v = lua_tostring(L, 2);
        if (v.size() > 4000)
            return luaL_error(L, "database.write: string values must be under 4000 bytes");
        for (char& ch : v)
            if (ch == '\n' || ch == '\r' || ch == '\t')
                ch = ' ';
        db[key] = "s\t" + v;
    } else {
        return luaL_error(L, "database.write: the value must be a string, number, boolean or nil");
    }
    std::ofstream f(folder_path(s->name + ".db"), std::ios::binary | std::ios::trunc);
    for (const auto& [k, v] : db)
        f << k << '\t' << v << '\n';
    return 0;
}

// ---- http (WinHTTP on a helper thread; the callback runs on the render thread) -------------------------------------------------------
std::wstring widen(const std::string& s) {
    if (s.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

void http_run(std::shared_ptr<HttpJob> job) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {}, path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2047;
    wchar_t extra[2048] = {};
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 2047;
    HINTERNET ses = nullptr, con = nullptr, req = nullptr;
    if (WinHttpCrackUrl(job->url.c_str(), 0, 0, &uc) &&
        (ses = WinHttpOpen(L"doliprane-lua", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)) != nullptr) {
        WinHttpSetTimeouts(ses, 10000, 10000, 15000, 15000);
        con = WinHttpConnect(ses, host, uc.nPort, 0);
        const std::wstring object = std::wstring(path) + extra;
        if (con)
            req = WinHttpOpenRequest(con, job->method.c_str(), object.empty() ? L"/" : object.c_str(), nullptr, WINHTTP_NO_REFERER,
                                     WINHTTP_DEFAULT_ACCEPT_TYPES, uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
        if (req && WinHttpSendRequest(req, job->headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : job->headers.c_str(),
                                      job->headers.empty() ? 0 : static_cast<DWORD>(-1L), job->body.empty() ? WINHTTP_NO_REQUEST_DATA : job->body.data(),
                                      static_cast<DWORD>(job->body.size()), static_cast<DWORD>(job->body.size()), 0) &&
            WinHttpReceiveResponse(req, nullptr)) {
            DWORD status = 0, size = sizeof(status);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
            job->status = static_cast<int>(status);
            char buf[8192];
            DWORD got = 0;
            while (WinHttpReadData(req, buf, sizeof(buf), &got) && got > 0 && job->response.size() < kMaxHttpBytes)
                job->response.append(buf, got);
            job->ok = true;
        }
    }
    if (req)
        WinHttpCloseHandle(req);
    if (con)
        WinHttpCloseHandle(con);
    if (ses)
        WinHttpCloseHandle(ses);
    job->done = true;
    --g_http_running;
}

int start_http(lua_State* L, const std::string& method, const std::string& url, int opts_idx, int cb_idx) {
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0)
        return luaL_error(L, "http: the url must start with http:// or https://");
    if (url.size() > 2000 || url.find_first_of("\r\n\"'` ") != std::string::npos)
        return luaL_error(L, "http: bad url");
    luaL_checktype(L, cb_idx, LUA_TFUNCTION);
    Script* s = script_of(L);
    if (s->http.size() >= 8)
        return luaL_error(L, "http: too many requests at once (max 8 per script)");
    auto job = std::make_shared<HttpJob>();
    job->method = widen(method);
    job->url = widen(url);
    if (opts_idx > 0 && lua_istable(L, opts_idx)) {
        lua_getfield(L, opts_idx, "headers");
        if (lua_istable(L, -1)) {
            const lua_Integer n = luaL_len(L, -1);
            for (lua_Integer k = 1; k <= n && k <= 32; ++k) {
                lua_rawgeti(L, -1, k);
                const std::string h = luaL_checkstring(L, -1);
                lua_pop(L, 1);
                if (h.find_first_of("\r\n") != std::string::npos)
                    return luaL_error(L, "http: a header contains a line break");
                job->headers += widen(h) + L"\r\n";
            }
        }
        lua_pop(L, 1);
        lua_getfield(L, opts_idx, "body");
        if (!lua_isnil(L, -1)) {
            size_t n = 0;
            const char* b = luaL_checklstring(L, -1, &n);
            job->body.assign(b, n);
        }
        lua_pop(L, 1);
    }
    lua_pushvalue(L, cb_idx);
    s->http.push_back({job, luaL_ref(L, LUA_REGISTRYINDEX)});
    ++g_http_running;
    std::thread(http_run, job).detach();
    return 0;
}
int l_http_get(lua_State* L) { return start_http(L, "GET", luaL_checkstring(L, 1), 0, 2); }
int l_http_request(lua_State* L) {
    std::string method = luaL_checkstring(L, 1);
    for (char& ch : method) {
        if (!std::isalpha(static_cast<unsigned char>(ch)))
            return luaL_error(L, "http.request: bad method");
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    const std::string url = luaL_checkstring(L, 2);
    return lua_istable(L, 3) ? start_http(L, method, url, 3, 4) : start_http(L, method, url, 0, 3);
}

// ---- doliprane: movement, menu, file ---------------------------------------------------------------------------------------------
int l_mv_get(lua_State* L) {
    feat::PawnState s;
    float view_yaw = 0.f;
    if (!local_state(s, view_yaw)) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 16);
    push_vec_table(L, s.origin);
    lua_setfield(L, -2, "origin");
    push_vec_table(L, s.vel);
    lua_setfield(L, -2, "velocity");
    lua_pushnumber(L, s.speed2d);
    lua_setfield(L, -2, "speed");
    lua_pushnumber(L, s.vel.z);
    lua_setfield(L, -2, "vertical_speed");
    lua_pushboolean(L, s.on_ground);
    lua_setfield(L, -2, "on_ground");
    lua_pushboolean(L, s.move_type == feat::kMoveLadder);
    lua_setfield(L, -2, "on_ladder");
    lua_pushinteger(L, s.health);
    lua_setfield(L, -2, "health");
    lua_pushboolean(L, s.health > 0);
    lua_setfield(L, -2, "alive");
    lua_pushinteger(L, s.flags);
    lua_setfield(L, -2, "flags");
    lua_pushinteger(L, s.move_type);
    lua_setfield(L, -2, "move_type");
    lua_pushnumber(L, s.duck_amount);
    lua_setfield(L, -2, "duck_amount");
    lua_pushnumber(L, s.water_level);
    lua_setfield(L, -2, "water_level");
    lua_pushnumber(L, view_yaw);
    lua_setfield(L, -2, "view_yaw");
    lua_pushnumber(L, s.max_speed);
    lua_setfield(L, -2, "max_speed");
    return 1;
}
int l_mv_hud(lua_State* L) {
    const feat::Hud h = feat::hud_snapshot();
    lua_createtable(L, 0, 7);
    lua_pushboolean(L, h.in_game);
    lua_setfield(L, -2, "in_game");
    lua_pushnumber(L, h.speed);
    lua_setfield(L, -2, "speed");
    lua_pushnumber(L, h.land_speed);
    lua_setfield(L, -2, "land_speed");
    lua_pushboolean(L, h.on_ground);
    lua_setfield(L, -2, "on_ground");
    lua_pushinteger(L, static_cast<lua_Integer>(h.edgebug_count));
    lua_setfield(L, -2, "edgebugs");
    lua_pushinteger(L, static_cast<lua_Integer>(h.pixelsurf_count));
    lua_setfield(L, -2, "pixelsurfs");
    lua_pushinteger(L, static_cast<lua_Integer>(h.user_buttons));
    lua_setfield(L, -2, "buttons");
    return 1;
}

int l_menu_accent(lua_State* L) {
    const ImU32 c = accent();
    lua_pushinteger(L, c & 0xFF);
    lua_pushinteger(L, (c >> 8) & 0xFF);
    lua_pushinteger(L, (c >> 16) & 0xFF);
    lua_pushinteger(L, 255);
    return 4;
}
int l_menu_set_accent(lua_State* L) {
    if (lua_isnoneornil(L, 1)) {
        set_accent_override(false, 0, 0, 0);
        return 0;
    }
    const ImU32 c = check_color(L, 1);
    set_accent_override(true, static_cast<int>(c & 0xFF), static_cast<int>((c >> 8) & 0xFF), static_cast<int>((c >> 16) & 0xFF));
    return 0;
}
int l_menu_set_open(lua_State* L) {
    overlay::set_menu_open(lua_toboolean(L, 1));
    return 0;
}
int l_menu_set_tab(lua_State* L) {
    int index = -1;
    if (lua_type(L, 1) == LUA_TSTRING) {
        const char* name = lua_tostring(L, 1);
        for (int k = 0; k < ui::kTabCount; ++k)
            if (!std::strcmp(ui::kTabNames[k], name))
                index = k;
        if (!std::strcmp(name, "players") || !std::strcmp(name, "world") || !std::strcmp(name, "view")) // the old tabs, now the visuals tab's pages
            index = ui::kTabVisuals;
    } else {
        index = static_cast<int>(luaL_checkinteger(L, 1)) - 1;
    }
    if (index < 0 || index >= ui::kTabCount)
        return luaL_error(L, "no such tab (movement, aim, visuals, hud, misc, inventory, lua, settings)");
    ui::preview_select_tab(index);
    return 0;
}
int l_menu_hovered(lua_State* L) {
    lua_pushboolean(L, ImGui::GetCurrentContext() && ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow));
    return 1;
}

int l_file_read(lua_State* L) {
    std::string text;
    if (!read_file(checked_file(L, 1), text))
        return 0;
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}
int file_put(lua_State* L, std::ios::openmode mode) {
    size_t n = 0;
    const std::string path = checked_file(L, 1);
    const char* data = luaL_checklstring(L, 2, &n);
    std::ofstream f(path, std::ios::binary | mode);
    f.write(data, static_cast<std::streamsize>(n));
    lua_pushboolean(L, static_cast<bool>(f));
    return 1;
}
int l_file_write(lua_State* L) { return file_put(L, std::ios::trunc); }
int l_file_append(lua_State* L) { return file_put(L, std::ios::app); }
int l_file_exists(lua_State* L) {
    const DWORD a = GetFileAttributesA(checked_file(L, 1).c_str());
    lua_pushboolean(L, a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY));
    return 1;
}

// ---- require: other .lua files of the folder, run once per script ---------------------------------------------------------------------
int l_require(lua_State* L) {
    std::string name = luaL_checkstring(L, 1);
    Script* s = script_of(L);
    const auto cached = s->modules.find(name);
    if (cached != s->modules.end()) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, cached->second);
        return 1;
    }
    std::string file = name;
    if (file.size() < 4 || file.substr(file.size() - 4) != ".lua")
        file += ".lua";
    if (!safe_name(file))
        return luaL_error(L, "bad module name \"%s\"", name.c_str());
    std::string code;
    if (!read_file(folder_path(file), code))
        return luaL_error(L, "module \"%s\" not found in the lua folder", name.c_str());
    if (luaL_loadbufferx(L, code.data(), code.size(), ("@" + file).c_str(), "t") != LUA_OK)
        return lua_error(L);
    lua_call(L, 0, 1);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
    }
    lua_pushvalue(L, -1);
    s->modules[name] = luaL_ref(L, LUA_REGISTRYINDEX);
    return 1;
}

// load() with text chunks only (no precompiled bytecode).
int l_load(lua_State* L) {
    size_t n = 0;
    const char* code = luaL_checklstring(L, 1, &n);
    const char* chunk = luaL_optstring(L, 2, "=(load)");
    if (luaL_loadbufferx(L, code, n, chunk, "t") != LUA_OK) {
        lua_pushnil(L);
        lua_insert(L, -2);
        return 2;
    }
    return 1;
}

// ---- building a state ----------------------------------------------------------------------------------------------------------------
void set_funcs(lua_State* L, const char* table, const luaL_Reg* fns) {
    lua_newtable(L);
    luaL_setfuncs(L, fns, 0);
    lua_setglobal(L, table);
}

void open_api(lua_State* L) {
    // safe standard libraries
    const luaL_Reg libs[] = {{LUA_GNAME, luaopen_base}, {LUA_TABLIBNAME, luaopen_table},   {LUA_STRLIBNAME, luaopen_string},
                             {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8}, {LUA_COLIBNAME, luaopen_coroutine},
                             {LUA_OSLIBNAME, luaopen_os}};
    for (const luaL_Reg& lib : libs) {
        luaL_requiref(L, lib.name, lib.func, 1);
        lua_pop(L, 1);
    }
    // os: only the clock and the date
    lua_getglobal(L, "os");
    for (const char* n : {"execute", "exit", "remove", "rename", "tmpname", "getenv", "setlocale"}) {
        lua_pushnil(L);
        lua_setfield(L, -2, n);
    }
    lua_pop(L, 1);
    for (const char* n : {"dofile", "loadfile"}) {
        lua_pushnil(L);
        lua_setglobal(L, n);
    }
    lua_register(L, "print", l_log);
    lua_register(L, "require", l_require);
    lua_register(L, "load", l_load);

    const luaL_Reg client[] = {{"set_event_callback", l_set_event_callback},
                               {"unset_event_callback", l_unset_event_callback},
                               {"log", l_log},
                               {"error_log", l_error_log},
                               {"color_log", l_color_log},
                               {"exec", l_exec},
                               {"play_sound", l_play_sound},
                               {"chat", l_chat},
                               {"delay_call", l_delay_call},
                               {"notify", l_notify},
                               {"clipboard_get", l_clipboard_get},
                               {"clipboard_set", l_clipboard_set},
                               {"get_time", l_get_time},
                               {"get_map_name", l_get_map_name},
                               {"get_screen_size", l_screen_size},
                               {"get_mouse_pos", l_mouse_pos},
                               {"is_mouse_down", l_mouse_down},
                               {"get_mouse_wheel", l_mouse_wheel},
                               {"is_menu_open", l_menu_open},
                               {"is_key_down", l_key_down},
                               {"is_key_pressed", l_key_pressed},
                               {"is_bind_down", l_key_down},
                               {"get_key_name", l_key_name},
                               {"get_fps", l_fps},
                               {"get_frametime", l_frametime},
                               {"get_tick_count", l_tick_count},
                               {"is_in_game", l_in_game},
                               {"get_script_name", l_script_name},
                               {"unload_script", l_unload},
                               {"userid_to_entindex", l_userid_to_entindex},
                               {"trace_line", l_trace_line},
                               {"trace_hull", l_trace_hull},
                               {nullptr, nullptr}};
    set_funcs(L, "client", client);

    const luaL_Reg globals[] = {{"realtime", l_g_realtime},       {"curtime", l_g_curtime},       {"frametime", l_frametime},
                                {"absoluteframetime", l_frametime}, {"tickcount", l_tick_count},  {"tickinterval", l_g_tickinterval},
                                {"framecount", l_g_framecount},   {"mapname", l_get_map_name},    {"maxplayers", l_g_maxplayers},
                                {nullptr, nullptr}};
    set_funcs(L, "globals", globals);

    const luaL_Reg cvar[] = {{"get_int", l_cvar_int},         {"get_float", l_cvar_float},       {"get_bool", l_cvar_bool},
                             {"set_float", l_cvar_set_float}, {"set_bool", l_cvar_set_bool}, {nullptr, nullptr}};
    set_funcs(L, "cvar", cvar);

    const luaL_Reg renderer[] = {{"text", l_text},
                                 {"text_size", l_text_size},
                                 {"scale", l_scale},
                                 {"line", l_line},
                                 {"rect", l_rect},
                                 {"filled_rect", l_filled_rect},
                                 {"rounded_rect", l_rounded_rect},
                                 {"gradient_rect", l_gradient_rect},
                                 {"circle", l_circle},
                                 {"circle_filled", l_circle_filled},
                                 {"triangle", l_triangle},
                                 {"polygon", l_polygon},
                                 {"arc", l_arc},
                                 {"push_clip", l_push_clip},
                                 {"pop_clip", l_pop_clip},
                                 {"panel", l_panel},
                                 {"world_to_screen", l_world_to_screen},
                                 {"load_image", l_load_image},
                                 {"load_rgba", l_load_rgba},
                                 {"image_ready", l_image_ready},
                                 {"image_size", l_image_size},
                                 {"image", l_image},
                                 {nullptr, nullptr}};
    set_funcs(L, "renderer", renderer);

    const luaL_Reg cmd[] = {{"set_buttons", l_cmd_set_buttons},       {"press_buttons", l_cmd_press_buttons},
                            {"release_buttons", l_cmd_release_buttons}, {"get_buttons", l_cmd_get_buttons},
                            {"is_button_down", l_cmd_is_button_down},   {"get_user_buttons", l_cmd_user_buttons},
                            {"get_view_angles", l_cmd_get_view},        {"set_view_angles", l_cmd_set_view},
                            {"set_camera_angles", l_cmd_set_camera},    {"get_forward_move", l_cmd_get_forward},
                            {"set_forward_move", l_cmd_set_forward},    {"get_left_move", l_cmd_get_left},
                            {"set_left_move", l_cmd_set_left},          {"set_move", l_cmd_set_move},
                            {"get_tick", l_cmd_tick},                   {nullptr, nullptr}};
    set_funcs(L, "cmd", cmd);

    lua_createtable(L, 0, 14);
    const struct {
        const char* n;
        lua_Integer v;
    } btns[] = {{"attack", 1ll << 0},     {"jump", 1ll << 1},    {"duck", 1ll << 2},        {"forward", 1ll << 3},  {"back", 1ll << 4},
                {"use", 1ll << 5},        {"moveleft", 1ll << 9}, {"moveright", 1ll << 10}, {"attack2", 1ll << 11}, {"reload", 1ll << 13},
                {"speed", 1ll << 16},     {"walk", 1ll << 16},   {"score", 1ll << 33},      {"inspect", 1ll << 35}};
    for (const auto& b : btns) {
        lua_pushinteger(L, b.v);
        lua_setfield(L, -2, b.n);
    }
    lua_setglobal(L, "buttons");

    const luaL_Reg entity[] = {{"get_local_player", l_ent_local_player},
                               {"get_local_pawn", l_ent_local_pawn},
                               {"get_players", l_ent_players},
                               {"get_player_pawn", l_ent_player_pawn},
                               {"get_player_weapon", l_ent_player_weapon},
                               {"get_player_name", l_ent_name},
                               {"get_player_info", l_ent_info},
                               {"get_team", l_ent_team},
                               {"is_alive", l_ent_alive},
                               {"is_enemy", l_ent_enemy},
                               {"is_teammate", l_ent_teammate},
                               {"from_handle", l_ent_from_handle},
                               {"get_prop", l_get_prop},
                               {"get_prop_bool", l_get_prop_bool},
                               {"get_prop_float", l_get_prop_float},
                               {"get_prop_string", l_get_prop_string},
                               {"get_prop_vector", l_get_prop_vector},
                               {"find_prop", l_find_prop},
                               {"find_prop_float", l_find_prop_float},
                               {"find_prop_string", l_find_prop_string},
                               {"find_prop_vector", l_find_prop_vector},
                               {"set_prop", l_set_prop},
                               {"set_prop_bool", l_set_prop_bool},
                               {"set_prop_float", l_set_prop_float},
                               {"set_prop_vector", l_set_prop_vector},
                               {"get_class", l_ent_class},
                               {"get_all", l_ent_all},
                               {"get_origin", l_ent_origin},
                               {"get_spectators", l_ent_spectators},
                               {nullptr, nullptr}};
    set_funcs(L, "entity", entity);

    const luaL_Reg gui[] = {{"tab", l_gui_tab},
                            {"page", l_gui_page},
                            {"checkbox", l_gui_checkbox},
                            {"slider", l_gui_slider},
                            {"float_slider", l_gui_float_slider},
                            {"dropdown", l_gui_dropdown},
                            {"color", l_gui_color},
                            {"keybind", l_gui_keybind},
                            {"text_input", l_gui_text_input},
                            {"divider", l_gui_divider},
                            {"label", l_gui_label},
                            {"button", l_gui_button},
                            {"get", l_gui_get},
                            {"set", l_gui_set},
                            {"set_visible", l_gui_set_visible},
                            {"set_callback", l_gui_set_callback},
                            {nullptr, nullptr}};
    set_funcs(L, "gui", gui);

    const luaL_Reg config[] = {{"get", l_config_get}, {"set", l_config_set}, {"list", l_config_list}, {"save", l_config_save}, {nullptr, nullptr}};
    set_funcs(L, "config", config);

    const luaL_Reg imgui[] = {{"begin", l_im_begin},
                              {"end_window", l_im_end},
                              {"set_next_window_pos", l_im_next_pos},
                              {"set_next_window_size", l_im_next_size},
                              {"text", l_im_text},
                              {"text_colored", l_im_text_colored},
                              {"checkbox", l_im_checkbox},
                              {"slider_float", l_im_slider_float},
                              {"slider_int", l_im_slider_int},
                              {"input_text", l_im_input_text},
                              {"input_int", l_im_input_int},
                              {"button", l_im_button},
                              {"combo", l_im_combo},
                              {"separator", l_im_separator},
                              {"same_line", l_im_same_line},
                              {"spacing", l_im_spacing},
                              {"color_edit", l_im_color_edit},
                              {nullptr, nullptr}};
    set_funcs(L, "imgui", imgui);

    const luaL_Reg database[] = {{"read", l_db_read}, {"write", l_db_write}, {nullptr, nullptr}};
    set_funcs(L, "database", database);
    const luaL_Reg http[] = {{"get", l_http_get}, {"request", l_http_request}, {nullptr, nullptr}};
    set_funcs(L, "http", http);

    const luaL_Reg movement[] = {{"get", l_mv_get}, {"hud", l_mv_hud}, {nullptr, nullptr}};
    set_funcs(L, "movement", movement);
    const luaL_Reg menu[] = {{"accent", l_menu_accent},     {"set_accent", l_menu_set_accent}, {"is_open", l_menu_open},
                             {"set_open", l_menu_set_open}, {"set_tab", l_menu_set_tab},       {"hovered", l_menu_hovered},
                             {nullptr, nullptr}};
    set_funcs(L, "menu", menu);
    const luaL_Reg file[] = {{"read", l_file_read}, {"write", l_file_write}, {"append", l_file_append}, {"exists", l_file_exists}, {nullptr, nullptr}};
    set_funcs(L, "file", file);
}

void release_refs(Script& s) {
    for (const Pending& p : s.pending) {
        luaL_unref(s.L, LUA_REGISTRYINDEX, p.fn);
        if (p.args != LUA_NOREF)
            luaL_unref(s.L, LUA_REGISTRYINDEX, p.args);
    }
    s.pending.clear();
    s.http.clear(); // the helper threads keep their jobs alive until they finish; nobody is called
}

void load_script(Script& s) {
    if (s.L)
        return;
    s.error.clear();
    s.callbacks.clear();
    s.items.clear();
    s.modules.clear();
    s.pending.clear();
    s.http.clear();
    s.imgui.clear();
    s.tab.clear();
    s.unload_requested = false;
    std::string code;
    if (!read_file(s.path, code)) {
        s.error = "could not read the file";
        console_error("[" + s.name + "] " + s.error);
        return;
    }
    load_values(s);
    lua_State* L = luaL_newstate();
    if (!L) {
        s.error = "out of memory";
        return;
    }
    *static_cast<Script**>(lua_getextraspace(L)) = &s;
    s.L = L;
    open_api(L);
    lua_sethook(L, limit_hook, LUA_MASKCOUNT, 10000);
    if (luaL_loadbufferx(L, kPrelude, std::strlen(kPrelude), "=prelude", "t") != LUA_OK || !protected_call(s, 0, 0, kLoadLimitMs)) {
        if (lua_gettop(L) > 0 && lua_isstring(L, -1))
            s.error = lua_tostring(L, -1);
        console_error("[" + s.name + "] the built-in helpers failed: " + s.error);
        lua_close(L);
        s.L = nullptr;
        return;
    }
    if (luaL_loadbufferx(L, code.data(), code.size(), ("@" + s.name + ".lua").c_str(), "t") != LUA_OK) {
        s.error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "syntax error";
        console_error("[" + s.name + "] " + s.error);
        lua_close(L);
        s.L = nullptr;
        s.items.clear();
        return;
    }
    if (!protected_call(s, 0, 0, kLoadLimitMs)) {
        fail(s);
        return;
    }
    console("[" + s.name + "] loaded", IM_COL32(120, 220, 120, 255));
}

void unload_script(Script& s, bool run_unload_callbacks) {
    if (!s.L)
        return;
    if (run_unload_callbacks) {
        const auto it = s.callbacks.find("unload");
        if (it != s.callbacks.end())
            for (int ref : std::vector<int>(it->second)) {
                lua_rawgeti(s.L, LUA_REGISTRYINDEX, ref);
                if (!protected_call(s, 0, 0))
                    break;
            }
    }
    save_values(s);
    release_refs(s);
    set_accent_override(false, 0, 0, 0);
    lua_close(s.L);
    s.L = nullptr;
    s.callbacks.clear();
    s.items.clear();
    s.modules.clear();
    s.imgui.clear();
    s.unload_requested = false;
    const std::string prefix = "lua/" + s.name + "/";
    for (auto it = g_images.begin(); it != g_images.end();) {
        if (it->second.rfind(prefix, 0) == 0) {
            ui::icons::drop_image(it->second);
            it = g_images.erase(it);
        } else {
            ++it;
        }
    }
    console("[" + s.name + "] unloaded", IM_COL32(150, 150, 150, 255));
}

// The folder's .lua files (the loaded ones stay as they are; a deleted file's script is unloaded).
void refresh() {
    std::vector<std::string> names;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(folder_path("*.lua").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                std::string n = fd.cFileName;
                names.push_back(n.substr(0, n.size() - 4));
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    std::sort(names.begin(), names.end());
    for (auto& sp : g_scripts)
        if (std::find(names.begin(), names.end(), sp->name) == names.end())
            unload_script(*sp);
    g_scripts.erase(std::remove_if(g_scripts.begin(), g_scripts.end(), [&](const auto& sp) {
                        return std::find(names.begin(), names.end(), sp->name) == names.end();
                    }),
                    g_scripts.end());
    for (const auto& n : names) {
        const bool have = std::any_of(g_scripts.begin(), g_scripts.end(), [&](const auto& sp) { return sp->name == n; });
        if (!have) {
            auto s = std::make_unique<Script>();
            s->name = n;
            s->path = folder_path(n + ".lua");
            g_scripts.push_back(std::move(s));
        }
    }
    std::sort(g_scripts.begin(), g_scripts.end(), [](const auto& a, const auto& b) { return a->name < b->name; });
    g_selected = std::clamp(g_selected, 0, std::max(0, static_cast<int>(g_scripts.size()) - 1));
}

// The game thread, every command (from the movement pipeline): the local player for scripts, then "createmove".
void on_command(feat::Ctx& c) {
    {
        std::lock_guard<std::mutex> l(g_local_mx);
        g_local = c.s;
        g_local_valid = c.s.valid;
        g_local_at = GetTickCount64();
    }
    std::lock_guard<std::recursive_mutex> l(g_mx);
    if (!g_ready || hooks::unloading())
        return;
    g_ctx = &c;
    fire("createmove", [](lua_State*) { return 0; });
    g_ctx = nullptr;
}

// ---- game events to the scripts ---------------------------------------------------------------------------------------------------
int field_int(const game_events::Event& e, const char* key, int def) {
    for (const auto& f : e.fields)
        if (!std::strcmp(f.key, key))
            return f.i;
    return def;
}

// Which game events a script gets: everything the game shows everyone (kills, rounds, the bomb, spawns, teams, connects); the ones that
// would tell where someone is or how hurt they are only when they are about you (your shots, your jumps, your nades, damage you dealt or
// took, purchases of your own team).
const std::set<std::string> g_yours_only = {"player_jump", "weapon_fire", "weapon_reload", "weapon_zoom", "bullet_impact", "item_pickup",
                                                "hegrenade_detonate", "flashbang_detonate", "smokegrenade_detonate", "molotov_detonate",
                                                "decoy_started"};

bool event_allowed(const game_events::Event& e, int local_slot, int local_team) {
    if (g_yours_only.count(e.name))
        return local_slot >= 0 && field_int(e, "userid", -1) == local_slot;
    if (e.name == "player_hurt" || e.name == "player_blind")
        return local_slot >= 0 && (field_int(e, "userid", -1) == local_slot || field_int(e, "attacker", -1) == local_slot);
    if (e.name == "item_purchase")
        return local_team > 1 && field_int(e, "team", 0) == local_team;
    return true;
}

void push_event(lua_State* L, const game_events::Event& e) {
    lua_createtable(L, 0, static_cast<int>(e.fields.size()) + 1);
    lua_pushstring(L, e.name.c_str());
    lua_setfield(L, -2, "name");
    for (const auto& f : e.fields) {
        switch (f.kind) {
        case game_events::Field::Float: lua_pushnumber(L, f.f); break;
        case game_events::Field::String: lua_pushstring(L, f.s.c_str()); break;
        case game_events::Field::Bool: lua_pushboolean(L, f.i != 0); break;
        default: lua_pushinteger(L, f.i); break;
        }
        lua_setfield(L, -2, f.key);
    }
}

void dispatch_game_events() {
    std::vector<game_events::Event> evs;
    game_events::drain(evs);
    if (evs.empty())
        return;
    const LocalInfo li = local_info();
    const int local_slot = li.controller_index > 0 ? li.controller_index - 1 : -1;
    for (const auto& e : evs) {
        if (!event_allowed(e, local_slot, li.team) || !any_callback(e.name.c_str()))
            continue;
        fire(e.name.c_str(), [&e](lua_State* L) {
            push_event(L, e);
            return 1;
        });
    }
}

void run_timers() {
    const ULONGLONG now = GetTickCount64();
    for (auto& sp : g_scripts) {
        Script& s = *sp;
        if (!s.L)
            continue;
        // delay_call
        std::vector<Pending> due;
        for (size_t i = 0; i < s.pending.size();) {
            if (s.pending[i].when <= now) {
                due.push_back(s.pending[i]);
                s.pending.erase(s.pending.begin() + static_cast<long>(i));
            } else {
                ++i;
            }
        }
        for (const Pending& p : due) {
            if (!s.L)
                break;
            lua_rawgeti(s.L, LUA_REGISTRYINDEX, p.fn);
            int n = 0;
            if (p.args != LUA_NOREF) {
                lua_rawgeti(s.L, LUA_REGISTRYINDEX, p.args);
                lua_getfield(s.L, -1, "n");
                const int count = static_cast<int>(lua_tointeger(s.L, -1));
                lua_pop(s.L, 1);
                for (int k = 1; k <= count; ++k)
                    lua_rawgeti(s.L, -1 - (k - 1), k);
                lua_remove(s.L, -1 - count);
                n = count;
            }
            luaL_unref(s.L, LUA_REGISTRYINDEX, p.fn);
            if (p.args != LUA_NOREF)
                luaL_unref(s.L, LUA_REGISTRYINDEX, p.args);
            if (!protected_call(s, n, 0)) {
                fail(s);
                break;
            }
        }
        // http results
        for (size_t i = 0; s.L && i < s.http.size();) {
            HttpCall call = s.http[i];
            if (!call.job->done) {
                ++i;
                continue;
            }
            s.http.erase(s.http.begin() + static_cast<long>(i));
            lua_rawgeti(s.L, LUA_REGISTRYINDEX, call.callback);
            luaL_unref(s.L, LUA_REGISTRYINDEX, call.callback);
            if (call.job->ok)
                lua_pushlstring(s.L, call.job->response.data(), call.job->response.size());
            else
                lua_pushnil(s.L);
            lua_pushinteger(s.L, call.job->status);
            if (!protected_call(s, 2, 0)) {
                fail(s);
                break;
            }
        }
        if (s.L && s.unload_requested)
            unload_script(s);
    }
}

// ---- the menu page's pieces ---------------------------------------------------------------------------------------------------------
void fill_script(int index, void* user, ListRow& out) {
    (void)user;
    const Script& s = *g_scripts[static_cast<size_t>(index)];
    out.text = s.name.c_str();
    if (s.L) {
        out.tag = "loaded";
        out.color = IM_COL32(140, 225, 140, 255);
    } else if (!s.error.empty()) {
        out.tag = "error";
        out.color = IM_COL32(240, 110, 100, 255);
    } else {
        out.tag = autoloaded(s.name) ? "on start" : nullptr;
    }
}

void draw_items(Script& s) {
    for (size_t idx = 0; idx < s.items.size(); ++idx) {
        GuiItem& e = *s.items[idx];
        if (!e.visible)
            continue;
        ImGui::PushID(&e);
        bool changed = false;
        switch (e.type) {
        case GuiItem::Checkbox: changed = checkbox(e.label.c_str(), &e.b); break;
        case GuiItem::Slider: changed = slider_int(e.label.c_str(), &e.i, e.ilo, e.ihi, "%d"); break;
        case GuiItem::FloatSlider: changed = slider_float(e.label.c_str(), &e.f, e.flo, e.fhi, "%.2f"); break;
        case GuiItem::Dropdown: changed = combo(e.label.c_str(), &e.i, e.item_ptrs.data(), static_cast<int>(e.item_ptrs.size())); break;
        case GuiItem::Color: changed = color_row(e.label.c_str(), &e.col, true); break;
        case GuiItem::Text: changed = text_input(e.label.c_str(), e.text, sizeof(e.text)); break;
        case GuiItem::Keybind: {
            const int before = e.i;
            key_field(e.label.c_str(), &e.i);
            changed = before != e.i;
            break;
        }
        case GuiItem::Divider:
            space(4.f);
            text_colored(grey(140), "%s", e.label.c_str());
            break;
        case GuiItem::Label: text("%s", e.label.c_str()); break;
        case GuiItem::Button:
            if (button(e.label.c_str()) && e.callback != LUA_NOREF && s.L) {
                lua_rawgeti(s.L, LUA_REGISTRYINDEX, e.callback);
                lua_pushinteger(s.L, static_cast<lua_Integer>(idx + 1));
                if (!protected_call(s, 1, 0))
                    s.unload_requested = true;
            }
            break;
        }
        ImGui::PopID();
        if (changed) {
            s.dirty = true;
            if (e.type != GuiItem::Button && e.callback != LUA_NOREF && s.L) {
                lua_rawgeti(s.L, LUA_REGISTRYINDEX, e.callback);
                lua_pushinteger(s.L, static_cast<lua_Integer>(idx + 1));
                if (!protected_call(s, 1, 0))
                    s.unload_requested = true;
            }
        }
        if (s.unload_requested || !s.L)
            break; // a callback failed or unloaded the script: its items are gone
    }
}

} // namespace

void set_folder(const char* folder) { g_folder = folder; }

void select_script(const char* name) {
    std::lock_guard<std::recursive_mutex> l(g_mx);
    for (size_t i = 0; i < g_scripts.size(); ++i)
        if (g_scripts[i]->name == name)
            g_selected = static_cast<int>(i);
}

void init() {
    std::lock_guard<std::recursive_mutex> l(g_mx);
    g_started = GetTickCount64();
    if (g_folder.rfind("C:\\doliprane_cs2", 0) == 0)
        CreateDirectoryA("C:\\doliprane_cs2", nullptr);
    CreateDirectoryA(g_folder.c_str(), nullptr);
    std::string text;
    if (read_file(folder_path("autoload.txt"), text)) {
        std::stringstream ss(text);
        std::string line;
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (!line.empty())
                g_autoload.push_back(line);
        }
    }
    refresh();
    feat::set_command_listener(&on_command);
    g_ready = true;
    for (auto& sp : g_scripts)
        if (autoloaded(sp->name))
            load_script(*sp);
    LOGI("lua: ready, %d script(s) in %s", static_cast<int>(g_scripts.size()), g_folder.c_str());
}

void on_paint() {
    std::lock_guard<std::recursive_mutex> l(g_mx);
    if (!g_ready || hooks::unloading())
        return;
    ++g_framecount;
    dispatch_game_events();

    // the movement events, from the HUD's counters
    static unsigned last_eb = 0, last_ps = 0;
    static bool seen = false;
    const feat::Hud h = feat::hud_snapshot();
    if (!seen) {
        seen = true;
        last_eb = h.edgebug_count;
        last_ps = h.pixelsurf_count;
    }
    const auto speed_event = [](const char* name, double speed) {
        fire(name, [speed](lua_State* L) {
            lua_createtable(L, 0, 1);
            lua_pushnumber(L, speed);
            lua_setfield(L, -2, "speed");
            return 1;
        });
    };
    if (h.edgebug_count != last_eb) {
        last_eb = h.edgebug_count;
        speed_event("edgebug", h.edgebug_speed);
    }
    if (h.pixelsurf_count != last_ps) {
        last_ps = h.pixelsurf_count;
        speed_event("pixelsurf", h.pixelsurf_speed);
    }
    run_timers();
    if (!g_images.empty() && !overlay::menu_open())
        ui::icons::pump(); // the scripts' pictures become textures (the menu does this while it is open)

    g_dl = ImGui::GetBackgroundDrawList();
    g_clip_depth = 0;
    fire("paint", [](lua_State*) { return 0; });
    while (g_clip_depth > 0) {
        g_dl->PopClipRect();
        --g_clip_depth;
    }
    g_dl = nullptr;
    draw_toasts();

    const ULONGLONG now = GetTickCount64();
    if (now - g_last_save > 2000) {
        g_last_save = now;
        for (auto& sp : g_scripts)
            if (sp->L && sp->dirty)
                save_values(*sp);
    }
}

void on_menu() {
    std::lock_guard<std::recursive_mutex> l(g_mx);
    if (!g_ready || hooks::unloading() || !any_callback("menu"))
        return;
    g_imgui = true;
    g_imgui_depth = 0;
    fire("menu", [](lua_State*) { return 0; });
    while (g_imgui_depth > 0) { // a script that failed between begin and end_window
        ImGui::End();
        --g_imgui_depth;
    }
    g_imgui = false;
}

void draw_page() {
    std::lock_guard<std::recursive_mutex> l(g_mx);
    const float top = content_top();

    // left: the scripts
    group_begin("scripts", kThirdX1, top, kThirdW);
    const float list_h = std::fmax(remaining_height() - 3.f * 24.f - 30.f, 60.f);
    list("##lua_scripts", list_h, static_cast<int>(g_scripts.size()), &g_selected, fill_script, nullptr);
    Script* sel = g_scripts.empty() ? nullptr : g_scripts[static_cast<size_t>(std::clamp(g_selected, 0, static_cast<int>(g_scripts.size()) - 1))].get();
    {
        const char* row1[] = {sel && sel->L ? "Unload" : "Load", "Reload"};
        switch (button_row(row1, 2)) {
        case 0:
            if (sel) {
                if (sel->L)
                    unload_script(*sel);
                else
                    load_script(*sel);
            }
            break;
        case 1:
            if (sel) {
                unload_script(*sel);
                load_script(*sel);
            }
            break;
        default: break;
        }
        const char* row2[] = {"Refresh", "Open folder"};
        switch (button_row(row2, 2)) {
        case 0: refresh(); break;
        case 1: ShellExecuteA(nullptr, "open", g_folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        default: break;
        }
        if (sel) {
            bool on_start = autoloaded(sel->name);
            if (checkbox("Load on start", &on_start)) {
                if (on_start)
                    g_autoload.push_back(sel->name);
                else
                    g_autoload.erase(std::remove(g_autoload.begin(), g_autoload.end(), sel->name), g_autoload.end());
                save_autoload();
            }
        }
    }
    group_end();

    // middle: the selected script's options
    const std::string title = !sel ? "options" : (!sel->tab.empty() && sel->L ? sel->tab : sel->name);
    group_begin(title.c_str(), kThirdX2, top, kThirdW);
    if (!sel) {
        text_colored(grey(130), "No scripts in the folder");
    } else if (!sel->L) {
        if (!sel->error.empty())
            text_colored(IM_COL32(240, 110, 100, 255), "Error, see the console");
        else
            text_colored(grey(130), "Not loaded");
    } else if (sel->items.empty()) {
        text_colored(grey(130), "No options");
    } else {
        draw_items(*sel);
        if (sel->unload_requested)
            unload_script(*sel);
    }
    group_end();

    // right: the console
    group_begin("console", kThirdX3, top, kThirdW);
    const float line_h = 17.f; // a text row and the gap after it
    const int fit = std::max(1, static_cast<int>((remaining_height() - 44.f) / line_h));
    const int first = std::max(0, static_cast<int>(g_console.size()) - fit);
    for (int i = first; i < static_cast<int>(g_console.size()); ++i)
        text_colored(g_console[static_cast<size_t>(i)].color, "%s", g_console[static_cast<size_t>(i)].text.c_str());
    if (g_console.empty())
        text_colored(grey(110), "Nothing yet");
    if (button("Clear"))
        g_console.clear();
    group_end();
}

void shutdown() {
    {
        std::lock_guard<std::recursive_mutex> l(g_mx);
        feat::set_command_listener(nullptr);
        g_ready = false;
        for (auto& sp : g_scripts)
            unload_script(*sp);
    }
    // the http helper threads run code of this DLL: let them finish (they time out after 15 s at most)
    for (int i = 0; i < 200 && g_http_running.load() > 0; ++i)
        Sleep(100);
}

} // namespace luaapi
