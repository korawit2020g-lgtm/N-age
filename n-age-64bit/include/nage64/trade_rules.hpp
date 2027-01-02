#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "nage64/npc_shop.hpp"

namespace nage64 {

// Exact N-Age 9.0 Exchange (P2P Trade) opcodes verified from N-Age-Play.exe
// (FUN_00477220..00477dd0, FUN_00603e70..006040a0, FUN_00607600..00607c90, FUN_0060b330)
// and map_server.exe (FUN_004ad980..004ade80).
inline constexpr uint16_t kOpTradeStartNotify  = 0x276Eu; // S2C: 6B [op u16][peer_id u32]
inline constexpr uint16_t kOpTradeEndNotify    = 0x276Fu; // S2C: 2B [op u16]
inline constexpr uint16_t kOpTradeComplete     = 0x2770u; // S2C: 2B [op u16]
inline constexpr uint16_t kOpTradeStartReq     = 0x2771u; // C2S: 6B [op u16][target_id u32]
inline constexpr uint16_t kOpTradeStartOk      = 0x2772u; // S2C: 2B [op u16]
inline constexpr uint16_t kOpTradeStartRej     = 0x2773u; // S2C: 4B [op u16][reason u16]
inline constexpr uint16_t kOpTradeEndReq       = 0x2774u; // C2S: 2B [op u16]
inline constexpr uint16_t kOpTradeEndOk        = 0x2775u; // S2C: 2B [op u16]
inline constexpr uint16_t kOpTradeEndRej       = 0x2776u; // S2C: 2B [op u16]
inline constexpr uint16_t kOpTradePeerCheckOn  = 0x2777u; // S2C: 2B [op u16]
inline constexpr uint16_t kOpTradePeerCheckOff = 0x2778u; // S2C: 2B [op u16]
inline constexpr uint16_t kOpTradeCheckOnReq   = 0x2779u; // C2S: 2B [op u16]
inline constexpr uint16_t kOpTradeCheckOnOk    = 0x277Au; // S2C: 2B [op u16]
inline constexpr uint16_t kOpTradeCheckOnRej   = 0x277Bu; // S2C: 4B [op u16][reason u16]
inline constexpr uint16_t kOpTradeCheckOffReq  = 0x277Cu; // C2S: 2B [op u16]
inline constexpr uint16_t kOpTradeCheckOffOk   = 0x277Du; // S2C: 2B [op u16]
inline constexpr uint16_t kOpTradeCheckOffRej  = 0x277Eu; // S2C: 4B [op u16][reason u16]
inline constexpr uint16_t kOpTradePeerItem     = 0x277Fu; // S2C: 64B [op u16][item 60B][x u8][y u8]
inline constexpr uint16_t kOpTradeAddItemReq   = 0x2780u; // C2S: 5B [op u16][board_slot u8][x u8][y u8]
inline constexpr uint16_t kOpTradeAddItemOk    = 0x2781u; // S2C: 2B [op u16]
inline constexpr uint16_t kOpTradeAddItemRej   = 0x2782u; // S2C: 4B [op u16][reason u16]
inline constexpr uint16_t kOpTradeAttachOk     = 0x2787u; // C2S: 3B [op u16][dest_bag_slot u8]
inline constexpr uint16_t kOpTradeAttachFail   = 0x2788u; // C2S: 2B [op u16]
inline constexpr uint16_t kOpTradePeerMoney    = 0x2789u; // S2C: 6B [op u16][money u32]
inline constexpr uint16_t kOpTradeSetMoneyReq  = 0x278Au; // C2S: 6B [op u16][money u32]
inline constexpr uint16_t kOpTradeSetMoneyOk   = 0x278Bu; // S2C: 2B [op u16]
inline constexpr uint16_t kOpTradeSetMoneyRej  = 0x278Cu; // S2C: 4B [op u16][reason u16]
inline constexpr uint16_t kOpTradeFlagReq      = 0x294Eu; // C2S: 3B [op u16][flag u8]

inline constexpr size_t   kMaxTradeItems        = 12u;
inline constexpr uint32_t kMaxTradeMoney        = 0x7FFFFFFFu; // fits CharInfo.money INT
inline constexpr float    kTradeRange           = 16.0f;
inline constexpr uint16_t kTradeReasonInvalid   = 1u;
inline constexpr uint16_t kTradeReasonBusy      = 2u;
inline constexpr uint16_t kTradeReasonRefused   = 3u;
inline constexpr uint16_t kTradeReasonNoMoney   = 4u;
inline constexpr uint16_t kTradeReasonOverflow  = 5u;
inline constexpr uint16_t kTradeReasonBagFull   = 6u;
inline constexpr uint16_t kTradeReasonNoItem    = 7u;
inline constexpr uint16_t kTradeReasonTooFar    = 8u;

struct TradeNotice {
    uint32_t to_char_id = 0;
    std::vector<uint8_t> packet;
};

struct TradeOutcome {
    std::vector<TradeNotice> notices;
    uint32_t save_a = 0; // non-zero when char A's inventory changed and must be saved
    uint32_t save_b = 0; // non-zero when char B's inventory changed and must be saved
    bool completed = false;
};

bool IsTradeOpcode(std::span<const uint8_t> packet) noexcept;

// In-memory P2P trade session table (guarded by caller's mutex).
class TradeTable {
public:
    bool InTrade(uint32_t char_id) const noexcept;
    uint32_t PeerOf(uint32_t char_id) const noexcept;
    void SetAllowTrade(uint32_t char_id, bool allow) noexcept;
    bool AllowsTrade(uint32_t char_id) const noexcept;

