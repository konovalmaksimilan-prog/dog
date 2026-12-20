#include "spectators.hpp"

#include "../config.hpp"
#include "../core/memory.hpp"
#include "../sdk/entities.hpp"
#include "../sdk/offsets.hpp"
#include "skin.hpp"

#include <imgui.h>

#include <cctype>
#include <cfloat>
#include <cmath>
#include <string>
#include <vector>

namespace ui::spectators {
namespace {

float text_width(ImFont* f, const char* s) { return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.f, s).x; }

// The names of the players watching the pawn you see through (at most 32).
std::vector<std::string> watchers() {
    std::vector<std::string> out;
    const uintptr_t es = ents::entity_system();
    if (!es)
        return out;
    const ents::Local loc = ents::find_local(es);
    if (!loc.controller || !loc.viewed)
        return out;
    for (int i = 1; i <= 64 && out.size() < 32; ++i) {
        const uintptr_t ctrl = ents::entity_at(es, i);
        if (!ctrl || ctrl == loc.controller || mem::read_or<uint8_t>(ctrl + off::CCSPlayerController_m_bPawnIsAlive))
            continue;
        const uintptr_t observer = ents::entity_from_handle(es, mem::read_or<uint32_t>(ctrl + off::CCSPlayerController_m_hObserverPawn));
        if (ents::observer_target(es, observer) != loc.viewed)
            continue;
        char name[64];
        if (!ents::read_text(mem::read_or<uintptr_t>(ctrl + off::CCSPlayerController_m_sSanitizedPlayerName), name, sizeof(name)))
            continue;
        std::string n(name);
        for (char& c : n)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        out.push_back(std::move(n));
    }
    return out;
}

} // namespace

void draw(ImDrawList* dl) {
    if (!dl || !cfg::get().spectator_list)
        return;
    const std::vector<std::string> names = watchers();
    if (names.empty())
        return;
    ImFont* regular = skin::fonts().regular;
    ImFont* bold = skin::fonts().bold;
    constexpr float margin = 10.f, pad = 10.f, head_h = 26.f, row_h = 16.f, eye_w = 14.f;
    const char* title = "spectators";
    float content_w = text_width(bold, title) + eye_w + 7.f;
    for (const std::string& n : names)
        content_w = std::fmax(content_w, text_width(regular, n.c_str()));
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const float w = std::floor(content_w + pad * 2.f);
    const float h = head_h + static_cast<float>(names.size()) * row_h + 7.f;
    const float x = std::floor(screen.x - w - margin), y = std::floor(screen.y * 0.5f - h * 0.5f);

    skin::draw_panel(dl, ImVec2(x, y), ImVec2(x + w, y + h), 240);

    // title (a small eye in front of it) and the rule under it
    const ImU32 ac = skin::grey(190);
    const float cy = y + head_h * 0.5f - 1.f, ex = x + pad;
    dl->AddBezierQuadratic(ImVec2(ex, cy), ImVec2(ex + eye_w * 0.5f, cy - 9.f), ImVec2(ex + eye_w, cy), ac, 1.2f);
    dl->AddBezierQuadratic(ImVec2(ex, cy), ImVec2(ex + eye_w * 0.5f, cy + 9.f), ImVec2(ex + eye_w, cy), ac, 1.2f);
    dl->AddCircleFilled(ImVec2(ex + eye_w * 0.5f, cy), 2.2f, ac, 12);
    skin::text_shadow(dl, bold, ImVec2(ex + eye_w + 7.f, y + (head_h - bold->FontSize) * 0.5f - 1.f), skin::grey(212), title);
    skin::draw_rule(dl, x + 8.f, x + w - 8.f, y + head_h - 2.f);

    float ty = y + head_h + 1.f;
    for (const std::string& n : names) {
        skin::text_shadow(dl, regular, ImVec2(x + pad, ty), skin::grey(200), n.c_str());
        ty += row_h;
    }
}

} // namespace ui::spectators
