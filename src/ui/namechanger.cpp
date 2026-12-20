#include "namechanger.hpp"

#include "clantag.hpp"

#include "../config.hpp"
#include "../core/hooks.hpp"
#include "../core/log.hpp"
#include "../core/memory.hpp"
#include "../inventory/inventory.hpp"
#include "../sdk/cvars.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/offsets.hpp"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace ui::namechanger {
namespace {

constexpr const char* kGateSig = "85 C0 74 ? 48 8B 40 30 48 0F BA E0 0A 72 ? 48 C1 E8 09 A8 01 75";
constexpr const char* kSetInfoSig = "40 55 41 57 48 8D 6C 24 ? 48 81 EC ? ? ? ? 45 33 FF";
constexpr size_t kTailOffset = 19;
constexpr size_t kJnzOffset = 21;
constexpr uint8_t kJnz = 0x75, kJmp = 0xEB;
constexpr int kExecuteSlot = 25;
constexpr uintptr_t kArgc = 0x438, kArgv = 0x440; // the command's arguments, as the handler reads them
constexpr unsigned long long kCheckEvery = 3000;  // the name the server shows, looked at while a kept name is on
constexpr int kTriesPerGame = 5;                  // sent again at most this often in one game (a server that keeps the Steam name)

std::atomic<uintptr_t> g_patched{0};
bool g_tried = false;
bool g_ok = false;
std::atomic<void*> g_input_service{nullptr};
std::atomic<bool> g_hooked{false};   // the main-thread callback is in
std::atomic<bool> g_shutting{false};
std::atomic<bool> g_ours{false};     // a name of ours is on (main thread)

using SetInfoFn = uintptr_t(__fastcall*)(void*, void*);
SetInfoFn g_setinfo = nullptr;
std::atomic<bool> g_from_us{false};     // our own setinfo is running (main thread): its value is not the player's own name
std::atomic<bool> g_passthrough{false}; // the own name going back: left as it is

std::mutex g_lock;
std::vector<std::string> g_pending; // the commands waiting for the main thread
std::string g_own;                  // the player's own name: what the game sets, or the server showed before ours
char g_send[128] = {};              // the value the hook gave the handler (main thread)
std::vector<std::string> g_sent;    // the names of ours sent lately: one coming back through setinfo is not the player's own

// No quotes, semicolons or control characters, `max` characters at most.
std::string clean(const char* name, size_t max) {
    std::string out;
    for (const char* p = name; p && *p && out.size() < max; ++p) {
        const unsigned char ch = static_cast<unsigned char>(*p);
        if (ch < 0x20 || ch == '"' || ch == ';' || ch == 0x7F)
            continue;
        out += static_cast<char>(ch);
    }
    return out;
}

std::string own_name() {
    std::lock_guard<std::mutex> l(g_lock);
    return g_own;
}

void remember_sent(const std::string& name) {
    std::lock_guard<std::mutex> l(g_lock);
    if (std::find(g_sent.begin(), g_sent.end(), name) != g_sent.end())
        return;
    g_sent.push_back(name);
    if (g_sent.size() > 96)
        g_sent.erase(g_sent.begin());
}

bool sent_by_us(const char* name) {
    std::lock_guard<std::mutex> l(g_lock);
    return std::find(g_sent.begin(), g_sent.end(), name) != g_sent.end();
}

std::string lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Every character a tag of `tag` can show (any animation: its letters in either case, the glitch's look-alikes, spaces).
bool tag_like(const std::string& inside, const std::string& tag) {
    static const char* lookalikes = "4310|5789";
    for (const char ch : lower(inside))
        if (ch != ' ' && tag.find(ch) == std::string::npos && !std::strchr(lookalikes, ch))
            return false;
    return true;
}

// A name without the tags in front of it - ours, any step of any animation ("[dolip] ", "{doliprane} "), and the older unbracketed
// ones ("doliprane doliprane name": the game sent a tagged name back as the player's own, and each step put one more in front).
std::string strip_tags(std::string name) {
    const std::string tag = lower(clantag::text());
    if (tag.empty())
        return name;
    for (int guard = 0; guard < 32; ++guard) {
        if (name.size() > 2 && std::strchr("[{(<|", name[0])) {
            const size_t close = name.find_first_of("]})>|", 1);
            if (close != std::string::npos && close + 1 < name.size() && name[close + 1] == ' ' && tag_like(name.substr(1, close - 1), tag)) {
                name.erase(0, close + 2);
                continue;
            }
        }
        const size_t space = name.find(' ');
        if (space != std::string::npos && space > 0 && space + 1 < name.size() && tag.rfind(lower(name.substr(0, space)), 0) == 0) {
            name.erase(0, space + 1);
            continue;
        }
        break;
    }
    return name;
}

void set_own(const std::string& name) {
    const std::string own = strip_tags(name);
    if (own.empty())
        return;
    std::lock_guard<std::mutex> l(g_lock);
    g_own = own;
}

// The name doliprane wants sent ("" = none: the value passes as it is).
std::string wanted() {
    const auto& S = cfg::get();
    std::string base = S.namechanger_on ? clean(S.namechanger_applied, 31) : std::string();
    const std::string tag = clantag::now();
    if (base.empty() && tag.empty())
        return {};
    if (base.empty())
        base = own_name();
    return tag.empty() ? base : base.empty() ? tag : tag + " " + base;
}

// ---- the setinfo hook ------------------------------------------------------------------------------------------------------------
// The value slot of a "setinfo name <value>" call and its text (false: another key, or not the arguments expected). Guarded as a whole.
bool name_value(void* args, const char*** slot, const char** value) {
    __try {
        const auto at = reinterpret_cast<uintptr_t>(args);
        if (*reinterpret_cast<const int*>(at + kArgc) != 3)
            return false;
        const char** argv = *reinterpret_cast<const char***>(at + kArgv);
        if (!argv || !argv[1] || !argv[2] || _stricmp(argv[1], "name") != 0)
            return false;
        *slot = &argv[2];
        *value = argv[2];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool put_value(const char** slot, const char* value) {
    __try {
        *slot = value;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uintptr_t __fastcall hk_setinfo(void* self, void* args) {
    hooks::Scope scope;
    const char** slot = nullptr;
    const char* value = nullptr;
    if (!hooks::unloading() && reinterpret_cast<uintptr_t>(args) > 0x10000 && name_value(args, &slot, &value)) {
        char given[128] = {};
        mem::read_cstr(reinterpret_cast<uintptr_t>(value), given, sizeof(given));
        // the game's own (a new game's Steam name) or the console's - not one of ours coming back: the game runs our setinfo later
        // in the frame, after the flags above are down
        if (!g_from_us.load() && !g_passthrough.load() && given[0] && !sent_by_us(given))
            set_own(given);
        const std::string want = g_passthrough.load() ? std::string() : wanted();
        if (!want.empty()) {
            std::snprintf(g_send, sizeof(g_send), "%s", want.c_str());
            remember_sent(g_send);
            put_value(slot, g_send);
        }
    }
    return g_setinfo(self, args);
}

// ---- engine2 -----------------------------------------------------------------------------------------------------------------------
bool write_code_byte(uintptr_t at, uint8_t value) {
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(at), 1, PAGE_EXECUTE_READWRITE, &old))
        return false;
    const bool ok = mem::write_raw(at, &value, 1);
    DWORD ignored = 0;
    VirtualProtect(reinterpret_cast<void*>(at), 1, old, &ignored);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), 1);
    return ok;
}

// The gate made a jmp, InputService_001 found, the handler hooked (render thread, once).
bool prepare() {
    if (g_tried)
        return g_ok;
    g_tried = true;
    mem::Module engine;
    if (!mem::get_module("engine2.dll", engine)) {
        LOGW("name changer: engine2.dll not found");
        return false;
    }
    size_t n = 0;
    const uintptr_t sig = mem::find_pattern(engine, kGateSig, &n);
    if (!sig || n != 1) {
        LOGW("name changer: the setinfo gate %s - left as it is", n ? "matched more than once" : "was not found");
        return false;
    }
    uint8_t tail[3] = {};
    if (!mem::read_raw(sig + kTailOffset, tail, sizeof(tail)) || tail[0] != 0xA8 || tail[1] != 0x01 || tail[2] != kJnz) {
        LOGW("name changer: the setinfo gate does not look as expected - left as it is");
        return false;
    }
    void* service = mem::get_interface("engine2.dll", "InputService_001");
    if (!service) {
        LOGW("name changer: InputService_001 not found");
        return false;
    }
    const uintptr_t jnz = sig + kJnzOffset;
    if (!write_code_byte(jnz, kJmp)) {
        LOGW("name changer: the setinfo gate could not be written");
        return false;
    }
    g_patched = jnz;
    g_input_service = service;
    g_ok = true;
    LOGI("name changer: setinfo gate patched at engine2.dll+0x%llx (75 -> EB)", static_cast<unsigned long long>(jnz - engine.base));
    char own[128] = {};
    if (own_name().empty() && cvars::get_string("name", own, sizeof(own))) // the player's own name, before any of ours
        set_own(own);

    size_t m = 0;
    const uintptr_t handler = mem::find_pattern(engine, kSetInfoSig, &m);
    if (handler && m == 1 && hooks::create_inline(reinterpret_cast<void*>(handler), reinterpret_cast<void*>(&hk_setinfo),
                                                  reinterpret_cast<void**>(&g_setinfo)))
        LOGI("name changer: setinfo hooked at engine2.dll+0x%llx", static_cast<unsigned long long>(handler - engine.base));
    else
        LOGW("name changer: the setinfo handler %s - names are sent as they are", m > 1 ? "matched more than once" : "was not hooked");
    return true;
}

// No C++ objects in here: it is guarded as a whole.
bool execute_native(void* service, const char* command) {
    __try {
        using Execute = void (*)(void*, int, const char*, int);
        const auto vtable = *reinterpret_cast<void***>(service);
        reinterpret_cast<Execute>(vtable[kExecuteSlot])(service, 5, command, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void* service() {
    if (!g_input_service.load())
        g_input_service = mem::get_interface("engine2.dll", "InputService_001");
    return g_input_service.load();
}

// Main thread: "setinfo name <name>", ours (not taken for the player's own) unless `own`.
void send_name(void* svc, const std::string& name, bool own) {
    const std::string text = clean(name.c_str(), 127);
    if (!own)
        remember_sent(text);
    const std::string command = "setinfo name \"" + text + "\"";
    (own ? g_passthrough : g_from_us) = true;
    if (!execute_native(svc, command.c_str()))
        LOGE("name changer: running setinfo faulted");
    g_from_us = false;
    g_passthrough = false;
}

// The name the server shows for you ("" when not in a game).
std::string shown_name(uintptr_t controller) {
    char buf[128] = {};
    if (!controller || !ents::read_text(mem::read_or<uintptr_t>(controller + off::CCSPlayerController_m_sSanitizedPlayerName), buf, sizeof(buf)))
        return {};
    return buf;
}

bool same_name(const std::string& a, const std::string& b) {
    const auto squeeze = [](const std::string& s) {
        std::string out;
        for (const char c : s)
            if (!std::isspace(static_cast<unsigned char>(c)))
                out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    return squeeze(a) == squeeze(b);
}

// The game's main thread, every frame: the commands waiting, then the name (the tag's steps; the kept name looked at now and then).
void main_frame(void*) {
    std::vector<std::string> commands;
    {
        std::lock_guard<std::mutex> l(g_lock);
        commands.swap(g_pending);
    }
    void* svc = g_input_service.load();
    if (!svc)
        return;
    for (const std::string& command : commands)
        if (!execute_native(svc, command.c_str()))
            LOGE("console: running \"%s\" faulted", command.c_str());

    static unsigned long long next = 0;
    static uintptr_t last_controller = 0;
    static int tries = 0;
    static std::string last_menu; // the name last sent outside a game
    const unsigned long long now = GetTickCount64();
    if (now < next)
        return;
    const uintptr_t es = ents::entity_system();
    const uintptr_t controller = es ? ents::find_local(es).controller : 0;
    if (controller != last_controller) { // another game (or out of one): looked at afresh
        last_controller = controller;
        tries = 0;
        last_menu.clear();
    }
    const std::string shown = shown_name(controller);
    if (!shown.empty() && !g_ours.load() && own_name().empty())
        set_own(shown); // the server's name for you before any of ours

    const std::string want = g_shutting.load() ? std::string() : wanted();
    if (want.empty()) { // neither on: the player's own name back, once
        next = now + 500;
        if (g_ours.exchange(false)) {
            const std::string own = own_name();
            if (!own.empty()) {
                send_name(svc, own, true);
                LOGI("name changer: own name back (%s)", own.c_str());
            }
        }
        return;
    }
    if (!clantag::now().empty()) { // the tag: every step, in a game
        next = now + static_cast<unsigned long long>(clantag::step_ms());
        if (controller) {
            send_name(svc, want, false);
            g_ours = true;
        }
        return;
    }
    // the kept name: sent outside a game when it changes (the next game starts with it), in a game whenever the server shows another
    next = now + (controller ? kCheckEvery : 500);
    if (!controller) {
        if (want != last_menu) {
            last_menu = want;
            send_name(svc, want, false);
            g_ours = true;
        }
    } else if (!same_name(shown, want) && tries < kTriesPerGame) {
        ++tries;
        send_name(svc, want, false);
        g_ours = true;
        LOGI("name changer: \"%s\" sent (the server showed \"%s\")%s", want.c_str(), shown.c_str(),
             tries == kTriesPerGame ? " - not again in this game" : "");
    }
}

} // namespace

bool set_name(const char* name) {
    if (!name || hooks::unloading() || !prepare())
        return false;
    auto& S = cfg::get();
    const std::string clean_name = clean(name, 31);
    if (clean_name.empty())
        return false;
    std::snprintf(S.namechanger_applied, sizeof(S.namechanger_applied), "%s", clean_name.c_str());
    S.namechanger_on = true;
    LOGI("name changer: \"%s\" kept", clean_name.c_str());
    return true;
}

void reset_name() {
    auto& S = cfg::get();
    S.namechanger_on = false;
    LOGI("name changer: own name");
}

bool run_command(const char* command) {
    if (!command || !*command || hooks::unloading() || !service())
        return false;
    std::lock_guard<std::mutex> l(g_lock);
    if (g_pending.size() >= 32)
        return false;
    g_pending.emplace_back(command);
    return true;
}

void tick() {
    const auto& S = cfg::get();
    bool waiting = false;
    {
        std::lock_guard<std::mutex> l(g_lock);
        waiting = !g_pending.empty();
    }
    const bool name_work = (S.namechanger_on && S.namechanger_applied[0]) || S.clantag || g_ours.load();
    if (name_work && !hooks::unloading() && !g_shutting.load())
        prepare();
    if ((waiting || name_work) && !g_hooked.load() && !hooks::unloading())
        g_hooked = inv::on_main_thread(&main_frame);
}

void shutdown() {
    g_shutting = true;
    if (g_hooked.load())
        for (int i = 0; i < 60 && g_ours.load(); ++i) // the main thread sends the own name back within a frame or two
            Sleep(10);
    const uintptr_t at = g_patched.exchange(0);
    if (at && write_code_byte(at, kJnz))
        LOGI("name changer: setinfo gate put back");
}

} // namespace ui::namechanger