    TradeOutcome Start(uint32_t from_id, uint32_t target_id, bool target_online, bool in_range);
    TradeOutcome Cancel(uint32_t char_id, PlayerInventory* self_inv, PlayerInventory* peer_inv);
    TradeOutcome AddItem(uint32_t char_id, PlayerInventory& self_inv, uint8_t board_slot, uint8_t x, uint8_t y);
    TradeOutcome AttachAck(uint32_t char_id, bool ok, uint8_t preferred_bag_slot);
    TradeOutcome SetMoney(uint32_t char_id, const PlayerInventory& self_inv, uint32_t amount);
    TradeOutcome CheckOn(uint32_t char_id, PlayerInventory& self_inv, PlayerInventory& peer_inv);
    TradeOutcome CheckOff(uint32_t char_id);

    // Returns staged items back to both owners if char_id disconnects mid-trade.
    TradeOutcome Disconnect(uint32_t char_id, PlayerInventory* self_inv, PlayerInventory* peer_inv);

private:
    struct OfferItem {
        uint8_t board_slot = 0;
        uint8_t x = 0;
        uint8_t y = 0;
        PlayerInventory::Slot raw{};
        uint8_t preferred_dest = 0xFFu;
    };

    struct Side {
        uint32_t char_id = 0;
        uint32_t money = 0;
        bool ready = false;
        std::vector<OfferItem> items;
    };

    struct Session {
        uint32_t id = 0;
        Side a;
        Side b;
    };

    uint32_t next_id_ = 1u;
    std::unordered_map<uint32_t, Session> sessions_;
    std::unordered_map<uint32_t, uint32_t> by_char_;
    std::unordered_map<uint32_t, bool> allow_flag_;

    static void ReturnItems(const std::vector<OfferItem>& items, PlayerInventory& owner) noexcept;
    static bool CanPlaceItems(const PlayerInventory& target, const std::vector<OfferItem>& items) noexcept;
    static void PlaceItems(PlayerInventory& target, const std::vector<OfferItem>& items) noexcept;
    TradeOutcome FinishCancel(uint32_t session_id, uint32_t caller_id, bool notify_caller,
                              PlayerInventory* caller_inv, PlayerInventory* peer_inv);
};

} // namespace nage64
