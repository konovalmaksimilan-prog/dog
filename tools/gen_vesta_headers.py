#!/usr/bin/env python3
"""Writes the two headers vesta's CMake generates at configure time, for the copy of vesta in third_party/vesta:

    third_party/vesta/generated/config/default_profile.hpp       configs/legit.cfg embedded (the product default profile)
    third_party/vesta/generated/diagnostics/build_identity.hpp   the journal's version / revision strings

    python tools/gen_vesta_headers.py
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
VESTA = os.path.join(HERE, "..", "third_party", "vesta")
OUT = os.path.join(VESTA, "generated")


def write(rel, text):
    path = os.path.join(OUT, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("wrote", os.path.relpath(path, os.path.join(HERE, "..")))


def main():
    data = open(os.path.join(VESTA, "configs", "legit.cfg"), "rb").read()
    rows = []
    for i in range(0, len(data), 24):
        rows.append("    " + ", ".join("0x%02x" % b for b in data[i:i + 24]) + ",")
    write("config/default_profile.hpp",
          "#pragma once\n\n#include <cstddef>\n\nnamespace config::embedded {\n\n"
          "inline constexpr unsigned char default_profile_json[]{\n" + "\n".join(rows) + "\n};\n"
          "inline constexpr std::size_t default_profile_json_size = sizeof( default_profile_json );\n\n"
          "} // namespace config::embedded\n")
    write("diagnostics/build_identity.hpp",
          '#pragma once\n#define VESTA_JOURNAL_VERSION "doliprane"\n#define VESTA_JOURNAL_REVISION "doliprane"\n')


if __name__ == "__main__":
    main()
