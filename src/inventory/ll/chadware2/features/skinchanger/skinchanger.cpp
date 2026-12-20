#include "skinchanger.h"
#include "../../../patterns.h"

#include "item_schema.h"
#include "skin_application.h"
#include "econ_item_attribute_manager.h"
#include "glove_changer.h"
#include "knife_model_changer.h"
#include "music_kit_changer.h"
#include "randomizer.h"
#include "stattrak_tracker.h"
#include "weapon_cosmetics.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <bit>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <chadware2/utils/math/vector/vector.h>
#include "../../config/config.h"
#include "../../globals/globals.h"
#include "../../interfaces/interfaces.h"
#include "../../utils/memory/Interface/Interface.h"
#include "../../utils/memory/patternscan/patternscan.h"
#include <cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h>


namespace
{
    constexpr int FORCE_UPDATE_FRAMES = 6;
using AgentSetModelFn = void(__fastcall*)(void*, const char*);
    using AgentPrecacheFn = void* (__fastcall*)(void*, void*, const char*);
    using BufferStringInsertFn = const char* (__fastcall*)(void*, int, const char*, int, bool);
    using BufferStringPurgeFn = void(__fastcall*)(void*, int);

    struct CBufferString
    {
        int m_nLength = 0;
        int m_nAllocatedSize = static_cast<int>(0xC0000008u);

        union
        {
            char* m_pString;
            char m_szString[8];
        };

        CBufferString()
        {
            m_pString = nullptr;
        }
    };

    std::uint16_t g_activeAgentDefinition = 0;
    std::uint16_t g_failedAgentDefinition = 0;
    std::uintptr_t g_agentPawnAddress = 0;
    Team g_agentTeam = Team::UNASSIGNED;
    float g_agentSpawnTime = -1.0f;
    std::string g_originalAgentModel;
    bool g_agentCustomApplied = false;
    std::atomic_bool g_forceAgentUpdate{ true };
    std::atomic_bool g_customModelActive{ false };

    std::uint16_t g_lastAgentTargetDefinition = 0;
    int g_agentApplyAttempts = 0;
    // RefreshPlayerModel: another model for one frame, then yours again
    std::atomic_int g_modelSwapRequest{ 0 };
    int g_modelSwapStep = 0;                 // 1 = the other model is on for this frame
    std::string g_modelSwapBack;

    bool IsErrorPlayerModelName(const std::string& modelName)
    {
        return modelName == "models/dev/error.vmdl" || modelName.ends_with("/error.vmdl");
    }

    AgentSetModelFn GetAgentSetModel()
    {
        const auto fn = M::ResolveCached([] { return reinterpret_cast<AgentSetModelFn>(M::scan("client.dll", Patterns::AgentSetModel)); });
        return fn;
    }

    AgentPrecacheFn GetAgentPrecache()
    {
        const auto fn = M::ResolveCached([] { return reinterpret_cast<AgentPrecacheFn>(M::scan("resourcesystem.dll", Patterns::AgentPrecache)); });
        return fn;
    }

    void* GetAgentResourceSystem()
    {
        void* resourceSystem = M::ResolveCached([] { return I::Get<void>("resourcesystem.dll", "ResourceSystem013"); });
        return resourceSystem;
    }

    BufferStringInsertFn GetBufferStringInsert()
    {
        const auto fn = M::ResolveCached([]
        {
            const HMODULE tier0 = GetModuleHandleA("tier0.dll");
            return tier0 ? reinterpret_cast<BufferStringInsertFn>(GetProcAddress(tier0, "?Insert@CBufferString@@QEAAPEBDHPEBDH_N@Z")) : nullptr;
        });
        return fn;
    }

    BufferStringPurgeFn GetBufferStringPurge()
    {
        const auto fn = M::ResolveCached([]
        {
            const HMODULE tier0 = GetModuleHandleA("tier0.dll");
            return tier0 ? reinterpret_cast<BufferStringPurgeFn>(GetProcAddress(tier0, "?Purge@CBufferString@@QEAAXH@Z")) : nullptr;
        });
        return fn;
    }

    bool PrecacheAgentModel(const std::string& modelName)
    {
        if (modelName.empty())
            return false;

        void* resourceSystem = GetAgentResourceSystem();
        const auto precache = GetAgentPrecache();
        const auto insert = GetBufferStringInsert();

        if (!resourceSystem || !precache || !insert)
            return false;

        CBufferString names;
        insert(&names, 0, modelName.c_str(), -1, false);
        precache(resourceSystem, &names, "");

        if (const auto purge = GetBufferStringPurge())
            purge(&names, 0);

        return true;
    }

    const char* GetCurrentPlayerModelName(C_BaseEntity* pawn)
    {
        if (!pawn)
            return nullptr;

        CGameSceneNode* sceneNode = pawn->m_pGameSceneNode();

        if (!sceneNode)
            return nullptr;

        CSkeletonInstance* skeleton = sceneNode->GetSkeletonInstance();

        if (!skeleton)
            return nullptr;

        C_ModelState* modelState = skeleton->m_model_state();

        if (!modelState)
            return nullptr;

        C_Model* model = modelState->m_model();

        if (!model || !model->perm_model_data.name || !*model->perm_model_data.name)
            return nullptr;

        return model->perm_model_data.name;
    }

    bool SetAgentModel(C_CSPlayerPawn* pawn, const char* modelName)
    {
        if (!pawn || !modelName || !*modelName)
            return false;

        const auto setModel = GetAgentSetModel();

        if (!setModel)
            return false;

        CCollisionProperty* collision = pawn->m_pCollision();
        Vector_t mins{};
        Vector_t maxs{};
        const bool preserveBounds = collision != nullptr;

        if (preserveBounds)
        {
            mins = collision->m_vecMins();
            maxs = collision->m_vecMaxs();
        }

        PrecacheAgentModel(modelName);
        setModel(pawn, modelName);

        collision = pawn->m_pCollision();

        if (preserveBounds && collision)
        {
            collision->m_vecMins() = mins;
            collision->m_vecMaxs() = maxs;
        }

        return true;
    }

    // Another model of this side for RefreshPlayerModel: the one you had before our agent, or any other agent.
    std::string OtherAgentModel(Team team, const std::string& current)
    {
        if (!g_originalAgentModel.empty() && g_originalAgentModel != current && !IsErrorPlayerModelName(g_originalAgentModel))
            return g_originalAgentModel;

        for (const ItemDefinitionInfo& item : Skins::g_ItemSchema.GetItems())
        {
            if (!item.isAgent || !item.hasUsableAgentModel || item.modelName.empty() || item.modelName == current)
                continue;

            if ((team == Team::T && item.isTerroristAgent) || (team == Team::CT && item.isCounterTerroristAgent))
                return item.modelName;
        }

        return {};
    }

    void ResetAgentRuntime()
    {
        g_modelSwapRequest.store(0, std::memory_order_release);
        g_modelSwapStep = 0;
        g_modelSwapBack.clear();
        g_agentPawnAddress = 0;
        g_agentTeam = Team::UNASSIGNED;
        g_agentSpawnTime = -1.0f;
        g_originalAgentModel.clear();
        g_agentCustomApplied = false;
        g_activeAgentDefinition = 0;
        g_failedAgentDefinition = 0;
        g_lastAgentTargetDefinition = 0;
        g_agentApplyAttempts = 0;
        g_forceAgentUpdate.store(true, std::memory_order_release);
    }

    std::atomic_int g_updateFrames{ FORCE_UPDATE_FRAMES };
    std::vector<CBaseHandle> g_lastWeaponHandles;
    std::unordered_map<std::uintptr_t, std::uint64_t> g_lastAppliedGunConfigHash;

