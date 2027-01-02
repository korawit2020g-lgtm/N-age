#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nage64 {

// Exact N-Age 9.0 chat protocol verified from N-Age-Play.exe (FUN_0042f0a0 / FUN_0042f110 /
// FUN_0042f020 / FUN_00427540 / FUN_00428f70 / FUN_004296e0 / FUN_00429b70 / FUN_0042c6e0 /
// VA 0x0057EFB1..0x0057F2BC), agent_server.exe (thunk_FUN_00411060 / FUN_00412f80) and
// map_server.exe (FUN_004acf80 / FUN_004ad100).
inline constexpr uint16_t kOpLocalChat     = 0x0BF9u; // C2S: [op u16][len u8][text]; S2C: [op u16][id u32][len u8][text]
inline constexpr uint16_t kOpPartyChat     = 0x0CB5u; // C2S: [op u16][len u8][text]; S2C: [op u16][id u32][len u8][text]
inline constexpr uint16_t kOpWhisper       = 0x2743u; // S2C target: [op u16][id u32][nlen u8][mlen u8][name 16B][msg]
inline constexpr uint16_t kOpWhisperSend   = 0x2744u; // C2S: [op u16][nlen u8][mlen u8][target 16B][msg]
inline constexpr uint16_t kOpWhisperOk     = 0x2745u; // S2C sender: [op u16]
inline constexpr uint16_t kOpWhisperReject = 0x2746u; // S2C sender: [op u16][reason u16]
inline constexpr uint16_t kOpUnionChatSend = 0x2A0Au; // C2S: [op u16][len u8][text]
inline constexpr uint16_t kOpUnionChatOk   = 0x2A0Bu; // S2C sender: [op u16]
inline constexpr uint16_t kOpUnionChatRej  = 0x2A0Cu; // S2C sender: [op u16][reason u16]
inline constexpr uint16_t kOpUnionChat     = 0x2A0Du; // S2C member: [op u16][nlen u8][name 16B][mlen u8][msg]

inline constexpr uint16_t kWhisperNotFound = 0x07D5u;
inline constexpr uint16_t kWhisperBlocked  = 0x17F7u;
inline constexpr uint16_t kUnionNoGuild    = 2u;
inline constexpr size_t   kMaxChatBytes    = 200u;
inline constexpr size_t   kMaxChatName     = 16u;
inline constexpr float    kLocalChatRange  = 120.0f;

enum class ChatKind : uint8_t {
    None = 0,
    Local,
    Party,
    Whisper,
    Union,
};

struct ChatRequest {
    ChatKind kind = ChatKind::None;
    std::string target;
    std::string text;
};

using Packet = std::vector<uint8_t>;

// Returns true when packet starts with a known chat C2S opcode (local, party, whisper, union).
bool IsChatOpcode(std::span<const uint8_t> packet) noexcept;

// Parses a C2S chat frame. Returns ChatKind::None on malformed or empty messages.
ChatRequest ParseChatRequest(std::span<const uint8_t> packet);

// ASCII case-insensitive equality for legacy character names (preserves CP874/high bytes verbatim).
bool SameChatName(std::string_view a, std::string_view b) noexcept;

Packet EncodeLocalChat(uint32_t sender_id, std::string_view text);
Packet EncodePartyChat(uint32_t sender_id, std::string_view text);
Packet EncodeWhisper(uint32_t sender_id, std::string_view sender_name, std::string_view text);
Packet EncodeWhisperOk();
Packet EncodeWhisperReject(uint16_t reason);
Packet EncodeUnionChat(std::string_view sender_name, std::string_view text);
Packet EncodeUnionReject(uint16_t reason);

} // namespace nage64
