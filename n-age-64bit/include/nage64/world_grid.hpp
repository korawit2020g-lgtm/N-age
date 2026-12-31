#pragma once

#include "nage64/world_types.hpp"

#include <cstdint>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace nage64 {

// Map entry policy matching NageBuff.cpp CanEnterMap (min-level kept, max-level toggleable).
struct MapLevelRule {
    uint32_t map_id    = 1;
    uint16_t min_level = 1;
    uint16_t max_level = 9999;
};

enum class MapEnterResult : uint8_t {
    kAllowed = 0,
    kTooLowLevel,
    kTooHighLevel,
};

MapEnterResult CheckCanEnterMap(uint16_t player_level, const MapLevelRule& rule, bool unlock_max_level) noexcept;

// Spatial sector grid for O(1) AOI neighbor lookup (replaces map_server SendArea 0x0043B880).
class SpatialWorld {
public:
    explicit SpatialWorld(float cell_size = 32.0f) noexcept;

    bool AddOrMovePlayer(PlayerEntity player);
    bool RemovePlayer(uint32_t char_id);
    bool UpdatePosition(uint32_t char_id, const Vec3Pos& pos);

    bool GetPlayerCopy(uint32_t char_id, PlayerEntity& out) const;
    bool FindBySession(uint64_t session_id, uint32_t& out_char_id) const;

    // Collects all char_ids in the 3x3 sector neighborhood around (pos.x, pos.z).
    std::vector<uint32_t> QueryNearby(const Vec3Pos& pos, uint32_t exclude_char_id = 0) const;
    size_t player_count() const;

    // Invokes callback for every nearby player's session_id.
    void ForEachNearbySession(
        const Vec3Pos& pos,
        uint32_t exclude_char_id,
        const std::function<void(uint32_t char_id, uint64_t session_id)>& fn
    ) const;

private:
    static int64_t CellKey(int32_t cx, int32_t cz) noexcept;
    int32_t ToCell(float coord) const noexcept;

    float cell_size_;
    mutable std::mutex mutex_;
    std::unordered_map<uint32_t, PlayerEntity> players_;
    std::unordered_map<uint64_t, uint32_t> session_to_char_;
    std::unordered_map<uint32_t, int64_t> player_cell_;
    std::unordered_map<int64_t, std::vector<uint32_t>> cells_;
};

} // namespace nage64