    struct AppliedKeychainState
    {
        bool effective = false;
        int id = 0;
        int seed = 0;
        float offsetX = 0.0f;
        float offsetY = 0.0f;
        float offsetZ = 0.0f;
    };

    std::unordered_map<std::uintptr_t, AppliedKeychainState> g_lastAppliedKeychainState;

    struct PendingKeychainOperation
    {
        CBaseHandle weaponHandle{};
        AppliedKeychainState desired{};
    };

    std::unordered_map<std::uintptr_t, PendingKeychainOperation> g_pendingKeychainOperations;

    // UI edits and FrameStageNotify run on different threads; use a short lease.
    std::atomic_bool g_interactiveEditActive{ false };
    std::atomic<std::uint64_t> g_interactiveEditHeartbeatMs{ 0 };

    constexpr std::uint64_t INTERACTIVE_EDIT_LEASE_MS = 500;

    // Keep the previous preview frame while live custom-material work settles.
    constexpr std::uint64_t PREVIEW_POST_UPDATE_SETTLE_MS = 500;
    std::atomic<std::uint64_t> g_previewBlockedUntilMs{ 0 };

    std::uint64_t NowMilliseconds()
    {
        using namespace std::chrono;
        return static_cast<std::uint64_t>(
            duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
    }

    void ExtendPreviewUpdateBlock()
    {
        g_previewBlockedUntilMs.store(
            NowMilliseconds() + PREVIEW_POST_UPDATE_SETTLE_MS,
            std::memory_order_release);
    }

    // Written by the game thread (UpdateLiveInfo); read by the preview on other threads, which must not touch the
    // pawn themselves (it can be freed under them, e.g. on disconnect).
    std::atomic_bool g_localAlive{ false };
    std::mutex g_ownedWeaponsMutex;
    std::vector<std::uint16_t> g_ownedWeapons;

    bool HasLivePreviewUpdateTarget()
    {
        return g_localAlive.load(std::memory_order_acquire);
    }

    bool g_restoreKnifeAfterDefault = false;
    std::uint16_t g_restoreKnifeDefinition = 0;

    // After a knife model change: its first-person model's animation graph is rebuilt ONCE (UC knife-inspect recipe),
    // after the forced update frames, ~0.25 s later and only while that knife is in your hand (rebuilding while an
    // inspect plays would restart it). A few tries in case the first-person model isn't there yet.
    std::uintptr_t g_knifeGraphWeapon = 0;
    std::uint64_t g_knifeGraphDueMs = 0;
    int g_knifeGraphTries = 0;
    constexpr std::uint64_t KNIFE_GRAPH_DELAY_MS = 250;
    constexpr int KNIFE_GRAPH_MAX_TRIES = 8;

    void ReportKnife(const char* line);   // a line in Lootline's log (next to the charm reports, below)

    void ResetKnifeDefaultRefresh()
    {
        g_restoreKnifeAfterDefault = false;
        g_restoreKnifeDefinition = 0;
    }

    std::uint16_t GetTemporaryKnifeDefinition(std::uint16_t currentDefinition)
    {
        return currentDefinition == 500 ? 507 : 500;
    }

    C_CSWeaponBase* GetWeaponFromHandle(const CBaseHandle& handle)
    {
        if (!handle.valid() || !I::GameEntity || !I::GameEntity->Instance)
            return nullptr;

        return I::GameEntity->Instance->Get<C_CSWeaponBase>(handle.index());
    }

    // The gun in your hands. Charms only go on (or come off) that one: a charm made on a holstered gun isn't hidden with
    // it - it hangs frozen where that gun is, in first person right next to the gun you hold.
    bool IsActiveWeapon(C_CSWeaponBase* weapon)
    {
        C_CSPlayerPawn* pawn = g_ctx ? g_ctx->local_pawn : nullptr;
        CCSPlayer_WeaponServices* services = pawn ? pawn->m_pWeaponServices() : nullptr;
        return weapon && services && GetWeaponFromHandle(services->m_hActiveWeapon()) == weapon;
    }

    C_EconItemView* GetWeaponItem(C_CSWeaponBase* weapon)
    {
        if (!weapon)
            return nullptr;

        C_AttributeContainer* attributeManager = weapon->m_AttributeManager();
        return attributeManager ? attributeManager->m_Item() : nullptr;
    }

    // A knife model change happened: its first-person animation graph gets rebuilt once it's settled and in your hand.
    void QueueKnifeGraphRebuild(C_CSWeaponBase* weapon, std::uint16_t definition)
    {
        g_knifeGraphWeapon = reinterpret_cast<std::uintptr_t>(weapon);
        g_knifeGraphDueMs = NowMilliseconds() + KNIFE_GRAPH_DELAY_MS;
        g_knifeGraphTries = 0;

        char line[128]{};
        snprintf(line, sizeof(line), "knife: model changed to %u (%s)", static_cast<unsigned>(definition),
            IsActiveWeapon(weapon) ? "in your hand" : "holstered - its animation waits until you pull it out");
        ReportKnife(line);
    }

    void ProcessKnifeGraphRebuild(C_CSWeaponBase* weapon, C_CSPlayerPawn* localPawn)
    {
        if (g_knifeGraphWeapon != reinterpret_cast<std::uintptr_t>(weapon) || NowMilliseconds() < g_knifeGraphDueMs ||
            g_updateFrames.load(std::memory_order_acquire) > 0 || !IsActiveWeapon(weapon))
            return;

        const char* problem = SkinApplication::RebuildHudAnimGraph(weapon, localPawn);
        ++g_knifeGraphTries;

        if (problem[0] != '\0' && g_knifeGraphTries < KNIFE_GRAPH_MAX_TRIES)
        {
            g_knifeGraphDueMs = NowMilliseconds() + KNIFE_GRAPH_DELAY_MS;   // the first-person model may not be there yet
            return;
        }

        g_knifeGraphWeapon = 0;

        char line[160]{};
        snprintf(line, sizeof(line), "knife: first-person animation %s%s", problem[0] == '\0' ? "rebuilt" : "NOT rebuilt: ", problem);
        ReportKnife(line);
    }

    // A custom knife model (SkinChanger::CustomKnife): the knife it is on and that knife as it was. ProcessKnife leaves it alone.
    struct CustomKnifeState
    {
        std::uintptr_t weapon = 0;
        std::uint16_t definition = 0;
        int quality = 0;
        int subclass = 0;
        std::string model;      // its model as it was
        bool bare = false;      // its finish was taken off
        std::string ours;       // the model set on it
        std::uint64_t putsSince = 0;   // the game putting another model back: since when, how often, which
        int puts = 0;
        bool gaveUp = false;
    };
    CustomKnifeState g_customKnife;

    // Its first-person animation graph rebuilt once things settle (as QueueKnifeGraphRebuild, but kept apart: the changer clears
    // that one every frame while it is switched off).
    struct CustomKnifeRebuild
    {
        std::uintptr_t weapon = 0;
        std::uint64_t dueMs = 0;
        int tries = 0;
    };
    CustomKnifeRebuild g_customKnifeRebuild;

    void QueueCustomKnifeRebuild(C_CSWeaponBase* weapon)
    {
        g_customKnifeRebuild = { reinterpret_cast<std::uintptr_t>(weapon), NowMilliseconds() + KNIFE_GRAPH_DELAY_MS, 0 };
    }

    const char* ProcessCustomKnifeRebuild(C_CSWeaponBase* weapon, C_CSPlayerPawn* localPawn)
    {
        if (g_customKnifeRebuild.weapon != reinterpret_cast<std::uintptr_t>(weapon) || NowMilliseconds() < g_customKnifeRebuild.dueMs ||
            (Config::Game().enabled && g_updateFrames.load(std::memory_order_acquire) > 0) || !IsActiveWeapon(weapon))
            return nullptr;

        const char* problem = SkinApplication::RebuildHudAnimGraph(weapon, localPawn);

        if (problem[0] != '\0' && ++g_customKnifeRebuild.tries < KNIFE_GRAPH_MAX_TRIES)
        {
            g_customKnifeRebuild.dueMs = NowMilliseconds() + KNIFE_GRAPH_DELAY_MS;
            return nullptr;
        }

        g_customKnifeRebuild = {};

        static char line[160];
        snprintf(line, sizeof(line), "first-person animation %s%s", problem[0] == '\0' ? "rebuilt" : "NOT rebuilt: ", problem);
        return line;
    }

    // "x.vmdl" and "x.vmdl_c", any case, either slash.
    bool SameModelName(const char* a, const char* b)
    {
        if (!a || !b)
            return false;
        const auto norm = [](const char* s) {
            std::string out;
            for (; *s; ++s)
                out += *s == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(*s)));
            if (out.size() > 2 && out.compare(out.size() - 2, 2, "_c") == 0)
                out.resize(out.size() - 2);
            return out;
        };
        return norm(a) == norm(b);
    }

    void ProcessKnife(C_CSWeaponBase* weapon, C_EconItemView* item, C_CSPlayerPawn* localPawn, bool forceUpdate, bool& didUpdate)
    {
        if (!weapon || !item || !localPawn)
            return;

        ProcessKnifeGraphRebuild(weapon, localPawn);

        if (g_customKnife.weapon == reinterpret_cast<std::uintptr_t>(weapon))
            return; // a custom model is on it (CustomKnife)

        if (g_restoreKnifeAfterDefault)
        {
            const std::uint16_t restoreDefinition = g_restoreKnifeDefinition;

            ResetKnifeDefaultRefresh();

            if (restoreDefinition >= 500 && KnifeModelChanger::Apply(weapon, item, restoreDefinition))
            {
                QueueKnifeGraphRebuild(weapon, restoreDefinition);
                SkinApplication::ClearHudWeaponIconFor(weapon);
                g_updateFrames.store(FORCE_UPDATE_FRAMES, std::memory_order_release);
                didUpdate = true;
            }

            return;
        }

        const Config::skin_changer_t& loadout = Config::GameLive();

        if (loadout.knifeDefinition < 500)
            return;

        const std::uint16_t targetDefinition = loadout.knifeDefinition;

        if (KnifeModelChanger::Apply(weapon, item, targetDefinition))
        {
            QueueKnifeGraphRebuild(weapon, targetDefinition);
            SkinApplication::ClearHudWeaponIconFor(weapon);
            g_updateFrames.store(FORCE_UPDATE_FRAMES, std::memory_order_release);
            didUpdate = true;
            return;
        }

        const auto configIt = loadout.knives.find(targetDefinition);
        Config::item_skin_t effectiveConfig;

        // Real StatTrak: the applied number comes from the kill tracker, not from the config.
        if (configIt != loadout.knives.end())
        {
            effectiveConfig = configIt->second;
            effectiveConfig.statTrakKills = StatTrakTracker::Displayed(targetDefinition, effectiveConfig);
        }

        const Config::item_skin_t* config = configIt != loadout.knives.end() ? &effectiveConfig : nullptr;

        if (!config || !config->enabled || config->paintKit <= 0)
        {
            const bool hadCustomPaint = weapon->m_nFallbackPaintKit() > 0;

            if (hadCustomPaint)
            {
                SkinApplication::ApplyDefault(weapon, item, localPawn, SkinApplication::ItemKind::Knife);

                const std::uint16_t temporaryDefinition = GetTemporaryKnifeDefinition(targetDefinition);

                if (KnifeModelChanger::Apply(weapon, item, temporaryDefinition))
                {
                    g_restoreKnifeAfterDefault = true;
                    g_restoreKnifeDefinition = targetDefinition;
                    g_updateFrames.store(FORCE_UPDATE_FRAMES, std::memory_order_release);
                }

                SkinApplication::ClearHudWeaponIconFor(weapon);
                didUpdate = true;
                return;
            }

            if (forceUpdate || !SkinApplication::IsDefaultState(weapon, item, SkinApplication::ItemKind::Knife))
            {
                SkinApplication::ApplyDefault(weapon, item, localPawn, SkinApplication::ItemKind::Knife);
                SkinApplication::ClearHudWeaponIconFor(weapon);
                didUpdate = true;
            }

            return;
        }

        if (!SkinApplication::NeedsUpdate(weapon, item, *config, forceUpdate, SkinApplication::ItemKind::Knife))
            return;

        SkinApplication::Apply(weapon, item, *config, localPawn, SkinApplication::ItemKind::Knife);
        SkinApplication::ClearHudWeaponIconFor(weapon);

        didUpdate = true;
    }

    // Charm upkeep (game thread). Your own gun's REAL charm comes from your inventory item (the game looks it up by
    // the item id — it is in neither attribute list of the weapon), and CS2 hangs it on by itself when the gun spawns
    // or comes out again. A gun with a picked charm is checked once a second: anything other than exactly the picked
    // charm hanging there → everything comes off and the picked one goes back on (at most 20 times per gun, so a
    // charm the game refuses can't loop forever).
    struct KeychainUpkeep
    {
        std::uint64_t nextCheckMs = 0;
        std::uint64_t reportAtMs = 0;   // the "3 s later" report (0 = none due)
        int repairs = 0;
        bool reported = false;          // the "first seen" report
    };

    std::unordered_map<std::uintptr_t, KeychainUpkeep> g_keychainUpkeep;
    constexpr std::uint64_t KEYCHAIN_CHECK_MS = 1000;
    constexpr std::uint64_t KEYCHAIN_REPORT_DELAY_MS = 3000;
    constexpr int KEYCHAIN_MAX_REPAIRS = 20;

    std::atomic<void (*)(const char*)> g_charmLog{ nullptr };   // Lootline's log; null in Chadware (no reports)

    void ReportKnife(const char* line)
    {
        if (const auto log = g_charmLog.load(std::memory_order_acquire))
            log(line);
    }

    void ReportCharm(const char* when, C_CSWeaponBase* weapon, C_EconItemView* item, std::uint16_t definitionIndex, int wanted)
    {
        const auto log = g_charmLog.load(std::memory_order_acquire);

        if (!log || !weapon || !item)
            return;

        const std::uint32_t lowOffset = SchemaFinder::GetCached<hash_32_fnv1a_const("C_EconItemView->m_iItemIDLow")>();
        const std::uint32_t low = lowOffset ? *reinterpret_cast<std::uint32_t*>(reinterpret_cast<std::uint8_t*>(item) + lowOffset) : 0;
        char head[256]{};
        snprintf(head, sizeof(head), "charm, gun %u, %s: picked charm %d, item id %08X%08X, keychain attribute %d (networked list %d); ",
            static_cast<unsigned>(definitionIndex), when, wanted, item->m_iItemIDHigh(), low,
            EconItemAttributeManager::GetKeychainId(item, true), EconItemAttributeManager::GetKeychainId(item, false));

        const std::string line = head + SkinApplication::DescribeKeychains(weapon, g_ctx ? g_ctx->local_pawn : nullptr);
        log(line.c_str());
    }

    bool HasCustomGunConfiguration(const Config::item_skin_t& config)
    {
        if (config.paintKit > 0)
            return true;

        if (config.statTrakEnabled)
            return true;

        if (!config.customName.empty())
            return true;

        return WeaponCosmetics::HasAny(config);
    }

    void HashByte(std::uint64_t& hash, std::uint8_t value)
    {
        constexpr std::uint64_t FNV_PRIME = 1099511628211ULL;
        hash ^= value;
        hash *= FNV_PRIME;
    }

    template <typename T>
    void HashPod(std::uint64_t& hash, const T& value)
    {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);

        for (std::size_t i = 0; i < sizeof(T); ++i)
            HashByte(hash, bytes[i]);
    }

    void HashFloat(std::uint64_t& hash, float value)
    {
        const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
        HashPod(hash, bits);
    }

    AppliedKeychainState GetDesiredKeychainState(const Config::item_skin_t& config)
    {
        AppliedKeychainState state{};
        state.effective = config.keychain.enabled && config.keychain.id > 0;

        if (!state.effective)
            return state;

        state.id = config.keychain.id;
        state.seed = (std::clamp)(config.keychain.seed, 0, 100000);
        state.offsetX = config.keychain.offsetX;
        state.offsetY = config.keychain.offsetY;
        state.offsetZ = config.keychain.offsetZ;
        return state;
    }

    bool KeychainStatesEqual(const AppliedKeychainState& lhs, const AppliedKeychainState& rhs)
    {
        if (lhs.effective != rhs.effective)
            return false;

        if (!lhs.effective)
            return true;

        return lhs.id == rhs.id &&
            lhs.seed == rhs.seed &&
            lhs.offsetX == rhs.offsetX &&
            lhs.offsetY == rhs.offsetY &&
            lhs.offsetZ == rhs.offsetZ;
    }

    // A charm change already waiting (for the gun to come out) is the same as this one.
    bool IsPendingKeychainState(std::uintptr_t weaponKey, const AppliedKeychainState& desired)
    {
        const auto it = g_pendingKeychainOperations.find(weaponKey);
        return it != g_pendingKeychainOperations.end() && KeychainStatesEqual(it->second.desired, desired);
    }

    bool IsAppliedKeychainStateCurrent(std::uintptr_t weaponKey, const AppliedKeychainState& desired)
    {
        const auto it = g_lastAppliedKeychainState.find(weaponKey);

        if (it == g_lastAppliedKeychainState.end())
            return !desired.effective;

        return KeychainStatesEqual(it->second, desired);
    }

    void QueueKeychainState(const CBaseHandle& weaponHandle, C_CSWeaponBase* weapon, std::uintptr_t weaponKey, const Config::item_skin_t& config)
    {
        if (!weapon || !weaponHandle.valid())
            return;

        PendingKeychainOperation pending{};
        pending.weaponHandle = weaponHandle;
        pending.desired = GetDesiredKeychainState(config);

        // Rapid committed edits collapse to the newest desired state. Native
        // C_KeychainModule creation/destruction is deliberately not performed from
        // the pre-original FRAME_NET_UPDATE_END skin pass.
        g_pendingKeychainOperations[weaponKey] = pending;
    }


    std::uint64_t ComputeGunConfigHash(const Config::item_skin_t& config)
    {
        constexpr std::uint64_t FNV_OFFSET_BASIS = 14695981039346656037ULL;

        std::uint64_t hash = FNV_OFFSET_BASIS;

        HashPod(hash, config.paintKit);
        HashPod(hash, config.seed);
        HashFloat(hash, config.wear);
        HashPod(hash, config.statTrakEnabled);
        HashPod(hash, config.statTrakKills);

        for (const char c : config.customName)
            HashByte(hash, static_cast<std::uint8_t>(c));

        HashByte(hash, 0xFF);

        for (const auto& sticker : config.stickers)
        {
            const bool effective = sticker.enabled && sticker.kit > 0;
            HashPod(hash, effective);

            if (!effective)
                continue;

            HashPod(hash, sticker.kit);
            HashFloat(hash, sticker.wear);
            HashFloat(hash, sticker.scale);
            HashFloat(hash, sticker.rotation);
            HashFloat(hash, sticker.offsetX);
            HashFloat(hash, sticker.offsetY);
        }

        const bool keychainEffective = config.keychain.enabled && config.keychain.id > 0;
        HashPod(hash, keychainEffective);

        if (keychainEffective)
        {
            HashPod(hash, config.keychain.id);
            HashPod(hash, config.keychain.seed);
            HashFloat(hash, config.keychain.offsetX);
            HashFloat(hash, config.keychain.offsetY);
            HashFloat(hash, config.keychain.offsetZ);
        }

        return hash;
    }

    void PruneAppliedKeychainState(const std::vector<CBaseHandle>& currentWeaponHandles)
    {
        for (auto it = g_lastAppliedKeychainState.begin(); it != g_lastAppliedKeychainState.end();)
        {
            bool stillPresent = false;

            for (const CBaseHandle& handle : currentWeaponHandles)
            {
                C_CSWeaponBase* weapon = GetWeaponFromHandle(handle);

                if (reinterpret_cast<std::uintptr_t>(weapon) == it->first)
                {
                    stillPresent = true;
                    break;
                }
            }

            if (stillPresent)
                ++it;
            else
                it = g_lastAppliedKeychainState.erase(it);
        }
        for (auto it = g_pendingKeychainOperations.begin(); it != g_pendingKeychainOperations.end();)
        {
            bool stillPresent = false;

            for (const CBaseHandle& handle : currentWeaponHandles)
            {
                C_CSWeaponBase* weapon = GetWeaponFromHandle(handle);

                if (reinterpret_cast<std::uintptr_t>(weapon) == it->first)
                {
                    stillPresent = true;
                    break;
                }
            }

            if (stillPresent)
                ++it;
            else
                it = g_pendingKeychainOperations.erase(it);
        }

    }

    void ProcessGun(const CBaseHandle& weaponHandle, C_CSWeaponBase* weapon, C_EconItemView* item, C_CSPlayerPawn* localPawn, std::uint16_t definitionIndex, bool forceUpdate, bool& didUpdate)
    {
        if (!weapon || !item || !localPawn)
            return;

        const std::uintptr_t weaponKey = reinterpret_cast<std::uintptr_t>(weapon);
        const Config::skin_changer_t& loadout = Config::GameLive();
        const auto configIt = loadout.weapons.find(definitionIndex);
        const std::uint64_t nowMs = NowMilliseconds();
        KeychainUpkeep& upkeep = g_keychainUpkeep[weaponKey];

        // charm reports (Lootline's log only): before anything is changed on this gun, and 3 s after ours went on
        if (g_charmLog.load(std::memory_order_acquire))
        {
            const bool picked = configIt != loadout.weapons.end() && configIt->second.enabled &&
                configIt->second.keychain.enabled && configIt->second.keychain.id > 0;
            const int wanted = picked ? configIt->second.keychain.id : 0;

            if (!upkeep.reported)
            {
                upkeep.reported = true;
                int hanging = 0;

                if (picked || SkinApplication::WorldKeychains(weapon, hanging) > 0)
                    ReportCharm("first seen", weapon, item, definitionIndex, wanted);
            }

            if (upkeep.reportAtMs != 0 && nowMs >= upkeep.reportAtMs)
            {
                upkeep.reportAtMs = 0;
                ReportCharm("3 s after ours went on", weapon, item, definitionIndex, wanted);
            }
        }

        if (configIt == loadout.weapons.end())
        {
            const auto keychainIt = g_lastAppliedKeychainState.find(weaponKey);
            const bool hadKeychain =
                keychainIt != g_lastAppliedKeychainState.end() && keychainIt->second.effective;

            if (hadKeychain)
            {
                PendingKeychainOperation pending{};
                pending.weaponHandle = weaponHandle;
                pending.desired = AppliedKeychainState{};
                g_pendingKeychainOperations[weaponKey] = pending;

                SkinApplication::ApplyDefault(weapon, item, localPawn, SkinApplication::ItemKind::Weapon);
                SkinApplication::ClearHudWeaponIconFor(weapon);
                didUpdate = true;
            }

            g_lastAppliedGunConfigHash.erase(weaponKey);
            return;
        }

        // Real StatTrak: the applied number comes from the kill tracker, not from the config.
        Config::item_skin_t effectiveConfig = configIt->second;
        effectiveConfig.statTrakKills = StatTrakTracker::Displayed(definitionIndex, effectiveConfig);

        const Config::item_skin_t& config = effectiveConfig;
        const AppliedKeychainState desiredKeychain = GetDesiredKeychainState(config);
        const bool keychainStateChanged =
            !IsAppliedKeychainStateCurrent(weaponKey, desiredKeychain) && !IsPendingKeychainState(weaponKey, desiredKeychain);

        if (!config.enabled || !HasCustomGunConfiguration(config))
        {
            const auto keychainIt = g_lastAppliedKeychainState.find(weaponKey);
            const bool hadKeychain =
                keychainIt != g_lastAppliedKeychainState.end() && keychainIt->second.effective;

            if (hadKeychain)
            {
                PendingKeychainOperation pending{};
                pending.weaponHandle = weaponHandle;
                pending.desired = AppliedKeychainState{};
                g_pendingKeychainOperations[weaponKey] = pending;
            }

            if (forceUpdate || hadKeychain || !SkinApplication::IsDefaultState(weapon, item, SkinApplication::ItemKind::Weapon))
            {
                SkinApplication::ApplyDefault(weapon, item, localPawn, SkinApplication::ItemKind::Weapon);
                SkinApplication::ClearHudWeaponIconFor(weapon);
                didUpdate = true;
            }

            g_lastAppliedGunConfigHash.erase(weaponKey);
            return;
        }

        // The picked charm is on: make sure it's the only one (CS2 puts your real one back when the gun comes out).
        if (desiredKeychain.effective && !keychainStateChanged && nowMs >= upkeep.nextCheckMs &&
            upkeep.repairs < KEYCHAIN_MAX_REPAIRS && !g_pendingKeychainOperations.contains(weaponKey) && IsActiveWeapon(weapon))
        {
            upkeep.nextCheckMs = nowMs + KEYCHAIN_CHECK_MS;
            int hanging = 0;
            const int count = SkinApplication::WorldKeychains(weapon, hanging);

            if (count != 1 || (hanging != 0 && hanging != desiredKeychain.id))
            {
                ++upkeep.repairs;
                QueueKeychainState(weaponHandle, weapon, weaponKey, config);

                if (const auto log = g_charmLog.load(std::memory_order_acquire))
                {
                    char line[160]{};
                    snprintf(line, sizeof(line), "charm, gun %u: %d hanging (first is charm %d), putting charm %d back (%d/%d)",
                        static_cast<unsigned>(definitionIndex), count, hanging, desiredKeychain.id, upkeep.repairs, KEYCHAIN_MAX_REPAIRS);
                    log(line);
                }
            }
        }

        const std::uint64_t configHash = ComputeGunConfigHash(config);
        const auto hashIt = g_lastAppliedGunConfigHash.find(weaponKey);
        const bool cosmeticStateChanged =
            hashIt == g_lastAppliedGunConfigHash.end() ||
            hashIt->second != configHash;

        if (!cosmeticStateChanged &&
            !keychainStateChanged &&
            !SkinApplication::NeedsUpdate(weapon, item, config, forceUpdate, SkinApplication::ItemKind::Weapon))
        {
            return;
        }

        // Apply keychains after the normal attribute/material refresh has finished.
        if (desiredKeychain.effective || keychainStateChanged)
            QueueKeychainState(weaponHandle, weapon, weaponKey, config);

        SkinApplication::Apply(weapon, item, config, localPawn, SkinApplication::ItemKind::Weapon);
        SkinApplication::ClearHudWeaponIconFor(weapon);

        g_lastAppliedGunConfigHash[weaponKey] = configHash;
        didUpdate = true;
    }
}

