#pragma once

#include "nage64/logger.hpp"
#include "nage64/packet_dispatcher.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace nage64 {

// Native 64-bit Windows IOCP (I/O Completion Ports) TCP server.
// Replaces both 32-bit COM INetwork.dll and the Phase 0 select() loop.
// Scales cleanly to thousands of concurrent sessions with exact N-Age 9.0
// LE uint16-length-prefixed framing per connection.
class NetServer {
public:
    NetServer(Logger& logger, PacketDispatcher& dispatcher);
    ~NetServer();

    NetServer(const NetServer&) = delete;
    NetServer& operator=(const NetServer&) = delete;

    // Starts IOCP workers, binds and listens. Pass port=0 for an ephemeral OS port.
    // worker_count=0 auto-selects based on hardware_concurrency (clamped 2..16).
    bool Start(const std::string& bind_address, uint16_t port, uint32_t max_clients, uint32_t worker_count = 0);
    void Stop();

    void SetDisconnectCallback(std::function<void(uint64_t session_id)> cb);
    void SetRateLimit(uint32_t max_packets_per_sec) noexcept;
    // Exempts authenticated peer server links (system/agent/npc) from per-player anti-flood
    // so startup table bursts (e.g. 758 x 0x0D5B in <2 ms) are never dropped.
    bool SetSessionRateExempt(uint64_t session_id, bool exempt);
    size_t SweepIdleSessions(uint64_t idle_timeout_ms);
    bool SendToSession(uint64_t session_id, std::span<const uint8_t> payload);
    void DisconnectSession(uint64_t session_id);

    [[nodiscard]] bool is_running() const noexcept { return running_.load(); }
    [[nodiscard]] uint16_t bound_port() const noexcept { return bound_port_; }
    [[nodiscard]] uint32_t worker_count() const noexcept { return worker_count_; }
    [[nodiscard]] uint64_t active_sessions() const noexcept { return active_sessions_.load(); }
    [[nodiscard]] uint64_t total_packets_received() const noexcept { return total_packets_rx_.load(); }
    [[nodiscard]] uint64_t total_bytes_received() const noexcept { return total_bytes_rx_.load(); }
    [[nodiscard]] uint64_t total_rate_limited_drops() const noexcept { return total_rate_drops_.load(); }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;

    Logger& logger_;
    PacketDispatcher& dispatcher_;
    uint16_t bound_port_ = 0;
    uint32_t worker_count_ = 0;
    std::atomic<bool> running_{false};
    std::atomic<uint32_t> max_packets_per_sec_{200};
    std::atomic<uint64_t> active_sessions_{0};
    std::atomic<uint64_t> total_packets_rx_{0};
    std::atomic<uint64_t> total_bytes_rx_{0};
    std::atomic<uint64_t> total_rate_drops_{0};
    std::function<void(uint64_t)> on_disconnect_;
};

} // namespace nage64
