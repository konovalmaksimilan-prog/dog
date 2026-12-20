#pragma once
// Netvars still read by the subtick bhop (pawn state + the movement hull trace).
// Defaults are the values tools/gen_offsets.py last wrote for these fields (client_dll.json of the parent tree).
// They were not re-dumped in this cut. schema::validate() still overwrites any of them that disagree with the
// running client. A field that is not in this list is not looked up.
//
// X(DeclaringClass, field, default_offset)

#define SCHEMA_FIELDS(X) \
    X(C_BaseEntity, m_pGameSceneNode, 0x330) \
    X(C_BaseEntity, m_iHealth, 0x34C) \
    X(C_BaseEntity, m_lifeState, 0x354) \
    X(C_BaseEntity, m_fFlags, 0x3F4) \
    X(C_BaseEntity, m_vecAbsVelocity, 0x3F8) \
    X(C_BaseEntity, m_vecVelocity, 0x430) \
    X(CNetworkVelocityVector, m_vecX, 0x10) \
    X(CNetworkVelocityVector, m_vecY, 0x18) \
    X(CNetworkVelocityVector, m_vecZ, 0x20) \
    X(C_BaseEntity, m_nActualMoveType, 0x526) \
    X(C_BaseEntity, m_flGravityScale, 0x540) \
    X(C_BaseEntity, m_flWaterLevel, 0x528) \
    X(C_BaseModelEntity, m_Collision, 0xD30) \
    X(CCollisionProperty, m_collisionAttribute, 0x10) \
    X(CCollisionProperty, m_vecMins, 0x40) \
    X(CCollisionProperty, m_vecMaxs, 0x4C) \
    X(VPhysicsCollisionAttribute_t, m_nInteractsWith, 0x10) \
    X(CGameSceneNode, m_vecAbsOrigin, 0xC8) \
    X(CGameSceneNode, m_vecOrigin, 0x80) \
    X(CNetworkOriginCellCoordQuantizedVector, m_vecX, 0x18) \
    X(CNetworkOriginCellCoordQuantizedVector, m_vecY, 0x20) \
    X(CNetworkOriginCellCoordQuantizedVector, m_vecZ, 0x28) \
    X(C_BasePlayerPawn, m_pMovementServices, 0x1330) \
    X(CCSPlayer_MovementServices, m_ModernJump, 0x6C8) \
    X(CCSPlayerModernJump, m_nLastActualJumpPressTick, 0x10) \
    X(CCSPlayerModernJump, m_flLastActualJumpPressFrac, 0x14) \
    X(CCSPlayerModernJump, m_nLastLandedTick, 0x20) \
    X(CCSPlayerModernJump, m_flLastLandedFrac, 0x24)
