#include "nage64/combat_boss.hpp"

#include <algorithm>
#include <cmath>

namespace nage64 {

DamageResult CombatEngine::ComputeAttack(
    int32_t attacker_ap,
    int32_t defender_dp,
    float skill_multiplier,
    uint32_t crit_percent,
    LegacyDropRng& rng
) noexcept {
    DamageResult r{};
    const float mult = skill_multiplier > 0.0f ? skill_multiplier : 1.0f;
    const double raw = static_cast<double>(std::max(1, attacker_ap)) * mult;
    const double mit = static_cast<double>(std::max(0, defender_dp)) * 0.55;
    double dmg = std::max(1.0, raw - mit);

    const uint32_t crit_roll = rng.Next() % 100u;
    if (crit_roll < std::min<uint32_t>(crit_percent, 100u)) {
        r.critical = true;
        dmg *= 1.5;
    }

    r.hit = true;
    r.damage = static_cast<int64_t>(std::llround(dmg));
    return r;
}

uint32_t BossManager::SpawnBoss(const NpcTemplate& tpl, const Vec3Pos& pos, int64_t respawn_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    BossInstance b{};
    b.prop_id        = tpl.prop_id;
    b.entity_id      = next_entity_id_++;
    b.name           = tpl.e_name.empty() ? tpl.k_name : tpl.e_name;
    b.level          = tpl.level;
    b.ap             = tpl.ap;
    b.dp             = tpl.dp;
    b.max_hp         = std::max<int64_t>(1, tpl.hp);
    b.hp             = b.max_hp;
    b.exp_reward     = tpl.exp;
    b.drop_group_id  = tpl.drop_group_id;
    b.self_regen     = tpl.self_regen;
    b.regen_per_tick = tpl.self_regen ? static_cast<int32_t>(std::max<int64_t>(1, b.max_hp / 500)) : 0;
    b.respawn_ms     = respawn_ms;
    b.respawn_remain = 0;
    b.alive          = true;
    b.spawn_pos      = pos;
    bosses_[b.entity_id] = b;
    return b.entity_id;
}

bool BossManager::ApplyDamage(
    uint32_t entity_id,
    int64_t dmg,
    LegacyDropRng& rng,
    bool& out_killed,
    std::vector<uint32_t>& out_drops
) {
    out_killed = false;
    out_drops.clear();
    if (dmg <= 0) return false;

    uint32_t drop_group = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = bosses_.find(entity_id);
        if (it == bosses_.end() || !it->second.alive) return false;
        it->second.hp -= dmg;
        if (it->second.hp <= 0) {
            it->second.hp = 0;
            it->second.alive = false;
            it->second.respawn_remain = it->second.respawn_ms;
            out_killed = true;
            drop_group = it->second.drop_group_id;
        }
    }

    if (out_killed && drop_group != 0) {
        const auto rows = data_.GetDropsForGroup(drop_group);
        if (!rows.empty()) {
            std::vector<DropWeightEntry> weights;
            weights.reserve(rows.size());
            for (const auto& r : rows) {
                weights.push_back({r.item_id, r.prob});
            }
            std::vector<DropCumulativeEntry> built;
            uint64_t total = 0;
            if (BuildDropTable(weights, drop_multiplier_, legacy_drop_compat_, built, total) == DropError::kOk) {
                DropPickResult pick{};
                const auto err = legacy_drop_compat_
                    ? PickDropLegacy(built, rng, pick)
                    : PickDrop64(built, total, rng, pick);
                if (err == DropError::kOk && pick.matched) {
                    out_drops.push_back(pick.item_id);
                }
            }
        }
    }
    return true;
}

void BossManager::Tick(int64_t delta_ms) {
    if (delta_ms <= 0) return;
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [_, b] : bosses_) {
        if (!b.alive) {
            b.respawn_remain -= delta_ms;
            if (b.respawn_remain <= 0) {
                b.alive = true;
                b.hp = b.max_hp;
                b.respawn_remain = 0;
            }
        } else if (b.self_regen && b.hp < b.max_hp) {
            b.hp = std::min(b.max_hp, b.hp + b.regen_per_tick);
        }
    }
}

bool BossManager::GetBossCopy(uint32_t entity_id, BossInstance& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = bosses_.find(entity_id);
    if (it == bosses_.end()) return false;
    out = it->second;
    return true;
}

size_t BossManager::boss_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return bosses_.size();
}

} // namespace nage64
