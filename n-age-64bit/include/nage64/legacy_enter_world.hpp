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

inline constexpr uint16_t kOpMapRegister0BD1    = 0x0BD1u;
inline constexpr uint16_t kOpEnterWorldReady    = 0x0BE0u;
inline constexpr uint16_t kOpLegacyEnterWorld   = 0x0C32u; // Exact N-Age 9.0 S2C enter-world packet (0x0AC8 = 2760B)
// map_server.exe fills 0x0000..0x0AAF, but N-Age-Play.exe (VA 0x00576EBF..0x00576F5B) also reads
// 0x0AB0..0x0AC7. Send those bytes as zeros so the client never reads stale receive-buffer data.
inline constexpr size_t   kLegacyEnterWorldSize = 0x0AC8u;
inline constexpr size_t   kLegacyEnterWorldServerBytes = 0x0AB0u;
// S2C on the LOGIN connection: [0x271A u16][map_number u8, 1-based]. The client stores map_number - 1
// (VA 0x00552649), loads that map, and only then sends 0x0BBC. Without it g_World has no map file name
// and the 0x0C32 handler crashes in strlen(NULL) at VA 0x00629460.
inline constexpr uint16_t kOpLegacySelCharMap   = 0x271Au;
inline constexpr uint8_t  kLegacyMapCount       = 31u; // names in the client table at VA 0x00A6929C
inline constexpr uint8_t  kLegacyMapBorbon      = 1u;
inline constexpr uint16_t kOpEnterWorldSnapV1   = 0xFE20u; // Native verified enter-world snapshot
inline constexpr uint32_t kEnterWorldMagic      = 0x3157454Eu; // "NEW1" LE

// Exact 0x2D (45-byte) slot layout verified directly from N-Age-Play.exe VA 0x0055212E..0x00552495:
//   [+0x00] u8  base_map
//   [+0x01] u8  char_no (body model)
//   [+0x02] u8  head
//   [+0x03] u8  chest
//   [+0x04] u8  leg
//   [+0x05] u8  foot
//   [+0x06] u8  slot_index (1-based: 1..5! client computes slot = byte - 1)
//   [+0x07] u16 * 9 worn item ids
//   [+0x19] u16 level (LE)
//   [+0x1B] u8  trade level
//   [+0x1C] u8  name_len (<= 16)
//   [+0x1D] char[16] char_name
struct CharSummary45 {
    uint32_t char_id = 0;
    std::array<uint8_t, 45> raw{};
    uint8_t map_number = kLegacyMapBorbon; // 1-based CharInfo.cmap; not part of the 45 wire bytes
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
    std::string char_name;             // client bytes (cp874)
    uint8_t char_no = 0;
    uint16_t level = 1;
    uint8_t map_id = kLegacyMapBorbon; // 1-based CharInfo.cmap
    uint8_t direction = 0;             // 0..31 (0 = +z, 8 = +x)
    // head, chest, leg, foot. Defaults are the values in a live 0x0C32 of a new character.
    std::array<uint8_t, 4> appearance{0x10, 0x20, 0x20, 0x20};
    float x = 0.0f; // world units; CharInfo stores them times 20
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
    std::array<uint8_t, 9 * 60> equipment{}; // CharInfo.eitem_ as stored; the client reads it unchanged
    std::array<uint8_t, 18 * 60> bag{};
    std::array<uint8_t, 60> hand{};          // CharInfo.hitem_, on the mouse cursor
    std::array<uint8_t, 12 * 60> storage{};  // CharInfo.titem_

    // Sent to the client as stored; the server does not use them yet.
    uint8_t base_map = 1;
    uint8_t base_skill = 0;
    uint8_t ec_level = 1; // trade level
    uint32_t ec_exp = 0;
    uint8_t free_level = 0;
    uint8_t license = 0;
    uint32_t trade_str = 0;
    uint8_t omap = 0, otype = 0;
    uint8_t pk = 0;
    uint8_t hero = 0;
    uint8_t layer = 0;
    uint16_t struct_id = 0;
    uint16_t lv_points = 0;
    uint16_t sk_points = 0;
    uint8_t mission_gage = 0;
    std::array<uint8_t, 5> flags{}; // chat, exchange, hide, private, friend
    std::array<int32_t, 13> skill_exp{}; // CharInfo.cskill; 1,000,000 per level
    std::array<uint8_t, 29> passive_skills{};
    std::array<uint8_t, 10> skill_keys{};
    std::array<uint8_t, 16> quick_items{};
    std::array<uint8_t, 9> restricted{};
    std::array<uint8_t, 96> item_effect{};
};

// The client refuses to attack with nothing in this equipment slot.
inline constexpr size_t kLegacyWeaponSlot = 2;
uint16_t EquippedWeaponId(const EnterWorldSnapshot& snap) noexcept;
uint16_t EquippedWeaponDurability(const EnterWorldSnapshot& snap) noexcept;

// Hard safety guard: only allows read-only ODBC queries against isolated NAGE_TEST.
bool IsSafeNageTestConnStr(std::string_view conn_str) noexcept;

CharSummary45 BuildCharSummary45(const CharacterRecord& rec, uint8_t slot_1based = 1) noexcept;
CharSummary45 BuildCharSummary45Synthetic(
    uint32_t char_id,
    std::string_view name,
    uint8_t map_id = 30,
    uint16_t level = 300,
    uint8_t slot_1based = 1
) noexcept;

// 3B 0x271A. Returns an empty vector when the client has no map with that number.
std::vector<uint8_t> EncodeSelCharMap271A(uint8_t map_number);

// Builds EnterWorldSnapshot from a loaded CharacterRecord (decodes 60B items + 8-slot buffs).
EnterWorldSnapshot BuildEnterWorldSnapshot(const CharacterRecord& rec, bool from_database);

// Builds synthetic fallback snapshot for offline test64 mode (never touches SQL).
EnterWorldSnapshot BuildSyntheticEnterWorldSnapshot(uint32_t char_id);

// Builds the 20B system_server -> map_server 0x0BD1 registration payload:
// [0x0BD1 u16][char_id u32][lv u16][x f32][y f32][z f32]
std::vector<uint8_t> EncodeMapRegister0BD1(const EnterWorldSnapshot& snap);

// Serializes / parses structured enter-world snapshot (0xFE20).
std::vector<uint8_t> EncodeEnterWorldSnapshotPacket(const EnterWorldSnapshot& snap);
bool DecodeEnterWorldSnapshotPacket(std::span<const uint8_t> payload, EnterWorldSnapshot& out);

// Builds exact N-Age 9.0 S2C 0x0C32 (2760B / 0x0AC8) enter-world packet verified from
// map_server.exe (functions-0012.c:10471..10566) and N-Age-Play.exe (VA 0x00574408..0x0057464C).
// Sets client g_GameState = 0x101D (spawn character). The map itself must already be loaded via 0x271A.
std::vector<uint8_t> EncodeLegacyEnterWorld0C32(const EnterWorldSnapshot& snap);

} // namespace nage64
