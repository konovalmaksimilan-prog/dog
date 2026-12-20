#!/usr/bin/env python3
"""Dump authoritative schema offsets for fields the aimbot/ESP port needs."""
import os
import re
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
# reuse Module from verify_sigs
import importlib.util
spec = importlib.util.spec_from_file_location(
    "verify_sigs",
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "verify_sigs.py"))
vs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(vs)

GAME = r"C:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive\game"
client = vs.Module(os.path.join(GAME, "csgo", "bin", "win64", "client.dll"))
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
        if not (rb <= h < rb + rn) or client.img[h - 1] != 0:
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

def dump(cls, fields):
    info = class_info(cls)
    if not info:
        print("%s: CLASS TABLE NOT FOUND" % cls)
        return
    cnt, base = info
    table = {}
    for k in range(cnt):
        e = base + k * 0x20
        nm = struct.unpack_from("<Q", client.img, e)[0] - ib
        if 0 < nm < len(client.img):
            table[cstr(nm)] = struct.unpack_from("<i", client.img, e + 0x10)[0]
    for f in fields:
        print("X(%s, %s, 0x%X)" % (cls, f, table[f]) if f in table else "%s::%s NOT IN TABLE" % (cls, f))

WANT = {
    "C_BaseModelEntity": ["m_vecViewOffset"],
    "C_CSPlayerPawnBase": ["m_flFlashDuration", "m_flFlashBangTime"],
    "C_CSPlayerPawn": ["m_aimPunchAngle", "m_bIsScoped", "m_ArmorValue", "m_entitySpottedState",
                       "m_angEyeAngles", "m_pWeaponServices", "m_pItemServices"],
    "CBasePlayerController": ["m_hPawn"],
    "CCSPlayerController": ["m_hPlayerPawn", "m_bPawnIsAlive", "m_sSanitizedPlayerName", "m_iPing",
                            "m_hObserverPawn", "m_pInGameMoneyServices"],
    "C_BasePlayerPawn": ["m_pObserverServices", "m_pCameraServices"],
    "CPlayer_WeaponServices": ["m_hActiveWeapon"],
    "C_BasePlayerWeapon": ["m_iClip1"],
    "CCSPlayer_ItemServices": ["m_bHasHelmet", "m_bHasDefuser"],
    "CSkeletonInstance": ["m_modelState"],
    "CGameSceneNode": ["m_vecAbsOrigin", "m_bDormant"],
    "CCollisionProperty": ["m_vecMins", "m_vecMaxs"],
    "C_BaseEntity": ["m_iHealth", "m_iTeamNum", "m_pGameSceneNode", "m_hOwnerEntity", "m_nSubclassID"],
    "CEntityInstance": ["m_pEntity"],
    "CEntityIdentity": ["m_designerName"],
}
for cls, fields in WANT.items():
    dump(cls, fields)
