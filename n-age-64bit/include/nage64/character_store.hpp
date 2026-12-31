#pragma once

#include "nage64/world_types.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace nage64 {

// Exact raw binary column sizes verified from NAGE.dbo.CharInfo (Tables-and-Columns.csv).
// Preserved losslessly until each legacy binary codec is reversed and verified against live data.
struct LegacyCharBlobs {
    std::array<uint8_t, 8>    b_skill{};
    std::array<uint8_t, 8>    b_att{};
    std::array<uint8_t, 8>    b_effect{};
    std::array<uint8_t, 32>   b_value{};
    std::array<uint8_t, 32>   b_spd{};
    std::array<uint8_t, 16>   skey{};
    std::array<uint8_t, 52>   cskill{};
    std::array<uint8_t, 32>   pskill{};
    std::array<uint8_t, 36>   rstr_abil{};
    std::array<uint8_t, 96>   item_effect{};
    std::array<uint8_t, 16>   qitem{};
    std::array<uint8_t, 60>   hitem{};
    std::array<uint8_t, 540>  eitem{};
    std::array<uint8_t, 1080> iitem{};
    std::array<uint8_t, 720>  titem{};
    std::array<uint8_t, 1000> quest{};
    std::array<uint8_t, 620>  quest_in{};

    [[nodiscard]] size_t TotalBytes() const noexcept {
        return b_skill.size() + b_att.size() + b_effect.size() + b_value.size() + b_spd.size() +
               skey.size() + cskill.size() + pskill.size() + rstr_abil.size() + item_effect.size() +
               qitem.size() + hitem.size() + eitem.size() + iitem.size() + titem.size() +
               quest.size() + quest_in.size();
    }
};

// Mirrors verified scalar + raw binary columns of NAGE.dbo.CharInfo.
// Internal money/bank_money/exp are 64-bit; ClampLegacyMoney() clamps cleanly when writing back to legacy int columns.
struct CharacterRecord {
    uint32_t    char_id     = 0;  // charPropID (PK)
    std::string char_name;        // charName char(16)
    uint8_t     char_no     = 0;  // charNo tinyint
    uint16_t    level       = 1;  // Lv smallint
    uint64_t    exp         = 0;  // Exp bigint
    int32_t     hp          = 0;  // HP int
    int32_t     sp          = 0;  // SP int
    int32_t     stm         = 0;  // STM int
    int32_t     str         = 0;  // Str int
    int32_t     dex         = 0;  // Dex int
    int32_t     esp         = 0;  // Esp int
    int32_t     spt         = 0;  // Spt int
    int32_t     intel       = 0;  // [Int] int
    int32_t     lv_point    = 0;  // lvpoint int
    uint8_t     sk_point    = 0;  // skpoint tinyint
    uint64_t    money       = 0;  // money int (clamped on legacy save; full u64 in CharSnapshotV1)
    uint64_t    bank_money  = 0;  // bankmoney int (clamped on legacy save; full u64 in CharSnapshotV1)
    uint8_t     cmap        = 1;  // cmap tinyint
    int16_t     x           = 0;  // x smallint
    int16_t     y           = 0;  // y smallint
    int16_t     z           = 0;  // z smallint
    uint8_t     layer       = 0;  // layer tinyint
    uint8_t     crime       = 0;  // crime tinyint
    int32_t     cr_pnt      = 0;  // cr_pnt int
    int32_t     gplaytime   = 0;  // gplaytime int
    bool        has_blobs   = false;
    LegacyCharBlobs blobs{};
};

// Versioned 64-bit extension snapshot (inspired by versioned struct design in D:\Juver2010\Source).
// Binary format: [magic "NG64" 4B][version u16][flags u16][payload_len u32][payload...][crc32 u32].
// Stores full 64-bit economy, +0..+10+ items across bag/equip/storage/qinv, and all active buffs.
inline constexpr uint32_t kCharSnapshotMagic   = 0x3436474Eu; // "NG64" LE
inline constexpr uint16_t kCharSnapshotVersion = 1;

struct CharSnapshotV1 {
    uint32_t char_id      = 0;
    uint64_t timestamp_ms = 0;
    uint16_t level        = 1;
    uint8_t  char_class   = 0;
    uint64_t exp          = 0;
    uint64_t money        = 0;
    uint64_t bank_money   = 0;
    int32_t  hp           = 0;
    int32_t  max_hp       = 0;
    int32_t  sp           = 0;
    int32_t  max_sp       = 0;
    uint32_t map_id       = 1;
    Vec3Pos  pos{};
    std::array<ActiveBuff, kMaxBuffSlots> buffs{};
    std::vector<ItemInstance> bag;
    std::vector<ItemInstance> equip;
    std::vector<ItemInstance> storage;
    std::vector<ItemInstance> qinv;
};

int32_t ClampLegacyMoney(uint64_t value) noexcept;
int16_t ClampLegacyCoord(float value) noexcept;
uint32_t ComputeCrc32(std::span<const uint8_t> data) noexcept;

void ApplyRecordToPlayer(const CharacterRecord& rec, PlayerEntity& out_player);
void UpdateRecordFromPlayer(const PlayerEntity& player, CharacterRecord& out_rec);

std::vector<uint8_t> SerializeCharSnapshot(const CharSnapshotV1& snap);
bool DeserializeCharSnapshot(std::span<const uint8_t> bytes, CharSnapshotV1& out_snap, std::string& out_error);

bool SaveCharSnapshotFile(const std::string& path, const CharSnapshotV1& snap, std::string& out_error);
bool LoadCharSnapshotFile(const std::string& path, CharSnapshotV1& out_snap, std::string& out_error);

} // namespace nage64
