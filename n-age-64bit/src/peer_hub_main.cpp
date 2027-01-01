#include "nage64/packet_framing.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

std::atomic<bool> g_stop{false};
std::mutex g_agent_mu;
SOCKET g_agent_sock = INVALID_SOCKET;
std::atomic<int> g_sys_rx_count{0};
std::atomic<int> g_agent_rx_count{0};
std::atomic<int> g_be0_rx_count{0};
std::atomic<int> g_bfb_rx_count{0};

void OnSignal(int) {
    g_stop.store(true);
}

bool SendFrame(SOCKET s, std::span<const uint8_t> payload) {
    if (s == INVALID_SOCKET || payload.size() > 0xFFFFu) return false;
    std::vector<uint8_t> f;
    f.reserve(2 + payload.size());
    const uint16_t len = static_cast<uint16_t>(payload.size());
    f.push_back(static_cast<uint8_t>(len & 0xFFu));
    f.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
    f.insert(f.end(), payload.begin(), payload.end());
    size_t sent = 0;
    while (sent < f.size()) {
        const int n = ::send(s, reinterpret_cast<const char*>(f.data() + sent), static_cast<int>(f.size() - sent), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool SendBootTableBurst(SOCKET s) {
    // Exact live N-Age 9.0 boot table sequence captured from map30/map31
    const uint8_t ef0[] = {0xF0, 0x0E, 0xF6, 0x02}; // 758
    if (!SendFrame(s, ef0)) return false;
    const uint8_t d5b[] = {0x5B, 0x0D, 0x01, 0x00, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00};
    for (int i = 0; i < 758; ++i) {
        if (!SendFrame(s, d5b)) return false;
    }
    const uint8_t ef1[] = {0xF1, 0x0E};
    const uint8_t e1a[] = {0x1A, 0x0E, 0x16, 0x49}; // 18710
    const uint8_t e85[] = {0x85, 0x0E, 0x1F, 0x10, 0x49}; // 31, 18704
    const uint8_t d83[] = {0x83, 0x0D, 0x11}; // 17
    const uint8_t d85[] = {0x85, 0x0D};
    const uint8_t ed6[] = {0xD6, 0x0E, 0x06}; // 6
    const uint8_t ed8[] = {0xD8, 0x0E};
    const uint8_t dfd[] = {0xFD, 0x0D, 0x40, 0x42, 0x0F, 0x00, 0x80, 0x84, 0x1E, 0x00, 0x40, 0x42, 0x0F, 0x00, 0xCC, 0xCC, 0xCC, 0xCC};
    nage64::PacketWriter d3c; d3c.WriteU16(0x0D3C); d3c.WriteU16(20);
    nage64::PacketWriter db5; db5.WriteU16(0x0DB5); db5.WriteU16(6);
    nage64::PacketWriter f96; f96.WriteU16(0x0F96); f96.WriteU16(200);
    nage64::PacketWriter d5c; d5c.WriteU16(0x0D5C); d5c.WriteU16(3);
    d5c.WriteU32(0); d5c.WriteU32(1'000'000); d5c.WriteU32(2'000'000);

    return SendFrame(s, ef1) && SendFrame(s, e1a) && SendFrame(s, e85) &&
           SendFrame(s, d83) && SendFrame(s, d85) && SendFrame(s, ed6) &&
           SendFrame(s, ed8) && SendFrame(s, dfd) &&
           SendFrame(s, d3c.payload()) && SendFrame(s, db5.payload()) &&
           SendFrame(s, f96.payload()) && SendFrame(s, d5c.payload());
}

SOCKET BindListen(const std::string& host, uint16_t port, uint16_t& out_port) {
    SOCKET ls = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int yes = 1;
    ::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1 ||
        ::bind(ls, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(ls, 16) != 0) {
        ::closesocket(ls);
        return INVALID_SOCKET;
    }
    int len = sizeof(addr);
    ::getsockname(ls, reinterpret_cast<sockaddr*>(&addr), &len);
    out_port = ntohs(addr.sin_port);
    return ls;
}

void HandleSystemClient(SOCKET s, bool trigger_probe) {
    std::vector<uint8_t> rx;
    uint8_t tmp[4096]{};
    nage64::PacketView views[64]{};
    bool boot_sent = false;
    while (!g_stop.load()) {
        const int n = ::recv(s, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
        if (n <= 0) break;
        rx.insert(rx.end(), tmp, tmp + n);
        while (!rx.empty()) {
            const auto ex = nage64::ExtractFrames(rx, views, true);
            if (ex.packet_count == 0) break;
            for (size_t i = 0; i < ex.packet_count; ++i) {
                if (views[i].payload_size < 2) continue;
                const uint16_t op = static_cast<uint16_t>(views[i].payload[0]) |
                                    (static_cast<uint16_t>(views[i].payload[1]) << 8);
                g_sys_rx_count.fetch_add(1);
                if (op == 0x0004 && !boot_sent) {
                    boot_sent = true;
                    uint16_t map_port = 0;
                    if (views[i].payload_size >= 4) {
                        std::memcpy(&map_port, views[i].payload + 2, 2);
                    }
                    std::printf("[peer-hub:sys] 0x0004 map startup port=%u -> sending 771 boot frames\n", map_port);
                    std::fflush(stdout);
                    SendBootTableBurst(s);
                    if (trigger_probe) {
                        // Also send live 0x0CB2 (char 400020) and 0x0BFB broadcast relay probe
                        const uint8_t cb2[] = {0xB2, 0x0C, 0x94, 0x1A, 0x06, 0x00};
                        const uint8_t bfb[] = {0xFB, 0x0B, 0x03, 0x00};
                        SendFrame(s, cb2);
                        SendFrame(s, bfb);
                    }
                }
            }
            rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
        }
    }
    ::closesocket(s);
}

void HandleAgentClient(SOCKET s) {
    {
        std::lock_guard<std::mutex> lock(g_agent_mu);
        g_agent_sock = s;
    }
    std::vector<uint8_t> rx;
    uint8_t tmp[4096]{};
    nage64::PacketView views[64]{};
    while (!g_stop.load()) {
        const int n = ::recv(s, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
        if (n <= 0) break;
        rx.insert(rx.end(), tmp, tmp + n);
        while (!rx.empty()) {
            const auto ex = nage64::ExtractFrames(rx, views, true);
            if (ex.packet_count == 0) break;
            for (size_t i = 0; i < ex.packet_count; ++i) {
                if (views[i].payload_size < 2) continue;
                const uint16_t op = static_cast<uint16_t>(views[i].payload[0]) |
                                    (static_cast<uint16_t>(views[i].payload[1]) << 8);
                g_agent_rx_count.fetch_add(1);
                if (op == 0x0004) {
                    uint16_t map_port = 0;
                    if (views[i].payload_size >= 4) std::memcpy(&map_port, views[i].payload + 2, 2);
                    std::printf("[peer-hub:agt] 0x0004 map startup port=%u\n", map_port);
                    std::fflush(stdout);
                } else if (op == 0x0BE0) {
                    g_be0_rx_count.fetch_add(1);
                    std::printf("[peer-hub:agt] 0x0BE0 received (from 0x0CB2 relay!)\n");
                    std::fflush(stdout);
                } else if (op == 0x0BFB) {
                    g_bfb_rx_count.fetch_add(1);
                    std::printf("[peer-hub:agt] 0x0BFB broadcast relay received!\n");
                    std::fflush(stdout);
                }
            }
            rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
        }
    }
    ::closesocket(s);
}

void AcceptLoop(SOCKET ls, bool is_sys, bool trigger_probe) {
    while (!g_stop.load()) {
        fd_set fds{};
        FD_ZERO(&fds);
        FD_SET(ls, &fds);
        timeval tv{0, 200000};
        if (::select(0, &fds, nullptr, nullptr, &tv) <= 0) continue;
        SOCKET c = ::accept(ls, nullptr, nullptr);
        if (c == INVALID_SOCKET) continue;
        std::thread([c, is_sys, trigger_probe]() {
            if (is_sys) HandleSystemClient(c, trigger_probe);
            else HandleAgentClient(c);
        }).detach();
    }
}

} // namespace

int main(int argc, char* argv[]) {
    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;

    std::string host = "127.0.0.1";
    uint16_t sys_port = 15001;
    uint16_t agt_port = 17001;
    bool selftest = false;
    bool probe = false;
    int run_sec = 0;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--selftest") selftest = true;
        else if (arg == "--probe") probe = true;
        else if (arg == "--host" && i + 1 < argc) host = argv[++i];
        else if (arg == "--sys-port" && i + 1 < argc) sys_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--agent-port" && i + 1 < argc) agt_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--duration-sec" && i + 1 < argc) run_sec = std::stoi(argv[++i]);
    }

    uint16_t bound_sys = 0, bound_agt = 0;
    SOCKET ls_sys = BindListen(host, selftest ? 0 : sys_port, bound_sys);
    SOCKET ls_agt = BindListen(host, selftest ? 0 : agt_port, bound_agt);
    if (ls_sys == INVALID_SOCKET || ls_agt == INVALID_SOCKET) {
        std::fprintf(stderr, "[peer-hub] FAIL bind listeners\n");
        if (ls_sys != INVALID_SOCKET) ::closesocket(ls_sys);
        if (ls_agt != INVALID_SOCKET) ::closesocket(ls_agt);
        ::WSACleanup();
        return 2;
    }

    if (selftest) {
        std::printf("[PEER-HUB SELFTEST] PASS sys_port=%u agent_port=%u\n", bound_sys, bound_agt);
        ::closesocket(ls_sys);
        ::closesocket(ls_agt);
        ::WSACleanup();
        return 0;
    }

    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);
    std::printf("[peer-hub] READY sys=%s:%u agent=%s:%u probe=%d\n",
                host.c_str(), bound_sys, host.c_str(), bound_agt, probe ? 1 : 0);
    std::fflush(stdout);

    std::thread t_sys([&]() { AcceptLoop(ls_sys, true, probe); });
    std::thread t_agt([&]() { AcceptLoop(ls_agt, false, false); });

    const auto start = std::chrono::steady_clock::now();
    while (!g_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (run_sec > 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count();
            if (elapsed >= run_sec) break;
        }
    }
    g_stop.store(true);
    t_sys.join();
    t_agt.join();
    ::closesocket(ls_sys);
    ::closesocket(ls_agt);
    std::printf("[peer-hub] SUMMARY sys_rx=%d agent_rx=%d be0=%d bfb=%d\n",
                g_sys_rx_count.load(), g_agent_rx_count.load(), g_be0_rx_count.load(), g_bfb_rx_count.load());
    ::WSACleanup();
    return 0;
}
