#!/usr/bin/env python3
"""Generate src/sdk/offsets_generated.hpp from a cs2-dumper style client_dll.json.

    python tools/gen_offsets.py                                  # uses %USERPROFILE%\\Downloads\\client_dll.json
    python tools/gen_offsets.py path\\to\\client_dll.json

Only the fields listed in FIELDS below are emitted (the DLL needs nothing else). If a class/field disappears after a
game update the script stops with an error instead of silently writing garbage. At runtime the DLL additionally
cross-checks every value against the game's own schema tables and logs any mismatch.
"""
import json
import os
import sys

# (declaring class, field). Offsets in the dump are per declaring class, so the class must be the one that declares it.
FIELDS = [
    ("C_BaseEntity", "m_pGameSceneNode"),
    ("C_BaseEntity", "m_iHealth"),
    ("C_BaseEntity", "m_lifeState"),
    ("C_BaseEntity", "m_iTeamNum"),
    ("C_BaseEntity", "m_fFlags"),
    ("C_BaseEntity", "m_vecAbsVelocity"),
    ("C_BaseEntity", "m_vecVelocity"),
    ("CNetworkVelocityVector", "m_vecX"),
    ("CNetworkVelocityVector", "m_vecY"),
    ("CNetworkVelocityVector", "m_vecZ"),
    ("C_BaseEntity", "m_vecBaseVelocity"),
    ("C_BaseEntity", "m_nActualMoveType"),
    ("C_BaseEntity", "m_hGroundEntity"),
    ("C_BaseEntity", "m_flFriction"),
    ("C_BaseEntity", "m_flGravityScale"),
    ("C_BaseEntity", "m_flWaterLevel"),
    ("C_BaseModelEntity", "m_Collision"),
    ("CCollisionProperty", "m_collisionAttribute"),
    ("CCollisionProperty", "m_vecMins"),
    ("CCollisionProperty", "m_vecMaxs"),
    ("VPhysicsCollisionAttribute_t", "m_nInteractsWith"),
    ("CGameSceneNode", "m_vecAbsOrigin"),
    ("CGameSceneNode", "m_vecOrigin"),
    ("CNetworkOriginCellCoordQuantizedVector", "m_vecX"),
    ("CNetworkOriginCellCoordQuantizedVector", "m_vecY"),
    ("CNetworkOriginCellCoordQuantizedVector", "m_vecZ"),
    ("C_BasePlayerPawn", "m_pMovementServices"),
    ("CPlayer_MovementServices", "m_flCmdForwardMove"),
    ("CPlayer_MovementServices", "m_flCmdLeftMove"),
    ("CPlayer_MovementServices", "m_flCmdUpMove"),
    ("CPlayer_MovementServices", "m_flMaxspeed"),
    ("CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction"),
    ("CPlayer_MovementServices_Humanoid", "m_flFallVelocity"),
    ("CPlayer_MovementServices_Humanoid", "m_groundNormal"),
    ("CCSPlayer_MovementServices", "m_bDucked"),
    ("CCSPlayer_MovementServices", "m_bDucking"),
    ("CCSPlayer_MovementServices", "m_bDesiresDuck"),
    ("CCSPlayer_MovementServices", "m_flDuckAmount"),
    ("CCSPlayer_MovementServices", "m_flDuckSpeed"),
    ("CCSPlayer_MovementServices", "m_flLastDuckTime"),
    ("CCSPlayer_MovementServices", "m_flStamina"),
    ("CCSPlayer_MovementServices", "m_nLastJumpTick"),
    ("CCSPlayer_MovementServices", "m_ModernJump"),
    ("CCSPlayer_MovementServices", "m_vecLadderNormal"),
    ("CCSPlayer_MovementServices", "m_flVelMulAtJumpStart"),
    ("CCSPlayerModernJump", "m_nLastActualJumpPressTick"),
    ("CCSPlayerModernJump", "m_flLastActualJumpPressFrac"),
    ("CCSPlayerModernJump", "m_nLastLandedTick"),
    ("CCSPlayerModernJump", "m_flLastLandedFrac"),
    ("CCSPlayerModernJump", "m_flLastLandedVelocityZ"),
    ("C_CSPlayerPawn", "m_flVelocityModifier"),
    ("C_CSGameRules", "m_fRoundStartTime"),
    ("CCSPlayerController", "m_bPawnIsAlive"),
    ("CCSPlayerController", "m_sSanitizedPlayerName"),
    ("CCSPlayerController", "m_iPing"),
    ("CCSPlayerController", "m_pActionTrackingServices"),
    ("CCSPlayerController", "m_iScore"),
    ("CCSPlayerController_ActionTrackingServices", "m_matchStats"),
    ("CSPerRoundStats_t", "m_iKills"),
    ("CSPerRoundStats_t", "m_iDeaths"),
    ("CSPerRoundStats_t", "m_iAssists"),
    ("CSPerRoundStats_t", "m_iDamage"),
    ("CEntityInstance", "m_pEntity"),
    ("CEntityIdentity", "m_designerName"),
    ("C_CSPlayerPawn", "m_bIsScoped"),
    ("CCSPlayerController", "m_hObserverPawn"),
    ("C_BasePlayerPawn", "m_pObserverServices"),
    ("C_BasePlayerPawn", "m_pCameraServices"),
    ("CPlayer_ObserverServices", "m_hObserverTarget"),
    ("CBasePlayerController", "m_bIsLocalPlayerController"),
    ("CCSPlayerController", "m_hPlayerPawn"),
    ("C_BaseEntity", "m_hOwnerEntity"),
    ("CGameSceneNode", "m_bDormant"),
    ("C_CSPlayerPawn", "m_entitySpottedState"),
    ("EntitySpottedState_t", "m_bSpotted"),
    ("C_CSPlayerPawn", "m_angEyeAngles"),
    ("C_PlantedC4", "m_bBombTicking"),
    ("C_PlantedC4", "m_nBombSite"),
    ("C_PlantedC4", "m_flC4Blow"),
    ("C_PlantedC4", "m_bHasExploded"),
    ("C_PlantedC4", "m_flTimerLength"),
    ("C_PlantedC4", "m_bBeingDefused"),
    ("C_PlantedC4", "m_flDefuseCountDown"),
    ("C_PlantedC4", "m_bBombDefused"),
    ("C_CSPlayerPawn", "m_ArmorValue"),
    ("CCSPlayerController", "m_pInGameMoneyServices"),
    ("CCSPlayerController_InGameMoneyServices", "m_iAccount"),
    ("C_BasePlayerWeapon", "m_iClip1"),
    ("CBasePlayerWeaponVData", "m_iMaxClip1"),
    ("C_BaseEntity", "m_nSubclassID"),
    ("CPlayer_WeaponServices", "m_hMyWeapons"),
    ("C_BaseGrenade", "m_hThrower"),
    ("C_BaseCSGrenadeProjectile", "m_nExplodeEffectTickBegin"),
    ("C_BaseCSGrenadeProjectile", "m_flSpawnTime"),
    ("C_BaseCSGrenadeProjectile", "m_nBounces"),
    ("C_SmokeGrenadeProjectile", "m_nSmokeEffectTickBegin"),
    ("C_SmokeGrenadeProjectile", "m_bDidSmokeEffect"),
    ("C_SmokeGrenadeProjectile", "m_vSmokeColor"),
    ("C_Inferno", "m_nFireEffectTickBegin"),
    ("C_Inferno", "m_nFireLifetime"),
    ("C_BaseCSGrenade", "m_bPinPulled"),
    ("C_BaseCSGrenade", "m_fThrowTime"),
    ("C_BaseCSGrenade", "m_flThrowStrength"),
    ("C_CSPlayerPawnBase", "m_flFlashBangTime"),
    ("C_CSPlayerPawnBase", "m_flFlashScreenshotAlpha"),
    ("C_CSPlayerPawnBase", "m_flFlashOverlayAlpha"),
    ("C_CSPlayerPawnBase", "m_bFlashBuildUp"),
    ("C_CSPlayerPawnBase", "m_bFlashDspHasBeenCleared"),
    ("C_CSPlayerPawnBase", "m_bFlashScreenshotHasBeenGrabbed"),
    ("C_CSPlayerPawnBase", "m_flFlashMaxAlpha"),
    ("C_CSPlayerPawn", "m_hHudModelArms"),
    # the aim tab, the ESP's weapons and the skeleton (these were in the header by hand before)
    ("C_BaseModelEntity", "m_vecViewOffset"),
    ("CBasePlayerController", "m_hPawn"),
    ("C_BasePlayerPawn", "m_pWeaponServices"),
    ("C_BasePlayerPawn", "m_pItemServices"),
    ("CPlayer_WeaponServices", "m_hActiveWeapon"),
    ("CCSPlayer_ItemServices", "m_bHasHelmet"),
    ("CCSPlayer_ItemServices", "m_bHasDefuser"),
    ("C_CSPlayerPawn", "m_pAimPunchServices"),
    ("CCSPlayer_AimPunchServices", "m_predictableBaseAngle"),
    ("CCSPlayer_AimPunchServices", "m_unpredictableBaseAngle"),
    ("C_CSPlayerPawnBase", "m_flFlashDuration"),
    ("CSkeletonInstance", "m_modelState"),
]


