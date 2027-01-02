#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "nage64/npc_shop.hpp"

namespace nage64 {

// Exact N-Age 9.0 Item Upgrade opcodes verified from N-Age-Play.exe
// (FUN_0044a210 / FUN_0044a280 / FUN_0044a740 / FUN_0060b840) and map_server.exe (FUN_004b40d0..004b41d0).
inline constexpr uint16_t kOpUpgradeReq    = 0x29B2u; // C2S: 8B [op u16][npc_id u32][target_slot u8][stone_slot u8]
inline constexpr uint16_t kOpUpgradeOk     = 0x29B3u; // S2C: 68B [op u16][result u8 (0=up,1=same)][slot u8][item 60B][money u32]
inline constexpr uint16_t kOpUpgradeRej    = 0x29B4u; // S2C: 8B [op u16][reason u16][money u32]
inline constexpr uint16_t kOpUpgradeNotice = 0x29B5u; // S2C: 5+N [op u16][item_id u16][name_len u8][name N]

inline constexpr uint16_t kUpgradeErrBadSlot = 1u;
inline constexpr uint16_t kUpgradeErrBadItem = 2u;
inline constexpr uint16_t kUpgradeErrBadGem  = 3u;
inline constexpr uint16_t kUpgradeErrMaxLv   = 4u;
inline constexpr uint16_t kUpgradeErrNoMoney = 5u;
inline constexpr uint16_t kUpgradeErrBroken  = 11u; // 0x0B verified in FUN_0044a280

struct LegacyUpgradeProb {
    uint16_t cur_level = 0;
    int32_t rating = 100;
    int32_t up_min = 0, up_max = 0;
    int32_t same_min = 0, same_max = 0;
    int32_t lost_min = 0, lost_max = 0;
    uint32_t cost = 0;
};

struct UpgradeStep {
    uint16_t next_item_id = 0;
    uint16_t cur_level = 0;
};

class UpgradeTable {
public:
    bool ParseProbs(std::string_view tsv, std::string& error);
    bool ParseChains(std::string_view tsv, std::string& error);
    bool ParseStones(std::string_view tsv, std::string& error);

    const LegacyUpgradeProb* FindProb(uint16_t cur_level) const noexcept;
    const UpgradeStep* FindStep(uint16_t item_id) const noexcept;
    uint8_t StoneType(uint16_t item_id) const noexcept; // 0=not a stone, 2=low(+0..+2), 3=high(+3..+9)

    size_t prob_count() const noexcept { return probs_.size(); }
    size_t chain_count() const noexcept { return chains_.size(); }
    size_t stone_count() const noexcept { return stones_.size(); }

private:
    std::unordered_map<uint16_t, LegacyUpgradeProb> probs_;
    std::unordered_map<uint16_t, UpgradeStep> chains_;
    std::unordered_map<uint16_t, uint8_t> stones_;
};

struct UpgradeReply {
    std::vector<uint8_t> packet;
    std::vector<uint8_t> broadcast; // non-empty for +7..+10 success (0x29B5)
    bool changed = false;
};

bool IsUpgradeOpcode(std::span<const uint8_t> packet) noexcept;

// Executes one 0x29B2 upgrade attempt using roll in [0, prob.rating].
std::optional<UpgradeReply> HandleUpgradePacket(
    PlayerInventory& inv,
    const UpgradeTable& table,
    std::string_view char_name,
    std::span<const uint8_t> packet,
    uint32_t roll_seed
);

} // namespace nage64
