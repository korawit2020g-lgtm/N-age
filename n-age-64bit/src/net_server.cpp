#include "nage64/net_server.hpp"

#include "nage64/packet_framing.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace nage64 {
namespace {

constexpr size_t kRecvChunkBytes    = 8192u;
constexpr size_t kMaxRxBufferBytes  = 256u * 1024u;
constexpr size_t kMaxFramesPerRead  = 64u;
constexpr ULONG_PTR kShutdownKey    = 0xFFFF'FFFF'FFFF'FFFFULL;
constexpr ULONG_PTR kAcceptWakeKey  = 0xFFFF'FFFF'FFFF'FFFEULL;

bool SendAllRaw(SOCKET s, const uint8_t* data, size_t len) noexcept {
    size_t sent = 0;
    while (sent < len) {
        const int chunk = static_cast<int>((len - sent) > 65536u ? 65536u : (len - sent));
        const int n = ::send(s, reinterpret_cast<const char*>(data + sent), chunk, 0);
        if (n <= 0) {
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool FrameBytes(std::span<const uint8_t> payload, std::vector<uint8_t>& out_frame) {
    if (payload.size() > 0xFFFFu) {
        return false;
    }
    const auto len = static_cast<uint16_t>(payload.size());
    out_frame.clear();
    out_frame.reserve(2 + payload.size());
    out_frame.push_back(static_cast<uint8_t>(len & 0xFFu));
    out_frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
    out_frame.insert(out_frame.end(), payload.begin(), payload.end());
    return true;
}

} // namespace

struct NetServer::Impl {
    struct IoSession : std::enable_shared_from_this<IoSession> {
        OVERLAPPED ov{};
        WSABUF wsa_buf{};
        std::array<uint8_t, kRecvChunkBytes> chunk{};
        std::vector<uint8_t> rx_buf;
        uint64_t id = 0;
        SOCKET sock = INVALID_SOCKET;
        std::mutex send_mutex;
        std::mutex recv_mutex; // Serializes rx_buf + rate-limiter per session
        std::atomic<bool> closed{false};
        std::atomic<bool> pending_recv{false};
        std::atomic<bool> rate_exempt{false};
        std::atomic<uint64_t> last_activity_ms{0};
        uint64_t rate_window_start_ms = 0;
        uint32_t rate_window_count = 0;

        bool AllowPacket(uint32_t max_per_sec) noexcept {
            const uint64_t now = ::GetTickCount64();
            last_activity_ms.store(now);
            if (rate_exempt.load() || max_per_sec == 0) return true;
            if (now - rate_window_start_ms >= 1000) {
                rate_window_start_ms = now;
                rate_window_count = 1;
                return true;
            }
            if (rate_window_count >= max_per_sec) {
                return false;
            }
            ++rate_window_count;
            return true;
        }

        bool SendPayload(std::span<const uint8_t> payload) {
            if (closed.load()) return false;
            std::vector<uint8_t> frame;
            if (!FrameBytes(payload, frame)) return false;
            std::lock_guard<std::mutex> lock(send_mutex);
            if (closed.load() || sock == INVALID_SOCKET) return false;
            return SendAllRaw(sock, frame.data(), frame.size());
        }

        void CloseSocket() {
            if (closed.exchange(true)) return;
            std::lock_guard<std::mutex> lock(send_mutex);
            if (sock != INVALID_SOCKET) {
                ::shutdown(sock, SD_BOTH);
                ::closesocket(sock);
                sock = INVALID_SOCKET;
            }
        }
    };

    HANDLE iocp = nullptr;
    SOCKET listen_sock = INVALID_SOCKET;
    uint32_t max_clients = 500;
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> next_id{1};

    std::mutex sessions_mutex;
    std::unordered_map<uint64_t, std::shared_ptr<IoSession>> sessions;
    // Keeps IoSession alive while an overlapped WSARecv is in flight on IOCP.
    std::mutex inflight_mutex;
    std::unordered_map<uintptr_t, std::shared_ptr<IoSession>> inflight;

    std::thread accept_thread;
    std::vector<std::thread> workers;

    bool PostRecv(const std::shared_ptr<IoSession>& s) {
        if (s->closed.load() || s->sock == INVALID_SOCKET) {
            return false;
        }
        std::memset(&s->ov, 0, sizeof(OVERLAPPED));
        s->wsa_buf.buf = reinterpret_cast<CHAR*>(s->chunk.data());
        s->wsa_buf.len = static_cast<ULONG>(s->chunk.size());
        {
            std::lock_guard<std::mutex> lock(inflight_mutex);
            inflight[reinterpret_cast<uintptr_t>(&s->ov)] = s;
        }
        s->pending_recv.store(true);
        DWORD flags = 0;
        DWORD bytes = 0;
        const int rc = ::WSARecv(s->sock, &s->wsa_buf, 1, &bytes, &flags, &s->ov, nullptr);
        if (rc == SOCKET_ERROR) {
            const int err = ::WSAGetLastError();
            if (err != WSA_IO_PENDING) {
                s->pending_recv.store(false);
                std::lock_guard<std::mutex> lock(inflight_mutex);
                inflight.erase(reinterpret_cast<uintptr_t>(&s->ov));
                return false;
            }
        }
        return true;
    }

    std::shared_ptr<IoSession> TakeInflight(OVERLAPPED* ov) {
        std::lock_guard<std::mutex> lock(inflight_mutex);
        const auto it = inflight.find(reinterpret_cast<uintptr_t>(ov));
        if (it == inflight.end()) return nullptr;
        auto sp = std::move(it->second);
        inflight.erase(it);
        sp->pending_recv.store(false);
        return sp;
    }

    void RemoveSession(NetServer& owner, const std::shared_ptr<IoSession>& s) {
        s->CloseSocket();
        bool removed = false;
        {
            std::lock_guard<std::mutex> lock(sessions_mutex);
            const auto it = sessions.find(s->id);
            if (it != sessions.end()) {
                sessions.erase(it);
                removed = true;
            }
        }
        if (removed) {
            owner.active_sessions_.fetch_sub(1);
            if (owner.on_disconnect_) {
                owner.on_disconnect_(s->id);
            }
        }
    }

    void AcceptLoop(NetServer& owner) {
        while (!stop.load()) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(listen_sock, &rfds);
            timeval tv{};
            tv.tv_usec = 25'000;
            const int ready = ::select(0, &rfds, nullptr, nullptr, &tv);
            if (ready <= 0) {
                continue;
            }
            while (!stop.load()) {
                sockaddr_in cli{};
                int cli_len = sizeof(cli);
                SOCKET cs = ::accept(listen_sock, reinterpret_cast<sockaddr*>(&cli), &cli_len);
                if (cs == INVALID_SOCKET) {
                    break;
                }
                if (owner.active_sessions_.load() >= max_clients) {
                    owner.logger_.Warn("iocp", "Rejected client: max_clients reached");
                    ::closesocket(cs);
                    continue;
                }

                BOOL nodelay = TRUE;
                ::setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

                auto sess = std::make_shared<IoSession>();
                sess->id = next_id.fetch_add(1);
                sess->sock = cs;
                sess->last_activity_ms.store(::GetTickCount64());
                sess->rx_buf.reserve(4096);

                if (::CreateIoCompletionPort(reinterpret_cast<HANDLE>(cs), iocp, static_cast<ULONG_PTR>(sess->id), 0) == nullptr) {
                    owner.logger_.Error("iocp", "Failed to bind client socket to IOCP");
                    ::closesocket(cs);
                    continue;
                }

                {
                    std::lock_guard<std::mutex> lock(sessions_mutex);
                    sessions[sess->id] = sess;
                }
                owner.active_sessions_.fetch_add(1);

                if (!PostRecv(sess)) {
                    RemoveSession(owner, sess);
                }
            }
        }
    }

    void WorkerLoop(NetServer& owner) {
        std::array<PacketView, kMaxFramesPerRead> frames{};
        while (true) {
            DWORD bytes = 0;
            ULONG_PTR key = 0;
            OVERLAPPED* ov = nullptr;
            const BOOL ok = ::GetQueuedCompletionStatus(iocp, &bytes, &key, &ov, INFINITE);

            if (key == kShutdownKey || (stop.load() && ov == nullptr)) {
                break;
            }
            if (ov == nullptr || key == kAcceptWakeKey) {
                continue;
            }

            auto sess = TakeInflight(ov);
            if (!sess) {
                continue;
            }
            if (!ok || bytes == 0 || sess->closed.load()) {
                RemoveSession(owner, sess);
                continue;
            }

            owner.total_bytes_rx_.fetch_add(bytes);
            std::vector<std::vector<uint8_t>> ready_packets;
            {
                std::lock_guard<std::mutex> lock(sess->recv_mutex);
                if (sess->rx_buf.size() + bytes > kMaxRxBufferBytes) {
                    owner.logger_.Warn("iocp", "Closing session " + std::to_string(sess->id) + ": rx buffer exceeded");
                    RemoveSession(owner, sess);
                    continue;
                }
                sess->rx_buf.insert(sess->rx_buf.end(), sess->chunk.data(), sess->chunk.data() + bytes);

                const uint32_t rate_limit = owner.max_packets_per_sec_.load();
                while (!sess->closed.load()) {
                    const auto extracted = ExtractFrames(sess->rx_buf, frames, /*preserve_legacy_gt2_quirk=*/true);
                    if (extracted.packet_count == 0) {
                        break;
                    }
                    for (size_t i = 0; i < extracted.packet_count; ++i) {
                        if (!sess->AllowPacket(rate_limit)) {
                            owner.total_rate_drops_.fetch_add(1);
                            continue;
                        }
                        owner.total_packets_rx_.fetch_add(1);
                        ready_packets.emplace_back(frames[i].payload, frames[i].payload + frames[i].payload_size);
                    }
                    sess->rx_buf.erase(sess->rx_buf.begin(), sess->rx_buf.begin() + static_cast<std::ptrdiff_t>(extracted.consumed_bytes));
                }
            }

            // Re-post WSARecv only after copying out frames and releasing recv_mutex.
            if (!ready_packets.empty()) {
                SessionContext ctx;
                ctx.session_id = sess->id;
                ctx.send_payload = [weak = std::weak_ptr<IoSession>(sess)](std::span<const uint8_t> payload) {
                    auto sp = weak.lock();
                    return sp ? sp->SendPayload(payload) : false;
                };
                for (const auto& pkt : ready_packets) {
                    owner.dispatcher_.Dispatch(ctx, pkt);
                }
            }

            if (!PostRecv(sess)) {
                RemoveSession(owner, sess);
            }
        }
    }
};

NetServer::NetServer(Logger& logger, PacketDispatcher& dispatcher)
    : impl_(std::make_unique<Impl>()), logger_(logger), dispatcher_(dispatcher) {}

NetServer::~NetServer() {
    Stop();
}

void NetServer::SetDisconnectCallback(std::function<void(uint64_t session_id)> cb) {
    on_disconnect_ = std::move(cb);
}

void NetServer::SetRateLimit(uint32_t max_packets_per_sec) noexcept {
    max_packets_per_sec_.store(max_packets_per_sec);
}

bool NetServer::SetSessionRateExempt(uint64_t session_id, bool exempt) {
    std::lock_guard<std::mutex> lock(impl_->sessions_mutex);
    const auto it = impl_->sessions.find(session_id);
    if (it == impl_->sessions.end()) return false;
    it->second->rate_exempt.store(exempt);
    return true;
}

size_t NetServer::SweepIdleSessions(uint64_t idle_timeout_ms) {
    if (idle_timeout_ms == 0) return 0;
    const uint64_t now = ::GetTickCount64();
    std::vector<std::shared_ptr<Impl::IoSession>> stale;
    {
        std::lock_guard<std::mutex> lock(impl_->sessions_mutex);
        for (const auto& [_, s] : impl_->sessions) {
            const uint64_t last = s->last_activity_ms.load();
            if (last != 0 && now >= last && (now - last) >= idle_timeout_ms) {
                stale.push_back(s);
            }
        }
    }
    for (const auto& s : stale) {
        impl_->RemoveSession(*this, s);
    }
    return stale.size();
}

bool NetServer::SendToSession(uint64_t session_id, std::span<const uint8_t> payload) {
    std::shared_ptr<Impl::IoSession> sess;
    {
        std::lock_guard<std::mutex> lock(impl_->sessions_mutex);
        const auto it = impl_->sessions.find(session_id);
        if (it == impl_->sessions.end()) return false;
        sess = it->second;
    }
    return sess->SendPayload(payload);
}

void NetServer::DisconnectSession(uint64_t session_id) {
    std::shared_ptr<Impl::IoSession> sess;
    {
        std::lock_guard<std::mutex> lock(impl_->sessions_mutex);
        const auto it = impl_->sessions.find(session_id);
        if (it == impl_->sessions.end()) return;
        sess = it->second;
    }
    impl_->RemoveSession(*this, sess);
}

bool NetServer::Start(const std::string& bind_address, uint16_t port, uint32_t max_clients, uint32_t worker_count) {
    if (running_.load()) {
        return false;
    }

    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        logger_.Error("iocp", "WSAStartup failed");
        return false;
    }

    SOCKET ls = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) {
        logger_.Error("iocp", "socket() failed: " + std::to_string(::WSAGetLastError()));
        ::WSACleanup();
        return false;
    }

