#include "watermark.hpp"

#include "../config.hpp"
#include "../core/memory.hpp"
#include "../sdk/entities.hpp"
#include "../features/movement.hpp"
#include "../sdk/game.hpp"
#include "../sdk/offsets.hpp"
#include "skin.hpp"

#include <Windows.h>
#include <imgui.h>

#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

#pragma comment(lib, "advapi32.lib") // RegGetValueW (where Steam is)

namespace ui {
namespace {

// The Steam name, known in the main menu too: the PersonaName Steam keeps for the account it signed in last, in its
// config\loginusers.vdf (read again each minute). Never through the Steam API: its calls wait on the Steam client, and made from
// the render thread right after the game started one froze the game (2026-10-10).
std::string steam_name() {
    static std::string cached;
    static ULONGLONG next = 0;
    const ULONGLONG now = GetTickCount64();
    if (now < next)
        return cached;
    next = now + 60000;
    wchar_t dir[MAX_PATH] = {};
    DWORD size = sizeof(dir);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, dir, &size) != ERROR_SUCCESS)
        return cached;
    std::ifstream f(std::wstring(dir) + L"\\config\\loginusers.vdf", std::ios::binary);
    if (!f)
        return cached;
    std::string text;
    text.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    // the account signed in now (Steam keeps its account id there while it runs); its entry is keyed by the 64-bit Steam id
    DWORD active = 0;
    DWORD active_size = sizeof(active);
    unsigned long long steam_id = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", L"ActiveUser", RRF_RT_REG_DWORD, nullptr, &active, &active_size) ==
            ERROR_SUCCESS &&
        active != 0)
        steam_id = 76561197960265728ull + active;
    if (const std::string n = steam_persona_from_vdf(text, steam_id); !n.empty())
        cached = n.substr(0, 63); // Steam's own string (UTF-8; the font draws the plain letters)
    return cached;
}

TickMeter g_ticks;

WatermarkInfo collect(const feat::Hud& h) {
    auto& S = cfg::get();
    WatermarkInfo info;
    if (S.wm_name)
        info.name = steam_name();
    // in a match: your controller (alive or dead) for the ping, and the name when Steam gave none
    const uintptr_t es = ents::entity_system();
    const ents::Local loc = es ? ents::find_local(es) : ents::Local{};
    if (loc.controller) {
        if (S.wm_ping)
            info.ping = mem::read_or<int>(loc.controller + off::CCSPlayerController_m_iPing, -1);
        if (S.wm_name && info.name.empty()) {
            char buf[64] = {};
            if (mem::read_cstr(mem::read_or<uintptr_t>(loc.controller + off::CCSPlayerController_m_sSanitizedPlayerName), buf, sizeof(buf)))
                info.name = buf;
        }
        if (S.wm_velocity)
            info.speed = h.in_game ? static_cast<int>(h.speed + 0.5f) : 0;
    }
    g_ticks.update(loc.controller ? game::tick_count() : -1, GetTickCount64());
    if (S.wm_tick)
        info.tick_rate = g_ticks.rate;
    if (S.wm_fps)
        info.fps = static_cast<int>(std::lround(ImGui::GetIO().Framerate));
    if (S.wm_time) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        std::snprintf(info.time, sizeof(info.time), "%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
    }
    return info;
}

// One part: a bold value and a regular grey unit after it ("24" + " ms").
struct Part {
    std::string value, unit;
    bool accent = false;
};

std::vector<Part> parts_of(const WatermarkInfo& info) {
    std::vector<Part> parts;
    parts.push_back({"doliprane", "", true});
    if (!info.name.empty())
        parts.push_back({info.name, ""});
    if (info.ping >= 0)
        parts.push_back({std::to_string(info.ping), " ms"});
    if (info.speed >= 0)
        parts.push_back({std::to_string(info.speed), " u/s"});
    if (info.tick_rate > 0)
        parts.push_back({std::to_string(info.tick_rate), " tick"});
    if (info.fps >= 0)
        parts.push_back({std::to_string(info.fps), " fps"});
    if (info.time[0])
        parts.push_back({info.time, ""});
    return parts;
}

} // namespace

std::string current_steam_name() { return steam_name(); }

