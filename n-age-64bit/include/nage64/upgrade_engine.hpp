#pragma once

#include "nage64/drop_engine.hpp"
#include "nage64/game_data.hpp"
#include "nage64/world_types.hpp"

#include <cstdint>

namespace nage64 {

enum class UpgradeOutcome : uint8_t {
    kSuccess = 0,
    kSame,
    kBroken,
    kMaxLevelReached,
    kInsufficientMoney,
    kNoRule,
};

struct UpgradeAttemptResult {
    UpgradeOutcome outcome   = UpgradeOutcome::kNoRule;
    uint16_t       old_level = 0;
    uint16_t       new_level = 0;
    uint64_t       cost_paid = 0;
    int32_t        roll      = 0;
};

// Configurable upgrade engine reading NAGE.dbo.UpgradeProb rows.
// Zero hardcoded +7 ceiling: set max_upgrade_level in nage64_map.ini (e.g. 10, 12, 15).
class UpgradeEngine {
public:
    UpgradeEngine(const GameDataStore& data, uint16_t max_upgrade_level = 10) noexcept
        : data_(data), max_upgrade_level_(max_upgrade_level) {}

    [[nodiscard]] uint16_t max_upgrade_level() const noexcept { return max_upgrade_level_; }
    void set_max_upgrade_level(uint16_t max_lv) noexcept { max_upgrade_level_ = max_lv; }

    UpgradeAttemptResult Attempt(
        ItemInstance& item,
        uint64_t& player_money,
        LegacyDropRng& rng
    ) const noexcept;

private:
    const GameDataStore& data_;
    uint16_t max_upgrade_level_;
};

} // namespace nage64
