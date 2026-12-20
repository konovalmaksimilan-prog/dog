#pragma once

#include "../C_EconEntity/C_EconEntity.h"
#include "../handle.h"
#include "../../../chadware2/utils/math/utlvector/utlvector.h"
#include "../../../chadware2/utils/memory/patternscan/patternscan.h"
#include "../../../chadware2/utils/schema/schema.h"
#include "../../../patterns.h"

class CCSPlayer_WeaponServices
{
public:
    schema(c_utl_vector<CBaseHandle>, m_hMyWeapons, "CPlayer_WeaponServices->m_hMyWeapons");
    schema(CBaseHandle, m_hActiveWeapon, "CPlayer_WeaponServices->m_hActiveWeapon");
};

class C_CSWeaponBase : public C_EconEntity
{
public:
    bool AddKeyChainEntity()
    {
        using Fn = bool(__fastcall*)(C_CSWeaponBase*, C_EconItemView*, bool);
        const auto fn = M::ResolveCached([] { return reinterpret_cast<Fn>(M::scan("client.dll", Patterns::AddKeyChainEntity)); });
        if (!fn)
            return false;

        C_AttributeContainer* attributeManager = m_AttributeManager();
        C_EconItemView* item = attributeManager ? attributeManager->m_Item() : nullptr;
        return item ? fn(this, item, false) : false;
    }
};