std::string steam_persona_from_vdf(const std::string& text, unsigned long long steam_id) {
    // the tokens: quoted strings (a backslash takes the next character as it is) and braces
    std::vector<std::string> toks;
    std::vector<char> kinds; // 's', '{', '}'
    for (size_t i = 0; i < text.size();) {
        const char c = text[i];
        if (c == '"') {
            std::string s;
            for (++i; i < text.size() && text[i] != '"'; ++i) {
                if (text[i] == '\\' && i + 1 < text.size())
                    ++i;
                s += text[i];
            }
            ++i;
            toks.push_back(std::move(s));
            kinds.push_back('s');
        } else if (c == '{' || c == '}') {
            toks.emplace_back();
            kinds.push_back(c);
            ++i;
        } else {
            ++i;
        }
    }
    // "users" { "<steam id>" { "PersonaName" "..." "MostRecent" "1" "Timestamp" "..." } ... }: the account `steam_id`, else the one
    // marked most recent (older Steam versions), else the one signed in last
    struct User {
        unsigned long long id = 0;
        std::string persona;
        bool recent = false;
        unsigned long long stamp = 0;
    } u;
    std::string active, recent, latest;
    unsigned long long latest_stamp = 0;
    int depth = 0;
    for (size_t i = 0; i < toks.size(); ++i) {
        if (kinds[i] == '{') {
            if (++depth == 2) {
                u = User{};
                if (i > 0 && kinds[i - 1] == 's')
                    u.id = std::strtoull(toks[i - 1].c_str(), nullptr, 10);
            }
            continue;
        }
        if (kinds[i] == '}') {
            if (depth == 2 && !u.persona.empty()) {
                if (steam_id && u.id == steam_id)
                    active = u.persona;
                if (u.recent && recent.empty())
                    recent = u.persona;
                if (latest.empty() || u.stamp > latest_stamp) {
                    latest = u.persona;
                    latest_stamp = u.stamp;
                }
            }
            --depth;
            continue;
        }
        if (depth == 2 && i + 1 < toks.size() && kinds[i + 1] == 's') { // a key and its value
            const std::string& k = toks[i];
            const std::string& v = toks[i + 1];
            if (_stricmp(k.c_str(), "PersonaName") == 0)
                u.persona = v;
            else if (_stricmp(k.c_str(), "MostRecent") == 0)
                u.recent = v == "1";
            else if (_stricmp(k.c_str(), "Timestamp") == 0)
                u.stamp = std::strtoull(v.c_str(), nullptr, 10);
            ++i;
        }
    }
    return !active.empty() ? active : (!recent.empty() ? recent : latest);
}

void TickMeter::update(int tick, unsigned long long now_ms) {
    if (tick < 0) { // not in a match
        tick0 = -1;
        rate = 0;
        return;
    }
    if (tick0 < 0 || tick < tick0 || now_ms < t0) { // a new match (the counter restarted)
        tick0 = tick;
        t0 = now_ms;
        return;
    }
    if (now_ms - t0 >= 1000) {
        const double r = static_cast<double>(tick - tick0) * 1000.0 / static_cast<double>(now_ms - t0);
        rate = static_cast<int>(std::lround(r));
        tick0 = tick;
        t0 = now_ms;
    }
}

std::string watermark_text(const WatermarkInfo& info) {
    std::string s;
    for (const Part& p : parts_of(info)) {
        if (!s.empty())
            s += " | ";
        s += p.value + p.unit;
    }
    return s;
}

namespace {
constexpr float kWmH = 26.f, kWmPad = 10.f, kWmGap = 8.f;
float wm_width(ImFont* f, const std::string& t) { return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.f, t.c_str()).x; }
float wm_total(const std::vector<Part>& parts) {
    float total = kWmPad * 2.f;
    for (size_t i = 0; i < parts.size(); ++i)
        total += wm_width(skin::fonts().regular, parts[i].value) + wm_width(skin::fonts().regular, parts[i].unit) +
                 (i ? kWmGap * 2.f + wm_width(skin::fonts().regular, "|") : 0.f);
    return total;
}
} // namespace

ImVec2 watermark_size(const feat::Hud& h) { return ImVec2(std::floor(wm_total(parts_of(collect(h)))), kWmH); }

void draw_watermark(ImDrawList* dl, const feat::Hud& h, ImVec2 pos) {
    const std::vector<Part> parts = parts_of(collect(h));

    // the look: the flat panel, the parts in light grey between grey "|", "doliprane" brighter
    ImFont* font = skin::fonts().regular;
    constexpr float kH = kWmH, kPad = kWmPad, kGap = kWmGap;
    const auto width = wm_width;
    const float total = std::floor(wm_total(parts));
    const float x = std::floor(pos.x), y = std::floor(pos.y);
    const float ty = y + (kH - font->FontSize) * 0.5f - 1.f;

    skin::draw_panel(dl, ImVec2(x, y), ImVec2(x + total, y + kH), 245);
    float cx = x + kPad;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) {
            cx += kGap;
            skin::text_shadow(dl, font, ImVec2(cx, ty), skin::grey(110), "|");
            cx += width(font, "|") + kGap;
        }
        const Part& p = parts[i];
        skin::text_shadow(dl, font, ImVec2(cx, ty), p.accent ? skin::grey(240) : skin::grey(206), p.value.c_str());
        cx += width(font, p.value);
        if (!p.unit.empty()) {
            skin::text_shadow(dl, font, ImVec2(cx, ty), skin::grey(206), p.unit.c_str());
            cx += width(font, p.unit);
        }
    }
}

} // namespace ui
