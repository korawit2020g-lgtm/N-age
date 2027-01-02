#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "nage64/legacy_char_codec.hpp"
#include "nage64/legacy_enter_world.hpp"

namespace nage64 {

// Shop and bag packets. Layouts come from the client's packet builders and handlers.
inline constexpr uint16_t kOpEnterStore       = 0x27DDu; // client -> server, 6B
inline constexpr uint16_t kOpEnterStoreOk     = 0x27DEu; // 11B
inline constexpr uint16_t kOpEnterStoreReject = 0x27DFu; // 4B
inline constexpr uint16_t kOpExitStore        = 0x27E0u; // client -> server, 6B, no answer
inline constexpr uint16_t kOpStoreList        = 0x28EBu; // client -> server, 8B
inline constexpr uint16_t kOpStoreListOk      = 0x28ECu; // 3B + 9 per item, 7 items at most
inline constexpr uint16_t kOpStoreListReject  = 0x28EDu; // 4B, reason 10 = end of the list
inline constexpr uint16_t kOpTalkNpc          = 0x29DDu; // client -> server, 6B
inline constexpr uint16_t kOpTalkNpcOk        = 0x29DEu;
inline constexpr uint16_t kOpBuyItem          = 0x274Du; // client -> server, 11B
inline constexpr uint16_t kOpBuyItemOk        = 0x274Fu; // 10B
inline constexpr uint16_t kOpBuyItemReject    = 0x2750u;
inline constexpr uint16_t kOpSellItem         = 0x274Eu; // client -> server, 15B
inline constexpr uint16_t kOpSellItemOk       = 0x2751u; // 6B
inline constexpr uint16_t kOpSellItemReject   = 0x2752u;
inline constexpr uint16_t kOpUseBagItem       = 0x2722u; // client -> server, 4B
inline constexpr uint16_t kOpAttachBag        = 0x2726u; // hand -> bag, 3B
inline constexpr uint16_t kOpDetachBag        = 0x2727u; // bag -> hand, 3B
inline constexpr uint16_t kOpAttachBody       = 0x2728u; // hand -> equipment, 3B
inline constexpr uint16_t kOpDetachBody       = 0x2729u; // equipment -> hand, 3B
inline constexpr uint16_t kOpSwapHand         = 0x2914u; // client -> server, 4B: place (0 worn, 2 bag), slot
inline constexpr uint16_t kOpSwapHandOk       = 0x2915u;
inline constexpr uint16_t kOpSwapHandReject   = 0x2916u;
inline constexpr uint16_t kOpOpenBItem        = 0x2878u; // client -> server, 112B (unpack box in storage -> bag)
inline constexpr uint16_t kOpOpenBItemOk      = 0x2879u; // 2B
inline constexpr uint16_t kOpOpenBItemReject  = 0x287Au; // 4B
inline constexpr uint16_t kOpBuyFTItm         = 0x287Bu; // client -> server, 10B (buy filled box -> storage)
inline constexpr uint16_t kOpBuyFTItmOk       = 0x287Cu; // 66B
inline constexpr uint16_t kOpBuyFTItmReject   = 0x287Du; // 4B
inline constexpr uint16_t kOpBuyTItm          = 0x287Eu; // client -> server, 10B (buy crate/box -> storage)
inline constexpr uint16_t kOpBuyTItmOk        = 0x287Fu; // 6B
inline constexpr uint16_t kOpBuyTItmReject    = 0x2880u; // 4B
inline constexpr uint16_t kOpSellTItm         = 0x2881u; // client -> server, 10B (sell crate/box from storage)
inline constexpr uint16_t kOpSellTItmOk       = 0x2882u; // 6B
inline constexpr uint16_t kOpSellTItmReject   = 0x2883u; // 4B
// Requests 0x2722..0x272B are refused with op + 10 and accepted with op + 20.
inline constexpr uint16_t kBagRejectOffset    = 10u;
inline constexpr uint16_t kBagAcceptOffset    = 20u;
inline constexpr size_t   kStorePageItems     = 7u;
inline constexpr uint32_t kSellPercent        = 50u;
inline constexpr float    kShopRange          = 12.0f; // the client walks up to 5 first

struct ShopItem {
    uint16_t id = 0;
    uint32_t price = 0;      // must equal the client's item table, which is what the player sees
    uint8_t stack = 1;       // most in one bag slot
    uint8_t body_slot = 0;   // 1..9 when it can be worn, 0 otherwise
    uint16_t durability = 0;
    bool usable = false;     // food and medicine
};

struct Shop {
    std::string npc;   // name in world_spawns.tsv, UTF-8
    uint8_t role = 0;  // the client picks the window from this
    std::vector<ShopItem> items;
};

class ShopTable {
public:
    // Tab separated UTF-8 with a header line: npc role item name price stack slot durability
    // All or nothing, like ParseSpawnTable.
    bool Parse(std::string_view text, std::string& error);
    // Every item of the game, for handling things no shop here sells. Same rules; header:
    // item name price stack slot durability usable
    bool ParseItems(std::string_view text, std::string& error);
    size_t item_count() const noexcept { return catalog_.size(); }
    const std::vector<Shop>& shops() const noexcept { return shops_; }
    const Shop* FindByNpc(std::string_view npc) const noexcept;
    const ShopItem* FindItem(uint16_t id) const noexcept; // in any shop or the item list
    // A shop listed as "name@map" wins over plain "name" on that map.
    const Shop* FindForSpawn(std::string_view npc, uint8_t map_id) const noexcept;
private:
    std::vector<Shop> shops_;
    std::unordered_map<uint16_t, ShopItem> items_;
    std::unordered_map<uint16_t, ShopItem> catalog_;
};

// What one player wears and carries, as raw 60-byte slots so unknown fields survive.
struct PlayerInventory {
    using Slot = std::array<uint8_t, kLegacyItemSlotBytes>;
    std::array<Slot, 9> equipment{};
    std::array<Slot, 18> bag{};
    std::array<Slot, 12> storage{}; // CharInfo.titem_ (warehouse)
    Slot hand{};              // on the mouse cursor
    uint8_t hand_from = 0;    // equipment slot (1..9) the hand item was taken from
    uint32_t money = 0;
    uint32_t bank_money = 0;  // CharInfo.bankmoney
    bool operator==(const PlayerInventory&) const = default;

    static PlayerInventory From(const EnterWorldSnapshot& snap);
    // Puts the hand item back first when there is room, because a fresh login shows an empty cursor.
    void ApplyTo(EnterWorldSnapshot& snap);

private:
    void ApplyFull(EnterWorldSnapshot& snap) const;
};

struct BagReply {
    std::vector<uint8_t> packet;    // empty = nothing to send
    bool equipment_changed = false;
};

// Handles one client packet. nullopt = not a shop or bag packet.
// shop_near: the shop of an NPC close enough to trade with, or nullptr.
std::optional<BagReply> HandleShopPacket(PlayerInventory& inv, const ShopTable& table,
                                         const std::function<const Shop*(uint32_t npc_id)>& shop_near,
                                         uint32_t& next_serial, std::span<const uint8_t> packet);

} // namespace nage64
