#pragma once

#include "nage64/character_store.hpp"
#include "nage64/inventory.hpp"
#include "nage64/world_types.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace nage64 {

// Exact N-Age 9.0 CharInfo binary layout verified against web-admin/PackedCodec.cs
// and live NAGE_TEST rows (cid=400016):
//   - Item slot size: 60 bytes
//       [0..1]   uint16 LE  item_id
//       [2..5]   uint32 LE  serial
//       [8..9]   uint16 LE  durability
//       [56..57] uint16 LE  count
//       [58..59] uint16 LE  max_durability / max_count
//   - Slot counts:
//       hitem_ (60B)   =  1 slot
//       eitem_ (540B)  =  9 slots
//       iitem_ (1080B) = 18 slots
//       titem_ (720B)  = 12 slots
//   - Buffs (8 active slots):
//       b_skill[8]   : uint8  skill_no
//       b_att[8]     : uint8  skill_type
//       b_effect[8]  : uint8  effect
//       b_value[32]  : float  value (LE)
//       b_spd[32]    : int32  remain_ms (LE)

inline constexpr size_t kLegacyItemSlotBytes   = 60;
inline constexpr size_t kLegacyHandSlots       = 1;
inline constexpr size_t kLegacyEquipSlots      = 9;
inline constexpr size_t kLegacyInventorySlots  = 18;
inline constexpr size_t kLegacyWarehouseSlots  = 12;
inline constexpr size_t kLegacyBuffSlots       = 8;

struct DecodedLegacyItem {
    size_t slot = 0;
    ItemInstance item{};
};

std::vector<DecodedLegacyItem> DecodeLegacyItemArray(std::span<const uint8_t> raw, size_t max_slots);
void EncodeLegacyItemSlot(const ItemInstance& item, std::span<uint8_t> dst_60b) noexcept;
void EncodeLegacyItemContainer(const InventoryContainer& container, std::span<uint8_t> raw_dst, size_t max_slots) noexcept;

// Decodes b_skill/b_att/b_effect/b_value/b_spd into ActiveBuff slots (0..7).
void DecodeLegacyBuffs(const LegacyCharBlobs& blobs, std::array<ActiveBuff, kMaxBuffSlots>& out_buffs) noexcept;
// Encodes ActiveBuff slots (0..7) back into b_skill/b_att/b_effect/b_value/b_spd.
void EncodeLegacyBuffs(const std::array<ActiveBuff, kMaxBuffSlots>& buffs, LegacyCharBlobs& out_blobs) noexcept;

// High-level loaders/savers between CharacterRecord (SQL) and live runtime containers.
struct LegacyDecodeStats {
    size_t hand_items      = 0;
    size_t equip_items     = 0;
    size_t inventory_items = 0;
    size_t warehouse_items = 0;
    size_t active_buffs    = 0;
};

LegacyDecodeStats DecodeCharacterBlobsToRuntime(
    const LegacyCharBlobs& blobs,
    InventoryContainer& out_bag,
    InventoryContainer& out_storage,
    InventoryContainer& out_equip,
    std::optional<ItemInstance>& out_hand,
    std::array<ActiveBuff, kMaxBuffSlots>& out_buffs
);

} // namespace nage64
