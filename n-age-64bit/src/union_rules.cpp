#include "nage64/union_rules.hpp"
#include "nage64/chat_rules.hpp"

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

std::vector<uint8_t> StrPkt(uint16_t op, std::string_view s, size_t max_len = 16u) {
    const size_t n = std::min(s.size(), max_len);
    std::vector<uint8_t> b(3u + n, 0);
    Put16(b, 0, op);
    b[2] = static_cast<uint8_t>(n);
    if (n > 0) std::memcpy(b.data() + 3, s.data(), n);
    return b;
}

void CopyFixed(std::vector<uint8_t>& b, size_t len_off, size_t data_off, std::string_view s, size_t max_len = 16u) {
    const size_t n = std::min(s.size(), max_len);
    b[len_off] = static_cast<uint8_t>(n);
    if (n > 0) std::memcpy(b.data() + data_off, s.data(), n);
}

std::string CleanName(std::string_view s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.remove_suffix(1);
    return std::string(s.substr(0, std::min<size_t>(s.size(), 16u)));
}

} // namespace

bool IsUnionOpcode(std::span<const uint8_t> packet) noexcept {
    if (packet.size() < 2u) return false;
    switch (Get16(packet, 0)) {
    case kOpUnionInfoReq:
    case kOpUnionListReq:
    case kOpUnionApplyReq:
    case kOpUnionAppListReq:
    case kOpUnionAcceptReq:
    case kOpUnionRejectReq:
    case kOpUnionLeaveReq:
    case kOpUnionKickReq:
    case kOpUnionRankReq:
    case kOpUnionCreateReq:
    case kOpUnionNickReq:
    case kOpUnionNoticeReq:
    case kOpUnionChatReq:
        return true;
    default:
        return false;
    }
}



void UnionTable::LoadFrom(std::vector<UnionRecord> unions) {
    unions_.clear();
    by_char_.clear();
    uint16_t max_id = 2999u;
    for (auto& u : unions) {
        if (u.union_id == 0) continue;
        if (u.union_id > max_id) max_id = u.union_id;
        for (const auto& m : u.members) {
            if (m.char_id != 0) by_char_[m.char_id] = u.union_id;
        }
        unions_[u.union_id] = std::move(u);
    }
    next_union_id_ = static_cast<uint16_t>(max_id + 1u);
}

const UnionRecord* UnionTable::FindById(uint16_t union_id) const noexcept {
    const auto it = unions_.find(union_id);
    return it == unions_.end() ? nullptr : &it->second;
}

const UnionRecord* UnionTable::FindOfChar(uint32_t char_id) const noexcept {
    const uint16_t uid = UnionIdOf(char_id);
    return uid == 0 ? nullptr : FindById(uid);
}

uint16_t UnionTable::UnionIdOf(uint32_t char_id) const noexcept {
    const auto it = by_char_.find(char_id);
    return it == by_char_.end() ? uint16_t{0} : it->second;
}

const UnionMemberRecord* UnionTable::FindMember(uint32_t char_id) const noexcept {
    const auto* u = FindOfChar(char_id);
    if (!u) return nullptr;
    for (const auto& m : u->members) {
        if (m.char_id == char_id) return &m;
    }
    return nullptr;
}

