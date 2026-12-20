#include "patternscan.h"

#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "../../offsets/offsets.h"

std::uint8_t* M::FindPattern(const char* moduleName, const std::string& builtInSequence)
{
    // offsets\patterns.txt can replace any built-in signature after a CS2 update (see offsets\README.txt)
    const std::string* override = Offsets::PatternOverride(builtInSequence);
    const std::string& byteSequence = override ? *override : builtInSequence;

    const HMODULE module = GetModuleHandleA(moduleName);
    if (!module)
        return nullptr;

    const auto dos = reinterpret_cast<PIMAGE_DOS_HEADER>(module);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return nullptr;

    const auto nt = reinterpret_cast<PIMAGE_NT_HEADERS>(reinterpret_cast<std::uint8_t*>(module) + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return nullptr;

    auto* codeBegin = reinterpret_cast<std::uint8_t*>(module) + nt->OptionalHeader.BaseOfCode;
    auto* codeEnd = codeBegin + nt->OptionalHeader.SizeOfCode;

    using PatternByte = std::pair<std::uint8_t, bool>;
    std::vector<PatternByte> sequence;
    std::stringstream stream(byteSequence);
    std::string token;

    while (stream >> token)
    {
        if (!token.empty() && token[0] == '?')
        {
            sequence.emplace_back(0, true);
            continue;
        }

        if (token.size() < 2 || !std::isxdigit(static_cast<unsigned char>(token[0])) || !std::isxdigit(static_cast<unsigned char>(token[1])))
            continue;

        sequence.emplace_back(static_cast<std::uint8_t>(std::strtoul(token.c_str(), nullptr, 16)), false);
    }

    if (sequence.empty())
        return nullptr;

    const auto result = std::search(codeBegin, codeEnd, sequence.begin(), sequence.end(), [](std::uint8_t byte, const PatternByte& patternByte)
    {
        return patternByte.second || byte == patternByte.first;
    });

    return result == codeEnd ? nullptr : result;
}

std::uint8_t* M::scan(const char* moduleName, const char* pattern)
{
    return FindPattern(moduleName, pattern ? pattern : "");
}

std::uint8_t* M::scan_absolute(const char* moduleName, const char* pattern, int preOffset, int postOffset)
{
    return GetAbsoluteAddress(FindPattern(moduleName, pattern ? pattern : ""), preOffset, postOffset);
}
