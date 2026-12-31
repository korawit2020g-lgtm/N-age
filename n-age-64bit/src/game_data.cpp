#include "nage64/game_data.hpp"

#include <mutex>

namespace nage64 {

void GameDataStore::SetItems(std::vector<ItemTemplate> items) {
    std::unique_lock lock(mutex_);
    items_.clear();
    items_.reserve(items.size());
    for (auto& it : items) {
        items_[it.item_id] = std::move(it);
    }
}

void GameDataStore::SetNpcs(std::vector<NpcTemplate> npcs) {
    std::unique_lock lock(mutex_);
    npcs_.clear();
    npcs_.reserve(npcs.size());
    for (auto& n : npcs) {
        npcs_[n.prop_id] = std::move(n);
    }
}

void GameDataStore::SetDropRows(std::vector<NpcDropRow> rows) {
    std::unique_lock lock(mutex_);
    drops_.clear();
    for (auto& r : rows) {
        drops_[r.drop_id].push_back(r);
    }
}

void GameDataStore::SetUpgradeProbs(std::vector<UpgradeProbRow> rows) {
    std::unique_lock lock(mutex_);
    upgrades_.clear();
    for (auto& r : rows) {
        upgrades_[r.upgrade] = r;
    }
}

void GameDataStore::SetPortals(std::vector<MapPortalRow> rows) {
    std::unique_lock lock(mutex_);
    portals_.clear();
    for (auto& r : rows) {
        portals_[r.map_no].push_back(std::move(r));
    }
}

bool GameDataStore::FindItem(uint32_t item_id, ItemTemplate& out) const {
    std::shared_lock lock(mutex_);
    const auto it = items_.find(item_id);
    if (it == items_.end()) return false;
    out = it->second;
    return true;
}

bool GameDataStore::FindNpc(uint32_t prop_id, NpcTemplate& out) const {
    std::shared_lock lock(mutex_);
    const auto it = npcs_.find(prop_id);
    if (it == npcs_.end()) return false;
    out = it->second;
    return true;
}

bool GameDataStore::FindUpgradeProb(uint16_t current_level, UpgradeProbRow& out) const {
    std::shared_lock lock(mutex_);
    const auto it = upgrades_.find(current_level);
    if (it == upgrades_.end()) return false;
    out = it->second;
    return true;
}

std::vector<NpcDropRow> GameDataStore::GetDropsForGroup(uint32_t drop_id) const {
    std::shared_lock lock(mutex_);
    const auto it = drops_.find(drop_id);
    if (it == drops_.end()) return {};
    return it->second;
}

std::vector<MapPortalRow> GameDataStore::GetPortalsForMap(uint32_t map_no) const {
    std::shared_lock lock(mutex_);
    const auto it = portals_.find(map_no);
    if (it == portals_.end()) return {};
    return it->second;
}

void GameDataStore::SeedDefaultUpgradeProbs() {
    // 100-point scale matching standard +0->+1 through +9->+10 curve (overridden when SQL loads).
    const std::vector<UpgradeProbRow> rows = {
        {0, 100, 1, 100,  0,   0,  0,   0,    10'000},
        {1, 100, 1,  90, 91, 100,  0,   0,    25'000},
        {2, 100, 1,  75, 76,  95, 96, 100,    50'000},
        {3, 100, 1,  60, 61,  85, 86, 100,   100'000},
        {4, 100, 1,  45, 46,  75, 76, 100,   250'000},
        {5, 100, 1,  35, 36,  68, 69, 100,   500'000},
        {6, 100, 1,  25, 26,  60, 61, 100, 1'000'000},
        {7, 100, 1,  18, 19,  50, 51, 100, 2'500'000},
        {8, 100, 1,  14, 15,  44, 45, 100, 5'000'000},
        {9, 100, 1,  10, 11,  38, 39, 100, 8'000'000},
    };
    SetUpgradeProbs(rows);
}

size_t GameDataStore::item_count() const {
    std::shared_lock lock(mutex_);
    return items_.size();
}
size_t GameDataStore::npc_count() const {
    std::shared_lock lock(mutex_);
    return npcs_.size();
}
size_t GameDataStore::drop_group_count() const {
    std::shared_lock lock(mutex_);
    return drops_.size();
}
size_t GameDataStore::upgrade_row_count() const {
    std::shared_lock lock(mutex_);
    return upgrades_.size();
}
size_t GameDataStore::portal_count() const {
    std::shared_lock lock(mutex_);
    return portals_.size();
}

} // namespace nage64
