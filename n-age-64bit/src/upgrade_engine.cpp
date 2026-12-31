#include "nage64/upgrade_engine.hpp"

namespace nage64 {

UpgradeAttemptResult UpgradeEngine::Attempt(
    ItemInstance& item,
    uint64_t& player_money,
    LegacyDropRng& rng
) const noexcept {
    UpgradeAttemptResult res{};
    res.old_level = item.upgrade_level;
    res.new_level = item.upgrade_level;

    if (item.upgrade_level >= max_upgrade_level_) {
        res.outcome = UpgradeOutcome::kMaxLevelReached;
        return res;
    }

    UpgradeProbRow rule{};
    if (!data_.FindUpgradeProb(item.upgrade_level, rule) || rule.rating <= 0) {
        res.outcome = UpgradeOutcome::kNoRule;
        return res;
    }

    if (player_money < rule.cost) {
        res.outcome = UpgradeOutcome::kInsufficientMoney;
        return res;
    }

    player_money -= rule.cost;
    res.cost_paid = rule.cost;

    const int32_t roll = static_cast<int32_t>(rng.Next() % static_cast<uint32_t>(rule.rating)) + 1;
    res.roll = roll;

    if (rule.upgrade_max >= rule.upgrade_min && roll >= rule.upgrade_min && roll <= rule.upgrade_max) {
        item.upgrade_level = static_cast<uint16_t>(item.upgrade_level + 1);
        res.new_level = item.upgrade_level;
        res.outcome = UpgradeOutcome::kSuccess;
    } else if (rule.same_max >= rule.same_min && rule.same_min > 0 && roll >= rule.same_min && roll <= rule.same_max) {
        res.outcome = UpgradeOutcome::kSame;
    } else {
        res.outcome = UpgradeOutcome::kBroken;
    }
    return res;
}

} // namespace nage64
