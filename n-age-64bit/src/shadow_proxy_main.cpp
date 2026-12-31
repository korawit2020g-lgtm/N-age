#include "nage64/opcodes_generated.hpp"
#include "nage64/packet_framing.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

std::atomic<bool> g_stop{false};

void OnSignal(int) {
    g_stop.store(true);
}

bool ParseHostPort(const std::string& spec, std::string& host, uint16_t& port) {
    const auto pos = spec.rfind(':');
    if (pos == std::string::npos) return false;
    host = spec.substr(0, pos);
    if (host.empty()) host = "127.0.0.1";
    try {
        const unsigned long p = std::stoul(spec.substr(pos + 1));
        if (p == 0 || p > 65535) return false;
        port = static_cast<uint16_t>(p);
        return true;
    } catch (...) {
        return false;
    }
}

double NowEpochSec() {
    using namespace std::chrono;
    return duration_cast<duration<double>>(system_clock::now().time_since_epoch()).count();
}

void WriteJsonLine(std::mutex& mu, std::ofstream& log, uint64_t conn_id, const char* dir,
                   std::span<const uint8_t> frame) {
    if (frame.size() < 2) return;
    const uint16_t op = static_cast<uint16_t>(frame[0]) | (static_cast<uint16_t>(frame[1]) << 8);
    const auto* meta = nage64::registry::FindLegacyOpcode(op);
    static constexpr char kHex[] = "0123456789abcdef";
    const size_t n = frame.size() > 256 ? 256 : frame.size();
    const bool trunc = frame.size() > 256;
    std::string hex;
    hex.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        hex.push_back(kHex[(frame[i] >> 4) & 0xFu]);
        hex.push_back(kHex[frame[i] & 0xFu]);
    }

    char va_buf[16]{};
    if (meta) std::snprintf(va_buf, sizeof(va_buf), "0x%08X", meta->legacy_handler_va);

    char hdr[768]{};
    std::snprintf(hdr, sizeof(hdr),
                  "{\"ts\":%.4f,\"conn\":%llu,\"dir\":\"%s\",\"opcode\":\"0x%04X\",\"len\":%zu,"
                  "\"va\":\"%s\",\"hex\":\"%s\",\"truncated\":%s}\n",
                  NowEpochSec(),
                  static_cast<unsigned long long>(conn_id),
                  dir,
                  op,
                  frame.size(),
                  va_buf,
                  hex.c_str(),
                  trunc ? "true" : "false");

    std::lock_guard<std::mutex> lock(mu);
    if (log.is_open()) {
        log << hdr;
        log.flush();
    }
}

bool SendAll(SOCKET s, const uint8_t* data, int len) {
    int sent = 0;
    while (sent < len) {
        const int r = ::send(s, reinterpret_cast<const char*>(data + sent), len - sent, 0);
        if (r <= 0) return false;
        sent += r;
    }
    return true;
}

SOCKET ConnectTcp(const std::string& host, uint16_t port) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* res = nullptr;
    const std::string port_s = std::to_string(port);
    if (::getaddrinfo(host.c_str(), port_s.c_str(), &hints, &res) != 0 || !res) {
        return INVALID_SOCKET;
    }
    SOCKET s = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s != INVALID_SOCKET && ::connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen)) != 0) {
        ::closesocket(s);
        s = INVALID_SOCKET;
    }
    ::freeaddrinfo(res);
    return s;
}

