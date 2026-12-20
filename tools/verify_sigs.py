#!/usr/bin/env python3
"""Check the DLL's assumptions against an installed CS2 build, without starting the game.

    python tools/verify_sigs.py                       # auto-detects the Steam install
    python tools/verify_sigs.py --game "D:\\...\\Counter-Strike Global Offensive\\game"

What it verifies
  1. every signature in src/sdk/signatures.inc matches client.dll exactly once (and what it resolves to)
  2. the CCSGOInput vtable can be located from the hooked function, slots [5] / [6] / [25] look right
  3. the trace-context offset (+0x7B0) still appears at the engine's own TraceHull call sites
  4. every netvar in src/sdk/offsets_generated.hpp equals what the game's own schema tables say

Exit code 0 = everything checks out. Needs `pip install pefile`.
"""
import argparse
import bisect
import os
import re
import struct
import sys

try:
    import pefile
except ImportError:
    sys.exit("pefile is required:  pip install pefile")

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))


def find_game_dir(cli):
    if cli:
        return cli
    cands = [
        r"C:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive\game",
        r"C:\Program Files\Steam\steamapps\common\Counter-Strike Global Offensive\game",
    ]
    for drive in "DEFG":
        cands.append(r"%s:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game" % drive)
    for c in cands:
        if os.path.isfile(os.path.join(c, "csgo", "bin", "win64", "client.dll")):
            return c
    sys.exit("could not find CS2; pass --game <path to the 'game' folder>")


class Module:
    def __init__(self, path):
        self.path = path
        self.pe = pefile.PE(path, fast_load=True)
        self.base = self.pe.OPTIONAL_HEADER.ImageBase
        self.img = bytearray(self.pe.get_memory_mapped_image())
        self.secs = {s.Name.rstrip(b"\0").decode(): (s.VirtualAddress, s.Misc_VirtualSize) for s in self.pe.sections}

    def text(self):
        b, n = self.secs[".text"]
        return b, bytes(self.img[b:b + n])

    def scan(self, pattern):
        toks = pattern.split()
        rx = b"".join(b"." if t in ("?", "??") else re.escape(bytes([int(t, 16)])) for t in toks)
        base, blob = self.text()
        return [base + m.start() for m in re.finditer(rx, blob, re.DOTALL)]

    def find_all(self, needle):
        out, i = [], 0
        while True:
            i = self.img.find(needle, i)
            if i < 0:
                return out
            out.append(i)
            i += 1

    def rel32(self, disp_at):
        return disp_at + 4 + struct.unpack_from("<i", self.img, disp_at)[0]

    def qword(self, rva):
        return struct.unpack_from("<Q", self.img, rva)[0]


class Report:
    def __init__(self):
        self.failed = 0

    def ok(self, msg):
        print("  [ ok ] " + msg)

    def bad(self, msg):
        self.failed += 1
        print("  [FAIL] " + msg)

    def info(self, msg):
        print("  [info] " + msg)


def parse_sigs():
    src = open(os.path.join(ROOT, "src", "sdk", "signatures.inc"), encoding="utf-8").read()
    rx = re.compile(r'^SIG\(\s*(\w+)\s*,\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,\s*(\w+)\s*,\s*(-?\d+)\s*\)', re.M)
    return [(m.group(1), m.group(2), m.group(3), m.group(4), int(m.group(5))) for m in rx.finditer(src)]


def check_signatures(game, rep):
    print("\n== 1. signatures ==")
    mods = {}
    resolved = {}
    for name, modname, pattern, mode, off in parse_sigs():
        path = os.path.join(game, "csgo", "bin", "win64", modname) if modname == "client.dll" else os.path.join(game, "bin", "win64", modname)
        if modname not in mods:
            mods[modname] = Module(path)
        m = mods[modname]
        hits = m.scan(pattern)
        if len(hits) != 1:
            rep.bad("%-18s %d matches (need exactly 1)" % (name, len(hits)))
            continue
        h = hits[0]
        if mode == "DIRECT":
            r = h + off
        elif mode == "CALL":
            if m.img[h + off] != 0xE8:
                rep.bad("%-18s expected E8 at +%d" % (name, off))
                continue
            r = m.rel32(h + off + 1)
        elif mode == "RIP":
            r = m.rel32(h + off)
        else:
            rep.bad("%-18s unknown mode %s" % (name, mode))
            continue
        resolved[name] = r
        rep.ok("%-18s -> %s+0x%X" % (name, modname, r))
    return mods.get("client.dll"), resolved


def check_vtable(client, resolved, rep):
    print("\n== 2. CCSGOInput vtable ==")
    fn = resolved.get("CreateMoveCmd")
    if client is None or fn is None:
        rep.bad("CreateMoveCmd unresolved, skipping")
        return
    rb, rn = client.secs[".rdata"]
    tb, tn = client.secs[".text"]
    blob = bytes(client.img[rb:rb + rn])
    needle = struct.pack("<Q", client.base + fn)
    found = False
    pos = 0
    while True:
        j = blob.find(needle, pos)
        if j < 0:
            break
        pos = j + 1
        if j % 8:
            continue
        slot = rb + j
        vt = slot - 25 * 8
        s5 = client.qword(vt + 5 * 8) - client.base
        s6 = client.qword(vt + 6 * 8) - client.base
        rtti = client.qword(vt - 8) - client.base
        in_text = lambda a: tb <= a < tb + tn
        if in_text(s5) and in_text(s6) and rb <= rtti < rb + rn:
            rep.ok("vtable @ client+0x%X: [5]=+0x%X (CreateMove)  [6]=+0x%X (move crc)  [25]=+0x%X (hooked)" % (vt, s5, s6, fn))
            found = True
    if not found:
        rep.bad("could not find a vtable holding the hooked function in slot 25")