void SkinChanger::Run()
{
    C_CSPlayerPawn* localPawn = g_ctx ? g_ctx->local_pawn : nullptr;

    // Config values are intentionally allowed to change while the user drags a menu
    // control, but the actual held weapon is not regenerated until the edit commits.
    if (IsInteractiveEditActive())
        return;

    // Which side you're on decides which loadout is applied. Switching sides re-applies everything from the
    // other side's loadout.
    if (localPawn)
    {
        const Team team = localPawn->getTeam();

        if (team == Team::T || team == Team::CT)
        {
            const int side = team == Team::CT ? Config::TEAM_CT : Config::TEAM_T;

            if (Config::liveTeam.exchange(side, std::memory_order_relaxed) != side)
            {
                g_updateFrames.store(FORCE_UPDATE_FRAMES, std::memory_order_release);
                g_lastAppliedGunConfigHash.clear();
                GloveChanger::ForceUpdate();
                ResetKnifeDefaultRefresh();
            }
        }
    }

    // New kills → credited to the StatTrak counter of the gun / knife in your hands. The counter is part of the
    // gun config hash (and the knife's NeedsUpdate check), so only that one weapon re-applies.
    StatTrakTracker::Poll(localPawn);

    if (!Config::Game().enabled)
    {
        if (localPawn && localPawn->m_iHealth() > 0)
            GloveChanger::Run(localPawn);

        MusicKitChanger::Run(localPawn);   // puts your own music kit back if we'd changed it

        g_updateFrames.store(FORCE_UPDATE_FRAMES, std::memory_order_release);
        g_lastWeaponHandles.clear();
        g_lastAppliedGunConfigHash.clear();
        g_lastAppliedKeychainState.clear();
        g_pendingKeychainOperations.clear();
        g_keychainUpkeep.clear();
        g_knifeGraphWeapon = 0;
        ResetKnifeDefaultRefresh();
        return;
    }

    // Music kit lives on the controller, not the pawn — it applies whether you're alive or dead
    // (MVP anthems play at round end, often while you're spectating).
    MusicKitChanger::Run(localPawn);

    if (!localPawn || !I::GameEntity || !I::GameEntity->Instance || localPawn->m_iHealth() <= 0)
        return;

    // "Every Round" randomizer: flag each respawn. The roll itself runs on the render thread (Menu::render),
    // where every other Config::skin_changer write happens. The first spawn seen after injecting is skipped.
    {
        static float lastSpawnTime = -1.0f;
        const float spawnTime = localPawn->m_flLastSpawnTimeIndex();

        if (spawnTime != lastSpawnTime)
        {
            if (lastSpawnTime >= 0.0f && Config::menu.randomEveryRound)
                Randomizer::RequestRandomize();

            lastSpawnTime = spawnTime;
        }
    }

    GloveChanger::Run(localPawn);

    CCSPlayer_WeaponServices* weaponServices = localPawn->m_pWeaponServices();

    if (!weaponServices)
        return;

    auto& weaponHandles = weaponServices->m_hMyWeapons();

    std::vector<CBaseHandle> currentWeaponHandles;
    currentWeaponHandles.reserve(weaponHandles.count());

    for (int i = 0; i < weaponHandles.count(); ++i)
    {
        const CBaseHandle handle = weaponHandles.element(i);

        if (handle.valid())
            currentWeaponHandles.emplace_back(handle);
    }

    if (currentWeaponHandles != g_lastWeaponHandles)
    {
        // Forget charm upkeep for weapons that are gone (their address may be reused by a new weapon).
        for (auto it = g_keychainUpkeep.begin(); it != g_keychainUpkeep.end();)
        {
            bool present = false;

            for (const CBaseHandle& handle : currentWeaponHandles)
            {
                if (reinterpret_cast<std::uintptr_t>(GetWeaponFromHandle(handle)) == it->first)
                {
                    present = true;
                    break;
                }
            }

            it = present ? std::next(it) : g_keychainUpkeep.erase(it);
        }

        g_lastWeaponHandles = currentWeaponHandles;
        g_lastAppliedGunConfigHash.clear();
        PruneAppliedKeychainState(currentWeaponHandles);
        g_updateFrames.store(FORCE_UPDATE_FRAMES, std::memory_order_release);
        ResetKnifeDefaultRefresh();
    }

    const bool forceUpdate = g_updateFrames.load(std::memory_order_acquire) > 0;

    // Each forced application frame extends the preview quiet period. This means the
    // standalone preview starts only after the last live-weapon refresh frame rather
    // than racing the same custom-material pipeline.
    if (forceUpdate)
        ExtendPreviewUpdateBlock();

    bool didUpdate = false;

    for (const CBaseHandle& handle : currentWeaponHandles)
    {
        C_CSWeaponBase* weapon = GetWeaponFromHandle(handle);

        if (!weapon)
            continue;

        C_EconItemView* item = GetWeaponItem(weapon);

        if (!item)
            continue;

        const std::uint16_t definitionIndex = item->m_iItemDefinitionIndex();

        if (KnifeModelChanger::IsKnifeDefinition(definitionIndex))
        {
            ProcessKnife(weapon, item, localPawn, forceUpdate, didUpdate);
            continue;
        }

        ProcessGun(handle, weapon, item, localPawn, definitionIndex, forceUpdate, didUpdate);
    }

    if (didUpdate)
    {
        SkinApplication::RegenerateSkins();
        ExtendPreviewUpdateBlock();
    }

    if (forceUpdate)
        g_updateFrames.fetch_sub(1, std::memory_order_acq_rel);
}

