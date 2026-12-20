#pragma once
// Clan tag (misc / other): "[text]" before your name, animated a step every clantag_speed ms - static, typing (typed out and taken back),
// scrolling, a wave (one capital letter running along), glitch (letters swapped for lookalikes), typing from the end, brackets (the
// brackets changing). The name changer's setinfo hook puts it in front of the name and sends it again at every step (namechanger.hpp).
#include <string>

namespace ui::clantag {

inline constexpr const char* kAnimations[] = {"static", "typing", "scrolling", "wave", "glitch", "typing from the end", "brackets"};
inline constexpr int kAnimationCount = 7;

// The tag as it stands now, brackets included ("" when it is off or has no text). Any thread.
std::string now();
// Its text as set: no brackets, no quotes or control characters ("" none). Any thread.
std::string text();
// Milliseconds between two steps.
int step_ms();

} // namespace ui::clantag