void RelayLoop(SOCKET src, SOCKET dst, const char* dir, uint64_t conn_id,
               std::mutex& log_mu, std::ofstream& log, std::atomic<uint64_t>& frames_logged) {
    std::vector<uint8_t> rx_buf;
    rx_buf.reserve(8192);
    uint8_t tmp[4096]{};
    while (!g_stop.load()) {
        const int n = ::recv(src, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
        if (n <= 0) break;
        if (!SendAll(dst, tmp, n)) break;
        rx_buf.insert(rx_buf.end(), tmp, tmp + n);
        nage64::PacketView views[64]{};
        while (!rx_buf.empty()) {
            const auto res = nage64::ExtractFrames(rx_buf, views, true);
            if (res.packet_count == 0) break;
            for (size_t i = 0; i < res.packet_count; ++i) {
                WriteJsonLine(log_mu, log, conn_id, dir,
                              std::span<const uint8_t>(views[i].payload, views[i].payload_size));
                frames_logged.fetch_add(1);
            }
            rx_buf.erase(rx_buf.begin(), rx_buf.begin() + static_cast<std::ptrdiff_t>(res.consumed_bytes));
        }
    }
    ::shutdown(dst, SD_SEND);
}

int RunSelfTest() {
    SOCKET srv = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(srv, 1) != 0) {
        ::closesocket(srv);
        std::fprintf(stderr, "[SHADOW-PROXY-CPP SELFTEST] FAIL bind backend\n");
        return 1;
    }
    int alen = sizeof(addr);
    ::getsockname(srv, reinterpret_cast<sockaddr*>(&addr), &alen);
    const uint16_t b_port = ::ntohs(addr.sin_port);

    std::atomic<bool> done{false};
    std::thread echo([&]() {
        SOCKET c = ::accept(srv, nullptr, nullptr);
        if (c == INVALID_SOCKET) return;
        char buf[1024];
        int n = 0;
        while ((n = ::recv(c, buf, sizeof(buf), 0)) > 0) {
            if (!SendAll(c, reinterpret_cast<uint8_t*>(buf), n)) break;
        }
        ::closesocket(c);
        done.store(true);
    });

    // Listen proxy on ephemeral port
    SOCKET p_srv = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in p_addr{};
    p_addr.sin_family = AF_INET;
    p_addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    p_addr.sin_port = 0;
    ::bind(p_srv, reinterpret_cast<sockaddr*>(&p_addr), sizeof(p_addr));
    ::listen(p_srv, 1);
    int plen = sizeof(p_addr);
    ::getsockname(p_srv, reinterpret_cast<sockaddr*>(&p_addr), &plen);
    const uint16_t p_port = ::ntohs(p_addr.sin_port);

    std::mutex log_mu;
    std::ofstream log;
    std::atomic<uint64_t> frames_logged{0};

    std::thread pxy([&]() {
        SOCKET c = ::accept(p_srv, nullptr, nullptr);
        if (c == INVALID_SOCKET) return;
        SOCKET t = ConnectTcp("127.0.0.1", b_port);
        if (t == INVALID_SOCKET) {
            ::closesocket(c);
            return;
        }
        std::thread up([&]() { RelayLoop(c, t, "C2S", 1, log_mu, log, frames_logged); });
        RelayLoop(t, c, "S2C", 1, log_mu, log, frames_logged);
        up.join();
        ::closesocket(t);
        ::closesocket(c);
    });

    SOCKET cli = ConnectTcp("127.0.0.1", p_port);
    if (cli == INVALID_SOCKET) return 2;
    nage64::PacketWriter pw;
    pw.WriteU16(0x0C12);
    pw.WriteU16(0x1234);
    std::vector<uint8_t> framed;
    pw.BuildFrame(framed);
    SendAll(cli, framed.data(), static_cast<int>(framed.size()));
    uint8_t got[6]{};
    int got_n = 0;
    while (got_n < 6) {
        int r = ::recv(cli, reinterpret_cast<char*>(got + got_n), 6 - got_n, 0);
        if (r <= 0) break;
        got_n += r;
    }
    ::closesocket(cli);
    pxy.join();
    echo.join();
    ::closesocket(p_srv);
    ::closesocket(srv);

    const bool ok = (got_n == 6 && std::memcmp(got, framed.data(), 6) == 0 && frames_logged.load() == 2);
    std::printf("[SHADOW-PROXY-CPP SELFTEST] %s (frames=%llu)\n",
                ok ? "PASS" : "FAIL",
                static_cast<unsigned long long>(frames_logged.load()));
    return ok ? 0 : 3;
}

} // namespace