void SkinChanger::RunAgentChanger()
{
    if (!I::EngineClient || !I::EngineClient->connected() || !I::EngineClient->in_game())
    {
        ResetAgentRuntime();
        return;
    }

    C_CSPlayerPawn* localPawn = I::GetLocalPawn();

    if (!localPawn || localPawn->m_iHealth() <= 0)
    {
        ResetAgentRuntime();
        return;
    }

    // the custom player model owns the model: nothing to do until it is switched off (then the agent goes on again)
    if (g_customModelActive.load(std::memory_order_acquire))
    {
        g_forceAgentUpdate.store(true, std::memory_order_release);
        g_modelSwapRequest.store(0, std::memory_order_release);
        g_modelSwapStep = 0;
        return;
    }

    const std::uintptr_t pawnAddress = reinterpret_cast<std::uintptr_t>(localPawn);
    const Team team = localPawn->getTeam();
    const float spawnTime = localPawn->m_flLastSpawnTimeIndex();

    if (pawnAddress != g_agentPawnAddress || team != g_agentTeam || spawnTime != g_agentSpawnTime)
    {
        g_agentPawnAddress = pawnAddress;
        g_agentTeam = team;
        g_agentSpawnTime = spawnTime;
        g_originalAgentModel.clear();
        g_agentCustomApplied = false;
        g_activeAgentDefinition = 0;
        g_failedAgentDefinition = 0;
        g_lastAgentTargetDefinition = 0;
        g_agentApplyAttempts = 0;
        g_forceAgentUpdate.store(true, std::memory_order_release);
        g_modelSwapStep = 0;
        g_modelSwapBack.clear();
        return;
    }

    // RefreshPlayerModel: another model for one frame, then this one again. The game rebuilds your first-person
    // gloves on a model change (it raises m_bNeedToReApplyGloves) and the glove changer puts yours back on.
    if (g_modelSwapStep == 1)
    {
        g_modelSwapStep = 0;

        if (!SetAgentModel(localPawn, g_modelSwapBack.c_str()))
            GloveChanger::LogEvent(localPawn, "model swap: couldn't put the model back");

        g_modelSwapBack.clear();
        return;
    }

    if (g_modelSwapRequest.exchange(0, std::memory_order_acq_rel) != 0)
    {
        const char* nowPtr = GetCurrentPlayerModelName(localPawn);
        const std::string current = nowPtr ? nowPtr : "";
        const std::string other = current.empty() ? std::string() : OtherAgentModel(team, current);

        if (!other.empty() && SetAgentModel(localPawn, other.c_str()))
        {
            g_modelSwapBack = current;
            g_modelSwapStep = 1;
            return;
        }

        GloveChanger::LogEvent(localPawn, "model swap: no other model to swap to");
    }

    std::uint16_t targetDefinition = 0;

    // Agents are always per side: the T pick on T, the CT pick on CT.
    if (Config::Game().enabled && (team == Team::T || team == Team::CT))
        targetDefinition = Config::GameAgentFor(team == Team::CT ? Config::TEAM_CT : Config::TEAM_T);

    const ItemDefinitionInfo* targetItem = targetDefinition != 0 ? Skins::g_ItemSchema.GetItem(targetDefinition) : nullptr;

    if (targetItem && (!targetItem->isAgent || !targetItem->hasUsableAgentModel || targetItem->modelName.empty()))
        targetItem = nullptr;

    // Never put a T agent on a CT (or the other way round) — e.g. an old single-agent config.
    if (targetItem &&
        ((team == Team::T && !targetItem->isTerroristAgent) || (team == Team::CT && !targetItem->isCounterTerroristAgent)))
    {
        targetItem = nullptr;
        targetDefinition = 0;
    }

    if (targetDefinition != g_lastAgentTargetDefinition)
    {
        g_lastAgentTargetDefinition = targetDefinition;
        g_agentApplyAttempts = 0;
    }

    if (g_failedAgentDefinition != 0 && targetDefinition != g_failedAgentDefinition)
        g_failedAgentDefinition = 0;

    if (targetItem && g_failedAgentDefinition == targetDefinition)
    {
        g_forceAgentUpdate.store(false, std::memory_order_release);
        return;
    }

    const char* currentModelPtr = GetCurrentPlayerModelName(localPawn);
    const std::string currentModel = currentModelPtr ? currentModelPtr : "";

    if (!targetItem)
    {
        if (g_agentCustomApplied && !g_originalAgentModel.empty() && (currentModel.empty() || g_originalAgentModel != currentModel))
            SetAgentModel(localPawn, g_originalAgentModel.c_str());

        g_agentCustomApplied = false;
        g_activeAgentDefinition = 0;
        g_agentApplyAttempts = 0;
        g_forceAgentUpdate.store(false, std::memory_order_release);
        return;
    }

    if (!g_agentCustomApplied && g_originalAgentModel.empty() && !currentModel.empty() && targetItem->modelName != currentModel)
        g_originalAgentModel = currentModel;

    const bool forceUpdate = g_forceAgentUpdate.exchange(false, std::memory_order_acq_rel);
    const bool needsApply = forceUpdate || currentModel.empty() || targetItem->modelName != currentModel;

    if (!needsApply)
    {
        g_agentCustomApplied = true;
        g_activeAgentDefinition = targetDefinition;
        g_agentApplyAttempts = 0;
        return;
    }

    const std::string beforeModel = currentModel;
    const bool setResult = SetAgentModel(localPawn, targetItem->modelName.c_str());
    const char* afterModelPtr = GetCurrentPlayerModelName(localPawn);
    const std::string afterModel = afterModelPtr ? afterModelPtr : "";

    ++g_agentApplyAttempts;

    if (IsErrorPlayerModelName(afterModel))
    {
        std::string rollbackModel;

        if (!beforeModel.empty() && !IsErrorPlayerModelName(beforeModel))
            rollbackModel = beforeModel;
        else if (!g_originalAgentModel.empty() && !IsErrorPlayerModelName(g_originalAgentModel))
            rollbackModel = g_originalAgentModel;

        if (!rollbackModel.empty())
            SetAgentModel(localPawn, rollbackModel.c_str());

        g_failedAgentDefinition = targetDefinition;
        g_agentCustomApplied = g_activeAgentDefinition != 0;
        g_forceAgentUpdate.store(false, std::memory_order_release);
        return;
    }

    if (setResult && afterModel == targetItem->modelName)
    {
        g_agentCustomApplied = true;
        g_activeAgentDefinition = targetDefinition;
        g_agentApplyAttempts = 0;
        return;
    }

    g_agentCustomApplied = false;
    g_forceAgentUpdate.store(g_agentApplyAttempts < 5, std::memory_order_release);
}

