#include "nage64/inventory.hpp"

namespace nage64 {

bool InventoryContainer::HasItem(size_t slot) const noexcept {
    return slot < slots_.size() && slots_[slot].occupied;
}

const ItemInstance* InventoryContainer::Get(size_t slot) const noexcept {
    return HasItem(slot) ? &slots_[slot].item : nullptr;
}

bool InventoryContainer::Place(size_t slot, const ItemInstance& item) {
    if (slot >= slots_.size() || slots_[slot].occupied) return false;
    slots_[slot].occupied = true;
    slots_[slot].item = item;
    return true;
}

bool InventoryContainer::Remove(size_t slot, ItemInstance& out_removed) {
    if (!HasItem(slot)) return false;
    out_removed = slots_[slot].item;
    slots_[slot] = SlotState{};
    return true;
}

size_t InventoryContainer::CountByItemId(uint32_t item_id) const noexcept {
    size_t count = 0;
    for (const auto& s : slots_) {
        if (s.occupied && s.item.item_id == item_id) ++count;
    }
    return count;
}

BulkStackResult InventoryContainer::BulkMoveAtomic(
    InventoryContainer& src,
    InventoryContainer& dst,
    uint32_t item_id,
    uint8_t requested_count,
    uint8_t seq
) {
    BulkStackResult res{};
    res.seq = seq;

    // Take clean snapshots so any mid-way error rolls back 100% atomically.
    const auto src_backup = src.slots_;
    const auto dst_backup = dst.slots_;

    uint8_t moved = 0;
    size_t dst_cursor = 0;
    for (size_t i = 0; i < src.slots_.size() && moved < requested_count; ++i) {
        if (!src.slots_[i].occupied || src.slots_[i].item.item_id != item_id) {
            continue;
        }
        while (dst_cursor < dst.slots_.size() && dst.slots_[dst_cursor].occupied) {
            ++dst_cursor;
        }
        if (dst_cursor >= dst.slots_.size()) {
            break; // Destination full — keep items moved so far cleanly
        }
        ItemInstance item{};
        if (!src.Remove(i, item) || !dst.Place(dst_cursor, item)) {
            src.slots_ = src_backup;
            dst.slots_ = dst_backup;
            res.ok = false;
            res.moved_count = 0;
            res.moved_serials.clear();
            return res;
        }
        res.moved_serials.push_back(item.serial);
        ++moved;
    }

    res.ok = true;
    res.moved_count = moved;
    return res;
}

BulkStackResult InventoryContainer::BulkDropAtomic(
    uint32_t item_id,
    uint8_t requested_count,
    uint8_t seq,
    std::vector<ItemInstance>& out_dropped
) {
    BulkStackResult res{};
    res.seq = seq;
    out_dropped.clear();

    const auto backup = slots_;
    uint8_t moved = 0;
    for (size_t i = 0; i < slots_.size() && moved < requested_count; ++i) {
        if (!slots_[i].occupied || slots_[i].item.item_id != item_id) {
            continue;
        }
        ItemInstance item{};
        if (!Remove(i, item)) {
            slots_ = backup;
            out_dropped.clear();
            res.ok = false;
            res.moved_count = 0;
            res.moved_serials.clear();
            return res;
        }
        res.moved_serials.push_back(item.serial);
        out_dropped.push_back(item);
        ++moved;
    }

    res.ok = true;
    res.moved_count = moved;
    return res;
}

uint64_t GroundDropManager::Spawn(
    const ItemInstance& item,
    uint32_t owner_id,
    uint8_t floor,
    uint16_t tile_x,
    uint16_t tile_z,
    int64_t ttl_ms
) {
    const uint64_t serial = next_serial_.fetch_add(1);
    GroundDropItem g{};
    g.serial   = serial;
    g.item     = item;
    g.item.serial = serial;
    g.owner_id = owner_id;
    g.floor    = floor;
    g.tile_x   = tile_x;
    g.tile_z   = tile_z;
    g.ttl_ms   = ttl_ms;

    std::lock_guard<std::mutex> lock(mutex_);
    drops_[serial] = g;
    return serial;
}

bool GroundDropManager::RestoreExact(const GroundDropItem& drop) {
    if (drop.serial == 0) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (drops_.contains(drop.serial)) return false;
    drops_[drop.serial] = drop;
    return true;
}

bool GroundDropManager::Pickup(uint64_t serial, GroundDropItem& out_item) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = drops_.find(serial);
    if (it == drops_.end()) return false;
    out_item = it->second;
    drops_.erase(it);
    return true;
}

bool GroundDropManager::PickupMatching(uint64_t serial, uint32_t expected_item_id, GroundDropItem& out_item) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = drops_.find(serial);
    if (it == drops_.end()) return false;
    if (expected_item_id != 0 && it->second.item.item_id != expected_item_id) return false;
    out_item = it->second;
    drops_.erase(it);
    return true;
}

size_t GroundDropManager::Tick(int64_t delta_ms) {
    if (delta_ms <= 0) return 0;
    size_t expired = 0;
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = drops_.begin(); it != drops_.end(); ) {
        it->second.ttl_ms -= delta_ms;
        if (it->second.ttl_ms <= 0) {
            it = drops_.erase(it);
            ++expired;
        } else {
            ++it;
        }
    }
    return expired;
}

size_t GroundDropManager::count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return drops_.size();
}

wire::AreaDropWire GroundDropManager::BuildAreaDropPacket(const GroundDropItem& drop) noexcept {
    wire::AreaDropWire pkt{};
    pkt.op      = wire::opcode::kInvDrop;
    pkt.item_id = static_cast<uint16_t>(drop.item.item_id & 0xFFFFu);
    pkt.extra   = drop.item.count;
    pkt.serial  = static_cast<uint32_t>(drop.serial & 0xFFFFFFFFu);
    pkt.floor   = drop.floor;
    pkt.tile_x  = drop.tile_x;
    pkt.tile_z  = drop.tile_z;
    return pkt;
}

} // namespace nage64
