#pragma once

#include "nage64/packet_framing.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <unordered_map>

namespace nage64 {

struct SessionContext {
    uint64_t session_id = 0;
    std::function<bool(std::span<const uint8_t> payload)> send_payload;
};

using PacketHandler = std::function<void(SessionContext& ctx, uint16_t opcode, std::span<const uint8_t> body)>;

// Modular replacement for map_server.exe's monolithic switch at VA 0x004679D0..0x0049DA54.
// Each gameplay subsystem registers its own opcode handlers cleanly.
class PacketDispatcher {
public:
    void RegisterHandler(uint16_t opcode, PacketHandler handler);
    void SetUnknownHandler(PacketHandler handler);

    // Parses leading LE uint16 opcode and dispatches the remaining payload body.
    // Returns false if packet is shorter than 2 bytes or no handler matched.
    bool Dispatch(SessionContext& ctx, std::span<const uint8_t> full_payload) const;

    [[nodiscard]] size_t handler_count() const noexcept { return handlers_.size(); }

private:
    std::unordered_map<uint16_t, PacketHandler> handlers_;
    PacketHandler unknown_handler_;
};

} // namespace nage64
