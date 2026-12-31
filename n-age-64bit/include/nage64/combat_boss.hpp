#pragma once

#include "nage64/drop_engine.hpp"
#include "nage64/game_data.hpp"
#include "nage64/world_types.hpp"

#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace nage64 {

struct DamageResult {
    bool    hit       = true;
    bool    critical  = false;
    int64_t damage    = 0;
};

struct BossInstance {
    uint32_t prop_id          = 0;
    uint32_t entity_id        = 0;
    std::string name;
    uint16_t level            = 1;
    int32_t  ap               = 0;
    int32_t  dp               = 0;
    int64_t  hp               = 1000;
    int64_t  max_hp           = 1000;
    uint64_t exp_reward       = 0;
    uint32_t drop_group_id    = 0;
    bool     self_regen       = false; // Maps directly to NAGE.dbo.npcinfo.bSelfRegen
    int32_t  regen_per_tick   = 0;
    int64_t  respawn_ms       = 300'000;
    int64_t  respawn_remain   = 0;
    bool     alive            = true;
    Vec3Pos  spawn_pos{};
};

class CombatEngine {
public:
    static DamageResult ComputeAttack(
        int32_t attacker_ap,
        int32_t defender_dp,
        float skill_multiplier,
        uint32_t crit_percent,
        LegacyDropRng& rng
    ) noexcept;
};

// Manages boss lifecycle, optional bSelfRegen (0 = disabled so bosses don't reset HP),
// respawn timers, and drop-table resolution on kill.
class BossManager {
public:
    BossManager(const GameDataStore& data, bool legacy_drop_compat, uint32_t drop_multiplier) noexcept
        : data_(data), legacy_drop_compat_(legacy_drop_compat), drop_multiplier_(drop_multiplier) {}

    uint32_t SpawnBoss(const NpcTemplate& tpl, const Vec3Pos& pos, int64_t respawn_ms = 300'000);
    bool ApplyDamage(uint32_t entity_id, int64_t dmg, LegacyDropRng& rng, bool& out_killed, std::vector<uint32_t>& out_drops);
    void Tick(int64_t delta_ms);
    bool GetBossCopy(uint32_t entity_id, BossInstance& out) const;
    size_t boss_count() const;

private:
    const GameDataStore& data_;
    bool legacy_drop_compat_;
    uint32_t drop_multiplier_;
    uint32_t next_entity_id_ = kMobIdBase + 1;
    mutable std::mutex mutex_;
    std::unordered_map<uint32_t, BossInstance> bosses_;
};

} // namespace nage64
