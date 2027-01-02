#include "nage64/upgrade_rules.hpp"

#include <algorithm>
#include <cstring>

#include "nage64/tsv.hpp"

namespace nage64 {
namespace {

uint16_t Get16(std::span<const uint8_t> b, size_t off) noexcept {
    return static_cast<uint16_t>(b[off] | (static_cast<uint16_t>(b[off + 1]) << 8u));
}

void Put16(std::vector<uint8_t>& b, size_t off, uint16_t v) noexcept {
    b[off] = static_cast<uint8_t>(v & 0xFFu);
    b[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
}

void Put32(std::vector<uint8_t>& b, size_t off, uint32_t v) noexcept {
    b[off] = static_cast<uint8_t>(v & 0xFFu);
    b[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
    b[off + 2] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
    b[off + 3] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
}

uint16_t SlotId(const PlayerInventory::Slot& s) noexcept {
    return static_cast<uint16_t>(s[0] | (static_cast<uint16_t>(s[1]) << 8u));
}

void SetSlotId(PlayerInventory::Slot& s, uint16_t id) noexcept {
    s[0] = static_cast<uint8_t>(id & 0xFFu);
    s[1] = static_cast<uint8_t>((id >> 8u) & 0xFFu);
}

std::vector<uint8_t> EncodeRej(uint16_t reason, uint32_t money) {
    std::vector<uint8_t> b(8, 0);
    Put16(b, 0, kOpUpgradeRej);
    Put16(b, 2, reason);
    Put32(b, 4, money);
    return b;
}

std::vector<uint8_t> EncodeOk(uint8_t result, uint8_t slot, const PlayerInventory::Slot& item, uint32_t money) {
    std::vector<uint8_t> b(68, 0);
    Put16(b, 0, kOpUpgradeOk);
    b[2] = result;
    b[3] = slot;
    std::memcpy(b.data() + 4, item.data(), item.size());
    Put32(b, 64, money);
    return b;
}

std::vector<uint8_t> EncodeNotice(uint16_t item_id, std::string_view name) {
    const size_t n = std::min<size_t>(name.size(), 16u);
    std::vector<uint8_t> b(5u + n, 0);
    Put16(b, 0, kOpUpgradeNotice);
    Put16(b, 2, item_id);
    b[4] = static_cast<uint8_t>(n);
    if (n > 0) std::memcpy(b.data() + 5, name.data(), n);
    return b;
}

void ConsumeOne(PlayerInventory::Slot& stone) noexcept {
    if (stone[6] > 1) {
        stone[6] = static_cast<uint8_t>(stone[6] - 1);
    } else {
        stone.fill(0);
    }
}

} // namespace

bool UpgradeTable::ParseProbs(std::string_view tsv, std::string& error) {
    probs_.clear();
    const bool ok = ReadTsv(tsv, "level\trating\tup_min\tup_max\tsame_min\tsame_max\tlost_min\tlost_max\tcost", 9, error,
        [&](const std::vector<std::string_view>& c) -> const char* {
            LegacyUpgradeProb p{};
            if (!TsvNumber(c[0], 0, 20, p.cur_level)) return "bad level";
            if (!TsvNumber(c[1], 1, 1000000, p.rating)) return "bad rating";
            if (!TsvNumber(c[2], 0, 1000000, p.up_min) || !TsvNumber(c[3], 0, 1000000, p.up_max)) return "bad up range";
            if (!TsvNumber(c[4], 0, 1000000, p.same_min) || !TsvNumber(c[5], 0, 1000000, p.same_max)) return "bad same range";
            if (!TsvNumber(c[6], 0, 1000000, p.lost_min) || !TsvNumber(c[7], 0, 1000000, p.lost_max)) return "bad lost range";
            if (!TsvNumber(c[8], 0, 2000000000LL, p.cost)) return "bad cost";
            probs_[p.cur_level] = p;
            return nullptr;
        });
    return ok && !probs_.empty();
}

bool UpgradeTable::ParseChains(std::string_view tsv, std::string& error) {
    chains_.clear();
    const bool ok = ReadTsv(tsv, "item_id\tnext_id\tcur_level", 3, error,
        [&](const std::vector<std::string_view>& c) -> const char* {
            uint16_t id = 0, next_id = 0, lv = 0;
            if (!TsvNumber(c[0], 1, 65535, id) || !TsvNumber(c[1], 1, 65535, next_id) || !TsvNumber(c[2], 0, 20, lv))
                return "bad upgrade chain row";
            chains_[id] = UpgradeStep{next_id, lv};
            return nullptr;
        });
    return ok && !chains_.empty();
}

bool UpgradeTable::ParseStones(std::string_view tsv, std::string& error) {
    stones_.clear();
    const bool ok = ReadTsv(tsv, "item_id\tstone_type", 2, error,
        [&](const std::vector<std::string_view>& c) -> const char* {
            uint16_t id = 0;
            uint8_t st = 0;
            if (!TsvNumber(c[0], 1, 65535, id) || !TsvNumber(c[1], 1, 10, st))
                return "bad upgrade stone row";
            stones_[id] = st;
            return nullptr;
        });
    return ok && !stones_.empty();
}

const LegacyUpgradeProb* UpgradeTable::FindProb(uint16_t cur_level) const noexcept {
    const auto it = probs_.find(cur_level);
    return it == probs_.end() ? nullptr : &it->second;
}

const UpgradeStep* UpgradeTable::FindStep(uint16_t item_id) const noexcept {
    const auto it = chains_.find(item_id);
    return it == chains_.end() ? nullptr : &it->second;
}

uint8_t UpgradeTable::StoneType(uint16_t item_id) const noexcept {
    const auto it = stones_.find(item_id);
    return it == stones_.end() ? uint8_t{0} : it->second;
}

bool IsUpgradeOpcode(std::span<const uint8_t> packet) noexcept {
    return packet.size() >= 2 && Get16(packet, 0) == kOpUpgradeReq;
}

std::optional<UpgradeReply> HandleUpgradePacket(
    PlayerInventory& inv,
    const UpgradeTable& table,
    std::string_view char_name,
    std::span<const uint8_t> p,
    uint32_t roll_seed
) {
    if (p.size() < 2 || Get16(p, 0) != kOpUpgradeReq) return std::nullopt;
    if (p.size() < 8) return UpgradeReply{EncodeRej(kUpgradeErrBadSlot, inv.money), {}, false};
    const uint8_t target_slot = p[6];
    const uint8_t stone_slot = p[7];
    if (target_slot >= inv.bag.size() || stone_slot >= inv.bag.size() || target_slot == stone_slot) {
        return UpgradeReply{EncodeRej(kUpgradeErrBadSlot, inv.money), {}, false};
    }
    auto& target = inv.bag[target_slot];
    auto& stone = inv.bag[stone_slot];
    const uint16_t item_id = SlotId(target);
    const uint16_t stone_id = SlotId(stone);
    if (item_id == 0) return UpgradeReply{EncodeRej(kUpgradeErrBadItem, inv.money), {}, false};

    const UpgradeStep* step = table.FindStep(item_id);
    if (step == nullptr) return UpgradeReply{EncodeRej(kUpgradeErrBadItem, inv.money), {}, false};
    if (step->cur_level >= 10u) return UpgradeReply{EncodeRej(kUpgradeErrMaxLv, inv.money), {}, false};

    const uint8_t st = table.StoneType(stone_id);
    if (st == 0 || (step->cur_level < 3u && st == 3u) || (step->cur_level >= 3u && st == 2u)) {
        return UpgradeReply{EncodeRej(kUpgradeErrBadGem, inv.money), {}, false};
    }

    const LegacyUpgradeProb* prob = table.FindProb(step->cur_level);
    if (prob == nullptr || prob->rating <= 0) {
        return UpgradeReply{EncodeRej(kUpgradeErrMaxLv, inv.money), {}, false};
    }
    if (inv.money < prob->cost) {
        return UpgradeReply{EncodeRej(kUpgradeErrNoMoney, inv.money), {}, false};
    }

    inv.money -= prob->cost;
    ConsumeOne(stone);

    const int32_t roll = static_cast<int32_t>(roll_seed % static_cast<uint32_t>(prob->rating + 1));
    if (roll >= prob->up_min && roll <= prob->up_max) {
        SetSlotId(target, step->next_item_id);
        std::vector<uint8_t> bcast;
        if (step->cur_level + 1u >= 7u) {
            bcast = EncodeNotice(step->next_item_id, char_name);
        }
        return UpgradeReply{EncodeOk(0u, target_slot, target, inv.money), std::move(bcast), true};
    }
    if (roll >= prob->same_min && roll <= prob->same_max) {
        return UpgradeReply{EncodeOk(1u, target_slot, target, inv.money), {}, true};
    }
    // Broken: destroy item and send 0x29B4 reason 0x0B.
    target.fill(0);
    return UpgradeReply{EncodeRej(kUpgradeErrBroken, inv.money), {}, true};
}

} // namespace nage64
