#include "nage64/npc_shop.hpp"
#include "nage64/tsv.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace nage64 {
namespace {

using Slot = PlayerInventory::Slot;

uint16_t Get16(std::span<const uint8_t> b, size_t o) {
    return static_cast<uint16_t>(b[o] | (static_cast<unsigned>(b[o + 1]) << 8u));
}
uint32_t Get32(std::span<const uint8_t> b, size_t o) {
    return Get16(b, o) | (static_cast<uint32_t>(Get16(b, o + 2)) << 16u);
}
void Put16(std::span<uint8_t> b, size_t o, uint16_t v) {
    b[o] = static_cast<uint8_t>(v & 0xFFu);
    b[o + 1] = static_cast<uint8_t>(v >> 8u);
}
void Put32(std::span<uint8_t> b, size_t o, uint32_t v) {
    Put16(b, o, static_cast<uint16_t>(v & 0xFFFFu));
    Put16(b, o + 2, static_cast<uint16_t>(v >> 16u));
}

uint16_t Id(const Slot& s) { return Get16(s, 0); }
uint16_t Count(const Slot& s) { return Id(s) == 0 ? uint16_t{0} : std::max<uint16_t>(Get16(s, 56), 1); }
void SetCount(Slot& s, uint16_t n) {
    if (n == 0) s.fill(0);
    else Put16(s, 56, n);
}

// Every refusal carries a reason; 0 shows no message of its own.
std::vector<uint8_t> Reject(uint16_t op, uint16_t reason = 0) {
    std::vector<uint8_t> b(4, 0);
    Put16(b, 0, op);
    Put16(b, 2, reason);
    return b;
}
std::vector<uint8_t> Plain(uint16_t op) {
    std::vector<uint8_t> b(2, 0);
    Put16(b, 0, op);
    return b;
}

constexpr uint32_t kMaxShopMoney = 2'000'000'000u;

bool IsBoxItemId(uint16_t id) noexcept {
    return id >= 42501u && id <= 42507u;
}

uint16_t BoxIdForItem(uint16_t id, const ShopItem& it) noexcept {
    if (IsBoxItemId(id)) return id;
    if (id >= 11000u && id < 12000u) return 42502u; // Food Box
    if (id >= 12000u && id < 13000u) return 42503u; // Medicine Box
    if (it.body_slot == 1u || it.body_slot == 4u || it.body_slot == 6u || it.body_slot == 7u) return 42504u; // Accessory Box
    if (it.body_slot == 2u || it.body_slot == 5u || it.body_slot == 8u || it.body_slot == 9u) return 42505u; // Clothing Box
    if (it.body_slot == 3u) return 42506u; // Weaponry Box
    return 42507u; // Rare Box
}

// The client only opens its shop window for these.
bool IsShopRole(uint8_t role) {
    constexpr uint8_t ok[] = {1, 3, 5, 6, 7, 8, 9, 10};
    return std::find(std::begin(ok), std::end(ok), role) != std::end(ok);
}

std::vector<uint8_t> StorePage(const Shop& shop, size_t start) {
    if (start >= shop.items.size()) return Reject(kOpStoreListReject, 10);
    const size_t n = std::min(kStorePageItems, shop.items.size() - start);
    std::vector<uint8_t> b(3 + 9 * n, 0);
    Put16(b, 0, kOpStoreListOk);
    b[2] = static_cast<uint8_t>(n);
    for (size_t i = 0; i < n; ++i) {
        const size_t o = 3 + 9 * i;
        Put16(b, o, shop.items[start + i].id);
        b[o + 2] = static_cast<uint8_t>(kSellPercent);
        b[o + 3] = 100; // buy price, percent of the item table
        Put16(b, o + 4, 9); // stock. The client miscounts stacks of 10 and more, so 9 per purchase
        Put16(b, o + 6, 9); // full stock
    }
    return b;
}

// item .. price stack slot durability
const char* ReadItem(std::string_view id, std::string_view price, std::string_view stack, std::string_view slot,
                     std::string_view durability, ShopItem& it) {
    if (!TsvNumber(id, 1, 65535, it.id)) return "bad item";
    if (!TsvNumber(price, 0, 2'000'000'000, it.price)) return "bad price";
    if (!TsvNumber(stack, 1, 255, it.stack)) return "bad stack";
    if (!TsvNumber(slot, 0, 9, it.body_slot)) return "bad slot";
    if (!TsvNumber(durability, 0, 65535, it.durability)) return "bad durability";
    return nullptr;
}

} // namespace

bool ShopTable::Parse(std::string_view text, std::string& error) {
    std::vector<Shop> shops;
    std::unordered_map<uint16_t, ShopItem> items;
    const auto row = [&](const std::vector<std::string_view>& f) -> const char* {
        uint8_t role = 0;
        ShopItem it{};
        if (f[0].empty()) return "npc is empty";
        if (!TsvNumber(f[1], 1, 255, role) || !IsShopRole(role)) return "role is not a shop";
        if (const char* why = ReadItem(f[2], f[4], f[5], f[6], f[7], it)) return why;
        it.usable = it.body_slot == 0;
        auto shop = std::find_if(shops.begin(), shops.end(), [&](const Shop& s) { return s.npc == f[0]; });
        if (shop == shops.end()) {
            shops.push_back({std::string(f[0]), role, {}});
            shop = shops.end() - 1;
        }
        if (shop->role != role) return "one npc has two roles";
        // The client has room for 96 items, and finds an item in the list by its id.
        if (shop->items.size() >= 90) return "more than 90 items in one shop";
        if (std::any_of(shop->items.begin(), shop->items.end(), [&](const ShopItem& x) { return x.id == it.id; }))
            return "item listed twice in one shop";
        const auto [known, fresh] = items.emplace(it.id, it);
        if (!fresh && (known->second.price != it.price || known->second.stack != it.stack ||
                       known->second.body_slot != it.body_slot || known->second.durability != it.durability))
            return "item differs from its other shop";
        shop->items.push_back(it);
        return nullptr;
    };
    if (!ReadTsv(text, "npc\trole\titem\tname\tprice\tstack\tslot\tdurability", 8, error, row)) return false;
    shops_ = std::move(shops);
    items_ = std::move(items);
    return true;
}

bool ShopTable::ParseItems(std::string_view text, std::string& error) {
    std::unordered_map<uint16_t, ShopItem> items;
    const auto row = [&](const std::vector<std::string_view>& f) -> const char* {
        ShopItem it{};
        if (const char* why = ReadItem(f[0], f[2], f[3], f[4], f[5], it)) return why;
        uint8_t usable = 0;
        if (!TsvNumber(f[6], 0, 1, usable)) return "usable must be 0 or 1";
        it.usable = usable != 0;
        return items.emplace(it.id, it).second ? nullptr : "item listed twice";
    };
    if (!ReadTsv(text, "item\tname\tprice\tstack\tslot\tdurability\tusable", 7, error, row)) return false;
    catalog_ = std::move(items);
    return true;
}

const Shop* ShopTable::FindByNpc(std::string_view npc) const noexcept {
    for (const auto& s : shops_) {
        if (s.npc == npc) return &s;
    }
    return nullptr;
}

const ShopItem* ShopTable::FindItem(uint16_t id) const noexcept {
    if (const auto it = items_.find(id); it != items_.end()) return &it->second;
    const auto it = catalog_.find(id);
    return it == catalog_.end() ? nullptr : &it->second;
}

const Shop* ShopTable::FindForSpawn(std::string_view npc, uint8_t map_id) const noexcept {
    const Shop* own = FindByNpc(std::string(npc) + "@" + std::to_string(map_id));
    return own != nullptr ? own : FindByNpc(npc);
}

PlayerInventory PlayerInventory::From(const EnterWorldSnapshot& snap) {
    PlayerInventory inv{};
    static_assert(sizeof(inv.equipment) == sizeof(snap.equipment) &&
                  sizeof(inv.bag) == sizeof(snap.bag) &&
                  sizeof(inv.storage) == sizeof(snap.storage));
    std::memcpy(inv.equipment.data(), snap.equipment.data(), sizeof(inv.equipment));
    std::memcpy(inv.bag.data(), snap.bag.data(), sizeof(inv.bag));
    std::memcpy(inv.storage.data(), snap.storage.data(), sizeof(inv.storage));
    inv.hand = snap.hand;
    inv.money = static_cast<uint32_t>(std::min<uint64_t>(snap.money, 0xFFFFFFFFu));
    inv.bank_money = static_cast<uint32_t>(std::min<uint64_t>(snap.bank_money, 0xFFFFFFFFu));
    return inv;
}

void PlayerInventory::ApplyTo(EnterWorldSnapshot& snap) {
    if (Id(hand) != 0) {
        const auto free = std::find_if(bag.begin(), bag.end(), [](const Slot& s) { return Id(s) == 0; });
        if (free != bag.end()) *free = hand;
        else if (hand_from != 0 && Id(equipment[hand_from - 1u]) == 0) equipment[hand_from - 1u] = hand;
        else return ApplyFull(snap);
        hand.fill(0);
        hand_from = 0;
    }
    ApplyFull(snap);
}

void PlayerInventory::ApplyFull(EnterWorldSnapshot& snap) const {
    std::memcpy(snap.equipment.data(), equipment.data(), sizeof(equipment));
    std::memcpy(snap.bag.data(), bag.data(), sizeof(bag));
    std::memcpy(snap.storage.data(), storage.data(), sizeof(storage));
    snap.hand = hand;
    snap.money = money;
    snap.bank_money = bank_money;
}

std::optional<BagReply> HandleShopPacket(PlayerInventory& inv, const ShopTable& table,
                                         const std::function<const Shop*(uint32_t npc_id)>& shop_near,
                                         uint32_t& next_serial, std::span<const uint8_t> p) {
    if (p.size() < 2) return std::nullopt;
    const uint16_t op = Get16(p, 0);
    const auto reply = [](std::vector<uint8_t> packet, bool equipment = false) {
        return BagReply{std::move(packet), equipment};
    };

    switch (op) {
    case kOpEnterStore: {
        const Shop* shop = p.size() >= 6 ? shop_near(Get32(p, 2)) : nullptr;
        if (shop == nullptr || shop->items.empty()) return reply(Reject(kOpEnterStoreReject));
        std::vector<uint8_t> b(11, 0);
        Put16(b, 0, kOpEnterStoreOk);
        Put16(b, 2, static_cast<uint16_t>(shop->items.size()));
        b[7] = static_cast<uint8_t>(kSellPercent); // for items this shop does not sell itself
        return reply(std::move(b));                // +8..+10: buy, sell and repair tax, all 0
    }
    case kOpExitStore:
        return reply({});
    case kOpStoreList: {
        const Shop* shop = p.size() >= 8 ? shop_near(Get32(p, 2)) : nullptr;
        return reply(shop ? StorePage(*shop, Get16(p, 6)) : Reject(kOpStoreListReject, 10));
    }
    case kOpTalkNpc: // until this is answered the client opens no other window
        return reply(Plain(kOpTalkNpcOk));

    case kOpBuyItem: {
        if (p.size() < 11) return reply(Reject(kOpBuyItemReject));
        const Shop* shop = shop_near(Get32(p, 2));
        const uint16_t id = Get16(p, 6);
        const uint8_t count = p[8], slot = p[10];
        if (shop == nullptr || count == 0 || slot >= inv.bag.size()) return reply(Reject(kOpBuyItemReject));
        const auto it = std::find_if(shop->items.begin(), shop->items.end(), [&](const ShopItem& x) { return x.id == id; });
        if (it == shop->items.end()) return reply(Reject(kOpBuyItemReject));
        Slot& s = inv.bag[slot];
        const uint64_t cost = static_cast<uint64_t>(it->price) * count;
        if ((Id(s) != 0 && Id(s) != id) || Count(s) + count > it->stack || cost > inv.money)
            return reply(Reject(kOpBuyItemReject));
        if (Id(s) == 0) {
            s.fill(0);
            Put16(s, 0, id);
            Put32(s, 2, next_serial++);
            Put16(s, 8, it->durability);
            Put16(s, 58, it->durability);
            SetCount(s, count);
        } else {
            SetCount(s, static_cast<uint16_t>(Count(s) + count));
        }
        inv.money -= static_cast<uint32_t>(cost);
        std::vector<uint8_t> b(10, 0);
        Put16(b, 0, kOpBuyItemOk);
        Put32(b, 2, Get32(s, 2));
        Put32(b, 6, inv.money);
        return reply(std::move(b));
    }
    case kOpSellItem: {
        if (p.size() < 15) return reply(Reject(kOpSellItemReject));
        const uint16_t id = Get16(p, 6);
        const uint8_t count = p[12], slot = p[14];
        const ShopItem* item = table.FindItem(id);
        if (shop_near(Get32(p, 2)) == nullptr || item == nullptr || count == 0 || slot >= inv.bag.size())
            return reply(Reject(kOpSellItemReject));
        Slot& s = inv.bag[slot];
        if (Id(s) != id || Get32(s, 2) != Get32(p, 8) || Count(s) < count) return reply(Reject(kOpSellItemReject));
        SetCount(s, static_cast<uint16_t>(Count(s) - count));
        const uint64_t gain = static_cast<uint64_t>(item->price) * count * kSellPercent / 100u;
        inv.money = static_cast<uint32_t>(std::min<uint64_t>(inv.money + gain, 2'000'000'000u));
        std::vector<uint8_t> b(6, 0);
        Put16(b, 0, kOpSellItemOk);
        Put32(b, 2, inv.money);
        return reply(std::move(b));
    }

    case kOpUseBagItem: {
        const ShopItem* item = nullptr;
        if (p.size() >= 4 && p[2] < inv.bag.size()) item = table.FindItem(Id(inv.bag[p[2]]));
        if (item == nullptr || !item->usable) return reply(Reject(op + kBagRejectOffset));
        SetCount(inv.bag[p[2]], static_cast<uint16_t>(Count(inv.bag[p[2]]) - 1));
        return reply(Plain(op + kBagAcceptOffset)); // the client adds the HP, SP and stamina itself
    }
    case kOpDetachBag: {
        if (p.size() < 3 || p[2] >= inv.bag.size() || Id(inv.hand) != 0 || Id(inv.bag[p[2]]) == 0)
            return reply(Reject(op + kBagRejectOffset));
        Slot& s = inv.bag[p[2]]; // one piece at a time, even from a stack
        inv.hand = s;
        inv.hand_from = 0;
        SetCount(inv.hand, 1);
        SetCount(s, static_cast<uint16_t>(Count(s) - 1));
        return reply(Plain(op + kBagAcceptOffset));
    }
    case kOpAttachBag: {
        if (p.size() < 3 || p[2] >= inv.bag.size() || Id(inv.hand) == 0) return reply(Reject(op + kBagRejectOffset));
        Slot& s = inv.bag[p[2]];
        const uint16_t have = Count(s);
        const ShopItem* item = table.FindItem(Id(inv.hand));
        if (have != 0 && (Id(s) != Id(inv.hand) || item == nullptr || have >= item->stack))
            return reply(Reject(op + kBagRejectOffset));
        s = inv.hand; // a stack takes the serial of the piece added last, like the client's copy
        SetCount(s, static_cast<uint16_t>(have + 1));
        inv.hand.fill(0);
        inv.hand_from = 0;
        return reply(Plain(op + kBagAcceptOffset));
    }
    case kOpAttachBody: {
        if (p.size() < 3 || p[2] < 1 || p[2] > inv.equipment.size() || Id(inv.hand) == 0)
            return reply(Reject(op + kBagRejectOffset));
        const ShopItem* item = table.FindItem(Id(inv.hand));
        const uint8_t fits = item ? item->body_slot : inv.hand_from;
        Slot& s = inv.equipment[p[2] - 1u];
        if (fits != p[2] || Id(s) != 0) return reply(Reject(op + kBagRejectOffset));
        s = inv.hand;
        inv.hand.fill(0);
        inv.hand_from = 0;
        return reply(Plain(op + kBagAcceptOffset), true);
    }
    case kOpDetachBody: {
        if (p.size() < 3 || p[2] < 1 || p[2] > inv.equipment.size() || Id(inv.hand) != 0 || Id(inv.equipment[p[2] - 1u]) == 0)
            return reply(Reject(op + kBagRejectOffset));
        Slot& s = inv.equipment[p[2] - 1u];
        inv.hand = s;
        inv.hand_from = p[2];
        SetCount(inv.hand, 1);
        s.fill(0);
        return reply(Plain(op + kBagAcceptOffset), true);
    }

    case kOpSwapHand: { // the cursor item trades places with the one it was dropped on
        if (p.size() < 4 || Id(inv.hand) == 0) return reply(Reject(kOpSwapHandReject));
        const uint8_t slot = p[3];
        if (p[2] == 0) {
            const ShopItem* item = table.FindItem(Id(inv.hand));
            const uint8_t fits = item ? item->body_slot : inv.hand_from;
            if (slot < 1 || slot > inv.equipment.size() || fits != slot || Id(inv.equipment[slot - 1u]) == 0)
                return reply(Reject(kOpSwapHandReject));
            std::swap(inv.hand, inv.equipment[slot - 1u]);
            inv.hand_from = slot;
            return reply(Plain(kOpSwapHandOk), true);
        }
        // Only a single piece fits on the cursor.
        if (p[2] != 2 || slot >= inv.bag.size() || Count(inv.bag[slot]) != 1) return reply(Reject(kOpSwapHandReject));
        std::swap(inv.hand, inv.bag[slot]);
        inv.hand_from = 0;
        return reply(Plain(kOpSwapHandOk));
    }

    case kOpOpenBItem: {
        if (p.size() < 4) return reply(Reject(kOpOpenBItemReject, 0x0Eu));
        const uint8_t src_slot = p[2];
        const uint8_t count = p[3];
        if (src_slot >= inv.storage.size() || count == 0 || count > 18u || p.size() < 4u + 6u * count)
            return reply(Reject(kOpOpenBItemReject, 0x0Eu));
        Slot& src = inv.storage[src_slot];
        const uint16_t box_id = Id(src);
        const uint16_t inner_id = Get16(src, 2);
        const uint16_t box_cnt = Get16(src, 6) != 0 ? Get16(src, 6) : Get16(src, 4);
        if (IsBoxItemId(inner_id)) return reply(Reject(kOpOpenBItemReject, 1u));
        const ShopItem* inner = inner_id != 0 ? table.FindItem(inner_id) : nullptr;
        if (!IsBoxItemId(box_id) || inner == nullptr || box_cnt == 0 || box_cnt > 10u || Get32(src, 16) == 0)
            return reply(Reject(kOpOpenBItemReject, 0x0Eu));

        auto bag_copy = inv.bag;
        std::array<bool, 18> used_dest{};
        uint32_t total_qty = 0;
        size_t serial_cursor = 0;
        for (size_t i = 0; i < count; ++i) {
            const size_t off = 4u + i * 6u;
            const uint8_t dest = p[off + 4u];
            const uint8_t qty = p[off + 5u];
            if (dest >= bag_copy.size() || used_dest[dest] || qty == 0 || total_qty + qty > box_cnt)
                return reply(Reject(kOpOpenBItemReject, 0x0Eu));
            used_dest[dest] = true;
            total_qty += qty;
            Slot& dst = bag_copy[dest];
            if (Id(dst) != 0 && (Id(dst) != inner_id || Count(dst) + qty > inner->stack))
                return reply(Reject(kOpOpenBItemReject, 0x0Eu));
            if (Id(dst) == 0) {
                uint32_t item_serial = 0;
                if (serial_cursor < box_cnt) item_serial = Get32(src, 16u + serial_cursor * 4u);
                if (item_serial == 0) item_serial = next_serial++;
                dst.fill(0);
                Put16(dst, 0, inner_id);
                Put32(dst, 2, item_serial);
                Put16(dst, 8, inner->durability);
                Put16(dst, 58, inner->durability);
                SetCount(dst, qty);
            } else {
                SetCount(dst, static_cast<uint16_t>(Count(dst) + qty));
            }
            serial_cursor = std::min<size_t>(box_cnt, serial_cursor + qty);
        }
        if (total_qty != box_cnt) return reply(Reject(kOpOpenBItemReject, 0x0Eu));
        inv.bag = bag_copy;
        src.fill(0);
        return reply(Plain(kOpOpenBItemOk));
    }

    case kOpBuyFTItm: {
        if (p.size() < 10) return reply(Reject(kOpBuyFTItmReject, 1u));
        const Shop* shop = shop_near(Get32(p, 2));
        const uint16_t req_id = Get16(p, 6);
        const uint8_t dest_slot = p[9];
        if (shop == nullptr || dest_slot >= inv.storage.size() || Id(inv.storage[dest_slot]) != 0)
            return reply(Reject(kOpBuyFTItmReject, 1u));

        const auto shop_it = std::find_if(shop->items.begin(), shop->items.end(),
                                          [&](const ShopItem& x) { return x.id == req_id; });
        uint16_t box_id = 0;
        uint16_t inner_id = 0;
        uint64_t cost = 0;
        if (shop_it != shop->items.end()) {
            inner_id = shop_it->id;
            box_id = BoxIdForItem(inner_id, *shop_it);
            cost = static_cast<uint64_t>(shop_it->price) * 10ull;
        } else if (IsBoxItemId(req_id) && req_id != 42501u) {
            if (table.FindItem(req_id) == nullptr) return reply(Reject(kOpBuyFTItmReject, 1u));
            box_id = req_id;
            const auto match = std::find_if(shop->items.begin(), shop->items.end(),
                                            [&](const ShopItem& x) { return BoxIdForItem(x.id, x) == box_id; });
            if (match == shop->items.end()) return reply(Reject(kOpBuyFTItmReject, 1u));
            inner_id = match->id;
            cost = static_cast<uint64_t>(match->price) * 10ull;
        } else {
            return reply(Reject(kOpBuyFTItmReject, 1u));
        }
        if (cost > inv.money) return reply(Reject(kOpBuyFTItmReject, 1u));

        Slot& s = inv.storage[dest_slot];
        s.fill(0);
        Put16(s, 0, box_id);
        Put16(s, 2, inner_id);
        Put16(s, 4, 10u);
        Put16(s, 6, 10u);
        Put16(s, 8, 100u);
        Put16(s, 10, 100u);
        for (size_t i = 0; i < 10u; ++i) Put32(s, 16u + i * 4u, next_serial++);
        Put16(s, 56, 10u);
        Put16(s, 58, 100u);
        inv.money -= static_cast<uint32_t>(cost);

        std::vector<uint8_t> b(66, 0);
        Put16(b, 0, kOpBuyFTItmOk);
        std::memcpy(b.data() + 2, s.data(), s.size());
        Put32(b, 62, inv.money);
        return reply(std::move(b));
    }

    case kOpBuyTItm: {
        if (p.size() < 10) return reply(Reject(kOpBuyTItmReject, 1u));
        const Shop* shop = shop_near(Get32(p, 2));
        const uint16_t item_id = Get16(p, 6);
        const uint8_t dest_slot = p[9];
        if (shop == nullptr || dest_slot >= inv.storage.size() || Id(inv.storage[dest_slot]) != 0)
            return reply(Reject(kOpBuyTItmReject, 1u));

        const ShopItem* item = nullptr;
        const auto shop_it = std::find_if(shop->items.begin(), shop->items.end(),
                                          [&](const ShopItem& x) { return x.id == item_id; });
        if (shop_it != shop->items.end()) item = &(*shop_it);
        else if (IsBoxItemId(item_id)) item = table.FindItem(item_id);
        if (item == nullptr || item->price > inv.money) return reply(Reject(kOpBuyTItmReject, 1u));

        Slot& s = inv.storage[dest_slot];
        s.fill(0);
        Put16(s, 0, item_id);
        Put32(s, 2, next_serial++);
        Put16(s, 8, item->durability);
        Put16(s, 10, item->durability);
        Put16(s, 56, 1u);
        Put16(s, 58, item->durability);
        inv.money -= item->price;

        std::vector<uint8_t> b(6, 0);
        Put16(b, 0, kOpBuyTItmOk);
        Put32(b, 2, inv.money);
        return reply(std::move(b));
    }

    case kOpSellTItm: {
        if (p.size() < 10) return reply(Reject(kOpSellTItmReject, 0x0Du));
        const Shop* shop = shop_near(Get32(p, 2));
        const uint16_t item_id = Get16(p, 6);
        const uint8_t src_slot = p[9];
        if (shop == nullptr) return reply(Reject(kOpSellTItmReject, 0x0Du));
        if (src_slot >= inv.storage.size()) return reply(Reject(kOpSellTItmReject, 0x10u));
        Slot& s = inv.storage[src_slot];
        if (Id(s) == 0 || Id(s) != item_id) return reply(Reject(kOpSellTItmReject, 0x10u));

        const ShopItem* item = table.FindItem(item_id);
        if (item == nullptr) {
            const auto shop_it = std::find_if(shop->items.begin(), shop->items.end(),
                                              [&](const ShopItem& x) { return x.id == item_id; });
            if (shop_it != shop->items.end()) item = &(*shop_it);
        }
        if (item == nullptr) return reply(Reject(kOpSellTItmReject, 0x10u));

        uint64_t gain = static_cast<uint64_t>(item->price) * kSellPercent / 100u;
        if (IsBoxItemId(item_id) && Get32(s, 16) != 0 && Get16(s, 6) > 0 && Get16(s, 2) != 0) {
            const uint16_t inner_id = Get16(s, 2);
            const uint16_t box_cnt = std::min<uint16_t>(Get16(s, 6), 10u);
            if (inner_id != item_id) {
                if (const ShopItem* inner = table.FindItem(inner_id); inner != nullptr) {
                    gain += static_cast<uint64_t>(inner->price) * box_cnt * kSellPercent / 100u;
                }
            }
        }
        if (inv.money > kMaxShopMoney || gain > kMaxShopMoney - inv.money)
            return reply(Reject(kOpSellTItmReject, 0x14u));

        s.fill(0);
        inv.money += static_cast<uint32_t>(gain);
        std::vector<uint8_t> b(6, 0);
        Put16(b, 0, kOpSellTItmOk);
        Put32(b, 2, inv.money);
        return reply(std::move(b));
    }

    // Not supported yet. An unanswered request would block the client's other windows.
    case 0x2723: case 0x2724: case 0x2725: case 0x272A: case 0x272B: // quick slots, ground items
        return reply(Reject(op + kBagRejectOffset));
    case 0x2753: case 0x2756:              // pick up straight into the bag
    case 0x275F:                           // special items
    case 0x2762:
    case 0x27D7:                           // repair
        return reply(Reject(op + 2u));
    default:
        return std::nullopt;
    }
}

} // namespace nage64