UnionResult UnionTable::Create(uint32_t owner_id, std::string_view owner_name, uint16_t owner_lv, std::string_view union_name) {
    UnionResult res;
    if (UnionIdOf(owner_id) != 0) {
        res.notices.push_back({owner_id, Reason(kOpUnionCreateRej, kUnionErrInUnion)});
        return res;
    }
    const std::string clean = CleanName(union_name);
    if (clean.empty()) {
        res.notices.push_back({owner_id, Reason(kOpUnionCreateRej, kUnionErrBadName)});
        return res;
    }
    for (const auto& [_, u] : unions_) {
        if (u.name == clean) {
            res.notices.push_back({owner_id, Reason(kOpUnionCreateRej, kUnionErrBadName)});
            return res;
        }
    }
    const uint16_t uid = next_union_id_++;
    UnionRecord rec{};
    rec.union_id = uid;
    rec.flag_id = uid;
    rec.owner_id = owner_id;
    rec.name = clean;
    rec.members.push_back(UnionMemberRecord{owner_id, uid, owner_lv, kUnionGradeLeader, CleanName(owner_name), {}});
    unions_[uid] = std::move(rec);
    by_char_[owner_id] = uid;

    std::vector<uint8_t> ok(6, 0);
    Put16(ok, 0, kOpUnionCreateOk);
    Put16(ok, 2, uid);
    Put16(ok, 4, uid);
    res.notices.push_back({owner_id, std::move(ok)});
    res.db_dirty = true;
    res.changed_union_id = uid;
    return res;
}

UnionResult UnionTable::JoinDirect(uint16_t union_id, uint32_t char_id, std::string_view char_name, uint16_t level) {
    UnionResult res;
    auto it = unions_.find(union_id);
    if (it == unions_.end() || UnionIdOf(char_id) != 0) return res;
    it->second.members.push_back(UnionMemberRecord{char_id, union_id, level, kUnionGradeMember, CleanName(char_name), {}});
    by_char_[char_id] = union_id;
    res.db_dirty = true;
    res.changed_union_id = union_id;
    return res;
}

UnionResult UnionTable::Apply(uint32_t char_id, std::string_view char_name, uint16_t level, std::string_view union_name) {
    UnionResult res;
    if (UnionIdOf(char_id) != 0) {
        res.notices.push_back({char_id, Reason(kOpUnionApplyRej, kUnionErrInUnion)});
        return res;
    }
    const std::string clean = CleanName(union_name);
    uint16_t target_uid = 0;
    for (const auto& [uid, u] : unions_) {
        if (u.name == clean) { target_uid = uid; break; }
    }
    if (target_uid == 0) {
        res.notices.push_back({char_id, Reason(kOpUnionApplyRej, kUnionErrNotFound)});
        return res;
    }
    auto& list = pending_[target_uid];
    if (std::none_of(list.begin(), list.end(), [&](const PendingApp& a) { return a.char_id == char_id; })) {
        list.push_back(PendingApp{char_id, level, CleanName(char_name)});
    }
    res.notices.push_back({char_id, Simple(kOpUnionApplyOk)});
    return res;
}

UnionResult UnionTable::AppList(uint32_t actor_id, uint8_t page) const {
    UnionResult res;
    const auto* u = FindOfChar(actor_id);
    if (!u) {
        res.notices.push_back({actor_id, Reason(kOpUnionAppListRej, kUnionErrNoUnion)});
        return res;
    }
    if (u->owner_id != actor_id) {
        res.notices.push_back({actor_id, Reason(kOpUnionAppListRej, kUnionErrNoPerm)});
        return res;
    }
    const auto pit = pending_.find(u->union_id);
    const size_t total = pit == pending_.end() ? 0u : pit->second.size();
    const size_t start = static_cast<size_t>(page) * 10u;
    const size_t count = start < total ? std::min<size_t>(10u, total - start) : 0u;
    std::vector<uint8_t> b(3u + count * 33u, 0);
    Put16(b, 0, kOpUnionAppListOk);
    b[2] = static_cast<uint8_t>(count);
    for (size_t i = 0; i < count; ++i) {
        const auto& a = pit->second[start + i];
        const size_t off = 3u + i * 33u;
        Put32(b, off, a.char_id);
        b[off + 4] = static_cast<uint8_t>(std::min<uint16_t>(a.level, 255u));
        b[off + 5] = 0;
        const size_t nlen = std::min<size_t>(a.name.size(), 16u);
        b[off + 6] = static_cast<uint8_t>(nlen);
        if (nlen > 0) std::memcpy(b.data() + off + 8, a.name.data(), nlen);
    }
    res.notices.push_back({actor_id, std::move(b)});
    return res;
}

