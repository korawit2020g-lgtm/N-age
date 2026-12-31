#pragma once

#include "nage64/opcodes.hpp"
#include "nage64/world_types.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace nage64 {

struct BuffDurationConfig {
    std::array<int32_t, 11> plus_sec = {
        3000, 4000, 5000, 6000, 7000, 8000, 9000, 10000, 11000, 12000, 13000
    };
    int32_t web_gun_sec = 20000;
};

// Verified rules ported directly from live server-ext/nage_buff.cpp.
int32_t GunUpgradeLevelForItemId(uint32_t item_id) noexcept;
int32_t GunBuffDurationSeconds(uint32_t item_id, const BuffDurationConfig& cfg) noexcept;
bool IsHelpfulGunEffect(uint16_t effect_no) noexcept;

// Manages active buffs per character, ticks remaining durations, builds exact
// 26-byte 0x2898 sync packets, and serializes snapshots for cross-map transfer
// (replaces the 32-bit shared-memory hook!).
class BuffManager {
public:
    explicit BuffManager(BuffDurationConfig cfg = {}) noexcept : cfg_(cfg) {}

    // Applies/refreshes buff slot. When skill_type==7 and effect is helpful gun buff,
    // computes duration from caster's best equipped gun if one is provided.
    bool ApplyBuff(
        std::array<ActiveBuff, kMaxBuffSlots>& slots,
        const ActiveBuff& incoming,
        const std::vector<ItemInstance>& caster_equipment
    ) const noexcept;

    // Advances all buff timers by delta_ms; clears expired slots and returns expired effects.
    std::vector<uint8_t> Tick(std::array<ActiveBuff, kMaxBuffSlots>& slots, int32_t delta_ms) const;

    // Encodes an active buff slot into exact 26-byte N-Age 9.0 opcode 0x2898 packet.
    static wire::BuffPacketWire BuildBuffPacket(
        const ActiveBuff& buff,
        uint32_t target_id,
        uint16_t tile_x,
        uint16_t tile_z
    ) noexcept;

    // Serializes/deserializes all 10 buff slots for seamless cross-map transfer (21-byte wire layout).
    static std::vector<uint8_t> SerializeSnapshot(const std::array<ActiveBuff, kMaxBuffSlots>& slots);
    static bool DeserializeSnapshot(const std::vector<uint8_t>& blob, std::array<ActiveBuff, kMaxBuffSlots>& out_slots);

private:
    BuffDurationConfig cfg_;
};

} // namespace nage64
