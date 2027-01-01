#include "nage64/social_manager.hpp"

#include <algorithm>
#include <unordered_set>

namespace nage64 {

// --- Party ---
uint32_t SocialManager::CreateParty(uint32_t leader_id) {
    if (leader_id == 0) return 0;
    std::lock_guard<std::mutex> lock(mutex_);
    if (char_to_party_.contains(leader_id)) return char_to_party_[leader_id];
    const uint32_t pid = next_party_id_++;
    PartyInfo info{};
    info.party_id = pid;
    info.leader_id = leader_id;
    info.members.push_back(leader_id);
    parties_.emplace(pid, std::move(info));
    char_to_party_[leader_id] = pid;
    return pid;
}

bool SocialManager::JoinParty(uint32_t party_id, uint32_t char_id) {
    if (party_id == 0 || char_id == 0) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (char_to_party_.contains(char_id)) return false;
    const auto it = parties_.find(party_id);
    if (it == parties_.end()) return false;
    if (it->second.members.size() >= kMaxPartyMembers) return false;
    it->second.members.push_back(char_id);
    char_to_party_[char_id] = party_id;
    return true;
}

bool SocialManager::LeaveParty(uint32_t char_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto cit = char_to_party_.find(char_id);
    if (cit == char_to_party_.end()) return false;
    const uint32_t pid = cit->second;
    char_to_party_.erase(cit);
    const auto pit = parties_.find(pid);
    if (pit == parties_.end()) return true;
    auto& m = pit->second.members;
    m.erase(std::remove(m.begin(), m.end(), char_id), m.end());
    if (m.empty()) {
        parties_.erase(pit);
    } else if (pit->second.leader_id == char_id) {
        pit->second.leader_id = m.front();
    }
    return true;
}

bool SocialManager::GetPartyForChar(uint32_t char_id, PartyInfo& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto cit = char_to_party_.find(char_id);
    if (cit == char_to_party_.end()) return false;
    const auto pit = parties_.find(cit->second);
    if (pit == parties_.end()) return false;
    out = pit->second;
    return true;
}

std::vector<uint32_t> SocialManager::GetExpShareMembers(uint32_t killer_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto cit = char_to_party_.find(killer_id);
    if (cit == char_to_party_.end()) return {killer_id};
    const auto pit = parties_.find(cit->second);
    if (pit == parties_.end() || pit->second.members.empty()) return {killer_id};
    return pit->second.members;
}

// --- Atomic Trade ---
uint32_t SocialManager::OpenTrade(uint32_t char_a, uint32_t char_b) {
    if (char_a == 0 || char_b == 0 || char_a == char_b) return 0;
    std::lock_guard<std::mutex> lock(mutex_);
    if (char_to_trade_.contains(char_a) || char_to_trade_.contains(char_b)) return 0;
    const uint32_t tid = next_trade_id_++;
    TradeSession ts{};
    ts.trade_id = tid;
    ts.a.char_id = char_a;
    ts.b.char_id = char_b;
    trades_.emplace(tid, std::move(ts));
    char_to_trade_[char_a] = tid;
    char_to_trade_[char_b] = tid;
    return tid;
}

bool SocialManager::SetTradeOfferMoney(uint32_t trade_id, uint32_t char_id, uint64_t money) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = trades_.find(trade_id);
    if (it == trades_.end()) return false;
    auto& ts = it->second;
    if (ts.a.char_id == char_id) ts.a.money = money;
    else if (ts.b.char_id == char_id) ts.b.money = money;
    else return false;
    // Any offer change resets both ready flags (anti-scam protection!)
    ts.a.ready = false;
    ts.b.ready = false;
    return true;
}

bool SocialManager::AddTradeOfferSlot(uint32_t trade_id, uint32_t char_id, size_t bag_slot) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = trades_.find(trade_id);
    if (it == trades_.end()) return false;
    auto& ts = it->second;
    TradeOffer* side = (ts.a.char_id == char_id) ? &ts.a : ((ts.b.char_id == char_id) ? &ts.b : nullptr);
    if (!side) return false;
    if (std::find(side->bag_slots.begin(), side->bag_slots.end(), bag_slot) != side->bag_slots.end()) return false;
    side->bag_slots.push_back(bag_slot);
    ts.a.ready = false;
    ts.b.ready = false;
    return true;
}

bool SocialManager::SetTradeReady(uint32_t trade_id, uint32_t char_id, bool ready, bool& out_both_ready) {
    std::lock_guard<std::mutex> lock(mutex_);
    out_both_ready = false;
    const auto it = trades_.find(trade_id);
    if (it == trades_.end()) return false;
    auto& ts = it->second;
    if (ts.a.char_id == char_id) ts.a.ready = ready;
    else if (ts.b.char_id == char_id) ts.b.ready = ready;
    else return false;
    out_both_ready = ts.a.ready && ts.b.ready;
    return true;
}

bool SocialManager::GetTradeParticipants(uint32_t trade_id, uint32_t& out_a, uint32_t& out_b) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = trades_.find(trade_id);
    if (it == trades_.end()) return false;
    out_a = it->second.a.char_id;
    out_b = it->second.b.char_id;
    return true;
}

bool SocialManager::CancelTrade(uint32_t trade_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = trades_.find(trade_id);
    if (it == trades_.end()) return false;
    char_to_trade_.erase(it->second.a.char_id);
    char_to_trade_.erase(it->second.b.char_id);
    trades_.erase(it);
    return true;
}

bool SocialManager::FindFreeSlots(const InventoryContainer& bag, size_t need, std::vector<size_t>& out_slots) {
    out_slots.clear();
    if (need == 0) return true;
    for (size_t i = 0; i < bag.capacity() && out_slots.size() < need; ++i) {
        if (!bag.HasItem(i)) out_slots.push_back(i);
    }
    return out_slots.size() == need;
}

