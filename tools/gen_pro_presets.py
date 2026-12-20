#!/usr/bin/env python3
"""Writes src/inventory/pro_presets.inc: the pro players' inventories of tools/pro_inventories.json, in the game's own names.

The JSON has the skins as people write them ("AK-47", "Wild Lotus", "Doppler (Ruby)"). The game's menus may be in any language, so
the DLL looks items up by their internal names instead: "weapon_ak47" and the paint kit "cu_ak47_..." This script finds those from
the installed game's files (read only): scripts/items/items_game.txt (paint kits and their name tokens), resource/csgo_english.txt
(the English names of those tokens) and pak01_dir.vpk's list of skin pictures (a finish exists for a weapon when the game has the
picture "<weapon>_<kit>_light"; several kits share one English name, the picture tells which is the weapon's).

    python tools/gen_pro_presets.py [path to the game's "game" folder]
"""
import json
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "src", "inventory", "pro_presets.inc")
DATA = os.path.join(HERE, "pro_inventories.json")
GAME = sys.argv[1] if len(sys.argv) > 1 else r"C:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive\game"

WEAPONS = {
    "AK-47": "weapon_ak47", "M4A4": "weapon_m4a1", "M4A1-S": "weapon_m4a1_silencer", "AWP": "weapon_awp", "SSG 08": "weapon_ssg08",
    "Galil AR": "weapon_galilar", "FAMAS": "weapon_famas", "AUG": "weapon_aug", "SG 553": "weapon_sg556", "Glock-18": "weapon_glock",
    "USP-S": "weapon_usp_silencer", "P2000": "weapon_hkp2000", "Desert Eagle": "weapon_deagle", "Tec-9": "weapon_tec9",
    "Five-SeveN": "weapon_fiveseven", "P250": "weapon_p250", "CZ75-Auto": "weapon_cz75a", "Dual Berettas": "weapon_elite",
    "MAC-10": "weapon_mac10", "MP9": "weapon_mp9", "MP7": "weapon_mp7", "MP5-SD": "weapon_mp5sd", "UMP-45": "weapon_ump45",
    "MAG-7": "weapon_mag7", "Negev": "weapon_negev",
    "Butterfly Knife": "weapon_knife_butterfly", "Karambit": "weapon_knife_karambit", "Skeleton Knife": "weapon_knife_skeleton",
    "M9 Bayonet": "weapon_knife_m9_bayonet",
    "Driver Gloves": "slick_gloves", "Sport Gloves": "sporty_gloves", "Specialist Gloves": "specialist_gloves",
}
# finishes whose English name is not the paint kit's own (the Doppler phases share "Doppler")
SPECIAL = {
    "Doppler (Ruby)": "am_ruby_marbleized", "Doppler (Sapphire)": "am_sapphire_marbleized",
    "Doppler (Phase 2)": "am_doppler_phase2", "Gamma Doppler (Emerald)": "am_emerald_marbleized",
}
WEAR = {"FN": 0.02, "MW": 0.10, "FT": 0.25, "WW": 0.41, "BS": 0.60}


class Vpk:
    def __init__(self, folder):
        self.folder = folder
        self.dir = open(os.path.join(folder, "pak01_dir.vpk"), "rb").read()
        sig, ver, tree = struct.unpack_from("<III", self.dir, 0)
        assert sig == 0x55AA1234 and ver == 2
        self.data_start = 28 + tree
        self.files = {}
        pos, end = 28, 28 + tree

        def cstr():
            nonlocal pos
            e = self.dir.index(b"\0", pos)
            s = self.dir[pos:e].decode("utf-8", "replace")
            pos = e + 1
            return s

        while pos < end:
            ext = cstr()
            if not ext:
                break
            while True:
                d = cstr()
                if not d:
                    break
                while True:
                    n = cstr()
                    if not n:
                        break
                    crc, pre, arc, off, length, term = struct.unpack_from("<IHHIIH", self.dir, pos)
                    pos += 18
                    preload = self.dir[pos:pos + pre]
                    pos += pre
                    path = ("%s/%s.%s" % (d, n, ext)) if d != " " else "%s.%s" % (n, ext)
                    self.files[path] = (arc, off, length, preload)

    def read(self, path):
        arc, off, length, preload = self.files[path]
        if arc == 0x7FFF:
            return preload + self.dir[self.data_start + off:self.data_start + off + length]
        with open(os.path.join(self.folder, "pak01_%03d.vpk" % arc), "rb") as f:
            f.seek(off)
            return preload + f.read(length)


