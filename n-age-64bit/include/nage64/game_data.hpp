#pragma once

#include "nage64/drop_engine.hpp"

#include <cstdint>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace nage64 {

// Verified columns from NAGE.dbo.iteminfo (Tables-and-Columns.csv)
struct ItemTemplate {
    uint32_t    item_id       = 0;
    std::string name;
    uint16_t    item_part     = 0;
    uint32_t    attack        = 0;
    uint32_t    defence       = 0;
    uint32_t    durability    = 0;
    uint32_t    max_count     = 1;
    uint32_t    buy_price     = 0;
    uint16_t    upgrade_flag  = 0;
    int32_t     add_str       = 0;
    int32_t     add_dex       = 0;
    int32_t     add_int       = 0;
    int32_t     add_hp        = 0;
    int32_t     add_sp        = 0;
    int32_t     add_ap        = 0;
    int32_t     add_dp        = 0;
    int32_t     need_skill    = 0;
    int32_t     need_str      = 0;
    int32_t     need_dex      = 0;
};

// Verified columns from NAGE.dbo.npcinfo
struct NpcTemplate {
    uint32_t    prop_id       = 0;
    std::string k_name;
    std::string e_name;
    uint16_t    level         = 1;
    int32_t     ap            = 0;
    int32_t     dp            = 0;
    int64_t     hp            = 100;
    uint64_t    exp           = 0;
    uint32_t    drop_group_id = 0;
    int32_t     response_time = 0;
    int32_t     speed         = 0;
    bool        self_regen    = false; // bSelfRegen
};

// Verified columns from NAGE.dbo.NpcDrop
struct NpcDropRow {
    uint32_t drop_id   = 0;
    uint32_t item_id   = 0;
    uint32_t prob      = 0;
    uint32_t min_money = 0;
    uint32_t max_money = 0;
    uint32_t gop       = 0;
};

// Verified columns from NAGE.dbo.UpgradeProb
struct UpgradeProbRow {
    uint16_t upgrade     = 0; // current level (e.g. 0 = +0->+1, 9 = +9->+10)
    int32_t  rating      = 10000;
    int32_t  upgrade_min = 0;
    int32_t  upgrade_max = 0;
    int32_t  same_min    = 0;
    int32_t  same_max    = 0;
    int32_t  lost_min    = 0;
    int32_t  lost_max    = 0;
    uint64_t cost        = 0;
};

// Verified columns from NAGE.dbo.mapPortal
struct MapPortalRow {
    int32_t     idx     = 0;
    uint32_t    map_no  = 0;
    std::string comment;
    float       fx      = 0.0f;
    float       fz      = 0.0f;
};

// Thread-safe read-mostly catalog replacing static 18,710-slot 32-bit arrays.
// Zero hardcoded item count or upgrade-level ceilings.
class GameDataStore {
public:
    void SetItems(std::vector<ItemTemplate> items);
    void SetNpcs(std::vector<NpcTemplate> npcs);
    void SetDropRows(std::vector<NpcDropRow> rows);
    void SetUpgradeProbs(std::vector<UpgradeProbRow> rows);
    void SetPortals(std::vector<MapPortalRow> rows);

    bool FindItem(uint32_t item_id, ItemTemplate& out) const;
    bool FindNpc(uint32_t prop_id, NpcTemplate& out) const;
    bool FindUpgradeProb(uint16_t current_level, UpgradeProbRow& out) const;
    std::vector<NpcDropRow> GetDropsForGroup(uint32_t drop_id) const;
    std::vector<MapPortalRow> GetPortalsForMap(uint32_t map_no) const;

    // Builds default seed upgrade probabilities (+0..+9 -> +10) for offline/test runs.
    void SeedDefaultUpgradeProbs();

    size_t item_count() const;
    size_t npc_count() const;
    size_t drop_group_count() const;
    size_t upgrade_row_count() const;
    size_t portal_count() const;

private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<uint32_t, ItemTemplate> items_;
    std::unordered_map<uint32_t, NpcTemplate> npcs_;
    std::unordered_map<uint32_t, std::vector<NpcDropRow>> drops_;
    std::unordered_map<uint16_t, UpgradeProbRow> upgrades_;
    std::unordered_map<uint32_t, std::vector<MapPortalRow>> portals_;
};

} // namespace nage64
