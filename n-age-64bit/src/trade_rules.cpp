#include "nage64/trade_rules.hpp"

#include <algorithm>
#include <cstring>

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

std::vector<uint8_t> Simple(uint16_t op) {
    std::vector<uint8_t> b(2, 0);
    Put16(b, 0, op);
    return b;
}

std::vector<uint8_t> Reason(uint16_t op, uint16_t r) {
    std::vector<uint8_t> b(4, 0);
    Put16(b, 0, op);
    Put16(b, 2, r);
    return b;
}

std::vector<uint8_t> WithU32(uint16_t op, uint32_t v) {
    std::vector<uint8_t> b(6, 0);
    Put16(b, 0, op);
    Put32(b, 2, v);
    return b;
}

std::vector<uint8_t> EncodePeerItem(const PlayerInventory::Slot& raw, uint8_t x, uint8_t y) {
    std::vector<uint8_t> b(64, 0);
    Put16(b, 0, kOpTradePeerItem);
    std::memcpy(b.data() + 2, raw.data(), raw.size());
    b[62] = x;
    b[63] = y;
    return b;
}

bool PutIntoFirstFreeBag(PlayerInventory& inv, const PlayerInventory::Slot& item, uint8_t preferred) noexcept {
    if (preferred < inv.bag.size() && SlotId(inv.bag[preferred]) == 0) {
        inv.bag[preferred] = item;
        return true;
    }
    for (auto& s : inv.bag) {
        if (SlotId(s) == 0) {
            s = item;
            return true;
        }
    }
    return false;
}

} // namespace

bool IsTradeOpcode(std::span<const uint8_t> packet) noexcept {
    if (packet.size() < 2) return false;
    switch (Get16(packet, 0)) {
    case kOpTradeStartReq:
    case kOpTradeEndReq:
    case kOpTradeCheckOnReq:
    case kOpTradeCheckOffReq:
    case kOpTradeAddItemReq:
    case kOpTradeAttachOk:
    case kOpTradeAttachFail:
    case kOpTradeSetMoneyReq:
    case kOpTradeFlagReq:
        return true;
    default:
        return false;
    }
}

bool TradeTable::InTrade(uint32_t char_id) const noexcept {
    return by_char_.find(char_id) != by_char_.end();
}

uint32_t TradeTable::PeerOf(uint32_t char_id) const noexcept {
    const auto it = by_char_.find(char_id);
    if (it == by_char_.end()) return 0;
    const auto sit = sessions_.find(it->second);
    if (sit == sessions_.end()) return 0;
    return sit->second.a.char_id == char_id ? sit->second.b.char_id : sit->second.a.char_id;
}

void TradeTable::SetAllowTrade(uint32_t char_id, bool allow) noexcept {
    allow_flag_[char_id] = allow;
}

bool TradeTable::AllowsTrade(uint32_t char_id) const noexcept {
    const auto it = allow_flag_.find(char_id);
    return it == allow_flag_.end() ? true : it->second;
}

void TradeTable::ReturnItems(const std::vector<OfferItem>& items, PlayerInventory& owner) noexcept {
    for (const auto& item : items) {
        if (!PutIntoFirstFreeBag(owner, item.raw, 0xFFu) && SlotId(owner.hand) == 0) {
            owner.hand = item.raw;
        }
    }
}

bool TradeTable::CanPlaceItems(const PlayerInventory& target, const std::vector<OfferItem>& items) noexcept {
    size_t free_slots = 0;
    for (const auto& s : target.bag) {
        if (SlotId(s) == 0) ++free_slots;
    }
    return free_slots >= items.size();
}

void TradeTable::PlaceItems(PlayerInventory& target, const std::vector<OfferItem>& items) noexcept {
    for (const auto& item : items) {
        (void)PutIntoFirstFreeBag(target, item.raw, item.preferred_dest);
    }
}

TradeOutcome TradeTable::Start(uint32_t from_id, uint32_t target_id, bool target_online, bool in_range) {
    TradeOutcome out;
    if (from_id == 0 || target_id == 0 || from_id == target_id) {
        out.notices.push_back({from_id, Reason(kOpTradeStartRej, kTradeReasonInvalid)});
        return out;
    }
    if (!target_online) {
        out.notices.push_back({from_id, Reason(kOpTradeStartRej, kTradeReasonInvalid)});
        return out;
    }
    if (!in_range) {
        out.notices.push_back({from_id, Reason(kOpTradeStartRej, kTradeReasonTooFar)});
        return out;
    }
    if (!AllowsTrade(target_id)) {
        out.notices.push_back({from_id, Reason(kOpTradeStartRej, kTradeReasonRefused)});
        return out;
    }
    if (InTrade(from_id) || InTrade(target_id)) {
        out.notices.push_back({from_id, Reason(kOpTradeStartRej, kTradeReasonBusy)});
        return out;
    }
    const uint32_t sid = next_id_++;
    Session s{};
    s.id = sid;
    s.a.char_id = from_id;
    s.b.char_id = target_id;
    sessions_.emplace(sid, std::move(s));
    by_char_[from_id] = sid;
    by_char_[target_id] = sid;
    out.notices.push_back({from_id, Simple(kOpTradeStartOk)});
    out.notices.push_back({target_id, WithU32(kOpTradeStartNotify, from_id)});
    return out;
}

