#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nage64 {

// Exact N-Age 9.0 Union/Guild opcodes verified from N-Age-Play.exe
// (FUN_0042c6e0, FUN_006049e0..00604e10, FUN_00609640..0060a0e0) and map_server.exe
// (FUN_004ae860..004af530, FUN_004b51d0..004b5220).
inline constexpr uint16_t kOpUnionInfoReq      = 0x27E9u; // C2S: 2B
inline constexpr uint16_t kOpUnionInfoOk       = 0x27EAu; // S2C: 73B
inline constexpr uint16_t kOpUnionInfoRej      = 0x27EBu; // S2C: 4B
inline constexpr uint16_t kOpUnionListReq      = 0x27ECu; // C2S: 3B [op][page]
inline constexpr uint16_t kOpUnionListOk       = 0x27EDu; // S2C: 3 + 44*N
inline constexpr uint16_t kOpUnionListRej      = 0x27EEu; // S2C: 4B
inline constexpr uint16_t kOpUnionApplyReq     = 0x27F0u; // C2S: [op][nlen][mlen][grade][name 16B][msg]
inline constexpr uint16_t kOpUnionApplyOk      = 0x27F1u; // S2C: 2B
inline constexpr uint16_t kOpUnionApplyRej     = 0x27F2u; // S2C: 4B
inline constexpr uint16_t kOpUnionAppListReq   = 0x27F3u; // C2S: 3B [op][page]
inline constexpr uint16_t kOpUnionAppListOk    = 0x27F4u; // S2C: 3 + 33*N
inline constexpr uint16_t kOpUnionAppListRej   = 0x27F5u; // S2C: 4B
inline constexpr uint16_t kOpUnionAcceptReq    = 0x27F9u; // C2S: 6B [op][target_id]
inline constexpr uint16_t kOpUnionAcceptOk     = 0x27FAu; // S2C: 8+N [op][upropid][uflagid][grade][len][union_name]
inline constexpr uint16_t kOpUnionRejectReq    = 0x27FBu; // C2S: 6B [op][target_id]
inline constexpr uint16_t kOpUnionAcceptRej    = 0x27FCu; // S2C: 4B
inline constexpr uint16_t kOpUnionLeaveReq     = 0x27FDu; // C2S: 2B
inline constexpr uint16_t kOpUnionLeaveNotify  = 0x27FEu; // S2C: 3+N [op][len][name]
inline constexpr uint16_t kOpUnionLeaveOk      = 0x27FFu; // S2C: 2B
inline constexpr uint16_t kOpUnionLeaveRej     = 0x2800u; // S2C: 4B
inline constexpr uint16_t kOpUnionKickReq      = 0x2801u; // C2S: 6B [op][target_id]
inline constexpr uint16_t kOpUnionKickNotify   = 0x2802u; // S2C: 2B
inline constexpr uint16_t kOpUnionKickOk       = 0x2803u; // S2C: 2B
inline constexpr uint16_t kOpUnionKickRej      = 0x2804u; // S2C: 4B
inline constexpr uint16_t kOpUnionRankReq      = 0x2805u; // C2S: 7B [op][target_id][grade]
inline constexpr uint16_t kOpUnionRankNotify   = 0x2806u; // S2C: 3B [op][grade]
inline constexpr uint16_t kOpUnionRankOk       = 0x2807u; // S2C: 2B
inline constexpr uint16_t kOpUnionRankRej      = 0x2808u; // S2C: 4B
inline constexpr uint16_t kOpUnionCreateReq    = 0x2809u; // C2S: 3+N [op][len][name]
inline constexpr uint16_t kOpUnionCreateOk     = 0x280Au; // S2C: 6B [op][upropid u16][uflagid u16]
inline constexpr uint16_t kOpUnionCreateRej    = 0x280Bu; // S2C: 4B [op][reason u16]
inline constexpr uint16_t kOpUnionNickReq      = 0x280Cu; // C2S: 7+N [op][target_id][len][nick]
inline constexpr uint16_t kOpUnionNickNotify   = 0x280Du; // S2C: 3+N [op][len][nick]
inline constexpr uint16_t kOpUnionNickOk       = 0x280Eu; // S2C: 2B
inline constexpr uint16_t kOpUnionNickRej      = 0x280Fu; // S2C: 4B
inline constexpr uint16_t kOpUnionNoticeReq    = 0x2810u; // C2S: 3+N [op][len][msg]
inline constexpr uint16_t kOpUnionNoticeOk     = 0x2811u; // S2C: 2B
inline constexpr uint16_t kOpUnionNoticeRej    = 0x2812u; // S2C: 4B
inline constexpr uint16_t kOpUnionNoticePush   = 0x2813u; // S2C: 4+N [op][type][len][msg]
inline constexpr uint16_t kOpUnionChatReq      = 0x2A0Au; // C2S: 3+N [op][len][msg]
inline constexpr uint16_t kOpUnionChatSendOk   = 0x2A0Bu; // S2C: 2B
inline constexpr uint16_t kOpUnionChatFail     = 0x2A0Cu; // S2C: 4B [op][reason]
inline constexpr uint16_t kOpUnionChatMsg      = 0x2A0Du; // S2C: 20+N [op][nlen][name 16B][mlen][msg]

