#include "nage64/chat_rules.hpp"
#include "nage64/legacy_client_crypto.hpp"
#include "nage64/legacy_enter_world.hpp"
#include "nage64/npc_shop.hpp"
#include "nage64/packet_framing.hpp"
#include "nage64/party_rules.hpp"
#include "nage64/personal_shop.hpp"
#include "nage64/player_rules.hpp"
#include "nage64/spawn_world.hpp"
#include "nage64/trade_rules.hpp"
#include "nage64/warehouse_rules.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

constexpr uint16_t kLegacyVerCheck     = 0x0009u;
constexpr uint16_t kLegacyVerOk        = 0x000Au;
constexpr uint16_t kLegacyEnterGameReq = 0x0BBCu;
constexpr uint16_t kLegacySelCharOk    = 0x0BBDu;
constexpr uint16_t kLegacyAgentAuthReq = 0x0BC2u;
constexpr uint16_t kLegacyAgentAuthOk  = 0x0BC3u;
constexpr uint16_t kLegacyLoginReq     = 0x2711u;
constexpr uint16_t kLegacyLoginOk      = 0x2712u;
constexpr uint16_t kLegacyNewCharReq   = 0x2714u;
constexpr uint16_t kLegacyNewCharOk    = 0x2715u;
constexpr uint16_t kLegacySelCharReq   = 0x2717u;
constexpr uint16_t kLegacySelCharMap   = 0x271Au;

struct SoakConfig {
    std::string host = "127.0.0.1";
    uint16_t login_port = 300;
    uint16_t agent_port = 100;
    int clients = 12;
    int duration_sec = 45;
    std::string account_prefix = "soak";
    std::string report_path;
};

struct CategoryMetrics {
    std::atomic<uint64_t> ok{0};
    std::atomic<uint64_t> errors{0};
};

struct AggregateMetrics {
    std::atomic<int> clients_connected{0};
    std::atomic<int> ready_in_world{0};
    std::atomic<uint64_t> packets_sent{0};
    std::atomic<uint64_t> packets_recv{0};
    std::atomic<uint64_t> unexpected_disconnects{0};
    CategoryMetrics movement;
    CategoryMetrics chat;
    CategoryMetrics combat;
    CategoryMetrics shop;
    CategoryMetrics inventory_warehouse;
    CategoryMetrics party;
    CategoryMetrics trade;
    CategoryMetrics personal_shop;
};

struct PairSync {
    std::mutex mu;
    std::condition_variable cv;
    uint32_t char_id[2]{};
    std::string char_name[2];
    int town_round[2]{};
    int party_stage = 0;  // 0=idle, 1=chatted, 2=done, -1=abort
    int trade_stage = 0;  // 0=idle, 1=started, 2=done, -1=abort
    int pshop_stage = 0;  // 0=idle, 1=open, 2=done, -1=abort
};

bool IsLoopbackIPv4(std::string_view host) noexcept {
    if (host.empty() || host.size() > 64u) return false;
    std::string s(host);
    in_addr addr{};
    if (::inet_pton(AF_INET, s.c_str(), &addr) != 1) return false;
    const uint32_t ip = ntohl(addr.s_addr);
    return (ip >> 24u) == 127u;
}

uint16_t ReadU16(std::span<const uint8_t> b, size_t off) noexcept {
    return static_cast<uint16_t>(b[off] | (static_cast<uint16_t>(b[off + 1]) << 8u));
}

uint32_t ReadU32(std::span<const uint8_t> b, size_t off) noexcept {
    return static_cast<uint32_t>(ReadU16(b, off)) |
           (static_cast<uint32_t>(ReadU16(b, off + 2u)) << 16u);
}

