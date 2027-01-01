#pragma once

#include "nage64/inventory.hpp"

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace nage64 {

struct PartyInfo {
    uint32_t party_id = 0;
    uint32_t leader_id = 0;
    std::vector<uint32_t> members;
};

struct TradeOffer {
    uint32_t char_id = 0;
    uint64_t money = 0;
    std::vector<size_t> bag_slots;
    bool ready = false;
};

struct TradeSession {
    uint32_t trade_id = 0;
    TradeOffer a;
    TradeOffer b;
};

struct GuildInfo {
    uint32_t guild_id = 0;
    std::string name;
    uint32_t master_id = 0;
    std::vector<uint32_t> members;
};

// Thread-safe social coordinator for Party, Atomic Trade (64-bit money), and Guild/Union.
class SocialManager {
public:
    static constexpr size_t kMaxPartyMembers = 8;
    static constexpr size_t kMaxGuildMembers = 100;

    // --- Party ---
    uint32_t CreateParty(uint32_t leader_id);
    bool JoinParty(uint32_t party_id, uint32_t char_id);
    bool LeaveParty(uint32_t char_id);
    bool GetPartyForChar(uint32_t char_id, PartyInfo& out) const;
    std::vector<uint32_t> GetExpShareMembers(uint32_t killer_id) const;

    // --- Atomic Trade ---
    uint32_t OpenTrade(uint32_t char_a, uint32_t char_b);
    bool SetTradeOfferMoney(uint32_t trade_id, uint32_t char_id, uint64_t money);
    bool AddTradeOfferSlot(uint32_t trade_id, uint32_t char_id, size_t bag_slot);
    bool SetTradeReady(uint32_t trade_id, uint32_t char_id, bool ready, bool& out_both_ready);
    bool GetTradeParticipants(uint32_t trade_id, uint32_t& out_a, uint32_t& out_b) const;
    bool CancelTrade(uint32_t trade_id);
    // Atomically swaps offered money & bag items between A and B.
    // Rolls back completely if either player lacks funds or empty bag slots.
    bool CommitTradeAtomic(
        uint32_t trade_id,
        InventoryContainer& bag_a, uint64_t& money_a,
        InventoryContainer& bag_b, uint64_t& money_b,
        std::string& out_error
    );

    // --- Guild / Union ---
    uint32_t CreateGuild(uint32_t master_id, const std::string& name);
    bool JoinGuild(uint32_t guild_id, uint32_t char_id);
    bool LeaveGuild(uint32_t char_id);
    bool GetGuildForChar(uint32_t char_id, GuildInfo& out) const;

    // Cleanup on disconnect (leaves party, cancels active trade; keeps guild membership).
    void OnPlayerDisconnect(uint32_t char_id);

private:
    static bool FindFreeSlots(const InventoryContainer& bag, size_t need, std::vector<size_t>& out_slots);

    mutable std::mutex mutex_;
    uint32_t next_party_id_ = 1;
    uint32_t next_trade_id_ = 1;
    uint32_t next_guild_id_ = 1;

    std::unordered_map<uint32_t, PartyInfo> parties_;
    std::unordered_map<uint32_t, uint32_t> char_to_party_;
    std::unordered_map<uint32_t, TradeSession> trades_;
    std::unordered_map<uint32_t, uint32_t> char_to_trade_;
    std::unordered_map<uint32_t, GuildInfo> guilds_;
    std::unordered_map<uint32_t, uint32_t> char_to_guild_;
};

} // namespace nage64