TradeOutcome TradeTable::FinishCancel(uint32_t session_id, uint32_t caller_id, bool notify_caller,
                                      PlayerInventory* caller_inv, PlayerInventory* peer_inv) {
    TradeOutcome out;
    const auto sit = sessions_.find(session_id);
    if (sit == sessions_.end()) {
        if (notify_caller) out.notices.push_back({caller_id, Simple(kOpTradeEndRej)});
        return out;
    }
    const Session s = std::move(sit->second);
    sessions_.erase(sit);
    by_char_.erase(s.a.char_id);
    by_char_.erase(s.b.char_id);

    const bool caller_is_a = (s.a.char_id == caller_id);
    const Side& cs = caller_is_a ? s.a : s.b;
    const Side& ps = caller_is_a ? s.b : s.a;
    if (caller_inv != nullptr && !cs.items.empty()) {
        ReturnItems(cs.items, *caller_inv);
        out.save_a = cs.char_id;
    }
    if (peer_inv != nullptr && !ps.items.empty()) {
        ReturnItems(ps.items, *peer_inv);
        out.save_b = ps.char_id;
    }
    if (notify_caller) out.notices.push_back({cs.char_id, Simple(kOpTradeEndOk)});
    out.notices.push_back({ps.char_id, Simple(kOpTradeEndNotify)});
    return out;
}

TradeOutcome TradeTable::Cancel(uint32_t char_id, PlayerInventory* self_inv, PlayerInventory* peer_inv) {
    const auto it = by_char_.find(char_id);
    if (it == by_char_.end()) {
        return {{{char_id, Simple(kOpTradeEndRej)}}, 0, 0, false};
    }
    return FinishCancel(it->second, char_id, true, self_inv, peer_inv);
}

TradeOutcome TradeTable::Disconnect(uint32_t char_id, PlayerInventory* self_inv, PlayerInventory* peer_inv) {
    allow_flag_.erase(char_id);
    const auto it = by_char_.find(char_id);
    if (it == by_char_.end()) return {};
    return FinishCancel(it->second, char_id, false, self_inv, peer_inv);
}

TradeOutcome TradeTable::AddItem(uint32_t char_id, PlayerInventory& self_inv, uint8_t board_slot, uint8_t x, uint8_t y) {
    TradeOutcome out;
    const auto it = by_char_.find(char_id);
    if (it == by_char_.end()) {
        out.notices.push_back({char_id, Reason(kOpTradeAddItemRej, kTradeReasonInvalid)});
        return out;
    }
    Session& s = sessions_.at(it->second);
    Side& self = (s.a.char_id == char_id) ? s.a : s.b;
    Side& peer = (s.a.char_id == char_id) ? s.b : s.a;
    if (SlotId(self_inv.hand) == 0) {
        out.notices.push_back({char_id, Reason(kOpTradeAddItemRej, kTradeReasonNoItem)});
        return out;
    }
    if (self.items.size() >= kMaxTradeItems) {
        out.notices.push_back({char_id, Reason(kOpTradeAddItemRej, kTradeReasonBagFull)});
        return out;
    }
    OfferItem offer{};
    offer.board_slot = board_slot;
    offer.x = x;
    offer.y = y;
    offer.raw = self_inv.hand;
    self_inv.hand.fill(0);
    self_inv.hand_from = 0;
    self.items.push_back(offer);
    self.ready = false;
    peer.ready = false;
    out.save_a = char_id;
    out.notices.push_back({char_id, Simple(kOpTradeAddItemOk)});
    out.notices.push_back({peer.char_id, EncodePeerItem(offer.raw, x, y)});
    return out;
}

TradeOutcome TradeTable::AttachAck(uint32_t char_id, bool ok, uint8_t preferred_bag_slot) {
    TradeOutcome out;
    const auto it = by_char_.find(char_id);
    if (it == by_char_.end()) return out;
    Session& s = sessions_.at(it->second);
    Side& peer = (s.a.char_id == char_id) ? s.b : s.a;
    if (ok) {
        for (auto& item : peer.items) {
            if (item.preferred_dest == 0xFFu) {
                item.preferred_dest = preferred_bag_slot;
                break;
            }
        }
    } else {
        s.a.ready = false;
        s.b.ready = false;
    }
    return out;
}

