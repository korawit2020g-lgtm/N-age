#pragma once

#include "nage64/logger.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <thread>

namespace nage64 {

// Persistent TCP client for peer server links in N-Age 9.0 topology:
//   map_server <-> system_server
//   map_server <-> agent_server
//   map_server <-> npc_server
// Uses identical LE uint16-length-prefixed framing with auto-reconnect.
class TcpPeerClient {
public:
    using PacketCallback = std::function<void(std::span<const uint8_t> payload)>;
    using ConnectCallback = std::function<void()>;

    TcpPeerClient(std::string role_name, Logger& logger);
    ~TcpPeerClient();

    TcpPeerClient(const TcpPeerClient&) = delete;
    TcpPeerClient& operator=(const TcpPeerClient&) = delete;

    void SetPacketCallback(PacketCallback cb);
    void SetConnectCallback(ConnectCallback cb);
    bool Start(const std::string& host, uint16_t port);
    void Stop();

    bool SendPayload(std::span<const uint8_t> payload);
    [[nodiscard]] bool is_connected() const noexcept { return connected_.load(); }
    [[nodiscard]] const std::string& role_name() const noexcept { return role_name_; }

private:
    void IoLoop();

    std::string role_name_;
    Logger& logger_;
    std::string host_;
    uint16_t port_ = 0;
    PacketCallback on_packet_;
    ConnectCallback on_connect_;

    std::mutex send_mutex_;
    uintptr_t sock_ = static_cast<uintptr_t>(~0ULL);
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_{false};
    std::atomic<bool> connected_{false};
    std::thread worker_;
};

} // namespace nage64