UnionResult UnionTable::AcceptApp(uint32_t actor_id, uint32_t target_id) {
    UnionResult res;
    const uint16_t uid = UnionIdOf(actor_id);
    if (uid == 0) {
        res.notices.push_back({actor_id, Reason(kOpUnionAcceptRej, kUnionErrNoUnion)});
        return res;
    }
    auto& u = unions_.at(uid);
    if (u.owner_id != actor_id) {
        res.notices.push_back({actor_id, Reason(kOpUnionAcceptRej, kUnionErrNoPerm)});
        return res;
    }
    auto& list = pending_[uid];
    auto it = std::find_if(list.begin(), list.end(), [&](const PendingApp& a) { return a.char_id == target_id; });
    if (it == list.end() || UnionIdOf(target_id) != 0) {
        if (it != list.end()) list.erase(it);
        res.notices.push_back({actor_id, Reason(kOpUnionAcceptRej, kUnionErrNotFound)});
        return res;
    }
    const PendingApp app = *it;
    list.erase(it);
    u.members.push_back(UnionMemberRecord{app.char_id, uid, app.level, kUnionGradeMember, app.name, {}});
    by_char_[app.char_id] = uid;

    const size_t nlen = std::min<size_t>(u.name.size(), 16u);
    std::vector<uint8_t> ok(8u + nlen, 0);
    Put16(ok, 0, kOpUnionAcceptOk);
    Put16(ok, 2, uid);
    Put16(ok, 4, u.flag_id);
    ok[6] = kUnionGradeMember;
    ok[7] = static_cast<uint8_t>(nlen);
    if (nlen > 0) std::memcpy(ok.data() + 8, u.name.data(), nlen);
    res.notices.push_back({actor_id, ok});
    res.notices.push_back({app.char_id, std::move(ok)});
    res.db_dirty = true;
    res.changed_union_id = uid;
    return res;
}

UnionResult UnionTable::RejectApp(uint32_t actor_id, uint32_t target_id) {
    UnionResult res;
    const uint16_t uid = UnionIdOf(actor_id);
    if (uid == 0) {
        res.notices.push_back({actor_id, Reason(kOpUnionAcceptRej, kUnionErrNoUnion)});
        return res;
    }
    auto& u = unions_.at(uid);
    if (u.owner_id != actor_id) {
        res.notices.push_back({actor_id, Reason(kOpUnionAcceptRej, kUnionErrNoPerm)});
        return res;
    }
    auto& list = pending_[uid];
    auto it = std::find_if(list.begin(), list.end(), [&](const PendingApp& a) { return a.char_id == target_id; });
    if (it != list.end()) list.erase(it);
    res.notices.push_back({actor_id, Reason(kOpUnionAcceptRej, 0u)});
    return res;
}

UnionResult UnionTable::Info(uint32_t char_id) const {
    UnionResult res;
    const auto* u = FindOfChar(char_id);
    if (!u) {
        res.notices.push_back({char_id, Reason(kOpUnionInfoRej, kUnionErrNoUnion)});
        return res;
    }
    std::string leader, vice, my_nick;
    for (const auto& m : u->members) {
        if (m.char_id == u->owner_id || m.grade == kUnionGradeLeader) leader = m.name;
        else if (m.grade == kUnionGradeVice && vice.empty()) vice = m.name;
        if (m.char_id == char_id) my_nick = m.nickname;
    }
    std::vector<uint8_t> b(73, 0);
    Put16(b, 0, kOpUnionInfoOk);
    b[2] = static_cast<uint8_t>(std::min<size_t>(u->members.size(), 255u));
    CopyFixed(b, 3, 4, u->name);
    CopyFixed(b, 20, 21, leader);
    CopyFixed(b, 37, 38, vice);
    b[54] = 0;
    b[55] = 0;
    CopyFixed(b, 56, 57, my_nick);
    res.notices.push_back({char_id, std::move(b)});
    return res;
}