void SkinChanger::ForceAgentUpdate()
{
    g_forceAgentUpdate.store(true, std::memory_order_release);
}

void SkinChanger::RefreshPlayerModel()
{
    g_modelSwapRequest.store(1, std::memory_order_release);
}

const char* SkinChanger::PlayerModelName(void* entity)
{
    return GetCurrentPlayerModelName(static_cast<C_BaseEntity*>(entity));
}

bool SkinChanger::SetPlayerModel(void* entity, const char* modelName)
{
    return SetAgentModel(static_cast<C_CSPlayerPawn*>(entity), modelName);
}

const char* SkinChanger::CustomKnife(void* entity, std::uint16_t definition, const char* modelName)
{
    auto* weapon = static_cast<C_CSWeaponBase*>(entity);
    C_CSPlayerPawn* localPawn = g_ctx ? g_ctx->local_pawn : nullptr;
    C_EconItemView* item = GetWeaponItem(weapon);

    if (!weapon || !item || !localPawn || !KnifeModelChanger::IsKnifeDefinition(item->m_iItemDefinitionIndex()))
        return nullptr;

    const auto key = reinterpret_cast<std::uintptr_t>(weapon);
    CustomKnifeState& state = g_customKnife;

    if (!modelName || !*modelName)
    {
        if (state.weapon == key)
        {
            // taken off: the knife as it was (kind, model, first-person model), then the changer's own knife and finish again
            const CustomKnifeState was = state;
            state = {};
            const bool back = KnifeModelChanger::Restore(weapon, item, was.definition, was.quality, was.subclass, was.model.c_str());

            QueueCustomKnifeRebuild(weapon);
            SkinApplication::ClearHudWeaponIconFor(weapon);
            g_updateFrames.store(FORCE_UPDATE_FRAMES, std::memory_order_release);
            return back ? "taken off, the knife as it was" : "taken off (the knife's own model would not go back)";
        }

        return ProcessCustomKnifeRebuild(weapon, localPawn);
    }

    if (state.weapon != key)
    {
        // a knife not seen yet (the first, or a new round's): written down as it is
        const char* now = GetCurrentPlayerModelName(weapon);

        if (!now || !*now || std::strstr(now, "error.vmdl"))
            return nullptr; // not loaded yet

        state = {};
        state.weapon = key;
        state.definition = item->m_iItemDefinitionIndex();
        state.quality = item->m_iEntityQuality();
        state.subclass = weapon->m_nSubclassID();
        state.model = now;
        ResetKnifeDefaultRefresh();
    }

    if (state.ours != modelName) // another model picked: tried afresh
    {
        state.ours = modelName;
        state.puts = 0;
        state.gaveUp = false;
    }

    if (state.gaveUp)
        return nullptr;

    const char* done = nullptr;
    bool changed = false;
    bool kindChanged = false;

    // the kind the model is made for: its animations
    if (definition >= 500 && item->m_iItemDefinitionIndex() != definition)
    {
        if (KnifeModelChanger::Apply(weapon, item, definition))
        {
            changed = kindChanged = true;
            done = "knife kind changed for the model";
        }
    }

    // no finish: the model's own materials
    if (!state.bare)
    {
        state.bare = true;

        if (weapon->m_nFallbackPaintKit() > 0 || !SkinApplication::IsDefaultState(weapon, item, SkinApplication::ItemKind::Knife))
        {
            SkinApplication::ApplyDefault(weapon, item, localPawn, SkinApplication::ItemKind::Knife);
            changed = true;
        }
    }

    const char* now = GetCurrentPlayerModelName(weapon);

    if (!SameModelName(now, modelName))
    {
        // ours was on and something put another back: counted - set again and again it restarts the knife (and its HUD entry) every
        // frame, so after a few in a row it is left as it is (the log says which model came back)
        if (!kindChanged && state.puts > 0 && NowMilliseconds() - state.putsSince < 3000 && ++state.puts >= 4)
        {
            state.gaveUp = true;
            static char line[256];
            snprintf(line, sizeof(line), "the game puts %s back on the knife every time - left as it is", now ? now : "another model");
            return line;
        }

        if (state.puts == 0 || NowMilliseconds() - state.putsSince >= 3000)
        {
            state.putsSince = NowMilliseconds();
            state.puts = 1;
        }

        if (!SetAgentModel(reinterpret_cast<C_CSPlayerPawn*>(weapon), modelName))
            return "the game's SetModel was not found";

        changed = true;
        done = done ? done : "model on";
    }

    // first person: the game sets that model from the knife's itself; its animation graph is rebuilt a moment later. The HUD's weapon
    // icon is redrawn only for a new kind (redrawn on every set, the HUD's knife entry flickered)
    if (changed)
    {
        QueueCustomKnifeRebuild(weapon);
        if (kindChanged)
            SkinApplication::ClearHudWeaponIconFor(weapon);
        return done;
    }

    return ProcessCustomKnifeRebuild(weapon, localPawn);
}