TradeOutcome TradeTable::SetMoney(uint32_t char_id, const PlayerInventory& self_inv, uint32_t amount) {
    TradeOutcome out;
    const auto it = by_char_.find(char_id);
    if (it == by_char_.end()) {
        out.notices.push_back({char_id, Reason(kOpTradeSetMoneyRej, kTradeReasonInvalid)});
        return out;
    }
    if (amount > kMaxTradeMoney || amount > self_inv.money) {
        out.notices.push_back({char_id, Reason(kOpTradeSetMoneyRej, kTradeReasonNoMoney)});
        return out;
    }
    Session& s = sessions_.at(it->second);
    Side& self = (s.a.char_id == char_id) ? s.a : s.b;
    Side& peer = (s.a.char_id == char_id) ? s.b : s.a;
    self.money = amount;
    self.ready = false;
    peer.ready = false;
    out.notices.push_back({char_id, Simple(kOpTradeSetMoneyOk)});
    out.notices.push_back({peer.char_id, WithU32(kOpTradePeerMoney, amount)});
    return out;
}

TradeOutcome TradeTable::CheckOff(uint32_t char_id) {
    TradeOutcome out;
    const auto it = by_char_.find(char_id);
    if (it == by_char_.end()) {
        out.notices.push_back({char_id, Reason(kOpTradeCheckOffRej, kTradeReasonInvalid)});
        return out;
    }
    Session& s = sessions_.at(it->second);
    Side& self = (s.a.char_id == char_id) ? s.a : s.b;
    Side& peer = (s.a.char_id == char_id) ? s.b : s.a;
    self.ready = false;
    out.notices.push_back({char_id, Simple(kOpTradeCheckOffOk)});
    out.notices.push_back({peer.char_id, Simple(kOpTradePeerCheckOff)});
    return out;
}

TradeOutcome TradeTable::CheckOn(uint32_t char_id, PlayerInventory& self_inv, PlayerInventory& peer_inv) {
    TradeOutcome out;
    const auto it = by_char_.find(char_id);
    if (it == by_char_.end()) {
        out.notices.push_back({char_id, Reason(kOpTradeCheckOnRej, kTradeReasonInvalid)});
        return out;
    }
    const uint32_t sid = it->second;
    Session& s = sessions_.at(sid);
    const bool self_is_a = (s.a.char_id == char_id);
    Side& self = self_is_a ? s.a : s.b;
    Side& peer = self_is_a ? s.b : s.a;

    if (self.money > self_inv.money) {
        out.notices.push_back({char_id, Reason(kOpTradeCheckOnRej, kTradeReasonNoMoney)});
        return out;
    }
    if (!peer.ready) {
        self.ready = true;
        out.notices.push_back({char_id, Simple(kOpTradeCheckOnOk)});
        out.notices.push_back({peer.char_id, Simple(kOpTradePeerCheckOn)});
        return out;
    }

    // Both ready: validate atomically before touching either inventory or sending OK.
    if (peer.money > peer_inv.money) {
        out.notices.push_back({char_id, Reason(kOpTradeCheckOnRej, kTradeReasonNoMoney)});
        return out;
    }
    const uint64_t self_after = static_cast<uint64_t>(self_inv.money - self.money) + peer.money;
    const uint64_t peer_after = static_cast<uint64_t>(peer_inv.money - peer.money) + self.money;
    if (self_after > kMaxTradeMoney || peer_after > kMaxTradeMoney) {
        out.notices.push_back({char_id, Reason(kOpTradeCheckOnRej, kTradeReasonOverflow)});
        return out;
    }
    if (!CanPlaceItems(self_inv, peer.items) || !CanPlaceItems(peer_inv, self.items)) {
        out.notices.push_back({char_id, Reason(kOpTradeCheckOnRej, kTradeReasonBagFull)});
        return out;
    }

    // Commit atomic swap.
    self_inv.money = static_cast<uint32_t>(self_after);
    peer_inv.money = static_cast<uint32_t>(peer_after);
    PlaceItems(self_inv, peer.items);
    PlaceItems(peer_inv, self.items);

    const uint32_t a_id = s.a.char_id;
    const uint32_t b_id = s.b.char_id;
    sessions_.erase(sid);
    by_char_.erase(a_id);
    by_char_.erase(b_id);

    out.save_a = a_id;
    out.save_b = b_id;
    out.completed = true;
    out.notices.push_back({char_id, Simple(kOpTradeCheckOnOk)});
    out.notices.push_back({peer.char_id, Simple(kOpTradePeerCheckOn)});
    out.notices.push_back({a_id, Simple(kOpTradeComplete)});
    out.notices.push_back({b_id, Simple(kOpTradeComplete)});
    return out;
}

} // namespace nage64
