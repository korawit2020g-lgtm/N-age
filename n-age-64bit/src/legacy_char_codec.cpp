#include "nage64/legacy_char_codec.hpp"

#include <algorithm>
#include <cstring>

namespace nage64 {
namespace {

uint16_t ReadU16Le(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadU32Le(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

int32_t ReadI32Le(const uint8_t* p) noexcept {
    const uint32_t u = ReadU32Le(p);
    int32_t v = 0;
    std::memcpy(&v, &u, sizeof(v));
    return v;
}

float ReadF32Le(const uint8_t* p) noexcept {
    const uint32_t u = ReadU32Le(p);
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

void WriteU16Le(uint8_t* p, uint16_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void WriteU32Le(uint8_t* p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void WriteI32Le(uint8_t* p, int32_t v) noexcept {
    uint32_t u = 0;
    std::memcpy(&u, &v, sizeof(u));
    WriteU32Le(p, u);
}

void WriteF32Le(uint8_t* p, float v) noexcept {
    uint32_t u = 0;
    std::memcpy(&u, &v, sizeof(u));
    WriteU32Le(p, u);
}

} // namespace

std::vector<DecodedLegacyItem> DecodeLegacyItemArray(std::span<const uint8_t> raw, size_t max_slots) {
    std::vector<DecodedLegacyItem> out;
    const size_t avail_slots = std::min(max_slots, raw.size() / kLegacyItemSlotBytes);
    for (size_t s = 0; s < avail_slots; ++s) {
        const uint8_t* p = raw.data() + (s * kLegacyItemSlotBytes);
        const uint16_t item_id = ReadU16Le(p + 0);
        if (item_id == 0) continue;

        DecodedLegacyItem di{};
        di.slot = s;
        di.item.item_id = item_id;
        di.item.serial = ReadU32Le(p + 2);
        di.item.durability = ReadU16Le(p + 8);
        const uint16_t cnt = ReadU16Le(p + 56);
        di.item.count = cnt == 0 ? 1u : static_cast<uint32_t>(cnt);
        di.item.max_durability = ReadU16Le(p + 58);
        out.push_back(di);
    }
    return out;
}

void EncodeLegacyItemSlot(const ItemInstance& item, std::span<uint8_t> dst_60b) noexcept {
    if (dst_60b.size() < kLegacyItemSlotBytes) return;
    // Update only verified fields — preserve any unknown bytes inside dst_60b losslessly!
    uint8_t* p = dst_60b.data();
    WriteU16Le(p + 0, static_cast<uint16_t>(std::min<uint32_t>(item.item_id, 0xFFFFu)));
    WriteU32Le(p + 2, static_cast<uint32_t>(item.serial & 0xFFFFFFFFULL));
    WriteU16Le(p + 8, static_cast<uint16_t>(std::min<uint32_t>(item.durability, 0xFFFFu)));
    WriteU16Le(p + 56, static_cast<uint16_t>(std::min<uint32_t>(item.count, 0xFFFFu)));
    WriteU16Le(p + 58, static_cast<uint16_t>(std::min<uint32_t>(item.max_durability, 0xFFFFu)));
}

void EncodeLegacyItemContainer(const InventoryContainer& container, std::span<uint8_t> raw_dst, size_t max_slots) noexcept {
    const size_t slots = std::min({max_slots, container.capacity(), raw_dst.size() / kLegacyItemSlotBytes});
    for (size_t s = 0; s < slots; ++s) {
        auto dst = raw_dst.subspan(s * kLegacyItemSlotBytes, kLegacyItemSlotBytes);
        if (const auto* it = container.Get(s)) {
            EncodeLegacyItemSlot(*it, dst);
        } else {
            std::memset(dst.data(), 0, kLegacyItemSlotBytes);
        }
    }
}

void DecodeLegacyBuffs(const LegacyCharBlobs& blobs, std::array<ActiveBuff, kMaxBuffSlots>& out_buffs) noexcept {
    out_buffs = {};
    for (size_t i = 0; i < kLegacyBuffSlots && i < kMaxBuffSlots; ++i) {
        const uint8_t eff = blobs.b_effect[i];
        const int32_t rem = ReadI32Le(blobs.b_spd.data() + (i * 4));
        if (eff == 0 && rem <= 0) continue;
        ActiveBuff b{};
        b.skill_no = blobs.b_skill[i];
        b.skill_type = blobs.b_att[i];
        b.effect = eff;
        b.value = ReadF32Le(blobs.b_value.data() + (i * 4));
        b.remain_ms = rem;
        out_buffs[i] = b;
    }
}

void EncodeLegacyBuffs(const std::array<ActiveBuff, kMaxBuffSlots>& buffs, LegacyCharBlobs& out_blobs) noexcept {
    out_blobs.b_skill.fill(0);
    out_blobs.b_att.fill(0);
    out_blobs.b_effect.fill(0);
    out_blobs.b_value.fill(0);
    out_blobs.b_spd.fill(0);
    for (size_t i = 0; i < kLegacyBuffSlots && i < kMaxBuffSlots; ++i) {
        const auto& b = buffs[i];
        if (b.effect == 0 && b.remain_ms <= 0) continue;
        out_blobs.b_skill[i] = b.skill_no;
        out_blobs.b_att[i] = b.skill_type;
        out_blobs.b_effect[i] = b.effect;
        WriteF32Le(out_blobs.b_value.data() + (i * 4), b.value);
        WriteI32Le(out_blobs.b_spd.data() + (i * 4), b.remain_ms);
    }
}

LegacyDecodeStats DecodeCharacterBlobsToRuntime(
    const LegacyCharBlobs& blobs,
    InventoryContainer& out_bag,
    InventoryContainer& out_storage,
    InventoryContainer& out_equip,
    std::optional<ItemInstance>& out_hand,
    std::array<ActiveBuff, kMaxBuffSlots>& out_buffs) {
    LegacyDecodeStats st{};
    const auto inv = DecodeLegacyItemArray(blobs.iitem, kLegacyInventorySlots);
    for (const auto& di : inv) {
        if (out_bag.Place(di.slot, di.item)) ++st.inventory_items;
    }
    const auto wh = DecodeLegacyItemArray(blobs.titem, kLegacyWarehouseSlots);
    for (const auto& di : wh) {
        if (out_storage.Place(di.slot, di.item)) ++st.warehouse_items;
    }
    const auto eq = DecodeLegacyItemArray(blobs.eitem, kLegacyEquipSlots);
    for (const auto& di : eq) {
        if (out_equip.Place(di.slot, di.item)) ++st.equip_items;
    }
    const auto hd = DecodeLegacyItemArray(blobs.hitem, kLegacyHandSlots);
    if (!hd.empty()) {
        out_hand = hd.front().item;
        st.hand_items = 1;
    } else {
        out_hand.reset();
    }
    DecodeLegacyBuffs(blobs, out_buffs);
    for (const auto& b : out_buffs) {
        if (b.effect != 0 || b.remain_ms > 0) ++st.active_buffs;
    }
    return st;
}

} // namespace nage64
