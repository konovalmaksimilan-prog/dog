#pragma once
// Menu window geometry shared by menu.cpp and the pages that live in their own file.
namespace ui::layout {

constexpr float kWinW = 860.f;
constexpr float kWinH = 500.f;
constexpr float kMargin = 12.f;
constexpr float kGroupGap = 10.f;

// Three equal columns across the window (and the x of each), the layout most pages use.
constexpr float kFullW = kWinW - 2.f * kMargin;
constexpr float kThirdW = (kFullW - 2.f * kGroupGap) / 3.f;
constexpr float kThirdX1 = kMargin, kThirdX2 = kMargin + kThirdW + kGroupGap, kThirdX3 = kMargin + 2.f * (kThirdW + kGroupGap);

} // namespace ui::layout
