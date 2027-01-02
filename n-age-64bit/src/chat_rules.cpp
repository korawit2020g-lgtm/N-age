#include "nage64/chat_rules.hpp"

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

unsigned char ToLowerAscii(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c - 'A' + 'a') : c;
}

std::string_view ClampText(std::string_view text) noexcept {
    return text.substr(0, std::min(text.size(), kMaxChatBytes));
}

Packet EncodeIdChat(uint16_t op, uint32_t sender_id, std::string_view text) {
    const auto clamped = ClampText(text);
    Packet p;
    p.reserve(7u + clamped.size());
    Put16(p, op);
    Put32(p, sender_id);
    p.push_back(static_cast<uint8_t>(clamped.size()));
    p.insert(p.end(), clamped.begin(), clamped.end());
    return p;
}

} // namespace

bool IsChatOpcode(std::span<const uint8_t> packet) noexcept {
    if (packet.size() < 2u) return false;
    const uint16_t op = Get16(packet, 0);
    return op == kOpLocalChat || op == kOpPartyChat || op == kOpWhisperSend || op == kOpUnionChatSend;
}

ChatRequest ParseChatRequest(std::span<const uint8_t> packet) {
    ChatRequest req{};
    if (packet.size() < 3u) return req;
    const uint16_t op = Get16(packet, 0);
    if (op == kOpLocalChat || op == kOpPartyChat || op == kOpUnionChatSend) {
        const size_t len = packet[2];
        if (len == 0u || 3u + len > packet.size()) return req;
        const size_t use = std::min(len, kMaxChatBytes);
        req.kind = op == kOpLocalChat ? ChatKind::Local : op == kOpPartyChat ? ChatKind::Party : ChatKind::Union;
        req.text.assign(reinterpret_cast<const char*>(packet.data() + 3u), use);
        return req;
    }
    if (op == kOpWhisperSend) {
        if (packet.size() < 20u) return req;
        const size_t nlen = packet[2];
        const size_t mlen = packet[3];
        if (nlen == 0u || nlen > kMaxChatName || mlen == 0u || 20u + mlen > packet.size()) return req;
        const size_t use = std::min(mlen, kMaxChatBytes);
        req.kind = ChatKind::Whisper;
        req.target.assign(reinterpret_cast<const char*>(packet.data() + 4u), nlen);
        req.text.assign(reinterpret_cast<const char*>(packet.data() + 20u), use);
        return req;
    }
    return req;
}

bool SameChatName(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (ToLowerAscii(static_cast<unsigned char>(a[i])) != ToLowerAscii(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

Packet EncodeLocalChat(uint32_t sender_id, std::string_view text) {
    return EncodeIdChat(kOpLocalChat, sender_id, text);
}

Packet EncodePartyChat(uint32_t sender_id, std::string_view text) {
    return EncodeIdChat(kOpPartyChat, sender_id, text);
}

Packet EncodeWhisper(uint32_t sender_id, std::string_view sender_name, std::string_view text) {
    const auto name = sender_name.substr(0, std::min(sender_name.size(), kMaxChatName));
    const auto msg = ClampText(text);
    Packet p;
    p.reserve(24u + msg.size());
    Put16(p, kOpWhisper);
    Put32(p, sender_id);
    p.push_back(static_cast<uint8_t>(name.size()));
    p.push_back(static_cast<uint8_t>(msg.size()));
    p.insert(p.end(), name.begin(), name.end());
    p.resize(24u, 0u);
    p.insert(p.end(), msg.begin(), msg.end());
    return p;
}

Packet EncodeWhisperOk() {
    Packet p;
    Put16(p, kOpWhisperOk);
    return p;
}

Packet EncodeWhisperReject(uint16_t reason) {
    Packet p;
    Put16(p, kOpWhisperReject);
    Put16(p, reason);
    return p;
}

Packet EncodeUnionChat(std::string_view sender_name, std::string_view text) {
    const auto name = sender_name.substr(0, std::min(sender_name.size(), kMaxChatName));
    const auto msg = ClampText(text);
    Packet p;
    p.reserve(20u + msg.size());
    Put16(p, kOpUnionChat);
    p.push_back(static_cast<uint8_t>(name.size()));
    p.insert(p.end(), name.begin(), name.end());
    p.resize(19u, 0u);
    p.push_back(static_cast<uint8_t>(msg.size()));
    p.insert(p.end(), msg.begin(), msg.end());
    return p;
}

Packet EncodeUnionReject(uint16_t reason) {
    Packet p;
    Put16(p, kOpUnionChatRej);
    Put16(p, reason);
    return p;
}

} // namespace nage64