UnionResult UnionTable::MemberList(uint32_t char_id, uint8_t page, const std::vector<uint32_t>& online_ids) const {
    UnionResult res;
    const auto* u = FindOfChar(char_id);
    if (!u) {
        res.notices.push_back({char_id, Reason(kOpUnionListRej, kUnionErrNoUnion)});
        return res;
    }
    const size_t start = static_cast<size_t>(page) * 10u;
    const size_t count = start < u->members.size() ? std::min<size_t>(10u, u->members.size() - start) : 0u;
    std::vector<uint8_t> b(3u + count * 44u, 0);
    Put16(b, 0, kOpUnionListOk);
    b[2] = static_cast<uint8_t>(count);
    for (size_t i = 0; i < count; ++i) {
        const auto& m = u->members[start + i];
        const size_t off = 3u + i * 44u;
        Put32(b, off, m.char_id);
        b[off + 4] = m.grade;
        Put16(b, off + 5, m.level);
        const bool is_on = std::find(online_ids.begin(), online_ids.end(), m.char_id) != online_ids.end();
        b[off + 7] = is_on ? 1u : 0u;
        CopyFixed(b, off + 8, off + 9, m.name);
        CopyFixed(b, off + 25, off + 26, m.nickname);
    }
    res.notices.push_back({char_id, std::move(b)});
    return res;
}

UnionResult UnionTable::Leave(uint32_t char_id) {
    UnionResult res;
    const uint16_t uid = UnionIdOf(char_id);
    if (uid == 0) {
        res.notices.push_back({char_id, Reason(kOpUnionLeaveRej, kUnionErrNoUnion)});
        return res;
    }
    auto& u = unions_.at(uid);
    std::string leaving_name;
    auto it = std::find_if(u.members.begin(), u.members.end(), [&](const auto& m) { return m.char_id == char_id; });
    if (it != u.members.end()) {
        leaving_name = it->name;
        u.members.erase(it);
    }
    by_char_.erase(char_id);
    res.notices.push_back({char_id, Simple(kOpUnionLeaveOk)});
    res.db_dirty = true;
    res.changed_union_id = uid;
    res.removed_member_id = char_id;
    if (u.members.empty()) {
        unions_.erase(uid);
        res.union_deleted = true;
        return res;
    }
    if (u.owner_id == char_id) {
        u.owner_id = u.members.front().char_id;
        u.members.front().grade = kUnionGradeLeader;
    }
    auto note = StrPkt(kOpUnionLeaveNotify, leaving_name);
    for (const auto& m : u.members) res.notices.push_back({m.char_id, note});
    return res;
}

UnionResult UnionTable::Kick(uint32_t actor_id, uint32_t target_id) {
    UnionResult res;
    const uint16_t uid = UnionIdOf(actor_id);
    if (uid == 0) {
        res.notices.push_back({actor_id, Reason(kOpUnionKickRej, kUnionErrNoUnion)});
        return res;
    }
    auto& u = unions_.at(uid);
    if (u.owner_id != actor_id || actor_id == target_id) {
        res.notices.push_back({actor_id, Reason(kOpUnionKickRej, kUnionErrNoPerm)});
        return res;
    }
    auto it = std::find_if(u.members.begin(), u.members.end(), [&](const auto& m) { return m.char_id == target_id; });
    if (it == u.members.end()) {
        res.notices.push_back({actor_id, Reason(kOpUnionKickRej, kUnionErrNotFound)});
        return res;
    }
    const std::string kicked_name = it->name;
    u.members.erase(it);
    by_char_.erase(target_id);
    res.notices.push_back({actor_id, Simple(kOpUnionKickOk)});
    res.notices.push_back({target_id, Simple(kOpUnionKickNotify)});
    auto note = StrPkt(kOpUnionLeaveNotify, kicked_name);
    for (const auto& m : u.members) res.notices.push_back({m.char_id, note});
    res.db_dirty = true;
    res.changed_union_id = uid;
    res.removed_member_id = target_id;
    return res;
}