const char* SkinChanger::FirstPersonModelName(void* entity)
{
    C_CSPlayerPawn* localPawn = g_ctx ? g_ctx->local_pawn : nullptr;
    C_BaseEntity* hud = entity && localPawn ? SkinApplication::FindHudWeaponFor(static_cast<C_BaseEntity*>(entity), localPawn) : nullptr;
    return hud ? GetCurrentPlayerModelName(hud) : nullptr;
}

bool SkinChanger::SetFirstPersonModel(void* entity, const char* modelName)
{
    C_CSPlayerPawn* localPawn = g_ctx ? g_ctx->local_pawn : nullptr;
    C_BaseEntity* hud = entity && localPawn ? SkinApplication::FindHudWeaponFor(static_cast<C_BaseEntity*>(entity), localPawn) : nullptr;
    return hud && SetAgentModel(reinterpret_cast<C_CSPlayerPawn*>(hud), modelName);
}

void SkinChanger::SetCustomModelActive(bool active)
{
    g_customModelActive.store(active, std::memory_order_release);
    if (!active)
        g_forceAgentUpdate.store(true, std::memory_order_release);
}

bool SkinChanger::IsAgentDefinitionRejected(std::uint16_t definitionIndex)
{
    (void)definitionIndex;
    return false;
}

