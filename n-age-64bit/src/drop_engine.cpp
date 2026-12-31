#include "nage64/drop_engine.hpp"

#include <limits>

namespace nage64 {

uint32_t LegacyDropRng::Next() noexcept {
    // Exact uint32 wrap-around math from map_server.exe VA 0x0042F740.
    const uint32_t old_state = state_;
    const uint32_t first_state = old_state * 0x10DCDu + 1u;
    state_ = first_state * 0x10DCDu + 1u;
    return (old_state & 0xFFFF0000u) | (first_state >> 16);
}

DropError PickDropLegacy(
    std::span<const DropCumulativeEntry> entries,
    LegacyDropRng& rng,
    DropPickResult& out
) noexcept {
    out = DropPickResult{};

    if (entries.size() > kLegacyDropMaxEntries) {
        return DropError::kTooManyEntries;
    }

    uint64_t previous = 0;
    for (const auto& entry : entries) {
        if (entry.cumulative_weight < previous || entry.cumulative_weight > kLegacyDropDenominator) {
            return DropError::kInvalidArgument;
        }
        previous = entry.cumulative_weight;
    }

    out.raw_draw = rng.Next();
    out.roll = static_cast<uint64_t>(out.raw_draw % kLegacyDropDenominator);

    for (size_t i = 0; i < entries.size(); ++i) {
        if (out.roll < entries[i].cumulative_weight) {
            out.matched = true;
            out.entry_index = i;
            out.item_id = entries[i].item_id;
            break;
        }
    }
    return DropError::kOk;
}

DropError BuildDropTable(
    std::span<const DropWeightEntry> weights,
    uint32_t non_money_multiplier,
    bool legacy_compat,
    std::vector<DropCumulativeEntry>& out_entries,
    uint64_t& out_total_weight
) {
    out_total_weight = 0;
    if (non_money_multiplier == 0) {
        return DropError::kInvalidArgument;
    }
    if (legacy_compat && weights.size() > kLegacyDropMaxEntries) {
        return DropError::kTooManyEntries;
    }

    const uint64_t ceiling = legacy_compat
        ? static_cast<uint64_t>(kLegacyDropDenominator)
        : std::numeric_limits<uint64_t>::max();

    uint64_t total = 0;
    for (const auto& w : weights) {
        const uint64_t factor = (w.item_id / 500u == kMoneyItemClassId)
            ? 1ull
            : static_cast<uint64_t>(non_money_multiplier);
        if (w.weight > (ceiling - total) / factor) {
            return DropError::kWeightOverflow;
        }
        total += w.weight * factor;
    }

    std::vector<DropCumulativeEntry> built;
    built.reserve(weights.size());
    uint64_t running = 0;
    for (const auto& w : weights) {
        const uint64_t factor = (w.item_id / 500u == kMoneyItemClassId)
            ? 1ull
            : static_cast<uint64_t>(non_money_multiplier);
        running += w.weight * factor;
        built.push_back(DropCumulativeEntry{w.item_id, running});
    }

    out_entries = std::move(built);
    out_total_weight = running;
    return DropError::kOk;
}

DropError PickDrop64(
    std::span<const DropCumulativeEntry> entries,
    uint64_t denominator,
    LegacyDropRng& rng,
    DropPickResult& out
) noexcept {
    out = DropPickResult{};
    if (denominator == 0) {
        return DropError::kInvalidArgument;
    }

    uint64_t previous = 0;
    for (const auto& entry : entries) {
        if (entry.cumulative_weight < previous || entry.cumulative_weight > denominator) {
            return DropError::kInvalidArgument;
        }
        previous = entry.cumulative_weight;
    }

    // Combine two 32-bit draws for wide 64-bit distribution when denominator > UINT32_MAX.
    if (denominator <= static_cast<uint64_t>(std::numeric_limits<uint32_t>::max())) {
        out.raw_draw = rng.Next();
        out.roll = static_cast<uint64_t>(out.raw_draw) % denominator;
    } else {
        const uint32_t hi = rng.Next();
        const uint32_t lo = rng.Next();
        out.raw_draw = lo;
        const uint64_t combined = (static_cast<uint64_t>(hi) << 32) | static_cast<uint64_t>(lo);
        out.roll = combined % denominator;
    }

    for (size_t i = 0; i < entries.size(); ++i) {
        if (out.roll < entries[i].cumulative_weight) {
            out.matched = true;
            out.entry_index = i;
            out.item_id = entries[i].item_id;
            break;
        }
    }
    return DropError::kOk;
}

} // namespace nage64