    BOOL reuse = TRUE;
    ::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (bind_address.empty() || bind_address == "0.0.0.0") {
        addr.sin_addr.s_addr = INADDR_ANY;
    } else if (::inet_pton(AF_INET, bind_address.c_str(), &addr.sin_addr) != 1) {
        logger_.Error("iocp", "Invalid bind address: " + bind_address);
        ::closesocket(ls);
        ::WSACleanup();
        return false;
    }

    if (::bind(ls, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        logger_.Error("iocp", "bind() failed: " + std::to_string(::WSAGetLastError()));
        ::closesocket(ls);
        ::WSACleanup();
        return false;
    }

    if (::listen(ls, SOMAXCONN) == SOCKET_ERROR) {
        logger_.Error("iocp", "listen() failed: " + std::to_string(::WSAGetLastError()));
        ::closesocket(ls);
        ::WSACleanup();
        return false;
    }

    u_long nb = 1;
    ::ioctlsocket(ls, FIONBIO, &nb);

    sockaddr_in actual{};
    int actual_len = sizeof(actual);
    if (::getsockname(ls, reinterpret_cast<sockaddr*>(&actual), &actual_len) == 0) {
        bound_port_ = ntohs(actual.sin_port);
    } else {
        bound_port_ = port;
    }

    const uint32_t hw = std::max(2u, std::min(16u, std::thread::hardware_concurrency()));
    worker_count_ = worker_count == 0 ? hw : std::max(1u, std::min(32u, worker_count));

    impl_->iocp = ::CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, worker_count_);
    if (impl_->iocp == nullptr) {
        logger_.Error("iocp", "CreateIoCompletionPort failed: " + std::to_string(::GetLastError()));
        ::closesocket(ls);
        ::WSACleanup();
        return false;
    }

