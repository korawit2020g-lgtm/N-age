#include "nage64/player_rules.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace nage64 {
namespace {

uint16_t Get16(std::span<const uint8_t> b, size_t o) { return static_cast<uint16_t>(b[o] | (b[o + 1] << 8u)); }
uint32_t Get32(std::span<const uint8_t> b, size_t o) { return Get16(b, o) | (static_cast<uint32_t>(Get16(b, o + 2)) << 16u); }

template <class T>
void Put(std::span<uint8_t> b, size_t o, T v) { std::memcpy(b.data() + o, &v, sizeof(v)); }

Packet Make(uint16_t op, size_t size) {
    Packet b(size, 0);
    Put(b, 0, op);
    return b;
}
Packet Reject(uint16_t op, uint16_t reason) {
    Packet b = Make(op, 4);
    Put(b, 2, reason);
    return b;
}
uint16_t Coord(float v) { return static_cast<uint16_t>(std::clamp(std::lround(v * 20.0f), 0L, 65535L)); }

constexpr size_t kSlotSerial = 2, kSlotDurability = 8, kSlotExpiry = 12, kSlotCount = 56, kSlotMaxDurability = 58;
constexpr float kPickUpRange = 10.0f;
constexpr float kItemViewRange = 50.0f;
constexpr uint32_t kMaxMoney = 2'000'000'000u;

} // namespace

Packet EncodePlayerHit(uint32_t attacker, uint16_t act, int32_t hp_left, uint8_t part, uint16_t durability) {
    Packet b = Make(kOpPlayerHit, 17);
    Put(b, 2, attacker);
    Put(b, 6, act);
    Put(b, 9, hp_left);
    b[13] = part;
    Put(b, 14, durability);
    b[16] = 1;
    return b;
}
Packet EncodeWornBroken(uint32_t player, uint8_t slot) {
    Packet b = Make(kOpWornBroken, 7);
    Put(b, 2, player);
    b[6] = slot;
    return b;
}
Packet EncodePlayerDied(uint32_t killer, uint64_t exp_missing) {
    Packet b = Make(kOpPlayerDied, 14);
    Put(b, 2, killer);
    Put(b, 6, exp_missing);
    return b;
}
Packet EncodeSomeoneDied(uint32_t who, uint32_t killer) {
    Packet b = Make(kOpSomeoneDied, 10);
    Put(b, 2, who);
    Put(b, 6, killer);
    return b;
}
Packet EncodeRevived(float x, float z, int32_t hp, uint32_t money_lost) {
    Packet b = Make(kOpRevived, 14);
    Put(b, 2, Coord(x));
    Put(b, 4, Coord(z));
    Put(b, 6, hp);
    Put(b, 10, money_lost);
    return b;
}
Packet EncodeMoveTo(uint8_t direction, float x, float z) {
    Packet b = Make(kOpMoveTo, 7);
    b[2] = direction;
    Put(b, 3, Coord(x));
    Put(b, 5, Coord(z));
    return b;
}
Packet EncodeId(uint16_t op, uint32_t id) {
    Packet b = Make(op, 6);
    Put(b, 2, id);
    return b;
}
Packet EncodeAmount(uint16_t op, uint64_t amount) {
    Packet b = Make(op, 10);
    Put(b, 2, amount);
    return b;
}
Packet EncodeSkillLevel(uint8_t skill, uint8_t level) {
    Packet b = Make(kOpSkillLevel, 4);
    b[2] = skill;
    b[3] = level;
    return b;
}

uint32_t Revive(Progress& p, int max_hp, uint32_t& money) {
    const uint32_t lost = money / 20u;
    money -= lost;
    p.hp = std::max(1, max_hp / 10);
    return lost;
}

std::optional<Packet> HandleHospitalHeal(Progress& p, int max_hp, uint32_t& money, std::span<const uint8_t> packet) {
    if (packet.size() < 2 || Get16(packet, 0) != kOpHospitalHeal) return std::nullopt;
    const uint32_t cost = p.level <= 5 ? 0u : static_cast<uint32_t>(max_hp) * 2u;
    if (p.hp <= 0) return Reject(kOpHospitalHeal + 2, 1);
    if (money < cost) return Reject(kOpHospitalHeal + 2, 2);
    money -= cost;
    p.hp = max_hp;
    return Make(kOpHospitalHeal + 1, 2);
}