def main():
    default = os.path.join(os.path.expanduser("~"), "Downloads", "client_dll.json")
    src = sys.argv[1] if len(sys.argv) > 1 else default
    here = os.path.dirname(os.path.abspath(__file__))
    out_path = os.path.join(here, "..", "src", "sdk", "offsets_generated.hpp")

    with open(src, encoding="utf-8") as f:
        classes = json.load(f)["client.dll"]["classes"]

    # A class the dump does not declare at all (some dumpers leave out the small network structs, which only show as field types) keeps
    # the value the header has now; a field missing from a class the dump does have is an error (the game changed).
    previous = {}
    if os.path.exists(out_path):
        import re
        for m in re.finditer(r"X\((\w+), (\w+), 0x([0-9A-Fa-f]+)\)", open(out_path, encoding="utf-8").read()):
            previous[(m.group(1), m.group(2))] = int(m.group(3), 16)

    lines = []
    missing = []
    kept = []
    for cls, field in FIELDS:
        entry = classes.get(cls, {}).get("fields", {}).get(field)
        if entry is None:
            if cls not in classes and (cls, field) in previous:
                kept.append("%s::%s" % (cls, field))
                lines.append((cls, field, previous[(cls, field)]))
                continue
            missing.append("%s::%s" % (cls, field))
            continue
        lines.append((cls, field, entry["offset"] if isinstance(entry, dict) else entry))  # (the dump stores either {"offset": n, ...} or just n)
    if kept:
        print("kept from the current header (their classes are not in this dump; tools/verify_sigs.py checks them against the game):")
        for k in kept:
            print("   ", k)

    if missing:
        print("ERROR: not found in %s:" % src)
        for m in missing:
            print("   ", m)
        print("The game changed (renamed/removed fields). Fix FIELDS in tools/gen_offsets.py, or use a newer dump.")
        sys.exit(1)

    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("// AUTO-GENERATED by tools/gen_offsets.py from %s\n" % os.path.basename(src))
        f.write("// Do not edit by hand. Re-run the script after a CS2 update.\n")
        f.write("#pragma once\n\n")
        f.write("// X(DeclaringClass, field, default_offset)\n")
        f.write("#define SCHEMA_FIELDS(X) \\\n")
        for i, (cls, field, off) in enumerate(lines):
            cont = " \\" if i + 1 < len(lines) else ""
            f.write("    X(%s, %s, 0x%X)%s\n" % (cls, field, off, cont))

    print("wrote %s (%d fields)" % (os.path.normpath(out_path), len(lines)))
    for cls, field, off in lines:
        print("  %-36s %-26s 0x%X" % (cls, field, off))


if __name__ == "__main__":
    main()