bool SocialManager::CommitTradeAtomic(
    uint32_t trade_id,
    InventoryContainer& bag_a, uint64_t& money_a,
    InventoryContainer& bag_b, uint64_t& money_b,
    std::string& out_error) {
    TradeSession ts{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = trades_.find(trade_id);
        if (it == trades_.end()) {
            out_error = "Trade not found";
            return false;
        }
        ts = it->second;
        if (!ts.a.ready || !ts.b.ready) {
            out_error = "Both players must be ready";
            return false;
        }
    }

    // 1. Validate funds (overflow-safe 64-bit checks)
    if (money_a < ts.a.money || money_b < ts.b.money) {
        out_error = "Insufficient funds";
        return false;
    }

    // 2. Validate offered slots exist & snapshot items
    std::vector<ItemInstance> items_a, items_b;
    std::unordered_set<size_t> seen_a, seen_b;
    for (size_t s : ts.a.bag_slots) {
        if (!seen_a.insert(s).second || !bag_a.HasItem(s)) {
            out_error = "Player A offered invalid/empty slot";
            return false;
        }
        items_a.push_back(*bag_a.Get(s));
    }
    for (size_t s : ts.b.bag_slots) {
        if (!seen_b.insert(s).second || !bag_b.HasItem(s)) {
            out_error = "Player B offered invalid/empty slot";
            return false;
        }
        items_b.push_back(*bag_b.Get(s));
    }

    // 3. Remove offered items into staging (safe rollback possible)
    std::vector<std::pair<size_t, ItemInstance>> removed_a, removed_b;
    for (size_t s : ts.a.bag_slots) {
        ItemInstance it{};
        if (!bag_a.Remove(s, it)) {
            for (const auto& r : removed_a) bag_a.Place(r.first, r.second);
            out_error = "Failed removing Player A item";
            return false;
        }
        removed_a.emplace_back(s, it);
    }
    for (size_t s : ts.b.bag_slots) {
        ItemInstance it{};
        if (!bag_b.Remove(s, it)) {
            for (const auto& r : removed_a) bag_a.Place(r.first, r.second);
            for (const auto& r : removed_b) bag_b.Place(r.first, r.second);
            out_error = "Failed removing Player B item";
            return false;
        }
        removed_b.emplace_back(s, it);
    }

    // 4. Verify destination slots after freeing offered slots
    std::vector<size_t> free_a, free_b;
    if (!FindFreeSlots(bag_a, items_b.size(), free_a) || !FindFreeSlots(bag_b, items_a.size(), free_b)) {
        for (const auto& r : removed_a) bag_a.Place(r.first, r.second);
        for (const auto& r : removed_b) bag_b.Place(r.first, r.second);
        out_error = "Insufficient inventory space";
        return false;
    }

    // 5. Commit both items and 64-bit money atomically
    for (size_t i = 0; i < items_b.size(); ++i) bag_a.Place(free_a[i], items_b[i]);
    for (size_t i = 0; i < items_a.size(); ++i) bag_b.Place(free_b[i], items_a[i]);
    money_a = (money_a - ts.a.money) + ts.b.money;
    money_b = (money_b - ts.b.money) + ts.a.money;

    CancelTrade(trade_id);
    return true;
}

// --- Guild / Union ---
uint32_t SocialManager::CreateGuild(uint32_t master_id, const std::string& name) {
    if (master_id == 0 || name.empty()) return 0;
    std::lock_guard<std::mutex> lock(mutex_);
    if (char_to_guild_.contains(master_id)) return 0;
    const uint32_t gid = next_guild_id_++;
    GuildInfo g{};
    g.guild_id = gid;
    g.name = name;
    g.master_id = master_id;
    g.members.push_back(master_id);
    guilds_.emplace(gid, std::move(g));
    char_to_guild_[master_id] = gid;
    return gid;
}

bool SocialManager::JoinGuild(uint32_t guild_id, uint32_t char_id) {
    if (guild_id == 0 || char_id == 0) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (char_to_guild_.contains(char_id)) return false;
    const auto it = guilds_.find(guild_id);
    if (it == guilds_.end() || it->second.members.size() >= kMaxGuildMembers) return false;
    it->second.members.push_back(char_id);
    char_to_guild_[char_id] = guild_id;
    return true;
}

bool SocialManager::LeaveGuild(uint32_t char_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto cit = char_to_guild_.find(char_id);
    if (cit == char_to_guild_.end()) return false;
    const uint32_t gid = cit->second;
    char_to_guild_.erase(cit);
    const auto git = guilds_.find(gid);
    if (git == guilds_.end()) return true;
    auto& m = git->second.members;
    m.erase(std::remove(m.begin(), m.end(), char_id), m.end());
    if (m.empty()) {
        guilds_.erase(git);
    } else if (git->second.master_id == char_id) {
        git->second.master_id = m.front();
    }
    return true;
}

bool SocialManager::GetGuildForChar(uint32_t char_id, GuildInfo& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto cit = char_to_guild_.find(char_id);
    if (cit == char_to_guild_.end()) return false;
    const auto git = guilds_.find(cit->second);
    if (git == guilds_.end()) return false;
    out = git->second;
    return true;
}

void SocialManager::OnPlayerDisconnect(uint32_t char_id) {
    LeaveParty(char_id);
    uint32_t tid = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = char_to_trade_.find(char_id);
        if (it != char_to_trade_.end()) tid = it->second;
    }
    if (tid != 0) CancelTrade(tid);
}

} // namespace nage64
