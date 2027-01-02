#include "nage64/personal_shop.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace nage64 {
namespace {

uint16_t Get16(std::span<const uint8_t> b, size_t off) noexcept {
    return static_cast<uint16_t>(b[off] | (static_cast<uint16_t>(b[off + 1]) << 8u));
}

uint32_t Get32(std::span<const uint8_t> b, size_t off) noexcept {
    return Get16(b, off) | (static_cast<uint32_t>(Get16(b, off + 2)) << 16u);
}

void Put16(std::span<uint8_t> b, size_t off, uint16_t v) noexcept {
    b[off] = static_cast<uint8_t>(v & 0xFFu);
    b[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
}

void Put32(std::span<uint8_t> b, size_t off, uint32_t v) noexcept {
    Put16(b, off, static_cast<uint16_t>(v & 0xFFFFu));
    Put16(b, off + 2, static_cast<uint16_t>(v >> 16u));
}

uint16_t SlotId(const PlayerInventory::Slot& s) noexcept {
    return Get16(s, 0);
}

uint16_t SlotCount(const PlayerInventory::Slot& s) noexcept {
    return SlotId(s) == 0 ? uint16_t{0} : std::max<uint16_t>(Get16(s, 56), 1);
}

void SetSlotCount(PlayerInventory::Slot& s, uint16_t n) noexcept {
    if (n == 0) s.fill(0);
    else Put16(s, 56, n);
}

void PopulateWireSlot(PlayerInventory::Slot& s) noexcept {
    if (Get16(s, 10) == 0) {
        const uint16_t max_dur = Get16(s, 58) != 0 ? Get16(s, 58) : Get16(s, 8);
        Put16(s, 10, max_dur);
    }
}

std::vector<uint8_t> Plain(uint16_t op) {
    std::vector<uint8_t> b(2, 0);
    Put16(b, 0, op);
    return b;
}

std::vector<uint8_t> Reject(uint16_t op, uint16_t reason) {
    std::vector<uint8_t> b(4, 0);
    Put16(b, 0, op);
    Put16(b, 2, reason);
    return b;
}

std::vector<uint8_t> EncodeBannerRaw(uint32_t seller_id, std::string_view title) {
    const size_t len = std::min<size_t>(title.size(), kMaxPersonalShopTitle);
    std::vector<uint8_t> b(7u + len, 0);
    Put16(b, 0, kOpPersonalShopBanner);
    Put32(b, 2, seller_id);
    b[6] = static_cast<uint8_t>(len);
    if (len > 0) std::memcpy(b.data() + 7u, title.data(), len);
    return b;
}

} // namespace

bool IsPersonalShopOpcode(std::span<const uint8_t> packet) noexcept {
    if (packet.size() < 2) return false;
    switch (Get16(packet, 0)) {
    case kOpPersonalShopOpenReq:
    case kOpPersonalShopCloseReq:
    case kOpPersonalShopListReq:
    case kOpPersonalShopUnviewReq:
    case kOpPersonalShopBuyReq:
    case kOpPersonalShopSetupOpenReq:
    case kOpPersonalShopSetupEndReq:
        return true;
    default:
        return false;
    }
}

bool PersonalShopTable::InShop(uint32_t char_id) const noexcept {
    return shops_.find(char_id) != shops_.end();
}

bool PersonalShopTable::InSetup(uint32_t char_id) const noexcept {
    return in_setup_.find(char_id) != in_setup_.end();
}

uint8_t PersonalShopTable::ShopMap(uint32_t char_id) const noexcept {
    const auto it = shops_.find(char_id);
    return it == shops_.end() ? uint8_t{0} : it->second.map_id;
}

const PersonalShopSession* PersonalShopTable::FindShop(uint32_t seller_id) const noexcept {
    const auto it = shops_.find(seller_id);
    return it == shops_.end() ? nullptr : &it->second;
}

std::vector<uint32_t> PersonalShopTable::ActiveSellersOnMap(uint8_t map_id) const {
    std::vector<uint32_t> out;
    for (const auto& [id, s] : shops_) {
        if (s.map_id == map_id) out.push_back(id);
    }
    return out;
}

std::vector<uint8_t> PersonalShopTable::EncodeBanner(uint32_t seller_id) const {
    const auto it = shops_.find(seller_id);
    if (it == shops_.end()) return {};
    return EncodeBannerRaw(seller_id, it->second.title);
}

std::vector<uint8_t> PersonalShopTable::EncodeEndArea(uint32_t seller_id) {
    std::vector<uint8_t> b(6, 0);
    Put16(b, 0, kOpPersonalShopEndArea);
    Put32(b, 2, seller_id);
    return b;
}

std::vector<uint8_t> PersonalShopTable::BuildInspectPacket(const PersonalShopSession& s) {
    std::vector<uint8_t> b(kPersonalShopListSize, 0);
    Put16(b, 0, kOpPersonalShopListOk);
    const size_t n = std::min<size_t>(s.items.size(), kMaxPersonalShopItems);
    b[2] = static_cast<uint8_t>(n);
    for (size_t i = 0; i < kMaxPersonalShopItems; ++i) {
        const size_t off = 3u + i * 65u;
        if (i < n) {
            std::memcpy(b.data() + off, s.items[i].slot_raw.data(), s.items[i].slot_raw.size());
            Put32(b, off + 60u, s.items[i].price);
            b[off + 64u] = s.items[i].sold ? uint8_t{1} : uint8_t{0};
        } else {
            b[off + 64u] = uint8_t{1};
        }
    }
    return b;
}

PersonalShopOutcome PersonalShopTable::SetupOpen(uint32_t char_id, bool in_trade, bool alive) {
    PersonalShopOutcome out;
    if (char_id == 0 || InShop(char_id) || in_trade || !alive) {
        out.notices.push_back({char_id, Reject(kOpPersonalShopSetupOpenRej, kPShopReasonBusy)});
        return out;
    }
    in_setup_.insert(char_id);
    out.notices.push_back({char_id, Plain(kOpPersonalShopSetupOpenOk)});
    return out;
}

PersonalShopOutcome PersonalShopTable::SetupClose(uint32_t char_id) {
    PersonalShopOutcome out;
    if (char_id == 0 || InShop(char_id)) {
        out.notices.push_back({char_id, Reject(kOpPersonalShopSetupEndRej, kPShopReasonBusy)});
        return out;
    }
    in_setup_.erase(char_id);
    out.notices.push_back({char_id, Plain(kOpPersonalShopSetupEndOk)});
    return out;
}

PersonalShopOutcome PersonalShopTable::Open(uint32_t seller_id, uint8_t map_id, const PlayerInventory& seller_inv,
                                            bool in_trade, bool alive, std::span<const uint8_t> packet) {
    PersonalShopOutcome out;
    if (seller_id == 0 || InShop(seller_id) || in_trade || !alive) {
        out.notices.push_back({seller_id, Reject(kOpPersonalShopOpenRej, kPShopReasonBusy)});
        return out;
    }
    if (packet.size() < 104u) {
        out.notices.push_back({seller_id, Reject(kOpPersonalShopOpenRej, kPShopReasonInvalid)});
        return out;
    }
    const uint8_t title_len = packet[2];
    const uint8_t item_count = packet[43];
    if (title_len == 0 || title_len > kMaxPersonalShopTitle || item_count == 0 || item_count > kMaxPersonalShopItems) {
        out.notices.push_back({seller_id, Reject(kOpPersonalShopOpenRej, kPShopReasonInvalid)});
        return out;
    }
    std::string title(reinterpret_cast<const char*>(packet.data() + 3u), title_len);
    while (!title.empty() && title.back() == '\0') title.pop_back();
    if (title.empty()) {
        out.notices.push_back({seller_id, Reject(kOpPersonalShopOpenRej, kPShopReasonInvalid)});
        return out;
    }

    PersonalShopSession session{};
    session.seller_id = seller_id;
    session.map_id = map_id;
    session.title = std::move(title);
    session.items.reserve(item_count);

    std::array<bool, 18> used_bag{};
    std::array<bool, 12> used_storage{};
    uint64_t total_price = 0;
    for (size_t i = 0; i < item_count; ++i) {
        const size_t off = 44u + i * 6u;
        const uint8_t container = packet[off];
        const uint8_t slot_idx = packet[off + 1u];
        const uint32_t price = Get32(packet, off + 2u);
        if (price == 0 || price > kMaxPersonalShopMoney) {
            out.notices.push_back({seller_id, Reject(kOpPersonalShopOpenRej, kPShopReasonInvalid)});
            return out;
        }
        total_price += price;
        if (seller_inv.money > kMaxPersonalShopMoney || total_price > kMaxPersonalShopMoney - seller_inv.money) {
            out.notices.push_back({seller_id, Reject(kOpPersonalShopOpenRej, kPShopReasonOverflow)});
            return out;
        }

        PlayerInventory::Slot raw{};
        if (container == kPersonalShopContainerBag) {
            if (slot_idx >= seller_inv.bag.size() || used_bag[slot_idx]) {
                out.notices.push_back({seller_id, Reject(kOpPersonalShopOpenRej, kPShopReasonInvalid)});
                return out;
            }
            used_bag[slot_idx] = true;
            raw = seller_inv.bag[slot_idx];
        } else if (container == kPersonalShopContainerTItm) {
            if (slot_idx >= seller_inv.storage.size() || used_storage[slot_idx]) {
                out.notices.push_back({seller_id, Reject(kOpPersonalShopOpenRej, kPShopReasonInvalid)});
                return out;
            }
            used_storage[slot_idx] = true;
            raw = seller_inv.storage[slot_idx];
        } else {
            out.notices.push_back({seller_id, Reject(kOpPersonalShopOpenRej, kPShopReasonInvalid)});
            return out;
        }
        if (SlotId(raw) == 0) {
            out.notices.push_back({seller_id, Reject(kOpPersonalShopOpenRej, kPShopReasonInvalid)});
            return out;
        }
        PopulateWireSlot(raw);
        session.items.push_back({container, slot_idx, price, false, raw});
    }

    in_setup_.erase(seller_id);
    out.area_packet = EncodeBannerRaw(seller_id, session.title);
    out.area_map = map_id;
    out.area_seller_id = seller_id;
    out.area_is_open = true;
    shops_.emplace(seller_id, std::move(session));
    out.notices.push_back({seller_id, Plain(kOpPersonalShopOpenOk)});
    return out;
}

PersonalShopOutcome PersonalShopTable::Close(uint32_t seller_id) {
    PersonalShopOutcome out;
    const auto it = shops_.find(seller_id);
    if (it == shops_.end()) {
        out.notices.push_back({seller_id, Reject(kOpPersonalShopCloseRej, kPShopReasonInvalid)});
        return out;
    }
    out.area_map = it->second.map_id;
    out.area_seller_id = seller_id;
    out.area_is_open = false;
    out.area_packet = EncodeEndArea(seller_id);
    shops_.erase(it);
    out.notices.push_back({seller_id, Plain(kOpPersonalShopCloseOk)});
    return out;
}

PersonalShopOutcome PersonalShopTable::Inspect(uint32_t viewer_id, uint32_t seller_id, bool same_map, bool in_range) {
    PersonalShopOutcome out;
    if (viewer_id == 0 || seller_id == 0 || viewer_id == seller_id) {
        out.notices.push_back({viewer_id, Reject(kOpPersonalShopListRej, kPShopReasonInvalid)});
        return out;
    }
    const auto it = shops_.find(seller_id);
    if (it == shops_.end()) {
        out.notices.push_back({viewer_id, Reject(kOpPersonalShopListRej, kPShopReasonInvalid)});
        return out;
    }
    if (!same_map || !in_range) {
        out.notices.push_back({viewer_id, Reject(kOpPersonalShopListRej, kPShopReasonTooFar)});
        return out;
    }
    auto& viewers = it->second.viewers;
    if (std::find(viewers.begin(), viewers.end(), viewer_id) == viewers.end()) {
        if (viewers.size() >= kMaxPersonalShopViewers) {
            out.notices.push_back({viewer_id, Reject(kOpPersonalShopListRej, kPShopReasonFull)});
            return out;
        }
        viewers.push_back(viewer_id);
    }
    out.notices.push_back({viewer_id, BuildInspectPacket(it->second)});
    return out;
}

PersonalShopOutcome PersonalShopTable::CloseInspect(uint32_t viewer_id, uint32_t seller_id) {
    PersonalShopOutcome out;
    const auto it = shops_.find(seller_id);
    if (it == shops_.end()) {
        out.notices.push_back({viewer_id, Reject(kOpPersonalShopUnviewRej, kPShopReasonInvalid)});
        return out;
    }
    auto& viewers = it->second.viewers;
    std::erase(viewers, viewer_id);
    out.notices.push_back({viewer_id, Plain(kOpPersonalShopUnviewOk)});
    return out;
}

void PersonalShopTable::RemoveViewerFromShop(uint32_t viewer_id, uint32_t seller_id) {
    const auto it = shops_.find(seller_id);
    if (it == shops_.end()) return;
    std::erase(it->second.viewers, viewer_id);
}

PersonalShopOutcome PersonalShopTable::Buy(uint32_t buyer_id, uint32_t seller_id, uint8_t shop_slot,
                                           uint8_t container_type, uint8_t dest_slot, bool same_map, bool in_range,
                                           PlayerInventory& buyer_inv, PlayerInventory& seller_inv,
                                           uint32_t& next_serial, const ShopTable* shop_table) {
    PersonalShopOutcome out;
    if (buyer_id == 0 || seller_id == 0 || buyer_id == seller_id) {
        out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonInvalid)});
        return out;
    }
    const auto it = shops_.find(seller_id);
    if (it == shops_.end()) {
        out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonInvalid)});
        return out;
    }
    if (!same_map || !in_range) {
        out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonTooFar)});
        return out;
    }
    PersonalShopSession& s = it->second;
    if (shop_slot >= s.items.size()) {
        out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonInvalid)});
        return out;
    }
    PersonalShopItem& entry = s.items[shop_slot];
    if (entry.sold) {
        out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonSoldOut)});
        return out;
    }
    if (entry.container_type != container_type) {
        out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonInvalid)});
        return out;
    }
    if (buyer_inv.money < entry.price) {
        out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonNoMoney)});
        return out;
    }
    if (seller_inv.money > kMaxPersonalShopMoney || entry.price > kMaxPersonalShopMoney - seller_inv.money) {
        out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonOverflow)});
        return out;
    }

    PlayerInventory::Slot* seller_slot_ptr = nullptr;
    PlayerInventory::Slot* buyer_slot_ptr = nullptr;
    if (container_type == kPersonalShopContainerBag) {
        if (entry.src_slot >= seller_inv.bag.size() || dest_slot >= buyer_inv.bag.size()) {
            out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonInvalid)});
            return out;
        }
        seller_slot_ptr = &seller_inv.bag[entry.src_slot];
        buyer_slot_ptr = &buyer_inv.bag[dest_slot];
        if (SlotId(*seller_slot_ptr) == 0 ||
            SlotId(*seller_slot_ptr) != SlotId(entry.slot_raw) ||
            Get32(*seller_slot_ptr, 2) != Get32(entry.slot_raw, 2) ||
            SlotCount(*seller_slot_ptr) < 1) {
            out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonSoldOut)});
            return out;
        }
        if (SlotId(*buyer_slot_ptr) != 0) {
            const uint16_t item_id = SlotId(*seller_slot_ptr);
            const ShopItem* meta = shop_table ? shop_table->FindItem(item_id) : nullptr;
            const uint8_t max_stack = meta ? meta->stack : uint8_t{1};
            if (SlotId(*buyer_slot_ptr) != item_id || SlotCount(*buyer_slot_ptr) + 1u > max_stack) {
                out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonFull)});
                return out;
            }
        }
    } else if (container_type == kPersonalShopContainerTItm) {
        if (entry.src_slot >= seller_inv.storage.size() || dest_slot >= buyer_inv.storage.size()) {
            out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonInvalid)});
            return out;
        }
        seller_slot_ptr = &seller_inv.storage[entry.src_slot];
        buyer_slot_ptr = &buyer_inv.storage[dest_slot];
        if (SlotId(*seller_slot_ptr) == 0 ||
            SlotId(*seller_slot_ptr) != SlotId(entry.slot_raw) ||
            Get32(*seller_slot_ptr, 2) != Get32(entry.slot_raw, 2) ||
            Get32(*seller_slot_ptr, 16) != Get32(entry.slot_raw, 16)) {
            out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonSoldOut)});
            return out;
        }
        if (SlotId(*buyer_slot_ptr) != 0) {
            out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonFull)});
            return out;
        }
    } else {
        out.notices.push_back({buyer_id, Reject(kOpPersonalShopBuyRej, kPShopReasonInvalid)});
        return out;
    }

    // Atomic commit
    buyer_inv.money -= entry.price;
    seller_inv.money += entry.price;
    PlayerInventory::Slot transferred = *seller_slot_ptr;
    PopulateWireSlot(transferred);

    if (container_type == kPersonalShopContainerBag) {
        const uint16_t src_cnt = SlotCount(*seller_slot_ptr);
        if (src_cnt > 1u) {
            SetSlotCount(*seller_slot_ptr, static_cast<uint16_t>(src_cnt - 1u));
            SetSlotCount(transferred, 1u);
            Put32(transferred, 2, next_serial++);
        } else {
            seller_slot_ptr->fill(0);
            SetSlotCount(transferred, 1u);
        }
        if (SlotId(*buyer_slot_ptr) == 0) {
            *buyer_slot_ptr = transferred;
        } else {
            SetSlotCount(*buyer_slot_ptr, static_cast<uint16_t>(SlotCount(*buyer_slot_ptr) + 1u));
            Put32(*buyer_slot_ptr, 2, Get32(transferred, 2));
        }
    } else {
        seller_slot_ptr->fill(0);
        *buyer_slot_ptr = transferred;
    }

    entry.sold = true;
    out.save_buyer = buyer_id;
    out.save_seller = seller_id;

    // 0x2A8B (68B) to buyer: [op u16][container u8][dest_slot u8][item_raw 60B][buyer_money u32]
    std::vector<uint8_t> buy_ok(68, 0);
    Put16(buy_ok, 0, kOpPersonalShopBuyOk);
    buy_ok[2] = container_type;
    buy_ok[3] = dest_slot;
    std::memcpy(buy_ok.data() + 4u, transferred.data(), transferred.size());
    Put32(buy_ok, 64u, buyer_inv.money);
    out.notices.push_back({buyer_id, std::move(buy_ok)});

    // 0x2A8D (15B) to seller and all active viewers
    std::vector<uint8_t> sold_pkt(15, 0);
    Put16(sold_pkt, 0, kOpPersonalShopSoldNotify);
    Put32(sold_pkt, 2, buyer_id);
    Put32(sold_pkt, 6, seller_id);
    sold_pkt[10] = shop_slot;
    Put32(sold_pkt, 11, seller_inv.money);
    out.notices.push_back({seller_id, sold_pkt});
    for (uint32_t vid : s.viewers) {
        if (vid != seller_id) out.notices.push_back({vid, sold_pkt});
    }

    const bool all_sold = std::all_of(s.items.begin(), s.items.end(), [](const PersonalShopItem& x) { return x.sold; });
    if (all_sold) {
        out.area_map = s.map_id;
        out.area_seller_id = seller_id;
        out.area_is_open = false;
        out.area_packet = EncodeEndArea(seller_id);
        shops_.erase(it);
        out.notices.push_back({seller_id, Plain(kOpPersonalShopCloseOk)});
    }
    return out;
}

PersonalShopOutcome PersonalShopTable::ForceClose(uint32_t char_id, bool notify_seller_close_ok) {
    PersonalShopOutcome out;
    if (char_id == 0) return out;
    in_setup_.erase(char_id);
    for (auto& [sid, shop] : shops_) {
        std::erase(shop.viewers, char_id);
    }
    const auto it = shops_.find(char_id);
    if (it != shops_.end()) {
        out.area_map = it->second.map_id;
        out.area_seller_id = char_id;
        out.area_is_open = false;
        out.area_packet = EncodeEndArea(char_id);
        shops_.erase(it);
        if (notify_seller_close_ok) {
            out.notices.push_back({char_id, Plain(kOpPersonalShopCloseOk)});
        }
    }
    return out;
}

} // namespace nage64
