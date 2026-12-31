#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace nage64 {

inline constexpr uint32_t kLegacyDropDenominator = 10'000'000u;
inline constexpr size_t   kLegacyDropMaxEntries  = 50u;
inline constexpr uint32_t kMoneyItemClassId      = 90u; // item_id / 500 == 90 (45000..45499)

// Exact 32-bit LCG recovered from map_server.exe VA 0x0042F740 (112 bytes).
// Advances state twice per Next() call.
class LegacyDropRng {
public:
    explicit LegacyDropRng(uint32_t seed = 0) noexcept : state_(seed) {}

    [[nodiscard]] uint32_t state() const noexcept { return state_; }
    void set_state(uint32_t s) noexcept { state_ = s; }

    uint32_t Next() noexcept;

private:
    uint32_t state_;
};

// Widened item_id (uint32_t) internally so n-age 64bit has no 16-bit item ceiling,
// while supporting exact N-Age 9.0 wire item IDs (0..65535).
struct DropWeightEntry {
    uint32_t item_id = 0;
    uint64_t weight  = 0;
};

struct DropCumulativeEntry {
    uint32_t item_id           = 0;
    uint64_t cumulative_weight = 0;
};

struct DropPickResult {
    uint32_t raw_draw    = 0;
    uint64_t roll        = 0;
    bool     matched     = false;
    size_t   entry_index = static_cast<size_t>(-1);
    uint32_t item_id     = 0;
};

enum class DropError {
    kOk = 0,
    kInvalidArgument,
    kWeightOverflow,
    kTooManyEntries,
};

// Strict N-Age 9.0 parity picker (VA 0x0042A990): denominator 10,000,000, max 50 entries.
DropError PickDropLegacy(
    std::span<const DropCumulativeEntry> entries,
    LegacyDropRng& rng,
    DropPickResult& out
) noexcept;

// Builds cumulative table with optional multiplier for non-money items.
// When `legacy_compat` is true, enforces <= 50 entries and denominator 10,000,000 (never clips).
// When `legacy_compat` is false (64-bit uncapped mode), allows arbitrary entry counts and 64-bit totals!
DropError BuildDropTable(
    std::span<const DropWeightEntry> weights,
    uint32_t non_money_multiplier,
    bool legacy_compat,
    std::vector<DropCumulativeEntry>& out_entries,
    uint64_t& out_total_weight
);

// Uncapped 64-bit drop picker using exact `total_weight` as denominator (supports > 10M & > 50 items).
DropError PickDrop64(
    std::span<const DropCumulativeEntry> entries,
    uint64_t denominator,
    LegacyDropRng& rng,
    DropPickResult& out
) noexcept;

} // namespace nage64
