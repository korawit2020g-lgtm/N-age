#include "nage64/peer_client.hpp"

#include "nage64/packet_framing.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <array>
#include <chrono>
#include <vector>

namespace nage64 {
namespace {

bool SendAllPeer(SOCKET s, const uint8_t* data, size_t len) noexcept {
    size_t sent = 0;
    while (sent < len) {
        const int chunk = static_cast<int>((len - sent) > 65536u ? 65536u : (len - sent));
        const int n = ::send(s, reinterpret_cast<const char*>(data + sent), chunk, 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

} // namespace

TcpPeerClient::TcpPeerClient(std::string role_name, Logger& logger)
    : role_name_(std::move(role_name)), logger_(logger) {}

TcpPeerClient::~TcpPeerClient() {
    Stop();
}

void TcpPeerClient::SetPacketCallback(PacketCallback cb) {
    on_packet_ = std::move(cb);
}

void TcpPeerClient::SetConnectCallback(ConnectCallback cb) {
    on_connect_ = std::move(cb);
}

bool TcpPeerClient::Start(const std::string& host, uint16_t port) {
    if (running_.load() || host.empty() || port == 0) {
        return false;
    }
    host_ = host;
    port_ = port;
    stop_.store(false);
    running_.store(true);
    worker_ = std::thread([this]() { IoLoop(); });
    return true;
}

void TcpPeerClient::Stop() {
    if (!running_.exchange(false)) {
        return;
    }
    stop_.store(true);
    {
        std::lock_guard<std::mutex> lock(send_mutex_);
        SOCKET s = static_cast<SOCKET>(sock_);
        if (s != INVALID_SOCKET) {
            ::shutdown(s, SD_BOTH);
            ::closesocket(s);
            sock_ = static_cast<uintptr_t>(INVALID_SOCKET);
        }
    }
    connected_.store(false);
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool TcpPeerClient::SendPayload(std::span<const uint8_t> payload) {
    if (!connected_.load() || payload.size() > 0xFFFFu) {
        return false;
    }
    std::vector<uint8_t> frame;
    frame.reserve(2 + payload.size());
    const auto len = static_cast<uint16_t>(payload.size());
    frame.push_back(static_cast<uint8_t>(len & 0xFFu));
    frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
    frame.insert(frame.end(), payload.begin(), payload.end());

    std::lock_guard<std::mutex> lock(send_mutex_);
    SOCKET s = static_cast<SOCKET>(sock_);
    if (s == INVALID_SOCKET) return false;
    return SendAllPeer(s, frame.data(), frame.size());
}

void TcpPeerClient::IoLoop() {
    WSADATA wsa{};
    const bool wsa_ok = (::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    std::array<uint8_t, 8192> chunk{};
    std::array<PacketView, 64> frames{};
    std::vector<uint8_t> rx_buf;
    rx_buf.reserve(4096);

    while (!stop_.load()) {
        SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) {
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port_);
        if (::inet_pton(AF_INET, host_.c_str(), &addr.sin_addr) != 1) {
            logger_.Error("peer:" + role_name_, "Invalid host IP: " + host_);
            ::closesocket(s);
            return;
        }

        if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
            ::closesocket(s);
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }

        BOOL nodelay = TRUE;
        ::setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
        DWORD timeout_ms = 500;
        ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

        {
            std::lock_guard<std::mutex> lock(send_mutex_);
            sock_ = static_cast<uintptr_t>(s);
        }
        connected_.store(true);
        rx_buf.clear();
        logger_.Info("peer:" + role_name_, "Connected to " + host_ + ":" + std::to_string(port_));
        if (on_connect_) {
            on_connect_();
        }

        while (!stop_.load()) {
            const int n = ::recv(s, reinterpret_cast<char*>(chunk.data()), static_cast<int>(chunk.size()), 0);
            if (n > 0) {
                rx_buf.insert(rx_buf.end(), chunk.data(), chunk.data() + n);
                while (true) {
                    const auto ex = ExtractFrames(rx_buf, frames, /*preserve_legacy_gt2_quirk=*/true);
                    if (ex.packet_count == 0) break;
                    if (on_packet_) {
                        for (size_t i = 0; i < ex.packet_count; ++i) {
                            on_packet_(std::span<const uint8_t>(frames[i].payload, frames[i].payload_size));
                        }
                    }
                    rx_buf.erase(rx_buf.begin(), rx_buf.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
                }
            } else if (n == 0) {
                break;
            } else {
                const int err = ::WSAGetLastError();
                if (err != WSAETIMEDOUT && err != WSAEWOULDBLOCK) {
                    break;
                }
            }
        }

        connected_.store(false);
        {
            std::lock_guard<std::mutex> lock(send_mutex_);
            if (sock_ == static_cast<uintptr_t>(s)) {
                ::closesocket(s);
                sock_ = static_cast<uintptr_t>(INVALID_SOCKET);
            }
        }
        if (!stop_.load()) {
            logger_.Warn("peer:" + role_name_, "Disconnected; reconnecting...");
            std::this_thread::sleep_for(std::chrono::seconds(2));
        }
    }
    if (wsa_ok) {
        ::WSACleanup();
    }
}

} // namespace nage64
