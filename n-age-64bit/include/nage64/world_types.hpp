#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace nage64 {

// 64-bit internal game models — freed from 32-bit pointer limits, 18,710 item ceiling,
// and hardcoded +7 upgrade caps. Wire adapters serialize down to N-Age 9.0 packets.

inline constexpr uint32_t kMobIdBase       = 0x77359400u; // IDs above this are monsters/NPCs
inline constexpr size_t   kMaxBuffSlots    = 10;          // Wire protocol supports 10 visible slots

struct ItemInstance {
    uint64_t serial        = 0;
    uint32_t item_id       = 0;
    uint32_t count         = 1;
    uint16_t upgrade_level = 0; // Supports +0..+10 and beyond without rebuilding
    uint32_t durability    = 0;
    uint32_t max_durability = 0;
    uint32_t options       = 0;
};

struct ActiveBuff {
    uint32_t caster_id    = 0;
    uint8_t  skill_no     = 0;
    uint8_t  skill_type   = 0;
    uint8_t  effect       = 0;
    uint8_t  level        = 0;
    float    value        = 0.0f;
    int32_t  remain_ms    = 0;
    int32_t  last_sync_ms = 0;
};

struct Vec3Pos {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct PlayerEntity {
    uint32_t    char_id    = 0;
    uint64_t    session_id = 0;
    std::string name;
    uint16_t    level      = 1;
    uint8_t     char_class = 0;
    uint64_t    exp        = 0;
    uint64_t    money      = 0; // Internal 64-bit avoids 32-bit signed overflow bugs
    int32_t     hp         = 0;
    int32_t     max_hp     = 0;
    int32_t     sp         = 0;
    int32_t     max_sp     = 0;
    Vec3Pos     pos;
    uint32_t    map_id     = 1;
    std::array<ActiveBuff, kMaxBuffSlots> buffs{};
    std::vector<ItemInstance> inventory;
    std::vector<ItemInstance> equipment;
};

} // namespace nage64