void Consume(Progress& p, const Fighter& f, const GearStats& item) {
    if (p.hp <= 0) return;
    p.hp = std::max(p.hp, std::min(p.hp + item.use_hp, f.MaxHp()));
    p.sp = std::max(p.sp, std::min(p.sp + item.use_sp, f.MaxSp()));
    p.stm = std::max(p.stm, std::min(p.stm + item.use_stm, f.MaxStm()));
}

std::optional<Packet> HandleAddStat(Progress& p, std::span<const uint8_t> packet) {
    if (packet.size() < 2) return std::nullopt;
    const uint16_t op = Get16(packet, 0);
    int32_t* stat = nullptr;
    switch (op) {
    case kOpAddStr: stat = &p.str; break;
    case kOpAddDex: stat = &p.dex; break;
    case kOpAddEsp: stat = &p.esp; break;
    case kOpAddSpt: stat = &p.spt; break;
    default: return std::nullopt;
    }
    if (p.lv_points == 0 || *stat >= kMaxStat) return Reject(static_cast<uint16_t>(op + 2), kNoStatPoints);
    --p.lv_points;
    ++*stat;
    return Make(static_cast<uint16_t>(op + 1), 2);
}

Wear WearItem(PlayerInventory& inv, uint8_t slot, int amount) {
    if (slot < 1 || slot > inv.equipment.size()) return {};
    auto& s = inv.equipment[slot - 1u];
    const uint16_t item = Get16(s, 0), left = Get16(s, kSlotDurability);
    if (item == 0) return {};
    if (item / 500u == 88u || Get32(s, kSlotExpiry) != 0) return {left, false}; // rented and costume items do not wear
    if (left > amount) {
        Put(s, kSlotDurability, static_cast<uint16_t>(left - amount));
        return {static_cast<uint16_t>(left - amount), false};
    }
    s.fill(0);
    return {0, true};
}

int WeaponWear(const ActRule& act, Rng& rng) {
    return (act.special != 0 ? 2 : 1) + std::uniform_int_distribution<int>(0, 1)(rng);
}

uint8_t StruckPart(Rng& rng) {
    constexpr uint8_t parts[] = {1, 2, 4, 5, 8, 9};
    return parts[std::uniform_int_distribution<size_t>(0, std::size(parts) - 1)(rng)];
}

Packet EncodeItemAppear(const GroundItem& g) {
    if (g.item == kMoneyItem) {
        Packet b = Make(kOpMoneyAppear, 14);
        Put(b, 2, g.money);
        Put(b, 6, g.handle);
        Put(b, 10, Coord(g.x));
        Put(b, 12, Coord(g.z));
        return b;
    }
    Packet b = Make(kOpItemAppear, 17);
    Put(b, 2, g.item);
    Put(b, 4, g.serial);
    Put(b, 8, g.handle);
    Put(b, 13, Coord(g.x));
    Put(b, 15, Coord(g.z));
    return b;
}

Packet EncodeItemTaken(const GroundItem& g) {
    if (g.item == kMoneyItem) {
        Packet b = Make(kOpMoneyTaken, 10);
        Put(b, 2, g.money);
        Put(b, 6, g.handle);
        return b;
    }
    Packet b = Make(kOpItemTaken, 12);
    Put(b, 2, g.item);
    Put(b, 4, g.serial);
    Put(b, 8, g.handle);
    return b;
}

void GroundItems::DropFrom(const Drop& drop, uint16_t durability, uint32_t serial, uint8_t map_id, float x, float z,
                           std::vector<uint32_t> owners, int64_t now_ms, Rng& rng) {
    if (drop.item == 0) return;
    if (items_.size() >= kMaxGroundItems) items_.erase(items_.begin());
    std::uniform_int_distribution<int> off(-1, 1);
    GroundItem g{};
    g.item = drop.item;
    g.money = drop.money;
    g.handle = next_handle_++;
    if (next_handle_ == 0) next_handle_ = 1;
    g.map_id = map_id;
    g.x = std::max(0.0f, x + static_cast<float>(off(rng)));
    g.z = std::max(0.0f, z + static_cast<float>(off(rng)));
    g.owners = std::move(owners);
    g.dropped_ms = now_ms;
    if (g.item != kMoneyItem) {
        g.serial = serial;
        Put(g.slot, 0, g.item);
        Put(g.slot, kSlotSerial, serial);
        Put(g.slot, kSlotDurability, durability);
        Put(g.slot, kSlotMaxDurability, durability);
        Put(g.slot, kSlotCount, uint16_t{1});
    }
    items_.push_back(std::move(g));
}

