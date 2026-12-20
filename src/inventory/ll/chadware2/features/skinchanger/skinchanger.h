#pragma once

#include <cstdint>
#include <vector>

namespace SkinChanger
{
    void Run();
    void RunAgentChanger();
    void ForceUpdate();
    void ForceAgentUpdate();

    // Another player model for one frame, then yours again. On a model change the game rebuilds your first-person
    // gloves and the glove changer puts yours back on: this is what brings them back after selling a defuse kit
    // (GloveChanger does it by itself then; the Misc tab has a button too). Any thread; done in RunAgentChanger.
    void RefreshPlayerModel();

    // The custom player model (visuals tab): the model an entity has now (null when none), setting one (precached, the collision
    // box kept), and while SetCustomModelActive(true) the agent changer leaves your model alone (it puts its agent on again after).
    [[nodiscard]] const char* PlayerModelName(void* entity);
    bool SetPlayerModel(void* entity, const char* modelName);
    void SetCustomModelActive(bool active);

    // A custom knife model (visuals/weapon_models.cpp), game thread, every frame a knife is in your hand. The knife is turned into the
    // kind the model is made for (`definition` 500...526: the animations fit the model's skeleton; 0 = it stays what it is), its
    // finish comes off, then the model goes on it (the first-person model follows it), whose animation is rebuilt a moment later; the knife
    // changer leaves that knife alone meanwhile. `modelName` null or "": none (taken off: the knife as it was, then the changer's knife
    // and finish again). Returns what happened this frame for the log (null: nothing).
    const char* CustomKnife(void* weapon, std::uint16_t definition, const char* modelName);
    // A weapon's first-person model: its model's name (null when it has none) / setting one. Game thread.
    [[nodiscard]] const char* FirstPersonModelName(void* weapon);
    bool SetFirstPersonModel(void* weapon, const char* modelName);
    bool IsAgentDefinitionRejected(std::uint16_t definitionIndex);
    void PrecacheAgentModels();
    void Reset();

    // Hold live application until the current continuous UI edit is committed.
    void SetInteractiveEditActive(bool active);
    [[nodiscard]] bool IsInteractiveEditActive();
    [[nodiscard]] bool IsUpdatePending();
    void ProcessPendingKeychains();

    // Game thread, every FRAME_NET_UPDATE_END (pawn may be null): records what the menu may ask about the local
    // player — alive or not, which guns it holds — so the render thread never walks game entities itself.
    void UpdateLiveInfo(void* localPawn);

    // Guns you're holding right now (active one first), as recorded by UpdateLiveInfo. Any thread.
    [[nodiscard]] std::vector<std::uint16_t> GetOwnedWeaponDefinitionIndices();

    // Optional: where charm reports go (one line each: what charms hang on a gun when it's first seen, after ours goes
    // on, 3 s later, and when one has to be put back). Set once at startup; null (the default) = no reports.
    void SetCharmLog(void (*log)(const char* line));
}