inline constexpr uint8_t  kUnionGradeLeader    = 0u;
inline constexpr uint8_t  kUnionGradeVice      = 1u;
inline constexpr uint8_t  kUnionGradeMember    = 4u;

inline constexpr uint16_t kUnionErrInUnion     = 1u;
inline constexpr uint16_t kUnionErrBadName     = 2u;
inline constexpr uint16_t kUnionErrNoUnion     = 2u;
inline constexpr uint16_t kUnionErrNoPerm      = 3u;
inline constexpr uint16_t kUnionErrNotFound    = 4u;

struct UnionMemberRecord {
    uint32_t char_id = 0;
    uint16_t union_id = 0;
    uint16_t level = 1;
    uint8_t grade = kUnionGradeMember;
    std::string name;
    std::string nickname;
};

struct UnionRecord {
    uint16_t union_id = 0;
    uint16_t flag_id = 0;
    uint32_t owner_id = 0;
    std::string name;
    std::vector<UnionMemberRecord> members;
};

struct UnionNotice {
    uint32_t to_char_id = 0;
    std::vector<uint8_t> packet;
};

struct UnionResult {
    std::vector<UnionNotice> notices;
    bool db_dirty = false;
    uint16_t changed_union_id = 0;
    uint32_t removed_member_id = 0;
    bool union_deleted = false;
};

bool IsUnionOpcode(std::span<const uint8_t> packet) noexcept;

// In-memory Union/Guild roster (loaded from / persisted to NAGE_TEST UnionInfo & UnionMember).
class UnionTable {
public:
    void LoadFrom(std::vector<UnionRecord> unions);
    const UnionRecord* FindById(uint16_t union_id) const noexcept;
    const UnionRecord* FindOfChar(uint32_t char_id) const noexcept;
    uint16_t UnionIdOf(uint32_t char_id) const noexcept;
    const UnionMemberRecord* FindMember(uint32_t char_id) const noexcept;

    UnionResult Create(uint32_t owner_id, std::string_view owner_name, uint16_t owner_lv, std::string_view union_name);
    UnionResult JoinDirect(uint16_t union_id, uint32_t char_id, std::string_view char_name, uint16_t level);
    UnionResult Apply(uint32_t char_id, std::string_view char_name, uint16_t level, std::string_view union_name);
    UnionResult AppList(uint32_t actor_id, uint8_t page) const;
    UnionResult AcceptApp(uint32_t actor_id, uint32_t target_id);
    UnionResult RejectApp(uint32_t actor_id, uint32_t target_id);
    UnionResult Info(uint32_t char_id) const;
    UnionResult MemberList(uint32_t char_id, uint8_t page, const std::vector<uint32_t>& online_ids) const;
    UnionResult Leave(uint32_t char_id);
    UnionResult Kick(uint32_t actor_id, uint32_t target_id);
    UnionResult ChangeRank(uint32_t actor_id, uint32_t target_id, uint8_t grade);
    UnionResult ChangeNickname(uint32_t actor_id, uint32_t target_id, std::string_view nick);
    UnionResult Notice(uint32_t actor_id, std::string_view msg) const;
    UnionResult Chat(uint32_t sender_id, std::string_view sender_name, std::string_view msg) const;

private:
    struct PendingApp {
        uint32_t char_id = 0;
        uint16_t level = 1;
        std::string name;
    };

    uint16_t next_union_id_ = 3000u;
    std::unordered_map<uint16_t, UnionRecord> unions_;
    std::unordered_map<uint32_t, uint16_t> by_char_;
    std::unordered_map<uint16_t, std::vector<PendingApp>> pending_;
};

} // namespace nage64
