#include "nage64/world_grid.hpp"

#include <algorithm>
#include <cmath>

namespace nage64 {

MapEnterResult CheckCanEnterMap(uint16_t player_level, const MapLevelRule& rule, bool unlock_max_level) noexcept {
    if (player_level < rule.min_level) {
        return MapEnterResult::kTooLowLevel;
    }
    if (!unlock_max_level && player_level > rule.max_level) {
        return MapEnterResult::kTooHighLevel;
    }
    return MapEnterResult::kAllowed;
}

SpatialWorld::SpatialWorld(float cell_size) noexcept
    : cell_size_(cell_size > 1.0f ? cell_size : 32.0f) {}

int64_t SpatialWorld::CellKey(int32_t cx, int32_t cz) noexcept {
    return (static_cast<int64_t>(cx) << 32) | static_cast<uint32_t>(cz);
}

int32_t SpatialWorld::ToCell(float coord) const noexcept {
    return static_cast<int32_t>(std::floor(coord / cell_size_));
}

bool SpatialWorld::AddOrMovePlayer(PlayerEntity player) {
    if (player.char_id == 0) return false;
    std::lock_guard<std::mutex> lock(mutex_);

    const int64_t new_key = CellKey(ToCell(player.pos.x), ToCell(player.pos.z));
    if (const auto old_it = player_cell_.find(player.char_id); old_it != player_cell_.end()) {
        if (old_it->second != new_key) {
            auto& old_vec = cells_[old_it->second];
            old_vec.erase(std::remove(old_vec.begin(), old_vec.end(), player.char_id), old_vec.end());
            if (old_vec.empty()) cells_.erase(old_it->second);
            cells_[new_key].push_back(player.char_id);
            old_it->second = new_key;
        }
    } else {
        cells_[new_key].push_back(player.char_id);
        player_cell_[player.char_id] = new_key;
    }

    if (const auto prev = players_.find(player.char_id); prev != players_.end() && prev->second.session_id != 0) {
        session_to_char_.erase(prev->second.session_id);
    }
    if (player.session_id != 0) {
        session_to_char_[player.session_id] = player.char_id;
    }
    players_[player.char_id] = std::move(player);
    return true;
}

bool SpatialWorld::RemovePlayer(uint32_t char_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = players_.find(char_id);
    if (it == players_.end()) return false;

    if (it->second.session_id != 0) {
        session_to_char_.erase(it->second.session_id);
    }
    if (const auto cit = player_cell_.find(char_id); cit != player_cell_.end()) {
        if (const auto cell_it = cells_.find(cit->second); cell_it != cells_.end()) {
            auto& v = cell_it->second;
            v.erase(std::remove(v.begin(), v.end(), char_id), v.end());
            if (v.empty()) cells_.erase(cell_it);
        }
        player_cell_.erase(cit);
    }
    players_.erase(it);
    return true;
}

bool SpatialWorld::UpdatePosition(uint32_t char_id, const Vec3Pos& pos) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = players_.find(char_id);
    if (it == players_.end()) return false;

    it->second.pos = pos;
    const int64_t new_key = CellKey(ToCell(pos.x), ToCell(pos.z));
    auto& cur_key = player_cell_[char_id];
    if (cur_key != new_key) {
        if (const auto old_it = cells_.find(cur_key); old_it != cells_.end()) {
            auto& v = old_it->second;
            v.erase(std::remove(v.begin(), v.end(), char_id), v.end());
            if (v.empty()) cells_.erase(old_it);
        }
        cells_[new_key].push_back(char_id);
        cur_key = new_key;
    }
    return true;
}

bool SpatialWorld::GetPlayerCopy(uint32_t char_id, PlayerEntity& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = players_.find(char_id);
    if (it == players_.end()) return false;
    out = it->second;
    return true;
}

bool SpatialWorld::FindBySession(uint64_t session_id, uint32_t& out_char_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = session_to_char_.find(session_id);
    if (it == session_to_char_.end()) return false;
    out_char_id = it->second;
    return true;
}

std::vector<uint32_t> SpatialWorld::QueryNearby(const Vec3Pos& pos, uint32_t exclude_char_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<uint32_t> result;
    const int32_t cx = ToCell(pos.x);
    const int32_t cz = ToCell(pos.z);

    for (int32_t dz = -1; dz <= 1; ++dz) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
            const auto it = cells_.find(CellKey(cx + dx, cz + dz));
            if (it == cells_.end()) continue;
            for (uint32_t cid : it->second) {
                if (cid != exclude_char_id) {
                    result.push_back(cid);
                }
            }
        }
    }
    return result;
}

void SpatialWorld::ForEachNearbySession(
    const Vec3Pos& pos,
    uint32_t exclude_char_id,
    const std::function<void(uint32_t char_id, uint64_t session_id)>& fn
) const {
    std::vector<std::pair<uint32_t, uint64_t>> targets;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const int32_t cx = ToCell(pos.x);
        const int32_t cz = ToCell(pos.z);
        for (int32_t dz = -1; dz <= 1; ++dz) {
            for (int32_t dx = -1; dx <= 1; ++dx) {
                const auto it = cells_.find(CellKey(cx + dx, cz + dz));
                if (it == cells_.end()) continue;
                for (uint32_t cid : it->second) {
                    if (cid == exclude_char_id) continue;
                    const auto pit = players_.find(cid);
                    if (pit != players_.end() && pit->second.session_id != 0) {
                        targets.emplace_back(cid, pit->second.session_id);
                    }
                }
            }
        }
    }
    for (const auto& [cid, sid] : targets) {
        fn(cid, sid);
    }
}

size_t SpatialWorld::player_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return players_.size();
}

} // namespace nage64