void WriteU16(std::span<uint8_t> b, size_t off, uint16_t v) noexcept {
    b[off] = static_cast<uint8_t>(v & 0xFFu);
    b[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
}

void WriteU32(std::span<uint8_t> b, size_t off, uint32_t v) noexcept {
    WriteU16(b, off, static_cast<uint16_t>(v & 0xFFFFu));
    WriteU16(b, off + 2u, static_cast<uint16_t>(v >> 16u));
}

bool SendRawFrame(SOCKET s, std::span<const uint8_t> payload, std::atomic<uint64_t>* sent_cnt = nullptr) {
    if (s == INVALID_SOCKET || payload.size() > 0xFFFFu) return false;
    std::vector<uint8_t> frame;
    frame.reserve(2u + payload.size());
    const uint16_t len = static_cast<uint16_t>(payload.size());
    frame.push_back(static_cast<uint8_t>(len & 0xFFu));
    frame.push_back(static_cast<uint8_t>(len >> 8u));
    frame.insert(frame.end(), payload.begin(), payload.end());
    size_t sent = 0;
    while (sent < frame.size()) {
        const int n = ::send(s, reinterpret_cast<const char*>(frame.data() + sent),
                             static_cast<int>(frame.size() - sent), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    if (sent_cnt) sent_cnt->fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool RecvOneFrame(SOCKET s, std::vector<uint8_t>& rx, std::vector<uint8_t>& out,
                  int timeout_ms, std::atomic<uint64_t>* recv_cnt = nullptr) {
    uint8_t tmp[4096]{};
    nage64::PacketView views[1]{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        if (!rx.empty()) {
            const auto ex = nage64::ExtractFrames(rx, views, true);
            if (ex.packet_count > 0) {
                out.assign(views[0].payload, views[0].payload + views[0].payload_size);
                rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
                if (recv_cnt) recv_cnt->fetch_add(1, std::memory_order_relaxed);
                return true;
            }
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return false;
        const auto rem_ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const int wait_ms = static_cast<int>(std::clamp<long long>(rem_ms, 1, 50));
        fd_set fds{};
        FD_ZERO(&fds);
        FD_SET(s, &fds);
        timeval tv{wait_ms / 1000, (wait_ms % 1000) * 1000};
        const int sel = ::select(0, &fds, nullptr, nullptr, &tv);
        if (sel < 0) return false;
        if (sel == 0) continue;
        const int n = ::recv(s, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
        if (n <= 0) return false;
        rx.insert(rx.end(), tmp, tmp + n);
    }
}

SOCKET ConnectTcp(const std::string& host, uint16_t port) {
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return INVALID_SOCKET;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1 ||
        ::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

struct EntityInfo {
    uint32_t id = 0;
    uint8_t role = 0;
    bool is_npc = false;
    bool is_monster = false;
    bool is_player = false;
    uint32_t hp = 0;
    float x = 0.0f;
    float z = 0.0f;
};

struct BagSlotMirror {
    uint16_t id = 0;
    uint32_t serial = 0;
    uint16_t count = 0;
};

class SoakClient {
public:
    SoakClient(int index, const SoakConfig& cfg, AggregateMetrics& metrics,
               PairSync* pair, int pair_role)
        : index_(index), cfg_(cfg), metrics_(metrics), pair_(pair), pair_role_(pair_role) {}

    ~SoakClient() { Close(); }

    void Close() {
        if (sock_ != INVALID_SOCKET) {
            ::closesocket(sock_);
            sock_ = INVALID_SOCKET;
        }
    }

    bool ConnectAndEnterWorld() {
        char acct_buf[32]{};
        std::snprintf(acct_buf, sizeof(acct_buf), "%s%02d", cfg_.account_prefix.c_str(), index_ + 1);
        const std::string account(acct_buf);
        std::string pass(acct_buf); // matches --soak-test password convention; wiped immediately after sealing 0x2711

        SOCKET ls = ConnectTcp(cfg_.host, cfg_.login_port);
        if (ls == INVALID_SOCKET) {
            SecureZeroMemory(pass.data(), pass.size());
            return false;
        }

        std::vector<uint8_t> lrx, pkt, env;
        if (!RecvOneFrame(ls, lrx, pkt, 5000, &metrics_.packets_recv) ||
            pkt.size() != 66u || pkt[0] != 0x2Bu || pkt[1] != 0x29u) {
            SecureZeroMemory(pass.data(), pass.size());
            ::closesocket(ls);
            return false;
        }
        nage64::LegacyClientCrypto lcli;
        if (!lcli.InitFromDescriptor(std::span<const uint8_t>(pkt.data() + 2u, 64u))) {
            SecureZeroMemory(pass.data(), pass.size());
            ::closesocket(ls);
            return false;
        }

        std::vector<uint8_t> req(36, 0);
        req[0] = static_cast<uint8_t>(kLegacyLoginReq & 0xFFu);
        req[1] = static_cast<uint8_t>(kLegacyLoginReq >> 8u);
        req[2] = static_cast<uint8_t>(std::min<size_t>(account.size(), 16u));
        req[3] = static_cast<uint8_t>(std::min<size_t>(pass.size(), 16u));
        std::memcpy(req.data() + 4u, account.data(), req[2]);
        std::memcpy(req.data() + 20u, pass.data(), req[3]);
        const bool sealed_login = lcli.SealEnvelope(req, env);
        SecureZeroMemory(req.data(), req.size());
        SecureZeroMemory(pass.data(), pass.size());
        pass.clear();
        if (!sealed_login || !SendRawFrame(ls, env, &metrics_.packets_sent)) {
            ::closesocket(ls);
            return false;
        }

        std::vector<uint8_t> login_ok, ver_pkt;
        if (!RecvOneFrame(ls, lrx, login_ok, 5000, &metrics_.packets_recv) ||
            login_ok.size() < 8u || ReadU16(login_ok, 0) != kLegacyLoginOk) {
            ::closesocket(ls);
            return false;
        }
        const uint8_t char_count = login_ok[7];
        bool has_slot1 = false;
        for (size_t i = 0; i < char_count && 8u + (i + 1u) * 45u <= login_ok.size(); ++i) {
            if (login_ok[8u + i * 45u + 6u] == 1u) {
                has_slot1 = true;
                break;
            }
        }

        if (!RecvOneFrame(ls, lrx, ver_pkt, 5000, &metrics_.packets_recv) ||
            ver_pkt.size() != 6u || ReadU16(ver_pkt, 0) != kLegacyVerCheck) {
            ::closesocket(ls);
            return false;
        }

        const uint8_t ver_ok[2] = {static_cast<uint8_t>(kLegacyVerOk & 0xFFu), static_cast<uint8_t>(kLegacyVerOk >> 8u)};
        if (!lcli.SealEnvelope(ver_ok, env) || !SendRawFrame(ls, env, &metrics_.packets_sent)) {
            ::closesocket(ls);
            return false;
        }

        if (!has_slot1) {
            char cname_buf[32]{};
            const uint32_t tag = static_cast<uint32_t>(::GetTickCount64() & 0xFFFFu);
            std::snprintf(cname_buf, sizeof(cname_buf), "Sk%02d%04X", index_ + 1, tag);
            const std::string cname(cname_buf);
            std::vector<uint8_t> cr{
                static_cast<uint8_t>(kLegacyNewCharReq & 0xFFu),
                static_cast<uint8_t>(kLegacyNewCharReq >> 8u),
                1u, 1u, 0u, 0x10u, 0x20u, 0x20u, 0x20u,
                20u, 20u, 15u, 0u, 0u, 2u,
                static_cast<uint8_t>(cname.size())
            };
            cr.insert(cr.end(), cname.begin(), cname.end());
            cr.resize(std::max<size_t>(cr.size(), 32u), 0u);
            std::vector<uint8_t> cr_ans;
            if (!lcli.SealEnvelope(cr, env) || !SendRawFrame(ls, env, &metrics_.packets_sent) ||
                !RecvOneFrame(ls, lrx, cr_ans, 5000, &metrics_.packets_recv) ||
                cr_ans.size() < 2u || ReadU16(cr_ans, 0) != kLegacyNewCharOk) {
                ::closesocket(ls);
                return false;
            }
        }

        const uint8_t sel_req[3] = {
            static_cast<uint8_t>(kLegacySelCharReq & 0xFFu),
            static_cast<uint8_t>(kLegacySelCharReq >> 8u),
            1u
        };
        std::vector<uint8_t> sel_map;
        if (!lcli.SealEnvelope(sel_req, env) || !SendRawFrame(ls, env, &metrics_.packets_sent) ||
            !RecvOneFrame(ls, lrx, sel_map, 5000, &metrics_.packets_recv) ||
            sel_map.size() != 3u || ReadU16(sel_map, 0) != kLegacySelCharMap) {
            ::closesocket(ls);
            return false;
        }

        const uint8_t enter_req[3] = {
            static_cast<uint8_t>(kLegacyEnterGameReq & 0xFFu),
            static_cast<uint8_t>(kLegacyEnterGameReq >> 8u),
            0x02u
        };
        std::vector<uint8_t> sel_ok;
        if (!lcli.SealEnvelope(enter_req, env) || !SendRawFrame(ls, env, &metrics_.packets_sent) ||
            !RecvOneFrame(ls, lrx, sel_ok, 5000, &metrics_.packets_recv) ||
            sel_ok.size() != 37u || ReadU16(sel_ok, 0) != kLegacySelCharOk) {
            ::closesocket(ls);
            return false;
        }

        char_id_ = ReadU32(sel_ok, 2u);
        std::array<uint32_t, 4> handoff_keys{};
        std::memcpy(handoff_keys.data(), sel_ok.data() + 6u, 16u);
        ::closesocket(ls);

        sock_ = ConnectTcp(cfg_.host, cfg_.agent_port);
        if (sock_ == INVALID_SOCKET) return false;

        nage64::PacketWriter bc2(22);
        bc2.WriteU16(kLegacyAgentAuthReq);
        bc2.WriteU32(char_id_);
        for (uint32_t k : handoff_keys) bc2.WriteU32(k);
        if (!SendRawFrame(sock_, bc2.payload(), &metrics_.packets_sent)) {
            Close();
            return false;
        }

        std::vector<uint8_t> bc3;
        if (!RecvOneFrame(sock_, rx_, bc3, 5000, &metrics_.packets_recv) ||
            bc3.size() != 66u || ReadU16(bc3, 0) != kLegacyAgentAuthOk) {
            Close();
            return false;
        }
        if (!crypto_.InitFromDescriptor(std::span<const uint8_t>(bc3.data() + 2u, 64u))) {
            Close();
            return false;
        }

        std::vector<uint8_t> ew;
        if (!RecvOneFrame(sock_, rx_, ew, 8000, &metrics_.packets_recv) ||
            ew.size() != nage64::kLegacyEnterWorldSize ||
            ReadU16(ew, 0) != nage64::kOpLegacyEnterWorld) {
            Close();
            return false;
        }

        ParseEnterWorld(ew);

        if (pair_ != nullptr) {
            std::lock_guard<std::mutex> lock(pair_->mu);
            pair_->char_id[pair_role_] = char_id_;
            pair_->char_name[pair_role_] = char_name_;
            pair_->cv.notify_all();
        }
        metrics_.clients_connected.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    void RunSoak(std::chrono::steady_clock::time_point end_time,
                 const std::atomic<bool>& all_ready,
                 const std::atomic<bool>& abort_all) {
        // Wait until all clients enter world (up to 15s) while pumping socket
        const auto barrier_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (!all_ready.load() && !abort_all.load() && std::chrono::steady_clock::now() < barrier_deadline) {
            if (!PumpOnce(25)) return;
        }
        if (abort_all.load() || !all_ready.load()) return;

        // Equip weapon in bag[0] if weapon slot is empty
        EnsureWeaponEquipped();

        int round = 0;
        while (std::chrono::steady_clock::now() < end_time && !disconnected_) {
            ++round;
            DoMovement();
            if (disconnected_ || std::chrono::steady_clock::now() >= end_time) break;

            DoChat();
            if (disconnected_ || std::chrono::steady_clock::now() >= end_time) break;

            DoShop();
            if (disconnected_ || std::chrono::steady_clock::now() >= end_time) break;

            DoInventoryAndWarehouse();
            if (disconnected_ || std::chrono::steady_clock::now() >= end_time) break;

            DoCombat();
            if (disconnected_ || std::chrono::steady_clock::now() >= end_time) break;

            if (pair_ != nullptr) {
                DoPairedActions(round, end_time);
            }
        }

        // Drain briefly on shutdown so server replies settle
        PumpOnce(50);
    }

    uint32_t char_id() const noexcept { return char_id_; }
    bool disconnected() const noexcept { return disconnected_; }

private:
    int index_ = 0;
    const SoakConfig& cfg_;
    AggregateMetrics& metrics_;
    PairSync* pair_ = nullptr;
    int pair_role_ = 0;

    SOCKET sock_ = INVALID_SOCKET;
    nage64::LegacyClientCrypto crypto_;
    std::vector<uint8_t> rx_;
    bool disconnected_ = false;

    uint32_t char_id_ = 0;
    std::string char_name_;
    uint8_t job_ = 2;
    uint32_t money_ = 0;
    uint32_t bank_money_ = 0;
    float x_ = 278.0f;
    float z_ = 500.0f;
    bool weapon_equipped_ = false;
    std::array<BagSlotMirror, 18> bag_{};

    std::unordered_map<uint32_t, EntityInfo> entities_;
    std::unordered_set<uint32_t> active_banners_;

    // Protocol transient flags
    std::optional<uint16_t> last_reply_op_;
    std::vector<uint8_t> last_reply_;
    bool local_chat_seen_ = false;
    bool party_chat_seen_ = false;
    uint32_t pending_party_inviter_ = 0;
    bool in_party_ = false;

    bool trade_started_ = false;
    bool trade_peer_item_ = false;
    std::array<uint8_t, 60> trade_offered_item_{};
    bool trade_peer_money_ = false;
    uint32_t trade_peer_money_amt_ = 0;
    bool trade_peer_ready_ = false;
    bool trade_completed_ = false;
    bool trade_ended_ = false;

    bool pshop_open_ = false;
    bool pshop_sold_notified_ = false;
    bool pshop_closed_ = false;
    bool pshop_buy_ok_ = false;
    std::array<uint8_t, 60> pshop_bought_raw_{};

    void ParseEnterWorld(std::span<const uint8_t> c32) {
        money_ = ReadU32(c32, 0x16u);
        x_ = static_cast<float>(ReadU16(c32, 7u)) * 0.05f;
        z_ = static_cast<float>(ReadU16(c32, 9u)) * 0.05f;
        job_ = c32[0x8Fu];
        const uint8_t nlen = std::min<uint8_t>(c32[0x6Fu], 16u);
        char_name_.assign(reinterpret_cast<const char*>(c32.data() + 0x70u), nlen);
        weapon_equipped_ = ReadU16(c32, 0xBBu + 2u * 60u) != 0u;
        for (size_t i = 0; i < bag_.size(); ++i) {
            const size_t o = 0x2E7u + i * 60u;
            bag_[i].id = ReadU16(c32, o);
            bag_[i].serial = ReadU32(c32, o + 2u);
            bag_[i].count = bag_[i].id == 0u ? 0u : std::max<uint16_t>(ReadU16(c32, o + 56u), 1u);
        }
    }

    bool SendSealed(std::span<const uint8_t> plain) {
        if (disconnected_ || sock_ == INVALID_SOCKET) return false;
        std::vector<uint8_t> env;
        if (!crypto_.SealEnvelope(plain, env) || !SendRawFrame(sock_, env, &metrics_.packets_sent)) {
            disconnected_ = true;
            metrics_.unexpected_disconnects.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        return true;
    }

    void ProcessFrame(std::span<const uint8_t> f) {
        if (f.size() < 2u) return;
        const uint16_t op = ReadU16(f, 0);
        if (op == nage64::kOpEntityAppear && f.size() == nage64::kEntityAppearSize) {
            EntityInfo e{};
            e.id = ReadU32(f, 4u);
            e.is_player = (f[13] & 0xF0u) == 0u;
            e.is_npc = (f[13] == 0x1Fu);
            e.is_monster = !e.is_player && !e.is_npc;
            e.x = static_cast<float>(ReadU16(f, 18u)) * 0.05f;
            e.z = static_cast<float>(ReadU16(f, 20u)) * 0.05f;
            e.hp = ReadU32(f, 26u);
            e.role = f[0x41u];
            entities_[e.id] = e;
        } else if (op == nage64::kOpEntityRemove && f.size() >= 6u) {
            entities_.erase(ReadU32(f, 2u));
        } else if (op == nage64::kOpEntityWalk && f.size() >= 18u) {
            if (auto it = entities_.find(ReadU32(f, 2u)); it != entities_.end()) {
                it->second.x = static_cast<float>(ReadU16(f, 12u)) * 0.05f;
                it->second.z = static_cast<float>(ReadU16(f, 14u)) * 0.05f;
            }
        } else if (op == nage64::kOpEntityStop && f.size() >= 11u) {
            if (auto it = entities_.find(ReadU32(f, 2u)); it != entities_.end()) {
                it->second.x = static_cast<float>(ReadU16(f, 7u)) * 0.05f;
                it->second.z = static_cast<float>(ReadU16(f, 9u)) * 0.05f;
            }
        } else if (op == nage64::kOpHitResult && f.size() >= 21u) {
            const uint32_t tid = ReadU32(f, 2u);
            const uint32_t rem_hp = ReadU32(f, 17u);
            if (rem_hp == 0u) entities_.erase(tid);
            else if (auto it = entities_.find(tid); it != entities_.end()) it->second.hp = rem_hp;
        } else if (op == nage64::kOpHitSeen && f.size() >= 17u) {
            const uint32_t tid = ReadU32(f, 6u);
            const uint32_t rem_hp = ReadU32(f, 13u);
            if (rem_hp == 0u) entities_.erase(tid);
            else if (auto it = entities_.find(tid); it != entities_.end()) it->second.hp = rem_hp;
        } else if (op == nage64::kOpPlayerDied && f.size() >= 14u) {
            const uint8_t rev[2] = {
                static_cast<uint8_t>(nage64::kOpReviveInTown & 0xFFu),
                static_cast<uint8_t>(nage64::kOpReviveInTown >> 8u)
            };
            (void)SendSealed(rev);
        } else if (op == nage64::kOpLocalChat && f.size() >= 7u) {
            if (ReadU32(f, 2u) == char_id_) local_chat_seen_ = true;
        } else if (op == nage64::kOpPartyChat && f.size() >= 7u) {
            party_chat_seen_ = true;
        } else if (op == nage64::kOpPartyInquire && f.size() >= 6u) {
            pending_party_inviter_ = ReadU32(f, 2u);
        } else if (op == nage64::kOpPartyCreated && f.size() == 31u) {
            in_party_ = true;
        } else if (op == nage64::kOpPartyLeft || op == nage64::kOpPartyLeaveOk) {
            in_party_ = false;
        } else if (op == nage64::kOpTradeStartNotify && f.size() >= 6u) {
            trade_started_ = true;
            trade_ended_ = false;
        } else if (op == nage64::kOpTradePeerItem && f.size() >= 64u) {
            trade_peer_item_ = true;
            std::memcpy(trade_offered_item_.data(), f.data() + 2u, 60u);
        } else if (op == nage64::kOpTradePeerMoney && f.size() >= 6u) {
            trade_peer_money_ = true;
            trade_peer_money_amt_ = ReadU32(f, 2u);
        } else if (op == nage64::kOpTradePeerCheckOn) {
            trade_peer_ready_ = true;
        } else if (op == nage64::kOpTradeComplete) {
            trade_completed_ = true;
            trade_started_ = false;
        } else if (op == nage64::kOpTradeEndNotify || op == nage64::kOpTradeEndOk) {
            trade_ended_ = true;
            trade_started_ = false;
        } else if (op == nage64::kOpPersonalShopBanner && f.size() >= 7u) {
            active_banners_.insert(ReadU32(f, 2u));
        } else if (op == nage64::kOpPersonalShopEndArea && f.size() >= 6u) {
            active_banners_.erase(ReadU32(f, 2u));
        } else if (op == nage64::kOpPersonalShopSoldNotify && f.size() >= 15u) {
            pshop_sold_notified_ = true;
            money_ = ReadU32(f, 11u);
        } else if (op == nage64::kOpPersonalShopCloseOk) {
            pshop_open_ = false;
            pshop_closed_ = true;
        } else if (op == nage64::kOpPersonalShopBuyOk && f.size() >= 68u) {
            pshop_buy_ok_ = true;
            std::memcpy(pshop_bought_raw_.data(), f.data() + 4u, 60u);
            money_ = ReadU32(f, 64u);
        }
        last_reply_op_ = op;
        last_reply_.assign(f.begin(), f.end());
    }

    bool PumpOnce(int wait_ms) {
        if (disconnected_ || sock_ == INVALID_SOCKET) return false;
        nage64::PacketView views[32]{};
        auto drain_rx = [&]() {
            while (!rx_.empty()) {
                const auto ex = nage64::ExtractFrames(rx_, views, true);
                if (ex.packet_count == 0) break;
                for (size_t i = 0; i < ex.packet_count; ++i) {
                    metrics_.packets_recv.fetch_add(1, std::memory_order_relaxed);
                    ProcessFrame(std::span<const uint8_t>(views[i].payload, views[i].payload_size));
                }
                rx_.erase(rx_.begin(), rx_.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
            }
        };
        drain_rx();
        fd_set fds{};
        FD_ZERO(&fds);
        FD_SET(sock_, &fds);
        timeval tv{wait_ms / 1000, (wait_ms % 1000) * 1000};
        const int sel = ::select(0, &fds, nullptr, nullptr, &tv);
        if (sel < 0) {
            disconnected_ = true;
            metrics_.unexpected_disconnects.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        if (sel > 0) {
            uint8_t tmp[4096]{};
            const int n = ::recv(sock_, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
            if (n <= 0) {
                disconnected_ = true;
                metrics_.unexpected_disconnects.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            rx_.insert(rx_.end(), tmp, tmp + n);
            drain_rx();
        }
        return true;
    }

    template <typename Pred>
    bool PumpUntil(Pred&& pred, int timeout_ms) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (!pred()) {
            if (disconnected_ || std::chrono::steady_clock::now() >= deadline) return false;
            if (!PumpOnce(25)) return false;
        }
        return pred();
    }

    bool WaitOp(uint16_t want1, uint16_t want2, std::vector<uint8_t>& out, int timeout_ms = 4000) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        nage64::PacketView views[16]{};
        for (;;) {
            while (!rx_.empty()) {
                const auto ex = nage64::ExtractFrames(rx_, views, true);
                if (ex.packet_count == 0) break;
                for (size_t i = 0; i < ex.packet_count; ++i) {
                    metrics_.packets_recv.fetch_add(1, std::memory_order_relaxed);
                    const std::span<const uint8_t> sp(views[i].payload, views[i].payload_size);
                    ProcessFrame(sp);
                    if (sp.size() >= 2u) {
                        const uint16_t op = ReadU16(sp, 0);
                        if (op == want1 || op == want2) {
                            out.assign(sp.begin(), sp.end());
                            rx_.erase(rx_.begin(), rx_.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
                            return true;
                        }
                    }
                }
                rx_.erase(rx_.begin(), rx_.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
            }
            const auto now = std::chrono::steady_clock::now();
            if (disconnected_ || now >= deadline) return false;
            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            const int wait_ms = static_cast<int>(std::clamp<long long>(rem, 1, 30));
            fd_set fds{};
            FD_ZERO(&fds);
            FD_SET(sock_, &fds);
            timeval tv{wait_ms / 1000, (wait_ms % 1000) * 1000};
            const int sel = ::select(0, &fds, nullptr, nullptr, &tv);
            if (sel < 0) {
                disconnected_ = true;
                metrics_.unexpected_disconnects.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            if (sel > 0) {
                uint8_t tmp[4096]{};
                const int n = ::recv(sock_, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
                if (n <= 0) {
                    disconnected_ = true;
                    metrics_.unexpected_disconnects.fetch_add(1, std::memory_order_relaxed);
                    return false;
                }
                rx_.insert(rx_.end(), tmp, tmp + n);
            }
        }
    }

    bool WalkTo(float nx, float nz) {
        std::vector<uint8_t> w(14, 0);
        WriteU16(w, 0, nage64::kOpClientWalk);
        WriteU16(w, 2, 0u);
        const uint16_t cx = static_cast<uint16_t>(std::lround(nx * 20.0f));
        const uint16_t cz = static_cast<uint16_t>(std::lround(nz * 20.0f));
        WriteU16(w, 4, cx);
        WriteU16(w, 6, cz);
        WriteU16(w, 8, cx);
        WriteU16(w, 10, cz);
        WriteU16(w, 12, 0u);
        if (!SendSealed(w)) return false;
        x_ = nx;
        z_ = nz;
        return true;
    }

    int FindEmptyBagSlot(int min_slot = 1) const noexcept {
        for (int i = min_slot; i < static_cast<int>(bag_.size()); ++i) {
            if (bag_[static_cast<size_t>(i)].id == 0u) return i;
        }
        return -1;
    }

    int FindDisposableBagSlot(uint16_t prefer_id = 0u) const noexcept {
        if (prefer_id != 0u) {
            for (int i = 1; i < static_cast<int>(bag_.size()); ++i) {
                if (bag_[static_cast<size_t>(i)].id == prefer_id && bag_[static_cast<size_t>(i)].count > 0u) return i;
            }
        }
        for (int i = 1; i < static_cast<int>(bag_.size()); ++i) {
            if (bag_[static_cast<size_t>(i)].id != 0u && bag_[static_cast<size_t>(i)].count > 0u) return i;
        }
        return -1;
    }

    void EnsureWeaponEquipped() {
        if (weapon_equipped_ || bag_[0].id == 0u) return;
        std::vector<uint8_t> f;
        const uint8_t det[3] = {
            static_cast<uint8_t>(nage64::kOpDetachBag & 0xFFu),
            static_cast<uint8_t>(nage64::kOpDetachBag >> 8u),
            0u
        };
        const uint8_t att[3] = {
            static_cast<uint8_t>(nage64::kOpAttachBody & 0xFFu),
            static_cast<uint8_t>(nage64::kOpAttachBody >> 8u),
            3u
        };
        if (SendSealed(det) && WaitOp(nage64::kOpDetachBag + 20u, nage64::kOpDetachBag + 10u, f) &&
            ReadU16(f, 0) == nage64::kOpDetachBag + 20u &&
            SendSealed(att) && WaitOp(nage64::kOpAttachBody + 20u, nage64::kOpAttachBody + 10u, f) &&
            ReadU16(f, 0) == nage64::kOpAttachBody + 20u) {
            bag_[0] = {};
            weapon_equipped_ = true;
        }
    }

    void DoMovement() {
        const float dx = static_cast<float>((index_ % 4) * 2) - 3.0f;
        const float dz = static_cast<float>((index_ / 4) * 2) - 2.0f;
        std::vector<uint8_t> stop(7, 0);
        WriteU16(stop, 0, nage64::kOpEntityStop);
        stop[2] = 0u;
        WriteU16(stop, 3, static_cast<uint16_t>(std::lround((278.0f + dx) * 20.0f)));
        WriteU16(stop, 5, static_cast<uint16_t>(std::lround((500.0f + dz) * 20.0f)));
        if (WalkTo(278.0f + dx, 500.0f + dz) && SendSealed(stop) && PumpOnce(40) && WalkTo(278.0f, 500.0f)) {
            metrics_.movement.ok.fetch_add(1, std::memory_order_relaxed);
        } else {
            metrics_.movement.errors.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void DoChat() {
        local_chat_seen_ = false;
        const std::string lmsg = "soak-local";
        std::vector<uint8_t> lc{
            static_cast<uint8_t>(nage64::kOpLocalChat & 0xFFu),
            static_cast<uint8_t>(nage64::kOpLocalChat >> 8u),
            static_cast<uint8_t>(lmsg.size())
        };
        lc.insert(lc.end(), lmsg.begin(), lmsg.end());
        bool ok = SendSealed(lc) && PumpUntil([&]() { return local_chat_seen_; }, 3000);

        if (ok && pair_ != nullptr) {
            std::string partner_name;
            {
                std::lock_guard<std::mutex> lock(pair_->mu);
                partner_name = pair_->char_name[1 - pair_role_];
            }
            if (!partner_name.empty()) {
                const std::string wmsg = "soak-wh";
                std::vector<uint8_t> wp(20u + wmsg.size(), 0u);
                WriteU16(wp, 0, nage64::kOpWhisperSend);
                const uint8_t nlen = static_cast<uint8_t>(std::min<size_t>(partner_name.size(), 16u));
                wp[2] = nlen;
                wp[3] = static_cast<uint8_t>(wmsg.size());
                std::memcpy(wp.data() + 4u, partner_name.data(), nlen);
                std::memcpy(wp.data() + 20u, wmsg.data(), wmsg.size());
                std::vector<uint8_t> f;
                ok = SendSealed(wp) && WaitOp(nage64::kOpWhisperOk, nage64::kOpWhisperReject, f, 3000) &&
                     ReadU16(f, 0) == nage64::kOpWhisperOk;
            }
        }
        if (ok) metrics_.chat.ok.fetch_add(1, std::memory_order_relaxed);
        else metrics_.chat.errors.fetch_add(1, std::memory_order_relaxed);
    }

    void DoShop() {
        // Walk to Chef YoungAe (role=1) at (261, 295)
        if (!WalkTo(261.0f, 295.0f)) {
            metrics_.shop.errors.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        uint32_t npc_id = 0;
        PumpUntil([&]() {
            for (const auto& [id, e] : entities_) {
                if (e.is_npc && e.role == 1u && std::hypot(e.x - 261.0f, e.z - 295.0f) <= 10.0f) {
                    npc_id = id;
                    return true;
                }
            }
            return false;
        }, 2500);
        if (npc_id == 0) {
            metrics_.shop.errors.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        std::vector<uint8_t> f;
        auto send_u32_cmd = [&](uint16_t op, uint32_t v) {
            std::vector<uint8_t> b(6, 0);
            WriteU16(b, 0, op);
            WriteU32(b, 2, v);
            return SendSealed(b);
        };

        bool ok = send_u32_cmd(nage64::kOpEnterStore, npc_id) &&
                  WaitOp(nage64::kOpEnterStoreOk, nage64::kOpEnterStoreReject, f, 3000) &&
                  ReadU16(f, 0) == nage64::kOpEnterStoreOk;

        uint16_t item_id = 0;
        if (ok) {
            std::vector<uint8_t> sl(8, 0);
            WriteU16(sl, 0, nage64::kOpStoreList);
            WriteU32(sl, 2, npc_id);
            WriteU16(sl, 6, 0u);
            ok = SendSealed(sl) && WaitOp(nage64::kOpStoreListOk, nage64::kOpStoreListReject, f, 3000) &&
                 ReadU16(f, 0) == nage64::kOpStoreListOk && f.size() >= 12u;
            if (ok) {
                item_id = ReadU16(f, 3u);
                // Prefer Donut (11002, 175g) if listed on page
                const uint8_t n = f[2];
                for (uint8_t i = 0; i < n && 3u + (i + 1u) * 9u <= f.size(); ++i) {
                    const uint16_t cand = ReadU16(f, 3u + i * 9u);
                    if (cand == 11002u) { item_id = cand; break; }
                }
            }
        }
        if (ok) {
            ok = send_u32_cmd(nage64::kOpTalkNpc, npc_id) &&
                 WaitOp(nage64::kOpTalkNpcOk, 0xFFFFu, f, 3000);
        }

        const int buy_slot = FindEmptyBagSlot(1);
        if (ok && buy_slot >= 1 && money_ >= 2000u) {
            // Buy 1 unit and immediately sell it back
            std::vector<uint8_t> buy(11, 0);
            WriteU16(buy, 0, nage64::kOpBuyItem);
            WriteU32(buy, 2, npc_id);
            WriteU16(buy, 6, item_id);
            buy[8] = 1u;
            buy[9] = 0u;
            buy[10] = static_cast<uint8_t>(buy_slot);
            ok = SendSealed(buy) && WaitOp(nage64::kOpBuyItemOk, nage64::kOpBuyItemReject, f, 3000) &&
                 ReadU16(f, 0) == nage64::kOpBuyItemOk && f.size() >= 10u;
            if (ok) {
                const uint32_t serial = ReadU32(f, 2u);
                money_ = ReadU32(f, 6u);

                std::vector<uint8_t> sell(15, 0);
                WriteU16(sell, 0, nage64::kOpSellItem);
                WriteU32(sell, 2, npc_id);
                WriteU16(sell, 6, item_id);
                WriteU32(sell, 8, serial);
                sell[12] = 1u;
                sell[13] = 0u;
                sell[14] = static_cast<uint8_t>(buy_slot);
                ok = SendSealed(sell) && WaitOp(nage64::kOpSellItemOk, nage64::kOpSellItemReject, f, 3000) &&
                     ReadU16(f, 0) == nage64::kOpSellItemOk && f.size() >= 6u;
                if (ok) money_ = ReadU32(f, 2u);
            }

            // Ensure at least 2 stackable Donuts in bag[1] for paired Trade + Personal Shop
            if (ok && (bag_[1].id == 0u || (bag_[1].id == item_id && bag_[1].count < 4u))) {
                std::vector<uint8_t> restock(11, 0);
                WriteU16(restock, 0, nage64::kOpBuyItem);
                WriteU32(restock, 2, npc_id);
                WriteU16(restock, 6, item_id);
                restock[8] = 2u;
                restock[9] = 0u;
                restock[10] = 1u;
                if (SendSealed(restock) && WaitOp(nage64::kOpBuyItemOk, nage64::kOpBuyItemReject, f, 3000) &&
                    ReadU16(f, 0) == nage64::kOpBuyItemOk && f.size() >= 10u) {
                    bag_[1].id = item_id;
                    bag_[1].serial = ReadU32(f, 2u);
                    bag_[1].count = static_cast<uint16_t>(bag_[1].count + 2u);
                    money_ = ReadU32(f, 6u);
                }
            }

            // Keep bag slots >= 2 tidy if excess items accumulate from trades
            for (int s = 2; ok && s < static_cast<int>(bag_.size()); ++s) {
                const auto& slot = bag_[static_cast<size_t>(s)];
                if (slot.id == 0u || slot.count == 0u) continue;
                std::vector<uint8_t> sell(15, 0);
                WriteU16(sell, 0, nage64::kOpSellItem);
                WriteU32(sell, 2, npc_id);
                WriteU16(sell, 6, slot.id);
                WriteU32(sell, 8, slot.serial);
                sell[12] = static_cast<uint8_t>(std::min<uint16_t>(slot.count, 255u));
                sell[13] = 0u;
                sell[14] = static_cast<uint8_t>(s);
                if (SendSealed(sell) && WaitOp(nage64::kOpSellItemOk, nage64::kOpSellItemReject, f, 3000) &&
                    ReadU16(f, 0) == nage64::kOpSellItemOk && f.size() >= 6u) {
                    money_ = ReadU32(f, 2u);
                    bag_[static_cast<size_t>(s)] = {};
                }
            }
        }
        (void)send_u32_cmd(nage64::kOpExitStore, npc_id);

        if (ok) metrics_.shop.ok.fetch_add(1, std::memory_order_relaxed);
        else metrics_.shop.errors.fetch_add(1, std::memory_order_relaxed);
    }

    void DoInventoryAndWarehouse() {
        std::vector<uint8_t> f;
        const uint8_t bal_req[2] = {
            static_cast<uint8_t>(nage64::kOpBankBalanceReq & 0xFFu),
            static_cast<uint8_t>(nage64::kOpBankBalanceReq >> 8u)
        };
        bool ok = SendSealed(bal_req) &&
                  WaitOp(nage64::kOpBankBalanceOk, nage64::kOpBankBalanceRej, f, 3000) &&
                  ReadU16(f, 0) == nage64::kOpBankBalanceOk && f.size() == 6u;
        if (ok) bank_money_ = ReadU32(f, 2u);

        if (ok && money_ >= 500u) {
            std::vector<uint8_t> dep(6, 0);
            WriteU16(dep, 0, nage64::kOpBankDepositReq);
            WriteU32(dep, 2, 500u);
            ok = SendSealed(dep) && WaitOp(nage64::kOpBankDepositOk, nage64::kOpBankDepositRej, f, 3000) &&
                 ReadU16(f, 0) == nage64::kOpBankDepositOk;
            if (ok) { money_ -= 500u; bank_money_ += 500u; }

            std::vector<uint8_t> wd(6, 0);
            WriteU16(wd, 0, nage64::kOpAtmWithdrawReq);
            WriteU32(wd, 2, 500u);
            if (ok) {
                ok = SendSealed(wd) && WaitOp(nage64::kOpAtmWithdrawOk, nage64::kOpAtmWithdrawRej, f, 3000) &&
                     ReadU16(f, 0) == nage64::kOpAtmWithdrawOk;
                if (ok) { money_ += 500u; bank_money_ -= 500u; }
            }
        }

        // Bag / Equip detach & re-attach round-trip (prefer high empty bag slot to avoid trade slots)
        int free_slot = -1;
        for (int i = static_cast<int>(bag_.size()) - 1; i >= 2; --i) {
            if (bag_[static_cast<size_t>(i)].id == 0u) { free_slot = i; break; }
        }
        if (ok && weapon_equipped_ && free_slot >= 2) {
            const uint8_t dbody[3] = {static_cast<uint8_t>(nage64::kOpDetachBody & 0xFFu),
                                      static_cast<uint8_t>(nage64::kOpDetachBody >> 8u), 3u};
            const uint8_t abag[3]  = {static_cast<uint8_t>(nage64::kOpAttachBag & 0xFFu),
                                      static_cast<uint8_t>(nage64::kOpAttachBag >> 8u), static_cast<uint8_t>(free_slot)};
            const uint8_t dbag[3]  = {static_cast<uint8_t>(nage64::kOpDetachBag & 0xFFu),
                                      static_cast<uint8_t>(nage64::kOpDetachBag >> 8u), static_cast<uint8_t>(free_slot)};
            const uint8_t abody[3] = {static_cast<uint8_t>(nage64::kOpAttachBody & 0xFFu),
                                      static_cast<uint8_t>(nage64::kOpAttachBody >> 8u), 3u};
            ok = SendSealed(dbody) && WaitOp(nage64::kOpDetachBody + 20u, nage64::kOpDetachBody + 10u, f, 3000) &&
                 ReadU16(f, 0) == nage64::kOpDetachBody + 20u &&
                 SendSealed(abag)  && WaitOp(nage64::kOpAttachBag + 20u, nage64::kOpAttachBag + 10u, f, 3000) &&
                 ReadU16(f, 0) == nage64::kOpAttachBag + 20u &&
                 SendSealed(dbag)  && WaitOp(nage64::kOpDetachBag + 20u, nage64::kOpDetachBag + 10u, f, 3000) &&
                 ReadU16(f, 0) == nage64::kOpDetachBag + 20u &&
                 SendSealed(abody) && WaitOp(nage64::kOpAttachBody + 20u, nage64::kOpAttachBody + 10u, f, 3000) &&
                 ReadU16(f, 0) == nage64::kOpAttachBody + 20u;
        }

        // Warehouse TINV put & take round-trip when holding a bag item
        const int wh_src = FindDisposableBagSlot();
        if (ok && wh_src >= 1) {
            const uint8_t dbag[3] = {static_cast<uint8_t>(nage64::kOpDetachBag & 0xFFu),
                                     static_cast<uint8_t>(nage64::kOpDetachBag >> 8u), static_cast<uint8_t>(wh_src)};
            const uint8_t put[3]  = {static_cast<uint8_t>(nage64::kOpWarehousePutReq & 0xFFu),
                                     static_cast<uint8_t>(nage64::kOpWarehousePutReq >> 8u), 0u};
            const uint8_t take[3] = {static_cast<uint8_t>(nage64::kOpWarehouseTakeReq & 0xFFu),
                                     static_cast<uint8_t>(nage64::kOpWarehouseTakeReq >> 8u), 0u};
            const uint8_t abag[3] = {static_cast<uint8_t>(nage64::kOpAttachBag & 0xFFu),
                                     static_cast<uint8_t>(nage64::kOpAttachBag >> 8u), static_cast<uint8_t>(wh_src)};
            ok = SendSealed(dbag) && WaitOp(nage64::kOpDetachBag + 20u, nage64::kOpDetachBag + 10u, f, 3000) &&
                 ReadU16(f, 0) == nage64::kOpDetachBag + 20u &&
                 SendSealed(put)  && WaitOp(nage64::kOpWarehousePutOk, nage64::kOpWarehousePutRej, f, 3000) &&
                 ReadU16(f, 0) == nage64::kOpWarehousePutOk &&
                 SendSealed(take) && WaitOp(nage64::kOpWarehouseTakeOk, nage64::kOpWarehouseTakeRej, f, 3000) &&
                 ReadU16(f, 0) == nage64::kOpWarehouseTakeOk &&
                 SendSealed(abag) && WaitOp(nage64::kOpAttachBag + 20u, nage64::kOpAttachBag + 10u, f, 3000) &&
                 ReadU16(f, 0) == nage64::kOpAttachBag + 20u;
        }

        if (ok) metrics_.inventory_warehouse.ok.fetch_add(1, std::memory_order_relaxed);
        else metrics_.inventory_warehouse.errors.fetch_add(1, std::memory_order_relaxed);
    }

    void DoCombat() {
        // Spread clients across 8 distinct Borbon Mad-dog I clusters
        constexpr std::array<std::array<float, 2>, 8> clusters{{
            {215.5f, 515.0f},
            {215.5f, 550.0f},
            {242.5f, 580.5f},
            {214.0f, 470.0f},
            {222.5f, 363.5f},
            {352.0f, 580.0f},
            {443.0f, 519.5f},
            {463.5f, 451.5f}
        }};
        const auto& c = clusters[static_cast<size_t>(index_ % 8)];
        if (!WalkTo(c[0], c[1])) {
            metrics_.combat.errors.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        uint32_t mob_id = 0;
        float mx = c[0], mz = c[1];
        auto find_mob = [&]() {
            mob_id = 0;
            float best_d = 1e9f;
            for (const auto& [id, e] : entities_) {
                if (!e.is_monster || e.hp == 0u) continue;
                const float d = std::hypot(e.x - x_, e.z - z_);
                if (d < best_d && d <= 55.0f) {
                    best_d = d;
                    mob_id = id;
                    mx = e.x;
                    mz = e.z;
                }
            }
            return mob_id != 0;
        };

        const uint16_t act = (job_ == 2u) ? uint16_t{60u} : uint16_t{36u};
        bool ok = false;
        for (int attempt = 0; attempt < 6 && !ok && !disconnected_; ++attempt) {
            if (!PumpUntil(find_mob, 2500)) {
                const auto& fb = clusters[static_cast<size_t>((index_ + attempt + 1) % 8)];
                if (!WalkTo(fb[0], fb[1]) || !PumpUntil(find_mob, 2500)) continue;
            }
            (void)WalkTo(mx, mz);
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            if (entities_.find(mob_id) == entities_.end()) continue; // died while walking

            std::vector<uint8_t> hit(19, 0);
            WriteU16(hit, 0, nage64::kOpClientHit);
            WriteU32(hit, 2, mob_id);
            WriteU16(hit, 6, act);
            std::vector<uint8_t> f;
            ok = SendSealed(hit) && WaitOp(nage64::kOpHitResult, nage64::kOpMissResult, f, 2000);
            if (!ok) entities_.erase(mob_id);
        }
        if (ok) metrics_.combat.ok.fetch_add(1, std::memory_order_relaxed);
        else metrics_.combat.errors.fetch_add(1, std::memory_order_relaxed);
    }

    void DoPairedActions(int round, std::chrono::steady_clock::time_point end_time) {
        if (!WalkTo(278.0f, 500.0f)) return;

        {
            std::lock_guard<std::mutex> lock(pair_->mu);
            pair_->town_round[pair_role_] = round;
            if (pair_role_ == 0) {
                pair_->party_stage = 0;
                pair_->trade_stage = 0;
                pair_->pshop_stage = 0;
            } else {
                pending_party_inviter_ = 0;
                in_party_ = false;
                party_chat_seen_ = false;
                trade_started_ = false;
                trade_peer_item_ = false;
                trade_peer_money_ = false;
                trade_completed_ = false;
                trade_ended_ = false;
                pshop_buy_ok_ = false;
            }
            pair_->cv.notify_all();
        }

        // Wait for partner to arrive at (278, 500) while pumping socket
        const auto wait_end = std::min(end_time + std::chrono::seconds(2),
                                       std::chrono::steady_clock::now() + std::chrono::seconds(8));
        bool both_ready = false;
        while (std::chrono::steady_clock::now() < wait_end && !disconnected_) {
            {
                std::lock_guard<std::mutex> lock(pair_->mu);
                if (pair_->town_round[0] >= round && pair_->town_round[1] >= round) {
                    both_ready = true;
                    break;
                }
            }
            if (!PumpOnce(25)) return;
        }
        if (!both_ready || std::chrono::steady_clock::now() >= end_time) return;

        uint32_t partner_id = 0;
        {
            std::lock_guard<std::mutex> lock(pair_->mu);
            partner_id = pair_->char_id[1 - pair_role_];
        }
        if (partner_id == 0) return;

        DoPairedParty(partner_id);
        if (disconnected_) return;
        DoPairedTrade(partner_id);
        if (disconnected_) return;
        DoPairedPersonalShop(partner_id);
    }

    void DoPairedParty(uint32_t partner_id) {
        std::vector<uint8_t> f;
        if (pair_role_ == 0) {
            in_party_ = false;
            // Wait until B is inside DoPairedParty and ready to receive 0x27A7
            if (!PumpUntil([&]() {
                    std::lock_guard<std::mutex> lock(pair_->mu);
                    return pair_->party_stage == 10 || pair_->party_stage == -1;
                }, 4000)) {
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->party_stage = -1;
                metrics_.party.errors.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            std::vector<uint8_t> inv(6, 0);
            WriteU16(inv, 0, nage64::kOpPartyInvite);
            WriteU32(inv, 2, partner_id);
            bool ok = SendSealed(inv) && PumpUntil([&]() { return in_party_; }, 4000);
            if (!ok) {
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->party_stage = -1;
                metrics_.party.errors.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            const std::string pmsg = "soak-pt";
            std::vector<uint8_t> pc{
                static_cast<uint8_t>(nage64::kOpPartyChat & 0xFFu),
                static_cast<uint8_t>(nage64::kOpPartyChat >> 8u),
                static_cast<uint8_t>(pmsg.size())
            };
            pc.insert(pc.end(), pmsg.begin(), pmsg.end());
            ok = SendSealed(pc);
            if (ok) {
                ok = PumpUntil([&]() {
                    std::lock_guard<std::mutex> lock(pair_->mu);
                    return pair_->party_stage == 1 || pair_->party_stage == -1;
                }, 4000);
            }
            const uint8_t leave[2] = {
                static_cast<uint8_t>(nage64::kOpPartyLeaveReq & 0xFFu),
                static_cast<uint8_t>(nage64::kOpPartyLeaveReq >> 8u)
            };
            if (ok && SendSealed(leave) && WaitOp(nage64::kOpPartyLeaveOk, nage64::kOpPartyLeaveRej, f, 3000) &&
                ReadU16(f, 0) == nage64::kOpPartyLeaveOk) {
                in_party_ = false;
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->party_stage = 2;
                metrics_.party.ok.fetch_add(1, std::memory_order_relaxed);
            } else {
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->party_stage = -1;
                metrics_.party.errors.fetch_add(1, std::memory_order_relaxed);
            }
        } else {
            pending_party_inviter_ = 0;
            in_party_ = false;
            party_chat_seen_ = false;
            {
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->party_stage = 10;
            }
            bool ok = PumpUntil([&]() {
                if (pending_party_inviter_ == partner_id) return true;
                std::lock_guard<std::mutex> lock(pair_->mu);
                return pair_->party_stage == -1;
            }, 4000);
            if (ok && pending_party_inviter_ == partner_id) {
                std::vector<uint8_t> acc(6, 0);
                WriteU16(acc, 0, nage64::kOpPartyAccept);
                WriteU32(acc, 2, partner_id);
                ok = SendSealed(acc) && PumpUntil([&]() { return in_party_; }, 4000);
                if (ok) {
                    ok = PumpUntil([&]() { return party_chat_seen_; }, 4000);
                }
                if (ok) {
                    {
                        std::lock_guard<std::mutex> lock(pair_->mu);
                        pair_->party_stage = 1;
                    }
                    ok = PumpUntil([&]() {
                        if (!in_party_) return true;
                        std::lock_guard<std::mutex> lock(pair_->mu);
                        return pair_->party_stage == -1;
                    }, 4000);
                }
            } else {
                ok = false;
            }
            if (ok && !in_party_) {
                metrics_.party.ok.fetch_add(1, std::memory_order_relaxed);
            } else {
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->party_stage = -1;
                metrics_.party.errors.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    void DoPairedTrade(uint32_t partner_id) {
        std::vector<uint8_t> f;
        if (pair_role_ == 0) {
            trade_started_ = false;
            trade_peer_ready_ = false;
            trade_completed_ = false;
            trade_ended_ = false;

            if (!PumpUntil([&]() {
                    std::lock_guard<std::mutex> lock(pair_->mu);
                    return pair_->trade_stage == 10 || pair_->trade_stage == -1;
                }, 4000)) {
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->trade_stage = -1;
                metrics_.trade.errors.fetch_add(1, std::memory_order_relaxed);
                return;
            }

            const int bs = FindDisposableBagSlot(11002u);
            if (bs < 1 || money_ < 100u) {
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->trade_stage = -1;
                return;
            }
            std::vector<uint8_t> treq(6, 0);
            WriteU16(treq, 0, nage64::kOpTradeStartReq);
            WriteU32(treq, 2, partner_id);
            bool ok = SendSealed(treq) && WaitOp(nage64::kOpTradeStartOk, nage64::kOpTradeStartRej, f, 3000) &&
                      ReadU16(f, 0) == nage64::kOpTradeStartOk;
            if (ok) {
                const uint8_t dbag[3] = {
                    static_cast<uint8_t>(nage64::kOpDetachBag & 0xFFu),
                    static_cast<uint8_t>(nage64::kOpDetachBag >> 8u),
                    static_cast<uint8_t>(bs)
                };
                const uint8_t add[5] = {
                    static_cast<uint8_t>(nage64::kOpTradeAddItemReq & 0xFFu),
                    static_cast<uint8_t>(nage64::kOpTradeAddItemReq >> 8u),
                    0u, 0u, 0u
                };
                std::vector<uint8_t> mreq(6, 0);
                WriteU16(mreq, 0, nage64::kOpTradeSetMoneyReq);
                WriteU32(mreq, 2, 100u);
                const uint8_t chk[2] = {
                    static_cast<uint8_t>(nage64::kOpTradeCheckOnReq & 0xFFu),
                    static_cast<uint8_t>(nage64::kOpTradeCheckOnReq >> 8u)
                };

                ok = SendSealed(dbag) && WaitOp(nage64::kOpDetachBag + 20u, nage64::kOpDetachBag + 10u, f, 3000) &&
                     ReadU16(f, 0) == nage64::kOpDetachBag + 20u &&
                     SendSealed(add) && WaitOp(nage64::kOpTradeAddItemOk, nage64::kOpTradeAddItemRej, f, 3000) &&
                     ReadU16(f, 0) == nage64::kOpTradeAddItemOk &&
                     SendSealed(mreq) && WaitOp(nage64::kOpTradeSetMoneyOk, nage64::kOpTradeSetMoneyRej, f, 3000) &&
                     ReadU16(f, 0) == nage64::kOpTradeSetMoneyOk &&
                     PumpUntil([&]() {
                         if (trade_peer_ready_) return true;
                         std::lock_guard<std::mutex> lock(pair_->mu);
                         return pair_->trade_stage == -1;
                     }, 4000) &&
                     trade_peer_ready_ &&
                     SendSealed(chk) && PumpUntil([&]() { return trade_completed_; }, 4000);
            }
            if (ok) {
                money_ -= 100u;
                auto& s = bag_[static_cast<size_t>(bs)];
                if (s.count > 1u) --s.count;
                else s = {};
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->trade_stage = 2;
                metrics_.trade.ok.fetch_add(1, std::memory_order_relaxed);
            } else {
                const uint16_t last_op = last_reply_op_.value_or(0u);
                std::fprintf(stderr, "[SOAK-ERR] client=%d trade_A failed bs=%d money=%u last_op=0x%04X peer_ready=%d done=%d\n",
                             index_, bs, money_, last_op, trade_peer_ready_ ? 1 : 0, trade_completed_ ? 1 : 0);
                const uint8_t end_req[2] = {
                    static_cast<uint8_t>(nage64::kOpTradeEndReq & 0xFFu),
                    static_cast<uint8_t>(nage64::kOpTradeEndReq >> 8u)
                };
                (void)SendSealed(end_req);
                PumpOnce(50);
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->trade_stage = -1;
                metrics_.trade.errors.fetch_add(1, std::memory_order_relaxed);
            }
        } else {
            trade_started_ = false;
            trade_peer_item_ = false;
            trade_peer_money_ = false;
            trade_completed_ = false;
            trade_ended_ = false;
            {
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->trade_stage = 10;
            }

            bool ok = PumpUntil([&]() {
                if (trade_started_) return true;
                std::lock_guard<std::mutex> lock(pair_->mu);
                return pair_->trade_stage == -1;
            }, 4000);
            if (!ok || !trade_started_) {
                std::lock_guard<std::mutex> lock(pair_->mu);
                if (pair_->trade_stage == -1) return; // Initiator skipped cleanly
                pair_->trade_stage = -1;
                metrics_.trade.errors.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            const int dst = FindEmptyBagSlot(1);
            ok = (dst >= 1) && PumpUntil([&]() { return trade_peer_item_; }, 4000);
            if (ok) {
                const uint8_t ack[3] = {
                    static_cast<uint8_t>(nage64::kOpTradeAttachOk & 0xFFu),
                    static_cast<uint8_t>(nage64::kOpTradeAttachOk >> 8u),
                    static_cast<uint8_t>(dst)
                };
                const uint8_t chk[2] = {
                    static_cast<uint8_t>(nage64::kOpTradeCheckOnReq & 0xFFu),
                    static_cast<uint8_t>(nage64::kOpTradeCheckOnReq >> 8u)
                };
                ok = SendSealed(ack) &&
                     PumpUntil([&]() { return trade_peer_money_; }, 4000) &&
                     SendSealed(chk) &&
                     PumpUntil([&]() { return trade_completed_; }, 4000);
            }
            if (ok) {
                money_ += trade_peer_money_amt_;
                auto& s = bag_[static_cast<size_t>(dst)];
                s.id = ReadU16(trade_offered_item_, 0);
                s.serial = ReadU32(trade_offered_item_, 2);
                s.count = std::max<uint16_t>(ReadU16(trade_offered_item_, 56), 1u);
                metrics_.trade.ok.fetch_add(1, std::memory_order_relaxed);
            } else {
                std::fprintf(stderr, "[SOAK-ERR] client=%d trade_B failed dst=%d item=%d money=%d done=%d last_op=0x%04X\n",
                             index_, dst, trade_peer_item_ ? 1 : 0, trade_peer_money_ ? 1 : 0,
                             trade_completed_ ? 1 : 0, last_reply_op_.value_or(0u));
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->trade_stage = -1;
                metrics_.trade.errors.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    void DoPairedPersonalShop(uint32_t partner_id) {
        std::vector<uint8_t> f;
        if (pair_role_ == 0) {
            pshop_open_ = false;
            pshop_sold_notified_ = false;
            pshop_closed_ = false;

            const int ps = FindDisposableBagSlot(11002u);
            if (ps < 1) {
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->pshop_stage = -1;
                return;
            }
            const uint8_t su_open[2] = {
                static_cast<uint8_t>(nage64::kOpPersonalShopSetupOpenReq & 0xFFu),
                static_cast<uint8_t>(nage64::kOpPersonalShopSetupOpenReq >> 8u)
            };
            const uint8_t su_end[2] = {
                static_cast<uint8_t>(nage64::kOpPersonalShopSetupEndReq & 0xFFu),
                static_cast<uint8_t>(nage64::kOpPersonalShopSetupEndReq >> 8u)
            };
            bool ok = SendSealed(su_open) &&
                      WaitOp(nage64::kOpPersonalShopSetupOpenOk, nage64::kOpPersonalShopSetupOpenRej, f, 3000) &&
                      ReadU16(f, 0) == nage64::kOpPersonalShopSetupOpenOk &&
                      SendSealed(su_end) &&
                      WaitOp(nage64::kOpPersonalShopSetupEndOk, nage64::kOpPersonalShopSetupEndRej, f, 3000) &&
                      ReadU16(f, 0) == nage64::kOpPersonalShopSetupEndOk;

            if (ok) {
                std::vector<uint8_t> oreq(104, 0);
                WriteU16(oreq, 0, nage64::kOpPersonalShopOpenReq);
                const std::string title = "SoakShop";
                oreq[2] = static_cast<uint8_t>(title.size());
                std::memcpy(oreq.data() + 3u, title.data(), title.size());
                oreq[43] = 1u;
                oreq[44] = nage64::kPersonalShopContainerBag;
                oreq[45] = static_cast<uint8_t>(ps);
                WriteU32(oreq, 46u, 100u);
                ok = SendSealed(oreq) &&
                     WaitOp(nage64::kOpPersonalShopOpenOk, nage64::kOpPersonalShopOpenRej, f, 3000) &&
                     ReadU16(f, 0) == nage64::kOpPersonalShopOpenOk;
            }

            if (ok) {
                pshop_open_ = true;
                {
                    std::lock_guard<std::mutex> lock(pair_->mu);
                    pair_->pshop_stage = 1;
                }
                ok = PumpUntil([&]() {
                    if (pshop_sold_notified_ && pshop_closed_) return true;
                    std::lock_guard<std::mutex> lock(pair_->mu);
                    return pair_->pshop_stage == -1;
                }, 5000);
                if (!ok && pshop_open_) {
                    const uint8_t cl[2] = {
                        static_cast<uint8_t>(nage64::kOpPersonalShopCloseReq & 0xFFu),
                        static_cast<uint8_t>(nage64::kOpPersonalShopCloseReq >> 8u)
                    };
                    (void)SendSealed(cl);
                    (void)WaitOp(nage64::kOpPersonalShopCloseOk, nage64::kOpPersonalShopCloseRej, f, 2000);
                    pshop_open_ = false;
                }
            } else {
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->pshop_stage = -1;
            }

            if (ok && pshop_sold_notified_ && pshop_closed_) {
                auto& s = bag_[static_cast<size_t>(ps)];
                if (s.count > 1u) --s.count;
                else s = {};
                metrics_.personal_shop.ok.fetch_add(1, std::memory_order_relaxed);
            } else {
                metrics_.personal_shop.errors.fetch_add(1, std::memory_order_relaxed);
            }
        } else {
            pshop_buy_ok_ = false;
            bool ok = PumpUntil([&]() {
                std::lock_guard<std::mutex> lock(pair_->mu);
                return pair_->pshop_stage == 1 || pair_->pshop_stage == -1;
            }, 5000);
            if (!ok) {
                std::lock_guard<std::mutex> lock(pair_->mu);
                if (pair_->pshop_stage == -1) return; // Seller skipped cleanly
                pair_->pshop_stage = -1;
                metrics_.personal_shop.errors.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            {
                std::lock_guard<std::mutex> lock(pair_->mu);
                if (pair_->pshop_stage != 1) return;
            }

            std::vector<uint8_t> ireq(6, 0);
            WriteU16(ireq, 0, nage64::kOpPersonalShopListReq);
            WriteU32(ireq, 2, partner_id);
            ok = SendSealed(ireq) &&
                 WaitOp(nage64::kOpPersonalShopListOk, nage64::kOpPersonalShopListRej, f, 3000) &&
                 ReadU16(f, 0) == nage64::kOpPersonalShopListOk &&
                 f.size() == nage64::kPersonalShopListSize && f[2] >= 1u;

            if (ok) {
                const uint16_t item_id = ReadU16(f, 3u);
                int dst = -1;
                for (int i = 1; i < static_cast<int>(bag_.size()); ++i) {
                    if (bag_[static_cast<size_t>(i)].id == item_id && bag_[static_cast<size_t>(i)].count < 200u) {
                        dst = i;
                        break;
                    }
                }
                if (dst < 0) dst = FindEmptyBagSlot(1);

                if (dst < 1 || money_ < 100u) {
                    ok = false;
                } else {
                    std::vector<uint8_t> breq(9, 0);
                    WriteU16(breq, 0, nage64::kOpPersonalShopBuyReq);
                    WriteU32(breq, 2, partner_id);
                    breq[6] = 0u;
                    breq[7] = nage64::kPersonalShopContainerBag;
                    breq[8] = static_cast<uint8_t>(dst);
                    ok = SendSealed(breq) &&
                         WaitOp(nage64::kOpPersonalShopBuyOk, nage64::kOpPersonalShopBuyRej, f, 3000) &&
                         ReadU16(f, 0) == nage64::kOpPersonalShopBuyOk && pshop_buy_ok_;
                    if (ok) {
                        auto& s = bag_[static_cast<size_t>(dst)];
                        s.id = ReadU16(pshop_bought_raw_, 0);
                        s.serial = ReadU32(pshop_bought_raw_, 2);
                        s.count = std::max<uint16_t>(ReadU16(pshop_bought_raw_, 56), 1u);
                        (void)PumpUntil([&]() { return !active_banners_.contains(partner_id); }, 2000);
                    }
                }
            }
            if (ok) {
                metrics_.personal_shop.ok.fetch_add(1, std::memory_order_relaxed);
            } else {
                std::lock_guard<std::mutex> lock(pair_->mu);
                pair_->pshop_stage = -1;
                metrics_.personal_shop.errors.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
};

std::string EscapeJson(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\\' || c == '"') out.push_back('\\');
        out.push_back(c);
    }
    return out;
}

} // namespace

int main(int argc, char* argv[]) {
    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;

    SoakConfig cfg{};
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--host" && i + 1 < argc) cfg.host = argv[++i];
        else if (arg == "--login-port" && i + 1 < argc) cfg.login_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--agent-port" && i + 1 < argc) cfg.agent_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--clients" && i + 1 < argc) cfg.clients = std::stoi(argv[++i]);
        else if (arg == "--duration-sec" && i + 1 < argc) cfg.duration_sec = std::stoi(argv[++i]);
        else if (arg == "--account-prefix" && i + 1 < argc) cfg.account_prefix = argv[++i];
        else if (arg == "--report" && i + 1 < argc) cfg.report_path = argv[++i];
    }

    if (!IsLoopbackIPv4(cfg.host)) {
        std::fprintf(stderr, "[SOAK-LOAD] FAIL --host must be an IPv4 loopback address (127.0.0.x), got '%s'\n",
                     cfg.host.c_str());
        ::WSACleanup();
        return 2;
    }
    if (cfg.clients < 1 || cfg.clients > 18 || cfg.duration_sec < 1) {
        std::fprintf(stderr, "[SOAK-LOAD] FAIL invalid clients=%d (1..18) or duration=%d (>=1)\n",
                     cfg.clients, cfg.duration_sec);
        ::WSACleanup();
        return 3;
    }

    AggregateMetrics metrics{};
    std::vector<PairSync> pairs(static_cast<size_t>(cfg.clients / 2));
    std::atomic<bool> all_ready{false};
    std::atomic<bool> abort_all{false};

    const auto start_tp = std::chrono::steady_clock::now();
    const auto end_tp = start_tp + std::chrono::seconds(cfg.duration_sec);

    std::vector<std::thread> threads;
    threads.reserve(static_cast<size_t>(cfg.clients));
    for (int i = 0; i < cfg.clients; ++i) {
        PairSync* pair_ptr = (i / 2 < static_cast<int>(pairs.size())) ? &pairs[static_cast<size_t>(i / 2)] : nullptr;
        const int role = i % 2;
        threads.emplace_back([&, i, pair_ptr, role]() {
            SoakClient client(i, cfg, metrics, pair_ptr, role);
            if (!client.ConnectAndEnterWorld()) {
                abort_all.store(true);
                return;
            }
            if (metrics.ready_in_world.fetch_add(1) + 1 == cfg.clients) {
                all_ready.store(true);
            }
            client.RunSoak(end_tp, all_ready, abort_all);
            client.Close();
        });
    }
    for (auto& t : threads) t.join();

    const auto elapsed_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_tp).count();
    const uint64_t actions_ok =
        metrics.movement.ok.load() + metrics.chat.ok.load() + metrics.combat.ok.load() +
        metrics.shop.ok.load() + metrics.inventory_warehouse.ok.load() + metrics.party.ok.load() +
        metrics.trade.ok.load() + metrics.personal_shop.ok.load();
    const uint64_t action_errors =
        metrics.movement.errors.load() + metrics.chat.errors.load() + metrics.combat.errors.load() +
        metrics.shop.errors.load() + metrics.inventory_warehouse.errors.load() + metrics.party.errors.load() +
        metrics.trade.errors.load() + metrics.personal_shop.errors.load();

    const bool pass = (metrics.clients_connected.load() == cfg.clients) &&
                      (metrics.unexpected_disconnects.load() == 0u) &&
                      (action_errors == 0u) &&
                      (actions_ok > 0u);

    std::string json;
    json.reserve(1024);
    char buf[1024]{};
    std::snprintf(
        buf, sizeof(buf),
        "{\n"
        "  \"status\": \"%s\",\n"
        "  \"host\": \"%s\",\n"
        "  \"login_port\": %u,\n"
        "  \"agent_port\": %u,\n"
        "  \"clients_target\": %d,\n"
        "  \"clients_connected\": %d,\n"
        "  \"duration_sec\": %d,\n"
        "  \"elapsed_sec\": %.2f,\n"
        "  \"packets_sent\": %llu,\n"
        "  \"packets_recv\": %llu,\n"
        "  \"actions_ok\": %llu,\n"
        "  \"action_errors\": %llu,\n"
        "  \"unexpected_disconnects\": %llu,\n"
        "  \"categories\": {\n"
        "    \"movement\": { \"ok\": %llu, \"errors\": %llu },\n"
        "    \"chat\": { \"ok\": %llu, \"errors\": %llu },\n"
        "    \"combat\": { \"ok\": %llu, \"errors\": %llu },\n"
        "    \"shop\": { \"ok\": %llu, \"errors\": %llu },\n"
        "    \"inventory_warehouse\": { \"ok\": %llu, \"errors\": %llu },\n"
        "    \"party\": { \"ok\": %llu, \"errors\": %llu },\n"
        "    \"trade\": { \"ok\": %llu, \"errors\": %llu },\n"
        "    \"personal_shop\": { \"ok\": %llu, \"errors\": %llu }\n"
        "  }\n"
        "}\n",
        pass ? "PASS" : "FAIL",
        EscapeJson(cfg.host).c_str(),
        cfg.login_port,
        cfg.agent_port,
        cfg.clients,
        metrics.clients_connected.load(),
        cfg.duration_sec,
        elapsed_sec,
        static_cast<unsigned long long>(metrics.packets_sent.load()),
        static_cast<unsigned long long>(metrics.packets_recv.load()),
        static_cast<unsigned long long>(actions_ok),
        static_cast<unsigned long long>(action_errors),
        static_cast<unsigned long long>(metrics.unexpected_disconnects.load()),
        static_cast<unsigned long long>(metrics.movement.ok.load()), static_cast<unsigned long long>(metrics.movement.errors.load()),
        static_cast<unsigned long long>(metrics.chat.ok.load()), static_cast<unsigned long long>(metrics.chat.errors.load()),
        static_cast<unsigned long long>(metrics.combat.ok.load()), static_cast<unsigned long long>(metrics.combat.errors.load()),
        static_cast<unsigned long long>(metrics.shop.ok.load()), static_cast<unsigned long long>(metrics.shop.errors.load()),
        static_cast<unsigned long long>(metrics.inventory_warehouse.ok.load()), static_cast<unsigned long long>(metrics.inventory_warehouse.errors.load()),
        static_cast<unsigned long long>(metrics.party.ok.load()), static_cast<unsigned long long>(metrics.party.errors.load()),
        static_cast<unsigned long long>(metrics.trade.ok.load()), static_cast<unsigned long long>(metrics.trade.errors.load()),
        static_cast<unsigned long long>(metrics.personal_shop.ok.load()), static_cast<unsigned long long>(metrics.personal_shop.errors.load())
    );
    json = buf;

    if (!cfg.report_path.empty()) {
        std::ofstream rf(cfg.report_path, std::ios::binary | std::ios::trunc);
        if (rf) {
            rf.write(json.data(), static_cast<std::streamsize>(json.size()));
        } else {
            std::fprintf(stderr, "[SOAK-LOAD] warning: failed to write report '%s'\n", cfg.report_path.c_str());
        }
    }

    std::printf(
        "[SOAK-LOAD] %s clients=%d/%d duration=%ds elapsed=%.2fs sent=%llu recv=%llu actions_ok=%llu action_errors=%llu disconnects=%llu "
        "(move=%llu chat=%llu combat=%llu shop=%llu inv_wh=%llu party=%llu trade=%llu pshop=%llu)\n",
        pass ? "PASS" : "FAIL",
        metrics.clients_connected.load(),
        cfg.clients,
        cfg.duration_sec,
        elapsed_sec,
        static_cast<unsigned long long>(metrics.packets_sent.load()),
        static_cast<unsigned long long>(metrics.packets_recv.load()),
        static_cast<unsigned long long>(actions_ok),
        static_cast<unsigned long long>(action_errors),
        static_cast<unsigned long long>(metrics.unexpected_disconnects.load()),
        static_cast<unsigned long long>(metrics.movement.ok.load()),
        static_cast<unsigned long long>(metrics.chat.ok.load()),
        static_cast<unsigned long long>(metrics.combat.ok.load()),
        static_cast<unsigned long long>(metrics.shop.ok.load()),
        static_cast<unsigned long long>(metrics.inventory_warehouse.ok.load()),
        static_cast<unsigned long long>(metrics.party.ok.load()),
        static_cast<unsigned long long>(metrics.trade.ok.load()),
        static_cast<unsigned long long>(metrics.personal_shop.ok.load())
    );
    std::fflush(stdout);
    ::WSACleanup();
    return pass ? 0 : 1;
}