void SkinChanger::PrecacheAgentModels()
{
    if (!Skins::g_ItemSchema.IsInitialized())
        return;

    for (const ItemDefinitionInfo& item : Skins::g_ItemSchema.GetItems())
    {
        if (item.isAgent && item.hasUsableAgentModel && !item.modelName.empty())
            PrecacheAgentModel(item.modelName);
    }
}

void SkinChanger::ProcessPendingKeychains()
{
    if (g_updateFrames.load(std::memory_order_acquire) > 0 || g_pendingKeychainOperations.empty())
        return;

    for (auto it = g_pendingKeychainOperations.begin(); it != g_pendingKeychainOperations.end();)
    {
        const std::uintptr_t weaponKey = it->first;
        const PendingKeychainOperation pending = it->second;
        C_CSWeaponBase* weapon = GetWeaponFromHandle(pending.weaponHandle);

        if (!weapon || reinterpret_cast<std::uintptr_t>(weapon) != weaponKey)
        {
            it = g_pendingKeychainOperations.erase(it);
            continue;
        }

        C_EconItemView* item = GetWeaponItem(weapon);

        if (!item)
        {
            it = g_pendingKeychainOperations.erase(it);
            continue;
        }

        // Holstered: it waits until you pull the gun out (see IsActiveWeapon).
        if (!IsActiveWeapon(weapon))
        {
            ++it;
            continue;
        }

        const auto currentIt = g_lastAppliedKeychainState.find(weaponKey);
        const bool hadKeychain =
            currentIt != g_lastAppliedKeychainState.end() && currentIt->second.effective;

        bool completed = true;
        int removed = 0;

        if (!pending.desired.effective)
        {
            if (hadKeychain)
            {
                // The item has no charm any more: AddKeyChainEntity takes ours off (and puts back whatever charm the
                // game itself finds on the item — your real one, if the gun has one).
                weapon->AddKeyChainEntity();
                SkinApplication::RebuildHudKeychainAddon(weapon, g_ctx ? g_ctx->local_pawn : nullptr);
            }
        }
        else
        {
            completed = EconItemAttributeManager::SetKeychainId(item, pending.desired.id);

            if (completed)
            {
                // EVERY charm comes off first — ours from before AND the real one CS2 hung on from your inventory item.
                // AddKeyChainEntity alone only swaps the one charm it finds itself, which left the real charm swinging
                // next to ours (the "double charm"). Then ours goes on, and the first-person model rebuilds its copy.
                removed = SkinApplication::RemoveWorldKeychains(weapon);
                weapon->AddKeyChainEntity();
                SkinApplication::RebuildHudKeychainAddon(weapon, g_ctx ? g_ctx->local_pawn : nullptr);
            }
        }

        if (completed)
        {
            g_lastAppliedKeychainState[weaponKey] = pending.desired;

            if (pending.desired.effective && g_charmLog.load(std::memory_order_acquire))
            {
                KeychainUpkeep& upkeep = g_keychainUpkeep[weaponKey];
                upkeep.reportAtMs = NowMilliseconds() + KEYCHAIN_REPORT_DELAY_MS;
                const std::string when = "ours just went on (" + std::to_string(removed) + " taken off first)";
                ReportCharm(when.c_str(), weapon, item, item->m_iItemDefinitionIndex(), pending.desired.id);
            }
        }

        it = g_pendingKeychainOperations.erase(it);
    }
}

