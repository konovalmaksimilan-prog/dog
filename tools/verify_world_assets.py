#!/usr/bin/env python3
"""Checks that the game files the world features name still exist in the installed CS2.

    python tools/verify_world_assets.py [path to the game folder]

The skybox textures (src/visuals/skybox.cpp), the cloud and sun materials the world tint recognises (src/visuals/visuals.cpp) and the
textures the embedded weather particles use (src/visuals/particle_data.hpp) and the textures the chams materials name
(src/esp/chams.cpp) are read out of the sources and looked up in the
game's VPK archives (the *_dir.vpk index files). Texture names carry a hash suffix that changes when Valve re-exports them, so
this is the first thing to run after a CS2 update if a skybox stops showing.
"""
import glob
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "src", "visuals")
DEFAULT_GAME = r"C:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive\game"


def vpk_files(path):
    data = open(path, "rb").read()
    sig, ver = struct.unpack_from("<II", data, 0)
    if sig != 0x55AA1234 or ver not in (1, 2):
        return set()
    off = 28 if ver == 2 else 12
    end = off + struct.unpack_from("<I", data, 8)[0]
    files = set()

    def cstr(o):
        e = data.index(b"\0", o)
        return data[o:e].decode("utf-8", "replace"), e + 1

    o = off
    while o < end:
        ext, o = cstr(o)
        if not ext:
            break
        while True:
            directory, o = cstr(o)
            if not directory:
                break
            while True:
                name, o = cstr(o)
                if not name:
                    break
                _, preload, _, _, _, _ = struct.unpack_from("<IHHIIH", data, o)
                o += 18 + preload
                files.add(("%s/%s.%s" % (directory, name, ext)) if directory != " " else "%s.%s" % (name, ext))
    return files


def particle_textures():
    """Texture names inside the compiled particle blobs (they are plain strings in the .vpcf_c data)."""
    text = open(os.path.join(SRC, "particle_data.hpp"), encoding="utf-8").read()
    found = set()
    for body in re.findall(r"= \{(.*?)\};", text, re.S):
        data = bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", body))
        for m in re.findall(rb"materials/[ -~]{3,80}?\.vtex", data):
            found.add(m.decode())
    return found


def main():
    game = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_GAME
    files = set()
    for vpk in glob.glob(os.path.join(game, "**", "*_dir.vpk"), recursive=True):
        files |= vpk_files(vpk)
    print("read %d file names from the game's archives" % len(files))
    if not files:
        print("no archives found under", game)
        return 2

    skybox_cpp = open(os.path.join(SRC, "skybox.cpp"), encoding="utf-8").read()
    visuals_cpp = open(os.path.join(SRC, "visuals.cpp"), encoding="utf-8").read()
    wanted = []
    wanted += [(p, "skybox") for p in re.findall(r'"(materials/skybox/[^"]+\.vtex)"', skybox_cpp)]
    wanted += [(p, "cloud / sun material") for p in re.findall(r'fnv1a\("(materials/[^"]+\.vmat)"\)', visuals_cpp)]
    wanted += [(p, "weather particle texture") for p in sorted(particle_textures())]
    chams_cpp = open(os.path.join(HERE, "..", "src", "esp", "chams.cpp"), encoding="utf-8").read()
    wanted += [(p, "chams texture") for p in sorted(set(re.findall(r'resource:"(materials/[^"]+\.vtex)"', chams_cpp)))]

    missing = 0
    for path, what in wanted:
        compiled = path + "_c"
        ok = compiled in files
        missing += 0 if ok else 1
        print("  [ %s ] %-24s %s" % ("ok" if ok else "MISSING", what, path))
    print("\n%d checked, %d missing" % (len(wanted), missing))
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