int main(int argc, char* argv[]) {
    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::fprintf(stderr, "WSAStartup failed\n");
        return 1;
    }

    std::string listen_spec, target_spec, out_path = "logs/shadow_capture.jsonl";
    bool selftest = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--selftest") selftest = true;
        else if (arg == "--listen" && i + 1 < argc) listen_spec = argv[++i];
        else if (arg == "--target" && i + 1 < argc) target_spec = argv[++i];
        else if (arg == "--out" && i + 1 < argc) out_path = argv[++i];
    }

    if (selftest) {
        const int rc = RunSelfTest();
        ::WSACleanup();
        return rc;
    }

    std::string l_host, t_host;
    uint16_t l_port = 0, t_port = 0;
    if (!ParseHostPort(listen_spec, l_host, l_port) || !ParseHostPort(target_spec, t_host, t_port)) {
        std::fprintf(stderr, "Usage: nage64_shadow_proxy --listen host:port --target host:port [--out capture.jsonl]\n");
        std::fprintf(stderr, "       nage64_shadow_proxy --selftest\n");
        ::WSACleanup();
        return 1;
    }

    std::ofstream log(out_path, std::ios::app);
    if (!log.is_open()) {
        std::fprintf(stderr, "Failed to open capture output: %s\n", out_path.c_str());
        ::WSACleanup();
        return 1;
    }

    SOCKET ls = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int yes = 1;
    ::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = ::htons(l_port);
    if (::inet_pton(AF_INET, l_host.c_str(), &addr.sin_addr) != 1 ||
        ::bind(ls, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(ls, 64) != 0) {
        std::fprintf(stderr, "Failed to bind/listen on %s:%u\n", l_host.c_str(), l_port);
        ::closesocket(ls);
        ::WSACleanup();
        return 2;
    }

    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);
    std::printf("[shadow-cpp] listening %s:%u -> %s:%u (out=%s)\n",
                l_host.c_str(), l_port, t_host.c_str(), t_port, out_path.c_str());
    std::fflush(stdout);

    std::mutex log_mu;
    std::atomic<uint64_t> conn_seq{0};
    std::atomic<uint64_t> frames_logged{0};

    while (!g_stop.load()) {
        fd_set fds{};
        FD_ZERO(&fds);
        FD_SET(ls, &fds);
        timeval tv{0, 200000};
        if (::select(0, &fds, nullptr, nullptr, &tv) <= 0) continue;

        SOCKET c = ::accept(ls, nullptr, nullptr);
        if (c == INVALID_SOCKET) continue;
        const uint64_t cid = ++conn_seq;
        std::thread([c, cid, t_host, t_port, &log_mu, &log, &frames_logged]() {
            SOCKET t = ConnectTcp(t_host, t_port);
            if (t == INVALID_SOCKET) {
                std::fprintf(stderr, "[shadow-cpp] conn=%llu connect target failed\n", static_cast<unsigned long long>(cid));
                ::closesocket(c);
                return;
            }
            std::printf("[shadow-cpp] conn=%llu opened\n", static_cast<unsigned long long>(cid));
            std::fflush(stdout);
            std::thread up([&]() { RelayLoop(c, t, "C2S", cid, log_mu, log, frames_logged); });
            RelayLoop(t, c, "S2C", cid, log_mu, log, frames_logged);
            up.join();
            ::closesocket(t);
            ::closesocket(c);
            std::printf("[shadow-cpp] conn=%llu closed (total_frames=%llu)\n",
                        static_cast<unsigned long long>(cid), static_cast<unsigned long long>(frames_logged.load()));
            std::fflush(stdout);
        }).detach();
    }

    ::closesocket(ls);
    ::WSACleanup();
    return 0;
}
