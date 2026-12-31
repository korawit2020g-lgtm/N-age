#include "nage64/packet_dispatcher.hpp"

namespace nage64 {

void PacketDispatcher::RegisterHandler(uint16_t opcode, PacketHandler handler) {
    handlers_[opcode] = std::move(handler);
}

void PacketDispatcher::SetUnknownHandler(PacketHandler handler) {
    unknown_handler_ = std::move(handler);
}

bool PacketDispatcher::Dispatch(SessionContext& ctx, std::span<const uint8_t> full_payload) const {
    if (full_payload.size() < 2) {
        return false;
    }

    const uint16_t opcode = static_cast<uint16_t>(full_payload[0]) |
        static_cast<uint16_t>(static_cast<uint16_t>(full_payload[1]) << 8);
    const std::span<const uint8_t> body = full_payload.subspan(2);

    const auto it = handlers_.find(opcode);
    if (it != handlers_.end() && it->second) {
        it->second(ctx, opcode, body);
        return true;
    }

    if (unknown_handler_) {
        unknown_handler_(ctx, opcode, body);
    }
    return false;
}

} // namespace nage64