void GroundItems::Tick(int64_t now_ms) {
    std::erase_if(items_, [&](const GroundItem& g) {
        const bool food = g.item / 500u == 22u || g.item / 500u == 24u;
        return now_ms - g.dropped_ms >= (food ? kFoodLastsMs : kDropLastsMs);
    });
}

std::optional<Packet> GroundItems::PickUp(PlayerInventory& inv, const ShopTable& items, uint32_t player, uint8_t map_id,
                                          float x, float z, int64_t now_ms, std::span<const uint8_t> p) {
    if (p.size() < 2) return std::nullopt;
    const uint16_t op = Get16(p, 0);
    const bool to_hand = op == kOpPickUp, to_bag = op == kOpPickUpToBag, to_stack = op == kOpPickUpToStack;
    const bool money = op == kOpPickUpMoney;
    if (!to_hand && !to_bag && !to_stack && !money) return std::nullopt;
    const auto refuse = [&](uint16_t reason) {
        return Reject(to_hand ? uint16_t{0x272E} : to_bag ? uint16_t{0x2755} : to_stack ? uint16_t{0x2758} : uint16_t{0x274B}, reason);
    };
    if (p.size() < (money ? 10u : to_hand ? 12u : 13u)) return refuse(kPickUpFailed);
    const uint32_t handle = Get32(p, money ? 2 : to_hand ? 8 : 9);
    const uint16_t item = money ? kMoneyItem : Get16(p, 2);
    const auto it = std::find_if(items_.begin(), items_.end(), [&](const GroundItem& g) { return g.handle == handle; });
    if (it == items_.end() || it->item != item || it->map_id != map_id ||
        std::abs(it->x - x) > kPickUpRange || std::abs(it->z - z) > kPickUpRange) return refuse(kPickUpFailed);
    if (now_ms - it->dropped_ms < kDropOwnedMs && !it->owners.empty() &&
        std::find(it->owners.begin(), it->owners.end(), player) == it->owners.end()) return refuse(kPickUpNotYours);

    Packet reply;
    if (money) {
        if (Get32(p, 6) != it->money || it->money > kMaxMoney - std::min(inv.money, kMaxMoney)) return refuse(kPickUpFailed);
        inv.money += it->money;
        reply = Make(0x2749, 2);
    } else if (to_stack) {
        const ShopItem* known = items.FindItem(item);
        if (p[8] >= inv.bag.size()) return refuse(kPickUpFailed);
        auto& s = inv.bag[p[8]];
        const uint16_t have = Get16(s, kSlotCount);
        if (Get16(s, 0) != item || known == nullptr || have >= known->stack) return refuse(0x1774);
        Put(s, kSlotCount, static_cast<uint16_t>(have + 1));
        reply = Make(0x2757, 2);
    } else {
        if (to_bag && p[8] >= inv.bag.size()) return refuse(kPickUpFailed);
        auto& s = to_hand ? inv.hand : inv.bag[p[8]];
        if (Get16(s, 0) != 0) return refuse(kPickUpFailed);
        s = it->slot;
        if (to_hand) inv.hand_from = 0;
        reply = Make(to_hand ? uint16_t{0x2738} : uint16_t{0x2754}, 2 + it->slot.size());
        std::copy(it->slot.begin(), it->slot.end(), reply.begin() + 2);
    }
    items_.erase(it);
    return reply;
}

std::vector<Packet> GroundItems::Refresh(std::unordered_map<uint32_t, Packet>& known, uint8_t map_id, float x, float z) const {
    std::vector<Packet> out;
    std::unordered_map<uint32_t, Packet> now;
    for (const GroundItem& g : items_) {
        if (g.map_id != map_id || std::hypot(g.x - x, g.z - z) > kItemViewRange) continue;
        const auto it = known.find(g.handle);
        if (it == known.end()) out.push_back(EncodeItemAppear(g));
        now.emplace(g.handle, it == known.end() ? EncodeItemTaken(g) : std::move(it->second));
    }
    for (auto& [handle, taken] : known) {
        if (!now.contains(handle)) out.push_back(std::move(taken));
    }
    known = std::move(now);
    return out;
}

} // namespace nage64
