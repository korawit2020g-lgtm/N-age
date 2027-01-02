#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "nage64/npc_shop.hpp"

namespace nage64 {

// Exact N-Age 9.0 Personal Shop (Street Stall / Private Store) opcodes verified from
// N-Age-Play.exe (FUN_00404c90..00406370, FUN_006097a0..00609a40, FUN_0060c140..0060c330)
// and map_server.exe (FUN_0042e870..0042f3a0, FUN_004b6620..004b6940).
inline constexpr uint16_t kOpPersonalShopBanner       = 0x2A7Cu; // S2C area: 7+len (max 47B)
inline constexpr uint16_t kOpPersonalShopOpenReq      = 0x2A7Du; // C2S: 104B
inline constexpr uint16_t kOpPersonalShopOpenOk       = 0x2A7Eu; // S2C: 2B
inline constexpr uint16_t kOpPersonalShopOpenRej      = 0x2A7Fu; // S2C: 4B
inline constexpr uint16_t kOpPersonalShopEndArea      = 0x2A80u; // S2C area: 6B
inline constexpr uint16_t kOpPersonalShopCloseReq     = 0x2A81u; // C2S: 2B
inline constexpr uint16_t kOpPersonalShopCloseOk      = 0x2A82u; // S2C: 2B
inline constexpr uint16_t kOpPersonalShopCloseRej     = 0x2A83u; // S2C: 4B
inline constexpr uint16_t kOpPersonalShopListReq      = 0x2A84u; // C2S: 6B
inline constexpr uint16_t kOpPersonalShopListOk       = 0x2A85u; // S2C: 653B (0x28D)
inline constexpr uint16_t kOpPersonalShopListRej      = 0x2A86u; // S2C: 4B
inline constexpr uint16_t kOpPersonalShopUnviewReq    = 0x2A87u; // C2S: 6B
inline constexpr uint16_t kOpPersonalShopUnviewOk     = 0x2A88u; // S2C: 2B
inline constexpr uint16_t kOpPersonalShopUnviewRej    = 0x2A89u; // S2C: 4B
inline constexpr uint16_t kOpPersonalShopBuyReq       = 0x2A8Au; // C2S: 9B
inline constexpr uint16_t kOpPersonalShopBuyOk        = 0x2A8Bu; // S2C: 68B (0x44)
inline constexpr uint16_t kOpPersonalShopBuyRej       = 0x2A8Cu; // S2C: 4B
inline constexpr uint16_t kOpPersonalShopSoldNotify   = 0x2A8Du; // S2C: 15B (0x0F)
inline constexpr uint16_t kOpPersonalShopSetupOpenReq = 0x2A8Eu; // C2S: 2B
inline constexpr uint16_t kOpPersonalShopSetupOpenOk  = 0x2A8Fu; // S2C: 2B
inline constexpr uint16_t kOpPersonalShopSetupOpenRej = 0x2A90u; // S2C: 4B
inline constexpr uint16_t kOpPersonalShopSetupEndReq  = 0x2A91u; // C2S: 2B
inline constexpr uint16_t kOpPersonalShopSetupEndOk   = 0x2A92u; // S2C: 2B
inline constexpr uint16_t kOpPersonalShopSetupEndRej  = 0x2A93u; // S2C: 4B

inline constexpr size_t   kMaxPersonalShopTitle       = 40u;
inline constexpr size_t   kMaxPersonalShopItems       = 10u;
inline constexpr size_t   kMaxPersonalShopViewers     = 20u;
inline constexpr float    kPersonalShopRange          = 16.0f;
inline constexpr uint32_t kMaxPersonalShopMoney       = 2'000'000'000u;
inline constexpr uint8_t  kPersonalShopContainerBag   = 2u;
inline constexpr uint8_t  kPersonalShopContainerTItm  = 3u;
inline constexpr size_t   kPersonalShopListSize       = 653u; // 3 + 10 * 65

inline constexpr uint16_t kPShopReasonInvalid         = 2u;
inline constexpr uint16_t kPShopReasonBusy            = 3u;
inline constexpr uint16_t kPShopReasonTooFar          = 4u;
inline constexpr uint16_t kPShopReasonFull            = 5u;
inline constexpr uint16_t kPShopReasonNoMoney         = 6u;
inline constexpr uint16_t kPShopReasonOverflow        = 7u;
inline constexpr uint16_t kPShopReasonSoldOut         = 8u;

struct PersonalShopNotice {
    uint32_t to_char_id = 0;
    std::vector<uint8_t> packet;
};

struct PersonalShopOutcome {
    std::vector<PersonalShopNotice> notices;
    std::vector<uint8_t> area_packet; // 0x2A7C (open) or 0x2A80 (close)
    uint8_t area_map = 0;
    uint32_t area_seller_id = 0;
    bool area_is_open = false;
    uint32_t save_buyer = 0;
    uint32_t save_seller = 0;
};

struct PersonalShopItem {
    uint8_t container_type = 0; // 2 = bag, 3 = TItm/storage
    uint8_t src_slot = 0;       // 0..17 for bag, 0..11 for storage
    uint32_t price = 0;
    bool sold = false;
    PlayerInventory::Slot slot_raw{};
};

struct PersonalShopSession {
    uint32_t seller_id = 0;
    uint8_t map_id = 0;
    std::string title;
    std::vector<PersonalShopItem> items;
    std::vector<uint32_t> viewers;
};

bool IsPersonalShopOpcode(std::span<const uint8_t> packet) noexcept;

// In-memory Personal Shop state table (guarded by caller's mutex).
class PersonalShopTable {
public:
    bool InShop(uint32_t char_id) const noexcept;
    bool InSetup(uint32_t char_id) const noexcept;
    uint8_t ShopMap(uint32_t char_id) const noexcept;
    const PersonalShopSession* FindShop(uint32_t seller_id) const noexcept;
    std::vector<uint32_t> ActiveSellersOnMap(uint8_t map_id) const;

    std::vector<uint8_t> EncodeBanner(uint32_t seller_id) const;
    static std::vector<uint8_t> EncodeEndArea(uint32_t seller_id);

    PersonalShopOutcome SetupOpen(uint32_t char_id, bool in_trade, bool alive);
    PersonalShopOutcome SetupClose(uint32_t char_id);

    PersonalShopOutcome Open(uint32_t seller_id, uint8_t map_id, const PlayerInventory& seller_inv,
                             bool in_trade, bool alive, std::span<const uint8_t> packet);
    PersonalShopOutcome Close(uint32_t seller_id);

    PersonalShopOutcome Inspect(uint32_t viewer_id, uint32_t seller_id, bool same_map, bool in_range);
    PersonalShopOutcome CloseInspect(uint32_t viewer_id, uint32_t seller_id);
    void RemoveViewerFromShop(uint32_t viewer_id, uint32_t seller_id);

    PersonalShopOutcome Buy(uint32_t buyer_id, uint32_t seller_id, uint8_t shop_slot,
                            uint8_t container_type, uint8_t dest_slot, bool same_map, bool in_range,
                            PlayerInventory& buyer_inv, PlayerInventory& seller_inv,
                            uint32_t& next_serial, const ShopTable* shop_table = nullptr);

    // Cleanly closes any active shop/setup/viewer state on disconnect, takeover, death, or map travel.
    PersonalShopOutcome ForceClose(uint32_t char_id, bool notify_seller_close_ok = false);

private:
    std::unordered_map<uint32_t, PersonalShopSession> shops_;
    std::unordered_set<uint32_t> in_setup_;

    static std::vector<uint8_t> BuildInspectPacket(const PersonalShopSession& s);
};

} // namespace nage64
