#include "nage64/party_rules.hpp"

#include <algorithm>
#include <cstring>

namespace nage64 {
namespace {

uint16_t Get16(std::span<const uint8_t> p, size_t off) noexcept {
    return static_cast<uint16_t>(p[off] | (static_cast<uint16_t>(p[off + 1]) << 8u));
}

void Put16(Packet& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
}

void Put32(Packet& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
}

uint16_t Coord20(float v) noexcept {
    const int scaled = static_cast<int>(v * 20.0f);
    return static_cast<uint16_t>(std::clamp(scaled, 0, 65535));
}

void AppendMemberCore(Packet& out, const PartyMemberInfo& m) {
    const size_t nlen = std::min<size_t>(m.name.size(), 16u);
    Put32(out, m.char_id);
    out.push_back(m.char_no);
    Put16(out, m.level);
    out.push_back(static_cast<uint8_t>(nlen));
    out.insert(out.end(), m.name.begin(), m.name.begin() + static_cast<std::ptrdiff_t>(nlen));
    out.resize(out.size() + (16u - nlen), 0u);
    Put16(out, Coord20(m.x));
    Put16(out, Coord20(m.z));
    out.push_back(m.map_id);
}

const PartyMemberInfo* FindInfo(const std::vector<PartyMemberInfo>& infos, uint32_t id) noexcept {
    for (const auto& info : infos) {
        if (info.char_id == id) return &info;
    }
    return nullptr;
}

} // namespace

bool IsPartyOpcode(std::span<const uint8_t> packet) noexcept {
    if (packet.size() < 2u) return false;
    const uint16_t op = Get16(packet, 0);
    return op == kOpPartyInvite || op == kOpPartyCancelReq || op == kOpPartyAccept ||
           op == kOpPartyRejectReq || op == kOpPartyLeaveReq;
}

Packet EncodePartyPeer(uint16_t op, const PartyMemberInfo& m) {
    Packet p;
    p.reserve(31u);
    Put16(p, op);
    AppendMemberCore(p, m);
    return p;
}

Packet EncodePartyInquire(uint32_t inviter_id) {
    Packet p;
    p.reserve(6u);
    Put16(p, kOpPartyInquire);
    Put32(p, inviter_id);
    return p;
}

Packet EncodePartyInfo(uint32_t leader_id, const std::vector<PartyMemberInfo>& members) {
    const uint8_t count = static_cast<uint8_t>(std::min<size_t>(members.size(), kMaxPartyMembers));
    Packet p;
    p.reserve(7u + static_cast<size_t>(count) * 35u);
    Put16(p, kOpPartyInfo);
    Put32(p, leader_id);
    p.push_back(count);
    for (uint8_t i = 0; i < count; ++i) {
        AppendMemberCore(p, members[i]);
        p.resize(p.size() + 6u, 0u); // pad entry to exact 0x23 (35B) stride verified in FUN_004bf890
    }
    return p;
}

Packet EncodePartySimple(uint16_t op) {
    Packet p;
    Put16(p, op);
    return p;
}

Packet EncodePartyReason(uint16_t op, uint16_t reason) {
    Packet p;
    Put16(p, op);
    Put16(p, reason);
    return p;
}

Packet EncodePartyLeft(uint32_t leaver_id) {
    Packet p;
    Put16(p, kOpPartyLeft);
    Put32(p, leaver_id);
    return p;
}

Packet EncodePartyStatus(uint8_t status, const PartyMemberInfo& m, uint32_t hp_value) {
    Packet p;
    p.reserve(38u);
    Put16(p, kOpPartyStatus);
    p.push_back(status);
    AppendMemberCore(p, m);
    p.push_back(0u);
    p.push_back(0u);
    Put32(p, hp_value); // offset 0x22 (34..37) -> total 38B (3 + 0x23)
    return p;
}

uint64_t CalcPartyExpShare(uint64_t base_exp, size_t member_count) noexcept {
    if (member_count == 0u || base_exp == 0u) return 0u;
    if (member_count == 1u) return base_exp;
    const size_t n = std::min<size_t>(member_count, kMaxPartyMembers);
    const uint64_t bonus_pct = 100u + 10u * static_cast<uint64_t>(n - 1u);
    const uint64_t pool = base_exp * bonus_pct / 100u;
    return std::max<uint64_t>(1u, pool / n);
}

std::vector<uint32_t> PartyTable::MembersOf(uint32_t char_id) const {
    const auto it = char_party_.find(char_id);
    if (it == char_party_.end()) return {};
    const auto pit = parties_.find(it->second);
    return pit == parties_.end() ? std::vector<uint32_t>{} : pit->second.members;
}

bool PartyTable::InParty(uint32_t char_id) const noexcept {
    return char_party_.find(char_id) != char_party_.end();
}

uint32_t PartyTable::LeaderOf(uint32_t char_id) const noexcept {
    const auto it = char_party_.find(char_id);
    if (it == char_party_.end()) return 0u;
    const auto pit = parties_.find(it->second);
    return pit == parties_.end() ? 0u : pit->second.leader_id;
}

std::vector<PartyNotice> PartyTable::Invite(uint32_t inviter_id, uint32_t target_id, bool target_online) {
    if (inviter_id == 0u || target_id == 0u || inviter_id == target_id) {
        return {{inviter_id, EncodePartyReason(kOpPartyRejected, kPartyReasonBusy)}};
    }
    if (!target_online) {
        return {{inviter_id, EncodePartyReason(kOpPartyRejected, kPartyReasonOffline)}};
    }
    if (InParty(target_id) || pending_by_target_.find(target_id) != pending_by_target_.end()) {
        return {{inviter_id, EncodePartyReason(kOpPartyRejected, kPartyReasonBusy)}};
    }
    if (const auto pit_map = char_party_.find(inviter_id); pit_map != char_party_.end()) {
        const auto& p = parties_.at(pit_map->second);
        if (p.leader_id != inviter_id || p.members.size() >= kMaxPartyMembers) {
            return {{inviter_id, EncodePartyReason(kOpPartyRejected, kPartyReasonFull)}};
        }
    }
    pending_by_target_[target_id] = inviter_id;
    return {{target_id, EncodePartyInquire(inviter_id)}};
}

std::vector<PartyNotice> PartyTable::Cancel(uint32_t inviter_id, uint32_t target_id) {
    const auto it = pending_by_target_.find(target_id);
    if (it == pending_by_target_.end() || it->second != inviter_id) return {};
    pending_by_target_.erase(it);
    return {{target_id, EncodePartySimple(kOpPartyCancelled)}};
}

std::vector<PartyNotice> PartyTable::Accept(
    uint32_t inviter_id,
    uint32_t target_id,
    const std::vector<PartyMemberInfo>& infos
) {
    const auto pit = pending_by_target_.find(target_id);
    if (pit == pending_by_target_.end() || pit->second != inviter_id) {
        return {{target_id, EncodePartyReason(kOpPartyRejected, kPartyReasonRefused)}};
    }
    pending_by_target_.erase(pit);

    const auto* inv_info = FindInfo(infos, inviter_id);
    const auto* tgt_info = FindInfo(infos, target_id);
    if (inv_info == nullptr || tgt_info == nullptr || InParty(target_id)) {
        return {{inviter_id, EncodePartyReason(kOpPartyRejected, kPartyReasonBusy)}};
    }

    std::vector<PartyNotice> out;
    if (const auto existing = char_party_.find(inviter_id); existing != char_party_.end()) {
        auto& party = parties_.at(existing->second);
        if (party.members.size() >= kMaxPartyMembers) {
            return {{inviter_id, EncodePartyReason(kOpPartyRejected, kPartyReasonFull)}};
        }
        const auto join_pkt = EncodePartyPeer(kOpPartyJoined, *tgt_info);
        for (uint32_t mid : party.members) {
            out.push_back({mid, join_pkt});
        }
        party.members.push_back(target_id);
        char_party_[target_id] = party.id;
        std::vector<PartyMemberInfo> full;
        for (uint32_t mid : party.members) {
            if (const auto* mi = FindInfo(infos, mid)) full.push_back(*mi);
        }
        out.push_back({target_id, EncodePartyInfo(party.leader_id, full)});
        return out;
    }

    // Create a brand new 2-person party (send 0x27A4 to both sides with the OTHER player's info).
    const uint32_t pid = next_party_id_++;
    Party party{pid, inviter_id, {inviter_id, target_id}};
    parties_[pid] = std::move(party);
    char_party_[inviter_id] = pid;
    char_party_[target_id] = pid;
    out.push_back({inviter_id, EncodePartyPeer(kOpPartyCreated, *tgt_info)});
    out.push_back({target_id, EncodePartyPeer(kOpPartyCreated, *inv_info)});
    return out;
}

std::vector<PartyNotice> PartyTable::Reject(uint32_t inviter_id, uint32_t target_id) {
    const auto it = pending_by_target_.find(target_id);
    if (it == pending_by_target_.end() || it->second != inviter_id) return {};
    pending_by_target_.erase(it);
    return {{inviter_id, EncodePartyReason(kOpPartyRejected, kPartyReasonRefused)}};
}

std::vector<PartyNotice> PartyTable::Leave(uint32_t char_id, bool notify_self) {
    std::vector<PartyNotice> out;
    for (auto it = pending_by_target_.begin(); it != pending_by_target_.end();) {
        if (it->first == char_id) {
            out.push_back({it->second, EncodePartyReason(kOpPartyRejected, kPartyReasonRefused)});
            it = pending_by_target_.erase(it);
        } else if (it->second == char_id) {
            out.push_back({it->first, EncodePartySimple(kOpPartyCancelled)});
            it = pending_by_target_.erase(it);
        } else {
            ++it;
        }
    }
    const auto cit = char_party_.find(char_id);
    if (cit == char_party_.end()) {
        if (notify_self) out.push_back({char_id, EncodePartyReason(kOpPartyLeaveRej, kPartyReasonNotIn)});
        return out;
    }
    const uint32_t pid = cit->second;
    auto& party = parties_.at(pid);
    party.members.erase(std::remove(party.members.begin(), party.members.end(), char_id), party.members.end());
    char_party_.erase(cit);
    if (notify_self) out.push_back({char_id, EncodePartySimple(kOpPartyLeaveOk)});

    const auto left_pkt = EncodePartyLeft(char_id);
    for (uint32_t mid : party.members) {
        out.push_back({mid, left_pkt});
    }
    if (party.members.size() < 2u) {
        for (uint32_t mid : party.members) char_party_.erase(mid);
        parties_.erase(pid);
    } else if (party.leader_id == char_id) {
        party.leader_id = party.members.front();
    }
    return out;
}

} // namespace nage64
