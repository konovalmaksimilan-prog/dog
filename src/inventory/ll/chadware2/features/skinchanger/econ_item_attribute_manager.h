#pragma once

#include <array>
#include <cstddef>

class C_EconItemView;

namespace EconItemAttributeManager
{
    constexpr std::size_t STICKER_SLOT_COUNT = 6;   // "sticker slot 0-5" (CS2 guns have up to 6 positions)

    struct StickerData
    {
        bool enabled = false;
        int kit = 0;

        float wear = 0.0f;
        float scale = 1.0f;
        float rotation = 0.0f;

        float offsetX = 0.0f;
        float offsetY = 0.0f;

        int schema = -1;            // the gun's sticker position it's drawn relative to; -1: SetStickerSchemaFromSlot decides
    };

    struct KeychainData
    {
        bool enabled = false;
        int id = 0;
        int seed = 0;

        float offsetX = 0.0f;
        float offsetY = 0.0f;
        float offsetZ = 0.0f;
    };

    using StickerArray = std::array<StickerData, STICKER_SLOT_COUNT>;

    void Create(C_EconItemView* item, int paintKit, float wear, int seed, int statTrak = -1, int statTrakScoreType = 0, const StickerArray* stickers = nullptr, const KeychainData* keychain = nullptr);
    void Remove(C_EconItemView* item);

    // The server's copy of your REAL item's attributes (m_NetworkedDynamicAttributes) fills in whatever our list leaves out: its
    // stickers, StatTrak and name tag showed on a skin of ours that has none. These take them out of it (charms stay: the charm code
    // reads the real one there); Has says whether any are in it (the server sends them again on a full update).
    bool StripNetworkedCosmetics(C_EconItemView* item);
    [[nodiscard]] bool HasNetworkedCosmetics(C_EconItemView* item);

    // Replaces only sticker-related attributes on an existing item while preserving
    // paint, StatTrak, keychain and any other attributes already populated by the game.
    bool SyncStickers(C_EconItemView* item, const StickerArray& stickers);

    // Updates the existing raw keychain-ID attribute without reallocating the list.
    bool SetKeychainId(C_EconItemView* item, int id);

    // Charm id the item carries in its attribute lists (0 = none). `includeMainList` = also look at m_AttributeList,
    // which only holds the real inventory values until the skin changer rewrites it; m_NetworkedDynamicAttributes is
    // never touched by us.
    int GetKeychainId(C_EconItemView* item, bool includeMainList);

    // "sticker slot N schema" is the slot whose POSITION a sticker is drawn at (its offsets are relative to it; the game
    // reads it as the sticker's slot when it's there). Off (the default, Chadware): 0, which the click-to-place
    // calibration was learned against. On (Lootline): the sticker's own slot, like CS2's sticker popup places it.
    void SetStickerSchemaFromSlot(bool fromSlot);
}