UnionResult UnionTable::ChangeRank(uint32_t actor_id, uint32_t target_id, uint8_t grade) {
    UnionResult res;
    const uint16_t uid = UnionIdOf(actor_id);
    if (uid == 0) {
        res.notices.push_back({actor_id, Reason(kOpUnionRankRej, kUnionErrNoUnion)});
        return res;
    }
    auto& u = unions_.at(uid);
    if (u.owner_id != actor_id) {
        res.notices.push_back({actor_id, Reason(kOpUnionRankRej, kUnionErrNoPerm)});
        return res;
    }
    auto it = std::find_if(u.members.begin(), u.members.end(), [&](const auto& m) { return m.char_id == target_id; });
    if (it == u.members.end()) {
        res.notices.push_back({actor_id, Reason(kOpUnionRankRej, kUnionErrNotFound)});
        return res;
    }
    it->grade = grade;
    res.notices.push_back({actor_id, Simple(kOpUnionRankOk)});
    res.notices.push_back({target_id, {static_cast<uint8_t>(kOpUnionRankNotify & 0xFFu),
                                       static_cast<uint8_t>(kOpUnionRankNotify >> 8u), grade}});
    res.db_dirty = true;
    res.changed_union_id = uid;
    return res;
}

UnionResult UnionTable::ChangeNickname(uint32_t actor_id, uint32_t target_id, std::string_view nick) {
    UnionResult res;
    const uint16_t uid = UnionIdOf(actor_id);
    if (uid == 0) {
        res.notices.push_back({actor_id, Reason(kOpUnionNickRej, kUnionErrNoUnion)});
        return res;
    }
    auto& u = unions_.at(uid);
    if (u.owner_id != actor_id) {
        res.notices.push_back({actor_id, Reason(kOpUnionNickRej, kUnionErrNoPerm)});
        return res;
    }
    auto it = std::find_if(u.members.begin(), u.members.end(), [&](const auto& m) { return m.char_id == target_id; });
    if (it == u.members.end()) {
        res.notices.push_back({actor_id, Reason(kOpUnionNickRej, kUnionErrNotFound)});
        return res;
    }
    it->nickname = CleanName(nick);
    res.notices.push_back({actor_id, Simple(kOpUnionNickOk)});
    res.notices.push_back({target_id, StrPkt(kOpUnionNickNotify, it->nickname)});
    res.db_dirty = true;
    res.changed_union_id = uid;
    return res;
}

UnionResult UnionTable::Notice(uint32_t actor_id, std::string_view msg) const {
    UnionResult res;
    const auto* u = FindOfChar(actor_id);
    if (!u) {
        res.notices.push_back({actor_id, Reason(kOpUnionNoticeRej, kUnionErrNoUnion)});
        return res;
    }
    if (u->owner_id != actor_id) {
        res.notices.push_back({actor_id, Reason(kOpUnionNoticeRej, kUnionErrNoPerm)});
        return res;
    }
    const size_t n = std::min<size_t>(msg.size(), 200u);
    std::vector<uint8_t> push(4u + n, 0);
    Put16(push, 0, kOpUnionNoticePush);
    push[2] = 0;
    push[3] = static_cast<uint8_t>(n);
    if (n > 0) std::memcpy(push.data() + 4, msg.data(), n);
    res.notices.push_back({actor_id, Simple(kOpUnionNoticeOk)});
    for (const auto& m : u->members) res.notices.push_back({m.char_id, push});
    return res;
}

UnionResult UnionTable::Chat(uint32_t sender_id, std::string_view sender_name, std::string_view msg) const {
    UnionResult res;
    const auto* u = FindOfChar(sender_id);
    if (!u) {
        res.notices.push_back({sender_id, Reason(kOpUnionChatFail, kUnionErrNoUnion)});
        return res;
    }
    const auto pkt = EncodeUnionChat(sender_name, msg);
    res.notices.push_back({sender_id, Simple(kOpUnionChatSendOk)});
    for (const auto& m : u->members) res.notices.push_back({m.char_id, pkt});
    return res;
}

} // namespace nage64
