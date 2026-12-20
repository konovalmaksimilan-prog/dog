#include "clantag.hpp"

#include "../config.hpp"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <vector>

namespace ui::clantag {
namespace {

std::string lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// The look-alike a glitch puts for a letter (0 none).
char lookalike(char c) {
    switch (std::tolower(static_cast<unsigned char>(c))) {
    case 'a': return '4';
    case 'e': return '3';
    case 'i': return '1';
    case 'o': return '0';
    case 'l': return '|';
    case 's': return '5';
    case 't': return '7';
    case 'b': return '8';
    case 'g': return '9';
    default: return 0;
    }
}

// The text at this step of the animation (between the brackets).
std::string frame(const std::string& t, int anim, unsigned long long step, char& open, char& close) {
    const size_t n = t.size();
    open = '[';
    close = ']';
    switch (anim) {
    case 1:   // typing: typed out a letter a step, held, taken back, empty once
    case 5: { // typing from the end: the same, the last letters first
        const size_t cycle = n + 3 + (n - 1) + 1;
        const size_t k = static_cast<size_t>(step % cycle);
        size_t shown = 0;
        if (k < n)
            shown = k + 1;
        else if (k < n + 3)
            shown = n;
        else if (k < n + 3 + (n - 1))
            shown = n - 1 - (k - n - 3);
        return anim == 1 ? t.substr(0, shown) : t.substr(n - shown);
    }
    case 2: { // scrolling: the text running through, a space between the turns
        const std::string ring = t + " ";
        const size_t k = static_cast<size_t>(step % ring.size());
        std::string out = ring.substr(k) + ring.substr(0, k);
        while (!out.empty() && out.back() == ' ')
            out.pop_back();
        while (!out.empty() && out.front() == ' ')
            out.erase(0, 1);
        return out;
    }
    case 3: { // wave: one capital letter running along
        std::string out = lower(t);
        std::vector<size_t> letters;
        for (size_t i = 0; i < n; ++i)
            if (std::isalpha(static_cast<unsigned char>(out[i])))
                letters.push_back(i);
        if (!letters.empty()) {
            const size_t at = letters[static_cast<size_t>(step % letters.size())];
            out[at] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[at])));
        }
        return out;
    }
    case 4: { // glitch: every third step clean, else a letter or two swapped for a look-alike
        std::string out = t;
        if (step % 3 == 0)
            return out;
        unsigned long long seed = step * 2654435761ull + 97;
        for (int swaps = 0; swaps < 2; ++swaps) {
            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            const size_t at = static_cast<size_t>((seed >> 33) % n);
            if (const char l = lookalike(out[at]))
                out[at] = l;
        }
        return out;
    }
    case 6: { // brackets: the brackets changing
        static const char pairs[][2] = {{'[', ']'}, {'{', '}'}, {'(', ')'}, {'<', '>'}, {'|', '|'}};
        const auto& p = pairs[static_cast<size_t>(step % (sizeof(pairs) / sizeof(pairs[0])))];
        open = p[0];
        close = p[1];
        return t;
    }
    default: // static
        return t;
    }
}

} // namespace

int step_ms() { return std::clamp(cfg::get().clantag_speed, 150, 1000); }

std::string text() {
    const auto& S = cfg::get();
    std::string t;
    for (const char* p = S.clantag_text; *p && t.size() < 20; ++p) {
        const unsigned char ch = static_cast<unsigned char>(*p);
        if (ch >= 0x20 && ch != '"' && ch != ';' && ch != 0x7F)
            t += static_cast<char>(ch);
    }
    // brackets typed around it are the tag's own
    while (!t.empty() && (t.front() == ' ' || t.front() == '['))
        t.erase(0, 1);
    while (!t.empty() && (t.back() == ' ' || t.back() == ']'))
        t.pop_back();
    return t;
}

std::string now() {
    const auto& S = cfg::get();
    if (!S.clantag)
        return {};
    const std::string t = text();
    if (t.empty())
        return {};
    const unsigned long long step = GetTickCount64() / static_cast<unsigned long long>(step_ms());
    char open = '[', close = ']';
    const std::string inside = frame(t, std::clamp(S.clantag_anim, 0, kAnimationCount - 1), step, open, close);
    return std::string(1, open) + inside + std::string(1, close);
}

} // namespace ui::clantag
