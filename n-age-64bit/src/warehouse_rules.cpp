#include "nage64/warehouse_rules.hpp"

#include <algorithm>
#include <cstring>

namespace nage64 {
namespace {

uint16_t Get16(std::span<const uint8_t> p, size_t off) noexcept {
    return static_cast<uint16_t>(p[off] | (static_cast<uint16_t>(p[off + 1]) << 8u));
}

uint32_t Get32(std::span<const uint8_t> p, size_t off) noexcept {
    uint32_t v = 0u;
    std::memcpy(&v, p.data() + off, 4u);
    return v;
}

uint16_t SlotId(const PlayerInventory::Slot& s) noexcept {
    return static_cast<uint16_t>(s[0] | (static_cast<uint16_t>(s[1]) << 8u));
}

std::vector<uint8_t> Plain(uint16_t op) {
    return {static_cast<uint8_t>(op & 0xFFu), static_cast<uint8_t>((op >> 8u) & 0xFFu)};
}

std::vector<uint8_t> Reject(uint16_t op, uint16_t reason) {
    return {
        static_cast<uint8_t>(op & 0xFFu), static_cast<uint8_t>((op >> 8u) & 0xFFu),
        static_cast<uint8_t>(reason & 0xFFu), static_cast<uint8_t>((reason >> 8u) & 0xFFu)
    };
}

std::vector<uint8_t> Balance(uint16_t op, uint32_t amount) {
    std::vector<uint8_t> p = Plain(op);
    p.push_back(static_cast<uint8_t>(amount & 0xFFu));
    p.push_back(static_cast<uint8_t>((amount >> 8u) & 0xFFu));
    p.push_back(static_cast<uint8_t>((amount >> 16u) & 0xFFu));
    p.push_back(static_cast<uint8_t>((amount >> 24u) & 0xFFu));
    return p;
}

std::vector<uint8_t> MoveMoney(uint32_t& from, uint32_t& to, uint32_t amount, uint16_t ok_op, uint16_t rej_op) {
    if (amount == 0u || amount > kMaxSafeMoney) return Reject(rej_op, kBankErrBadAmount);
    if (amount > from) return Reject(rej_op, kBankErrNoFunds);
    if (static_cast<uint64_t>(to) + static_cast<uint64_t>(amount) > kMaxSafeMoney) {
        return Reject(rej_op, kBankErrOverflow);
    }
    from -= amount;
    to += amount;
    return Plain(ok_op);
}

} // namespace

bool IsWarehouseOpcode(std::span<const uint8_t> packet) noexcept {
    if (packet.size() < 2u) return false;
    switch (Get16(packet, 0)) {
    case kOpBankBalanceReq:
    case kOpBankWithdrawReq:
    case kOpBankDepositReq:
    case kOpAtmBalanceReq:
    case kOpAtmWithdrawReq:
    case kOpAtmDepositReq:
    case kOpWarehousePutReq:
    case kOpWarehouseTakeReq:
        return true;
    default:
        return false;
    }
}

std::optional<std::vector<uint8_t>> HandleWarehousePacket(
    PlayerInventory& inv,
    std::span<const uint8_t> p
) {
    if (!IsWarehouseOpcode(p)) return std::nullopt;
    const uint16_t op = Get16(p, 0);
    switch (op) {
    case kOpBankBalanceReq:
        return Balance(kOpBankBalanceOk, inv.bank_money);
    case kOpAtmBalanceReq:
        return Balance(kOpAtmBalanceOk, inv.bank_money);
    case kOpBankWithdrawReq:
    case kOpAtmWithdrawReq: {
        const uint16_t ok = op == kOpBankWithdrawReq ? kOpBankWithdrawOk : kOpAtmWithdrawOk;
        const uint16_t rej = op == kOpBankWithdrawReq ? kOpBankWithdrawRej : kOpAtmWithdrawRej;
        if (p.size() < 6u) return Reject(rej, kBankErrBadAmount);
        return MoveMoney(inv.bank_money, inv.money, Get32(p, 2u), ok, rej);
    }
    case kOpBankDepositReq:
    case kOpAtmDepositReq: {
        const uint16_t ok = op == kOpBankDepositReq ? kOpBankDepositOk : kOpAtmDepositOk;
        const uint16_t rej = op == kOpBankDepositReq ? kOpBankDepositRej : kOpAtmDepositRej;
        if (p.size() < 6u) return Reject(rej, kBankErrBadAmount);
        return MoveMoney(inv.money, inv.bank_money, Get32(p, 2u), ok, rej);
    }
    case kOpWarehousePutReq: {
        if (p.size() < 3u || p[2] >= inv.storage.size() || SlotId(inv.hand) == 0u || SlotId(inv.storage[p[2]]) != 0u) {
            return Reject(kOpWarehousePutRej, kWarehouseErrInvalid);
        }
        inv.storage[p[2]] = inv.hand;
        inv.hand.fill(0);
        inv.hand_from = 0;
        return Plain(kOpWarehousePutOk);
    }
    case kOpWarehouseTakeReq: {
        if (p.size() < 3u || p[2] >= inv.storage.size() || SlotId(inv.hand) != 0u || SlotId(inv.storage[p[2]]) == 0u) {
            return Reject(kOpWarehouseTakeRej, kWarehouseErrInvalid);
        }
        inv.hand = inv.storage[p[2]];
        inv.hand_from = 0;
        inv.storage[p[2]].fill(0);
        return Plain(kOpWarehouseTakeOk);
    }
    default:
        return std::nullopt;
    }
}

} // namespace nage64
