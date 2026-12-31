#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

namespace nage64 {

// Known server type identifiers observed in map_server.exe recvmsg.cpp
namespace server_type {
    inline constexpr uint8_t kUnknown = 0;
    inline constexpr uint8_t kSystem  = 1;
    inline constexpr uint8_t kNpc     = 4;
    inline constexpr uint8_t kAgent   = 8; // Verified from VA 0x00496BFF (push 8)
} // namespace server_type

struct PeerServerInfo {
    uint16_t server_id   = 0;
    uint8_t  type        = server_type::kUnknown;
    uint64_t session_id  = 0;
    std::function<bool(std::span<const uint8_t>)> send_payload;
};

// Replacement for legacy map_server.exe SystemMgr (ds:[0x00648624]).
class PeerRegistry {
public:
    void Register(PeerServerInfo info);
    bool RemoveByServerId(uint16_t server_id);
    bool RemoveBySession(uint64_t session_id);

    bool FindById(uint16_t server_id, PeerServerInfo& out) const;
    bool FindFirstByType(uint8_t type, PeerServerInfo& out) const;
    bool ForwardToType(uint8_t type, std::span<const uint8_t> payload) const;

    size_t count() const;

private:
    mutable std::mutex mutex_;
    std::unordered_map<uint16_t, PeerServerInfo> by_id_;
    std::unordered_map<uint64_t, uint16_t> session_to_id_;
};

} // namespace nage64
