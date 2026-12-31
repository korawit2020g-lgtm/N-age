#pragma once

#include "nage64/opcodes.hpp"
#include "nage64/world_types.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace nage64 {

// Result of atomic bulk stack transfer/drop (matches NageBuff.cpp 0x272F reply encoding).
struct BulkStackResult {
    bool     ok = false;
    uint8_t  seq = 0;
    uint8_t  moved_count = 0;
    std::vector<uint64_t> moved_serials;

    [[nodiscard]] uint16_t EncodeReplyCode() const noexcept {
        return static_cast<uint16_t>(0xE000u | (static_cast<uint16_t>(seq) << 8) | moved_count);
    }
};

// Manages bag/storage slots with atomic bulk move/drop & automatic rollback on failure.
class InventoryContainer {
public:
    explicit InventoryContainer(size_t capacity = 30) : slots_(capacity) {}

    [[nodiscard]] size_t capacity() const noexcept { return slots_.size(); }
    [[nodiscard]] bool HasItem(size_t slot) const noexcept;
    const ItemInstance* Get(size_t slot) const noexcept;
    bool Place(size_t slot, const ItemInstance& item);
    bool Remove(size_t slot, ItemInstance& out_removed);

    // Moves up to `requested_count` stackable items matching `item_id` from source to target
    // atomically — if any step fails, both containers roll back to their exact pre-state.
    static BulkStackResult BulkMoveAtomic(
        InventoryContainer& src,
        InventoryContainer& dst,
        uint32_t item_id,
        uint8_t requested_count,
        uint8_t seq
    );

    // Atomically removes up to `requested_count` matching items for ground drop.
    BulkStackResult BulkDropAtomic(
        uint32_t item_id,
        uint8_t requested_count,
        uint8_t seq,
        std::vector<ItemInstance>& out_dropped
    );

    size_t CountByItemId(uint32_t item_id) const noexcept;

private:
    struct SlotState {
        bool occupied = false;
        ItemInstance item{};
    };
    std::vector<SlotState> slots_;
};

struct GroundDropItem {
    uint64_t     serial    = 0;
    ItemInstance item{};
    uint32_t     owner_id  = 0;
    uint8_t      floor     = 0;
    uint16_t     tile_x    = 0;
    uint16_t     tile_z    = 0;
    int64_t      ttl_ms    = 60'000;
};

class GroundDropManager {
public:
    uint64_t Spawn(const ItemInstance& item, uint32_t owner_id, uint8_t floor, uint16_t tile_x, uint16_t tile_z, int64_t ttl_ms = 60'000);
    // Restores an item keeping its exact original serial (for safe pickup rollback).
    bool RestoreExact(const GroundDropItem& drop);
    bool Pickup(uint64_t serial, GroundDropItem& out_item);
    bool PickupMatching(uint64_t serial, uint32_t expected_item_id, GroundDropItem& out_item);
    size_t Tick(int64_t delta_ms);
    size_t count() const;

    static wire::AreaDropWire BuildAreaDropPacket(const GroundDropItem& drop) noexcept;

private:
    std::atomic<uint64_t> next_serial_{1};
    mutable std::mutex mutex_;
    std::unordered_map<uint64_t, GroundDropItem> drops_;
};

} // namespace nage64
