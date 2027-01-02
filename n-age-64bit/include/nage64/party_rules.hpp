#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nage64 {

// Exact N-Age 9.0 party protocol verified from N-Age-Play.exe (FUN_004bea20 / FUN_004bf0a0 /
// FUN_004bf3e0 / FUN_004bf570 / FUN_004bf620 / FUN_004bf890 / FUN_004bfb70 / FUN_004bfbf0 /
// FUN_004bfef0 / FUN_006042e0..00604440 / FUN_00607e40..006082d0).
inline constexpr uint16_t kOpPartyCreated   = 0x27A4u; // S2C: 31B peer info when 2-person party forms
inline constexpr uint16_t kOpPartyInvite    = 0x27A5u; // C2S: 6B [op u16][target_id u32]
inline constexpr uint16_t kOpPartyCancelReq = 0x27A6u; // C2S: 6B [op u16][target_id u32]
inline constexpr uint16_t kOpPartyInquire   = 0x27A7u; // S2C: 6B [op u16][inviter_id u32]
inline constexpr uint16_t kOpPartyAccept    = 0x27A8u; // C2S: 6B [op u16][inviter_id u32]
inline constexpr uint16_t kOpPartyJoined    = 0x27A9u; // S2C: 31B new member info to existing members
inline constexpr uint16_t kOpPartyInfo      = 0x27AAu; // S2C: 7 + 35*N full member list to newcomer
inline constexpr uint16_t kOpPartyCancelled = 0x27ABu; // S2C: 2B invite cancelled
inline constexpr uint16_t kOpPartyRejectReq = 0x27ACu; // C2S: 6B [op u16][inviter_id u32]
inline constexpr uint16_t kOpPartyRejected  = 0x27ADu; // S2C: 4B [op u16][reason u16]
inline constexpr uint16_t kOpPartyLeft      = 0x27AEu; // S2C: 6B [op u16][leaver_id u32]
inline constexpr uint16_t kOpPartyLeaveReq  = 0x27AFu; // C2S: 2B [op u16]
inline constexpr uint16_t kOpPartyLeaveOk   = 0x27B0u; // S2C: 2B [op u16]
inline constexpr uint16_t kOpPartyLeaveRej  = 0x27B1u; // S2C: 4B [op u16][reason u16]
inline constexpr uint16_t kOpPartyStatus    = 0x27BEu; // S2C: 38B [op u16][status u8][member 35B]

inline constexpr uint8_t  kPartyStatusUpdate = 0u;
inline constexpr uint8_t  kPartyStatusDead   = 1u;
inline constexpr uint8_t  kPartyStatusAlive  = 2u;
inline constexpr float    kPartyExpRange     = 40.0f;

inline constexpr size_t   kMaxPartyMembers  = 4u;
inline constexpr uint16_t kPartyReasonRefused = 1u;
inline constexpr uint16_t kPartyReasonFull    = 2u;
inline constexpr uint16_t kPartyReasonBusy    = 3u;
inline constexpr uint16_t kPartyReasonNotIn   = 4u;
inline constexpr uint16_t kPartyReasonOffline = 5u;

using Packet = std::vector<uint8_t>;

struct PartyMemberInfo {
    uint32_t char_id = 0;
    uint8_t char_no = 0;
    uint16_t level = 1;
    std::string name;
    float x = 0.0f;
    float z = 0.0f;
    uint8_t map_id = 1;
};

struct PartyNotice {
    uint32_t to_char_id = 0;
    Packet packet;
};

bool IsPartyOpcode(std::span<const uint8_t> packet) noexcept;

Packet EncodePartyPeer(uint16_t op, const PartyMemberInfo& m);
Packet EncodePartyInquire(uint32_t inviter_id);
Packet EncodePartyInfo(uint32_t leader_id, const std::vector<PartyMemberInfo>& members);
Packet EncodePartySimple(uint16_t op);
Packet EncodePartyReason(uint16_t op, uint16_t reason);
Packet EncodePartyLeft(uint32_t leaver_id);
Packet EncodePartyStatus(uint8_t status, const PartyMemberInfo& m, uint32_t hp_value = 0);

// Calculates each eligible party member's EXP share when N >= 2 members share a kill.
// Adds +10% bonus per extra member (2p=110%, 3p=120%, 4p=130%), at least 1 EXP each.
uint64_t CalcPartyExpShare(uint64_t base_exp, size_t member_count) noexcept;

// In-memory party roster & pending invite manager (guarded by caller's mutex).
class PartyTable {
public:
    // Returns all member char_ids in the same party as char_id (empty if solo).
    std::vector<uint32_t> MembersOf(uint32_t char_id) const;
    bool InParty(uint32_t char_id) const noexcept;
    uint32_t LeaderOf(uint32_t char_id) const noexcept;

    // Validates and registers a pending invite inviter -> target.
    std::vector<PartyNotice> Invite(uint32_t inviter_id, uint32_t target_id, bool target_online);

    // Cancels a pending invite sent by inviter -> target.
    std::vector<PartyNotice> Cancel(uint32_t inviter_id, uint32_t target_id);

    // Accepts a pending invite inviter -> target. Uses info_fn(id) to populate 0x27A4/0x27A9/0x27AA.
    std::vector<PartyNotice> Accept(
        uint32_t inviter_id,
        uint32_t target_id,
        const std::vector<PartyMemberInfo>& infos
    );

    // Rejects a pending invite inviter -> target.
    std::vector<PartyNotice> Reject(uint32_t inviter_id, uint32_t target_id);

    // Removes char_id from their party (disbands when < 2 remain) and clears pending invites.
    std::vector<PartyNotice> Leave(uint32_t char_id, bool notify_self);

private:
    struct Party {
        uint32_t id = 0;
        uint32_t leader_id = 0;
        std::vector<uint32_t> members;
    };

    uint32_t next_party_id_ = 1u;
    std::unordered_map<uint32_t, Party> parties_;
    std::unordered_map<uint32_t, uint32_t> char_party_;
    std::unordered_map<uint32_t, uint32_t> pending_by_target_; // target_id -> inviter_id
};

} // namespace nage64