void SkinChanger::SetInteractiveEditActive(bool active)
{
    if (active)
    {
        g_interactiveEditHeartbeatMs.store(NowMilliseconds(), std::memory_order_release);
        g_interactiveEditActive.store(true, std::memory_order_release);
        return;
    }

    g_interactiveEditActive.store(false, std::memory_order_release);
}

bool SkinChanger::IsInteractiveEditActive()
{
    if (!g_interactiveEditActive.load(std::memory_order_acquire))
        return false;

    const std::uint64_t heartbeat =
        g_interactiveEditHeartbeatMs.load(std::memory_order_acquire);

    const std::uint64_t now = NowMilliseconds();

    if (heartbeat == 0 || now - heartbeat > INTERACTIVE_EDIT_LEASE_MS)
    {
        g_interactiveEditActive.store(false, std::memory_order_release);
        return false;
    }

    return true;
}

bool SkinChanger::IsUpdatePending()
{
    // Main-menu previews do not have a live weapon update to wait for.
    if (!HasLivePreviewUpdateTarget())
        return false;

    if (g_updateFrames.load(std::memory_order_acquire) > 0)
        return true;

    return NowMilliseconds() <
        g_previewBlockedUntilMs.load(std::memory_order_acquire);
}

void SkinChanger::ForceUpdate()
{
    // Preserve the frame budget while an interactive edit is still active.
    g_updateFrames.store(FORCE_UPDATE_FRAMES, std::memory_order_release);
}

void SkinChanger::Reset()
{
    g_interactiveEditActive.store(false, std::memory_order_release);
    g_interactiveEditHeartbeatMs.store(0, std::memory_order_release);
    g_previewBlockedUntilMs.store(0, std::memory_order_release);

    g_updateFrames.store(FORCE_UPDATE_FRAMES, std::memory_order_release);
    g_lastWeaponHandles.clear();
    g_lastAppliedGunConfigHash.clear();
    g_lastAppliedKeychainState.clear();
    g_pendingKeychainOperations.clear();
    g_keychainUpkeep.clear();
    ResetKnifeDefaultRefresh();
    ResetAgentRuntime();
    g_failedAgentDefinition = 0;
    GloveChanger::Reset();
    MusicKitChanger::Reset();
}

std::vector<std::uint16_t> SkinChanger::GetOwnedWeaponDefinitionIndices()
{
    std::lock_guard lock(g_ownedWeaponsMutex);
    return g_ownedWeapons;
}

void SkinChanger::UpdateLiveInfo(void* pawn)
{
    C_CSPlayerPawn* localPawn = static_cast<C_CSPlayerPawn*>(pawn);
    const bool alive = localPawn && localPawn->m_iHealth() > 0;
    g_localAlive.store(alive, std::memory_order_release);

    std::vector<std::uint16_t> result;

    if (!alive || !I::GameEntity || !I::GameEntity->Instance || !Skins::g_ItemSchema.IsInitialized())
    {
        std::lock_guard lock(g_ownedWeaponsMutex);
        g_ownedWeapons.clear();
        return;
    }

    CCSPlayer_WeaponServices* weaponServices = localPawn->m_pWeaponServices();

    if (!weaponServices)
    {
        std::lock_guard lock(g_ownedWeaponsMutex);
        g_ownedWeapons.clear();
        return;
    }

    const auto appendWeapon = [&](const CBaseHandle& handle)
    {
        C_CSWeaponBase* weapon = GetWeaponFromHandle(handle);

        if (!weapon)
            return;

        C_EconItemView* item = GetWeaponItem(weapon);

        if (!item)
            return;

        const std::uint16_t definitionIndex = item->m_iItemDefinitionIndex();

        if (KnifeModelChanger::IsKnifeDefinition(definitionIndex))
            return;

        const ItemDefinitionInfo* itemInfo = Skins::g_ItemSchema.GetItem(definitionIndex);

        if (!itemInfo || !itemInfo->isWeapon)
            return;

        if (std::find(result.begin(), result.end(), definitionIndex) == result.end())
            result.emplace_back(definitionIndex);
    };

    const CBaseHandle activeWeapon = weaponServices->m_hActiveWeapon();

    if (activeWeapon.valid())
        appendWeapon(activeWeapon);

    auto& weapons = weaponServices->m_hMyWeapons();

    for (int i = 0; i < weapons.count(); ++i)
    {
        const CBaseHandle handle = weapons.element(i);

        if (handle.valid() && handle != activeWeapon)
            appendWeapon(handle);
    }

    std::lock_guard lock(g_ownedWeaponsMutex);
    g_ownedWeapons = std::move(result);
}

void SkinChanger::SetCharmLog(void (*log)(const char* line))
{
    g_charmLog.store(log, std::memory_order_release);
}