    impl_->listen_sock = ls;
    impl_->max_clients = max_clients;
    impl_->stop.store(false);
    running_.store(true);

    impl_->workers.reserve(worker_count_);
    for (uint32_t i = 0; i < worker_count_; ++i) {
        impl_->workers.emplace_back([this]() { impl_->WorkerLoop(*this); });
    }
    impl_->accept_thread = std::thread([this]() { impl_->AcceptLoop(*this); });

    logger_.Info("iocp", "Listening on " + (bind_address.empty() ? "0.0.0.0" : bind_address) +
        ":" + std::to_string(bound_port_) + " (max_clients=" + std::to_string(max_clients) +
        ", workers=" + std::to_string(worker_count_) + ")");
    return true;
}

void NetServer::Stop() {
    if (!running_.exchange(false)) {
        return;
    }
    impl_->stop.store(true);

    if (impl_->accept_thread.joinable()) {
        impl_->accept_thread.join();
    }

    // Close all active client sockets so pending WSARecv operations complete immediately.
    std::vector<std::shared_ptr<Impl::IoSession>> to_close;
    {
        std::lock_guard<std::mutex> lock(impl_->sessions_mutex);
        to_close.reserve(impl_->sessions.size());
        for (auto& [_, s] : impl_->sessions) {
            to_close.push_back(s);
        }
        impl_->sessions.clear();
    }
    for (auto& s : to_close) {
        s->CloseSocket();
    }
    active_sessions_.store(0);

    // Wake and join all IOCP workers.
    for (size_t i = 0; i < impl_->workers.size(); ++i) {
        ::PostQueuedCompletionStatus(impl_->iocp, 0, kShutdownKey, nullptr);
    }
    for (auto& t : impl_->workers) {
        if (t.joinable()) t.join();
    }
    impl_->workers.clear();

    {
        std::lock_guard<std::mutex> lock(impl_->inflight_mutex);
        impl_->inflight.clear();
    }

    if (impl_->listen_sock != INVALID_SOCKET) {
        ::closesocket(impl_->listen_sock);
        impl_->listen_sock = INVALID_SOCKET;
    }
    if (impl_->iocp != nullptr) {
        ::CloseHandle(impl_->iocp);
        impl_->iocp = nullptr;
    }
    ::WSACleanup();
    logger_.Info("iocp", "Stopped");
}

} // namespace nage64