def check_trace_context(client, resolved, rep):
    print("\n== 3. hull trace call convention ==")
    fn = resolved.get("TraceHull")
    if client is None or fn is None:
        rep.bad("TraceHull unresolved, skipping")
        return
    tb, blob = client.text()
    callers, i = [], 0
    while True:
        i = blob.find(b"\xE8", i)
        if i < 0 or i + 5 > len(blob):
            break
        if tb + i + 5 + struct.unpack_from("<i", blob, i + 1)[0] == fn:
            callers.append(i)
        i += 1
    if not callers:
        rep.bad("no direct callers of TraceHull found")
        return
    lea_b007 = re.compile(rb"\x48\x8D[\x88-\x8F\x80-\x87]\xB0\x07\x00\x00")  # lea rcx,[reg+0x7B0] (various base regs)
    with_ctx = sum(1 for c in callers if lea_b007.search(blob[max(c - 0x90, 0):c]))
    if with_ctx >= max(1, len(callers) // 2):
        rep.ok("%d/%d call sites load the trace context as [movement_services + 0x7B0]" % (with_ctx, len(callers)))
    else:
        rep.bad("only %d/%d call sites show +0x7B0 - the context offset (off::kMovementTraceContext) may have moved" % (with_ctx, len(callers)))


def check_schema(client, rep):
    print("\n== 4. netvar offsets vs the game's schema tables ==")
    hdr = open(os.path.join(ROOT, "src", "sdk", "offsets_generated.hpp"), encoding="utf-8").read()
    entries = re.findall(r"X\((\w+),\s*(\w+),\s*0x([0-9A-Fa-f]+)\)", hdr)
    if not entries:
        rep.bad("offsets_generated.hpp has no entries")
        return
    rb, rn = client.secs[".rdata"]
    db, dn = client.secs[".data"]
    ib = client.base

    def cstr(rva, n=96):
        return bytes(client.img[rva:rva + n]).split(b"\0")[0].decode("latin1", "replace")

    cache = {}

    def class_info(cls):
        if cls in cache:
            return cache[cls]
        res = None
        for h in client.find_all(cls.encode() + b"\0"):
            prev = client.img[h - 1]  # the name on its own (most have a 0 before them, C_EconEntity a 0xFF)
            if not (rb <= h < rb + rn) or (prev < 128 and (chr(prev).isalnum() or prev == ord('_'))):
                continue
            blob = bytes(client.img[db:db + dn])
            ptr = struct.pack("<Q", ib + h)
            j = blob.find(ptr)
            while j >= 0 and res is None:
                info = db + j - 8
                cnt = struct.unpack_from("<H", client.img, info + 0x24)[0]
                fields = struct.unpack_from("<Q", client.img, info + 0x30)[0] - ib
                if 0 < cnt < 4096 and 0 < fields < client.pe.OPTIONAL_HEADER.SizeOfImage:
                    res = (cnt, fields)
                j = blob.find(ptr, j + 1)
            if res:
                break
        cache[cls] = res
        return res

    bad = unknown = good = 0
    for cls, field, want_hex in entries:
        want = int(want_hex, 16)
        info = class_info(cls)
        if not info:
            unknown += 1
            rep.info("%s::%s: class table not found (cannot verify)" % (cls, field))
            continue
        cnt, fields = info
        got = None
        for k in range(cnt):
            e = fields + k * 0x20
            nm = struct.unpack_from("<Q", client.img, e)[0] - ib
            if 0 < nm < len(client.img) and cstr(nm) == field:
                got = struct.unpack_from("<i", client.img, e + 0x10)[0]
                break
        if got is None:
            unknown += 1
            rep.info("%s::%s: not in the class table" % (cls, field))
        elif got != want:
            bad += 1
            rep.bad("%s::%s generated 0x%X but the game has 0x%X  -> re-run tools/gen_offsets.py" % (cls, field, want, got))
        else:
            good += 1
    if bad == 0:
        rep.ok("%d offsets match the game (%d could not be checked)" % (good, unknown))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", help="path to the CS2 'game' folder")
    args = ap.parse_args()

    game = find_game_dir(args.game)
    inf = os.path.join(game, "csgo", "steam.inf")
    if os.path.isfile(inf):
        txt = open(inf, encoding="utf-8", errors="replace").read()
        pv = re.search(r"PatchVersion=(\S+)", txt)
        vd = re.search(r"VersionDate=(.+)", txt)
        print("CS2 %s (%s)   %s" % (pv.group(1) if pv else "?", vd.group(1).strip() if vd else "?", game))

    rep = Report()
    client, resolved = check_signatures(game, rep)
    if client:
        check_vtable(client, resolved, rep)
        check_trace_context(client, resolved, rep)
        check_schema(client, rep)

    print("\n%s" % ("ALL CHECKS PASSED" if rep.failed == 0 else "%d CHECK(S) FAILED" % rep.failed))
    sys.exit(1 if rep.failed else 0)


if __name__ == "__main__":
    main()
