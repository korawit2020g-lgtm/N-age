#pragma once

#include "nage64/character_store.hpp"
#include "nage64/world_types.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nage64 {

inline constexpr uint16_t kOpMapRegister0BD1  = 0x0BD1u;
inline constexpr uint16_t kOpEnterWorldReady  = 0x0BE0u;
inline constexpr uint16_t kOpEnterWorldSnapV1 = 0xFE20u; // Native verified enter-world snapshot
inline constexpr uint32_t kEnterWorldMagic    = 0x3157454Eu; // "NEW1" LE

struct CharSummary44 {
    uint32_t char_id = 0;
    std::array<uint8_t, 44> raw{}; // Exact 0x2C slot layout carried inside 0x2712
};

struct EnterWorldBuffSummary {
    uint8_t skill_no = 0;
    uint8_t skill_type = 0;
    uint8_t effect = 0;
    float value = 0.0f;
    int32_t remain_ms = 0;
};

struct EnterWorldSnapshot {
    bool from_database = false;
    uint32_t char_id = 0;
    std::string char_name;
    uint8_t char_no = 0;
    uint16_t level = 1;
    uint8_t map_id = 30;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    int32_t hp = 0;
    int32_t sp = 0;
    int32_t stm = 0;
    uint64_t exp = 0;
    uint64_t money = 0;
    uint64_t bank_money = 0;
    int32_t stat_str = 0;
    int32_t stat_dex = 0;
    int32_t stat_esp = 0;
    int32_t stat_spt = 0;
    int32_t stat_int = 0;
    uint8_t hand_count = 0;
    uint8_t equip_count = 0;
    uint8_t bag_count = 0;
    uint8_t warehouse_count = 0;
    std::array<EnterWorldBuffSummary, kMaxBuffSlots> buffs{};
};

// Hard safety guard: only allows read-only ODBC queries against isolated NAGE_TEST.
bool IsSafeNageTestConnStr(std::string_view conn_str) noexcept;

CharSummary44 BuildCharSummary44(const CharacterRecord& rec) noexcept;
CharSummary44 BuildCharSummary44Synthetic(
    uint32_t char_id,
    std::string_view name,
    uint8_t map_id = 30,
    uint16_t level = 300
) noexcept;

// Builds EnterWorldSnapshot from a loaded CharacterRecord (decodes 60B items + 8-slot buffs).
EnterWorldSnapshot BuildEnterWorldSnapshot(const CharacterRecord& rec, bool from_database);

// Builds synthetic fallback snapshot for offline test64 mode (never touches SQL).
EnterWorldSnapshot BuildSyntheticEnterWorldSnapshot(uint32_t char_id);

// Loads real read-only NAGE_TEST.dbo.CharInfo if conn_str is non-empty and targets NAGE_TEST;
// otherwise falls back cleanly to synthetic offline snapshot.
EnterWorldSnapshot LoadEnterWorldSnapshot(const std::string& conn_str, uint32_t char_id);

// Builds the 20B system_server -> map_server 0x0BD1 registration payload:
// [0x0BD1 u16][char_id u32][lv u16][x f32][y f32][z f32]
std::vector<uint8_t> EncodeMapRegister0BD1(const EnterWorldSnapshot& snap);

// Serializes / parses structured enter-world snapshot (0xFE20).
std::vector<uint8_t> EncodeEnterWorldSnapshotPacket(const EnterWorldSnapshot& snap);
bool DecodeEnterWorldSnapshotPacket(std::span<const uint8_t> payload, EnterWorldSnapshot& out);

} // namespace nage64