def tokens(text):
    rx = re.compile(r'"((?:[^"\\]|\\.)*)"|([{}])')
    return [m.group(1) if m.group(1) is not None else m.group(2) for m in rx.finditer(re.sub(r"//[^\n]*", "", text))]


def paint_kits(items_game):
    """id -> (name, description tag) for every paint kit (every "paint_kits" block)."""
    t = tokens(items_game)
    kits = {}
    i, depth = 0, 0
    while i < len(t):
        tok = t[i]
        if tok == "{":
            depth += 1
        elif tok == "}":
            depth -= 1
        elif depth == 1 and tok == "paint_kits" and i + 1 < len(t) and t[i + 1] == "{":
            i += 2
            while i < len(t) and t[i] != "}":
                key = t[i]
                if t[i + 1] != "{":
                    i += 2
                    continue
                i += 2
                kv, d = {}, 1
                while d:
                    if t[i] == "{":
                        d += 1
                        i += 1
                    elif t[i] == "}":
                        d -= 1
                        i += 1
                    else:
                        if d == 1 and t[i + 1] not in ("{", "}"):
                            kv[t[i]] = t[i + 1]
                            i += 2
                        else:
                            i += 1
                if key.isdigit() and "name" in kv:
                    kits[int(key)] = (kv["name"], kv.get("description_tag", ""))
            i += 1  # the block's own "}" (its "{" was not counted either)
            continue
        i += 1
    return kits


def ascii_label(text):
    """The label in plain ASCII (the menu font has the plain letters only): "Saibā" -> "Saiba", "弐" -> "2"."""
    import unicodedata
    text = text.replace("弐", "2").replace('"', "'")
    return "".join(c for c in unicodedata.normalize("NFKD", text) if ord(c) < 128)


def english(text):
    out = {}
    for m in re.finditer(r'^\s*"([^"]+)"\s+"((?:[^"\\]|\\.)*)"', text, re.M):
        out.setdefault(m.group(1).lower(), m.group(2))
    return out


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    data = json.load(open(DATA, encoding="utf-8"))
    vpk = Vpk(os.path.join(GAME, "csgo"))
    kits = paint_kits(vpk.read("scripts/items/items_game.txt").decode("utf-8", "replace"))
    names = english(vpk.read("resource/csgo_english.txt").decode("utf-8-sig", "replace"))
    art = {p.split("/")[-1][:-len("_png.vtex_c")] for p in vpk.files if p.startswith("panorama/images/econ/default_generated/")}
    by_english = {}
    for kid, (kname, tag) in kits.items():
        eng = names.get(tag.lstrip("#").lower())
        if eng:
            by_english.setdefault(eng.lower(), []).append(kname)

    out, problems = [], []
    for player in data["players"]:
        rows = []
        for weapon, finish, wear, sides in player["items"]:
            internal = WEAPONS.get(weapon)
            if not internal:
                problems.append("%s: no weapon name for %r" % (player["name"], weapon))
                continue
            if finish in SPECIAL:  # (some knives have their own "_b" version of a Doppler phase)
                cands = [SPECIAL[finish], SPECIAL[finish] + "_b"]
            else:
                cands = by_english.get(finish.lower(), [])
            have = [k for k in cands if "%s_%s_light" % (internal, k) in art]
            if not have:
                problems.append("%s: %s | %s not found (candidates %s)" % (player["name"], weapon, finish, cands[:6]))
                continue
            side = (1 if "T" in sides.split() else 0) | (2 if "CT" in sides.split() else 0)
            rows.append((internal, have[0], WEAR[wear], side, "%s | %s (%s)" % (weapon, finish, wear)))
        out.append((player["name"], player["team"], rows))

    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write("// Generated by tools/gen_pro_presets.py from tools/pro_inventories.json (%s). Do not edit by hand.\n" % data["source"])
        f.write("// {weapon, paint kit, wear, sides (1 T, 2 CT), as the tracker writes it}: the game's internal names, found in its own files.\n")
        for name, team, rows in out:
            f.write('{"%s", "%s", {\n' % (name, team))
            for internal, kit, wear, side, label in rows:
                f.write('    {"%s", "%s", %.2ff, %d, "%s"},\n' % (internal, kit, wear, side, ascii_label(label)))
            f.write("}},\n")
    total = sum(len(r) for _, _, r in out)
    print("wrote %s: %d players, %d items" % (os.path.normpath(OUT), len(out), total))
    for p in problems:
        print("  NOT FOUND:", p)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
