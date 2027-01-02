#include "nage64/boss_rules.hpp"
#include "nage64/chat_rules.hpp"
#include "nage64/game_store.hpp"
#include "nage64/legacy_client_crypto.hpp"
#include "nage64/legacy_enter_world.hpp"
#include "nage64/map_rules.hpp"
#include "nage64/packet_framing.hpp"
#include "nage64/party_rules.hpp"
#include "nage64/personal_shop.hpp"
#include "nage64/player_rules.hpp"
#include "nage64/spawn_world.hpp"
#include "nage64/trade_rules.hpp"
#include "nage64/union_rules.hpp"
#include "nage64/upgrade_rules.hpp"
#include "nage64/warehouse_rules.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <sql.h>
#include <sqlext.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <random>
#include <map>
#include <memory>
#include <set>
#include <array>
#include <initializer_list>
#include <utility>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

bool g_probe_combat = false;
int g_probe_kills = 1;            // --kills N, with --combat
int g_probe_learn = 0;            // --learn N, number of a special, with --combat
int g_probe_act = 0;              // --act N, the act to fight with instead of a plain blow
int g_probe_self = 0;             // --self-act N, an act to use on itself first
bool g_probe_die = false;         // --die, with --combat
bool g_probe_shop = false;
bool g_probe_state = false;       // --state: print what the character owns after entering
bool g_probe_delete = false;      // --delete: delete the character in the slot instead of playing
std::string g_probe_create;       // --create NAME: make the character first
uint8_t g_probe_slot = 1;         // --slot N
bool g_probe_keep = false;        // --keep: with --shop, buy one more in every shop and hold one on the cursor
std::array<float, 2> g_probe_walk{-1.0f, -1.0f}; // --walk X Z: go there first, and again at the end
int g_probe_hold_sec = 0;         // --hold N: stay connected that long at the end

std::string g_probe_tour;         // --tour DIR: try every portal of the tables in DIR
uint8_t g_probe_ride_to = 0;      // --ride-to N: take a station trip from current map to map N
std::string g_probe_chat_to;      // --chat NAME: send local, party, union and whisper packets to NAME
bool g_probe_party = false;       // --party: invite the other online player, verify 0x0CB5 party chat, leave
bool g_probe_warehouse = false;   // --warehouse: test bank/ATM deposit/withdraw and TINV put/take
bool g_probe_trade = false;       // --trade: start trade with other player, swap bag[0] + 10000 money
bool g_probe_trade_auto = false;  // --trade-auto: in --hold loop, auto-ack and accept incoming trade
bool g_probe_upgrade = false;     // --upgrade: attempt upgrading bag[0] with stone in bag[1]
std::string g_probe_union;        // --union NAME: create/info/list/notice/chat/leave union
bool g_probe_gm = false;          // --gm-test: send /money, /lv, /item, /notice GM slash commands
bool g_probe_bitem_titem = false; // --bitem-titem: test 0x2878..0x2883 BItem/TItm/FTItm flows
bool g_probe_personal_shop = false;        // --personal-shop: buyer inspects & buys from seller shop
bool g_probe_personal_shop_seller = false; // --personal-shop-seller: opens shop & checks lock in --hold

constexpr uint16_t kOpAuthRequest = 0xFE10u;
constexpr uint16_t kOpAuthReply   = 0xFE11u;

// Verified legacy N-Age 9.0 client <-> login_server opcodes (login_server.exe VA 0x00404320..0x00405380)
constexpr uint16_t kLegacyVerCheck     = 0x0009u;
constexpr uint16_t kLegacyVerOk        = 0x000Au;
constexpr uint16_t kLegacyVerBad       = 0x000Bu;
constexpr uint16_t kLegacyEnterGameReq = 0x0BBCu;
constexpr uint16_t kLegacySelCharOk    = 0x0BBDu;
constexpr uint16_t kLegacyEnterGameErr = 0x0BBEu;
constexpr uint16_t kLegacyHubHandoff   = 0x0BBFu;
constexpr uint16_t kLegacyLoginReq     = 0x2711u;
constexpr uint16_t kLegacyLoginOk      = 0x2712u;
constexpr uint16_t kLegacyLoginErr     = 0x2713u;
constexpr uint16_t kLegacyNewCharReq   = 0x2714u;
constexpr uint16_t kLegacyNewCharOk    = 0x2715u;
constexpr uint16_t kLegacyNewCharErr   = 0x2716u;
constexpr uint16_t kLegacySelCharReq   = 0x2717u;
constexpr uint16_t kLegacySelCharErr   = 0x2719u;
constexpr uint16_t kLegacyDelCharReq   = 0x271Bu;
constexpr uint16_t kLegacyDelCharOk    = 0x271Du;
constexpr uint16_t kLegacyDelCharErr   = 0x271Cu;
constexpr uint32_t kLegacyServerVer    = 0x04082401u; // FUN_00405330

std::atomic<bool> g_stop{false};
std::unique_ptr<nage64::GameStore> g_store; // null = offline, one synthetic character per account
std::atomic<uint64_t> g_auth_ok{0};
std::atomic<uint64_t> g_auth_fail{0};
std::atomic<uint64_t> g_legacy_ok{0};
std::atomic<uint64_t> g_legacy_sel{0};
std::mutex g_rng_mu;
std::mt19937_64 g_rng(0x646E616765ULL ^ static_cast<uint64_t>(::GetTickCount64()));

void OnSignal(int) {
    g_stop.store(true);
}

bool ConstantTimeEqual(const std::string& a, const std::string& b) noexcept {
    if (a.size() != b.size()) return false;
    uint8_t diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<uint8_t>(a[i] ^ b[i]);
    }
    return diff == 0;
}

uint64_t NextSessionToken() {
    std::lock_guard<std::mutex> lock(g_rng_mu);
    return g_rng();
}

std::string TrimRight(const char* buf, SQLLEN ind) {
    if (ind <= 0 || !buf) return {};
    std::string s(buf, static_cast<size_t>(ind));
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0' || s.back() == '\r' || s.back() == '\n')) {
        s.pop_back();
    }
    return s;
}

struct LoginConfig {
    std::string host = "127.0.0.1";
    uint16_t port = 16001;
    uint16_t legacy_port = 16300; // 0 disables legacy N-Age 9.0 client wire listener
    std::string agent_host = "127.0.0.1";
    uint16_t agent_port = 17200;
    uint16_t hub_agent_port = 0; // Optional peer_hub agent port for 0x0BBF handoff notice
    std::string odbc_conn;       // Empty = offline test-account mode (NageMember read-only)
    std::string game_odbc_conn;  // Optional NAGE_TEST: characters are listed, made and deleted there
    bool allow_test_accounts = true;
    bool soak_test = false;      // --soak-test: loopback-only soak01..soak18 -> 199003..199020
};

bool IsLoopbackHost(std::string_view host) noexcept {
    return host.rfind("127.", 0) == 0 || host == "localhost" || host == "::1";
}

// false = the database did not answer. An account without characters is an empty list.
bool BuildCharList(uint32_t prop_id, std::vector<nage64::CharSummary45>& out) {
    if (g_store) {
        std::string error;
        if (g_store->List(prop_id, out, error)) return true;
        std::printf("[login-64:legacy] character list FAILED: %s\n", error.c_str());
        std::fflush(stdout);
        return false;
    }
    out = {nage64::BuildCharSummary45Synthetic(prop_id, prop_id == 400017 ? "Test64Hero2" : "Test64Hero", nage64::kLegacyMapBorbon, 300, 1)};
    return true;
}

void NotifyHubHandoff(const LoginConfig& cfg, uint32_t prop_id, uint32_t char_id,
                      const std::array<uint32_t, 4>& keys) {
    if (cfg.hub_agent_port == 0) return;
    SOCKET hs = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (hs == INVALID_SOCKET) return;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(cfg.hub_agent_port);
    if (::inet_pton(AF_INET, cfg.agent_host.c_str(), &addr.sin_addr) == 1 &&
        ::connect(hs, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
        // Exact 0x0BBF 27B packet matching login_server FUN_004051A0
        nage64::PacketWriter w(32);
        w.WriteU16(kLegacyHubHandoff);
        w.WriteU32(prop_id);
        w.WriteU32(char_id);
        w.WriteU8(0); // zone/flag
        for (uint32_t k : keys) w.WriteU32(k);
        std::vector<uint8_t> frame;
        if (w.BuildFrame(frame)) {
            ::send(hs, reinterpret_cast<const char*>(frame.data()), static_cast<int>(frame.size()), 0);
        }
    }
    ::closesocket(hs);
}

struct AuthResult {
    bool ok = false;
    uint32_t prop_id = 0;
    uint64_t session_token = 0;
};

AuthResult VerifyCredentialsOdbc(const std::string& conn_str, const std::string& user, const std::string& pass) {
    AuthResult res{};
    if (conn_str.empty() || user.empty() || user.size() > 16 || pass.size() > 16) return res;

    SQLHENV env = SQL_NULL_HENV;
    SQLHDBC dbc = SQL_NULL_HDBC;
    SQLHSTMT stmt = SQL_NULL_HSTMT;
    auto cleanup = [&]() {
        if (stmt != SQL_NULL_HSTMT) ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        if (dbc != SQL_NULL_HDBC) {
            ::SQLDisconnect(dbc);
            ::SQLFreeHandle(SQL_HANDLE_DBC, dbc);
        }
        if (env != SQL_NULL_HENV) ::SQLFreeHandle(SQL_HANDLE_ENV, env);
    };

    if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env))) return res;
    ::SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0);
    if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_DBC, env, &dbc))) { cleanup(); return res; }
    SQLCHAR out_buf[512]{};
    SQLSMALLINT out_len = 0;
    if (!SQL_SUCCEEDED(::SQLDriverConnectA(dbc, nullptr,
            reinterpret_cast<SQLCHAR*>(const_cast<char*>(conn_str.c_str())), SQL_NTS,
            out_buf, sizeof(out_buf), &out_len, SQL_DRIVER_NOPROMPT))) {
        cleanup();
        return res;
    }
    if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_STMT, dbc, &stmt))) { cleanup(); return res; }

    // Exact verified schema from NageMember.dbo.chr_log_info (read-only NOLOCK + parameterized)
    const char* sql =
        "SELECT propid, id_passwd, sta_num FROM dbo.chr_log_info WITH (NOLOCK) WHERE id_loginid = ?";
    if (!SQL_SUCCEEDED(::SQLPrepareA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(sql)), SQL_NTS))) {
        cleanup();
        return res;
    }
    SQLLEN uind = static_cast<SQLLEN>(user.size());
    if (!SQL_SUCCEEDED(::SQLBindParameter(stmt, 1, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_VARCHAR, 16, 0,
            const_cast<char*>(user.c_str()), static_cast<SQLLEN>(user.size()), &uind)) ||
        !SQL_SUCCEEDED(::SQLExecute(stmt)) ||
        !SQL_SUCCEEDED(::SQLFetch(stmt))) {
        cleanup();
        return res;
    }

    SQLINTEGER propid = 0, sta_num = 0;
    char db_pass[32]{};
    SQLLEN pind = 0, ind = 0;
    ::SQLGetData(stmt, 1, SQL_C_SLONG, &propid, 0, &ind);
    ::SQLGetData(stmt, 2, SQL_C_CHAR, db_pass, sizeof(db_pass), &pind);
    ::SQLGetData(stmt, 3, SQL_C_SLONG, &sta_num, 0, &ind);
    cleanup();

    const std::string stored = TrimRight(db_pass, pind);
    // Wipe temporary buffer before returning
    SecureZeroMemory(db_pass, sizeof(db_pass));

    if (propid > 0 && sta_num == 0 && ConstantTimeEqual(stored, pass)) {
        res.ok = true;
        res.prop_id = static_cast<uint32_t>(propid);
        res.session_token = NextSessionToken();
    }
    return res;
}

AuthResult VerifyCredentials(const LoginConfig& cfg, const std::string& user, const std::string& pass) {
    if (!cfg.odbc_conn.empty()) {
        return VerifyCredentialsOdbc(cfg.odbc_conn, user, pass);
    }
    // Offline test-zone mode (never used in production)
    AuthResult res{};
    if (cfg.allow_test_accounts && user == "test64" && ConstantTimeEqual(pass, "test64")) {
        res.ok = true;
        res.prop_id = g_store ? 199001 : 400016; // with a database, accounts nobody else has
        res.session_token = NextSessionToken();
    } else if (cfg.allow_test_accounts && user == "test64b" && ConstantTimeEqual(pass, "test64b")) {
        // Second offline player, to see two players on screen
        res.ok = true;
        res.prop_id = g_store ? 199002 : 400017;
        res.session_token = NextSessionToken();
    } else if (cfg.soak_test && cfg.allow_test_accounts && IsLoopbackHost(cfg.host) &&
               user.size() == 6 && user.rfind("soak", 0) == 0 &&
               user[4] >= '0' && user[4] <= '1' && user[5] >= '0' && user[5] <= '9') {
        const int idx = (user[4] - '0') * 10 + (user[5] - '0');
        if (idx >= 1 && idx <= 18) {
            std::string expected = user;
            const bool match = ConstantTimeEqual(pass, expected);
            SecureZeroMemory(expected.data(), expected.size());
            if (match) {
                res.ok = true;
                res.prop_id = 199002u + static_cast<uint32_t>(idx); // 199003..199020
                res.session_token = NextSessionToken();
            }
        }
    }
    return res;
}

bool SendFrame(SOCKET s, std::span<const uint8_t> payload) {
    if (payload.size() > 0xFFFFu) return false;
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

void HandleClient(SOCKET s, const LoginConfig& cfg) {
    std::vector<uint8_t> rx;
    uint8_t tmp[2048]{};
    nage64::PacketView views[16]{};
    while (!g_stop.load()) {
        const int n = ::recv(s, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
        if (n <= 0) break;
        rx.insert(rx.end(), tmp, tmp + n);
        while (!rx.empty()) {
            const auto ex = nage64::ExtractFrames(rx, views, true);
            if (ex.packet_count == 0) break;
            for (size_t i = 0; i < ex.packet_count; ++i) {
                const auto pl = std::span<const uint8_t>(views[i].payload, views[i].payload_size);
                nage64::PacketReader r(pl);
                uint16_t op = 0;
                if (!r.ReadU16(op)) continue;
                if (op == kOpAuthRequest) {
                    uint8_t ulen = 0, plen = 0;
                    if (!r.ReadU8(ulen) || ulen == 0 || ulen > 32 || r.remaining() < ulen) continue;
                    std::string user(ulen, '\0');
                    r.ReadBytes(std::span<uint8_t>(reinterpret_cast<uint8_t*>(user.data()), ulen));
                    if (!r.ReadU8(plen) || plen > 64 || r.remaining() < plen) continue;
                    std::string pass(plen, '\0');
                    if (plen > 0) r.ReadBytes(std::span<uint8_t>(reinterpret_cast<uint8_t*>(pass.data()), plen));

                    const auto res = VerifyCredentials(cfg, user, pass);
                    SecureZeroMemory(pass.data(), pass.size()); // Never retain password in memory

                    if (res.ok) g_auth_ok.fetch_add(1);
                    else g_auth_fail.fetch_add(1);

                    // Reply NEVER echoes password!
                    nage64::PacketWriter out(64);
                    out.WriteU16(kOpAuthReply);
                    out.WriteU8(res.ok ? 1 : 0);
                    out.WriteU32(res.prop_id);
                    out.WriteU64(res.session_token);
                    out.WriteU16(res.ok ? cfg.agent_port : 0);
                    const uint8_t hlen = static_cast<uint8_t>(res.ok ? std::min<size_t>(cfg.agent_host.size(), 64) : 0);
                    out.WriteU8(hlen);
                    if (hlen > 0) {
                        out.WriteBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(cfg.agent_host.data()), hlen));
                    }
                    SendFrame(s, out.payload());
                } else if (op == 0xFF01u) {
                    SendFrame(s, pl);
                }
            }
            rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
        }
    }
    ::closesocket(s);
}

void HandleLegacyClient(SOCKET s, const LoginConfig& cfg) {
    // 1. Initialize per-connection N-Age 9.0 cipher and send unencrypted 0x292B (66B) handshake
    nage64::LegacyClientCrypto crypto;
    const uint32_t seed = static_cast<uint32_t>(NextSessionToken() & 0xFFFFFFFFu);
    crypto.InitServerRandom(seed, 0, true);
    const auto hs = crypto.BuildHandshakePacket();
    std::printf("[login-64:legacy] ACCEPT variant=0x%02X sending 0x292B (66B+2B frame)\n", crypto.variant());
    std::fflush(stdout);
    if (!SendFrame(s, hs)) {
        ::closesocket(s);
        return;
    }

    bool logged_in = false;
    bool version_ok = false;
    uint32_t prop_id = 0;
    std::vector<nage64::CharSummary45> chars;
    const nage64::CharSummary45* selected = nullptr; // set by 0x2717, consumed by 0x0BBC

    auto send_u16_code = [&](uint16_t op, uint16_t code) {
        nage64::PacketWriter w(4);
        w.WriteU16(op);
        w.WriteU16(code);
        std::printf("[login-64:legacy] SEND op=0x%04X code=%u\n", op, code);
        std::fflush(stdout);
        SendFrame(s, w.payload());
    };

    std::vector<uint8_t> rx;
    uint8_t tmp[4096]{};
    nage64::PacketView views[16]{};
    while (!g_stop.load()) {
        const int n = ::recv(s, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
        if (n <= 0) {
            std::printf("[login-64:legacy] DISCONNECT n=%d wsa=%d rx_rem=%zu\n",
                        n, ::WSAGetLastError(), rx.size());
            std::fflush(stdout);
            break;
        }
        std::printf("[login-64:legacy] RECV raw=%dB hex=", n);
        for (int k = 0; k < std::min(n, 48); ++k) std::printf("%02X", tmp[k]);
        std::printf("\n");
        std::fflush(stdout);
        rx.insert(rx.end(), tmp, tmp + n);
        while (!rx.empty()) {
            const auto ex = nage64::ExtractFrames(rx, views, true);
            if (ex.packet_count == 0) break;
            for (size_t i = 0; i < ex.packet_count; ++i) {
                const auto raw_env = std::span<const uint8_t>(views[i].payload, views[i].payload_size);
                std::vector<uint8_t> plain;
                if (!crypto.OpenEnvelope(raw_env, plain) || plain.size() < 2) {
                    std::printf("[login-64:legacy] DECRYPT/CRC FAIL env_len=%u wire_crc=0x%02X calc_crc=0x%02X\n",
                                views[i].payload_size,
                                raw_env.empty() ? 0 : raw_env[0],
                                crypto.LastCrc8());
                    std::fflush(stdout);
                    ::closesocket(s);
                    return;
                }
                nage64::PacketReader r(plain);
                uint16_t op = 0;
                if (!r.ReadU16(op)) continue;
                std::printf("[login-64:legacy] RX op=0x%04X plain_len=%zu\n", op, plain.size());
                std::fflush(stdout);

                if (op == kLegacyLoginReq) {
                    // FUN_00402940: +2 u8 user_len, +3 u8 pass_len, +4 char[16] id, +20 char[16] pass
                    if (plain.size() < 36) {
                        send_u16_code(kLegacyLoginErr, 1000);
                        continue;
                    }
                    const size_t ulen = std::min<size_t>(plain[2], 16);
                    const size_t plen = std::min<size_t>(plain[3], 16);
                    std::string user(reinterpret_cast<const char*>(plain.data() + 4), ulen);
                    std::string pass(reinterpret_cast<const char*>(plain.data() + 20), plen);
                    while (!user.empty() && user.back() == '\0') user.pop_back();
                    while (!pass.empty() && pass.back() == '\0') pass.pop_back();

                    const auto res = VerifyCredentials(cfg, user, pass);
                    SecureZeroMemory(pass.data(), pass.size());
                    if (!res.ok) {
                        g_auth_fail.fetch_add(1);
                        send_u16_code(kLegacyLoginErr, 1000);
                        continue;
                    }
                    selected = nullptr;
                    if (!BuildCharList(res.prop_id, chars)) {
                        send_u16_code(kLegacyLoginErr, 1001);
                        continue;
                    }
                    g_auth_ok.fetch_add(1);
                    g_legacy_ok.fetch_add(1);
                    logged_in = true;
                    prop_id = res.prop_id;

                    // 0x2712 (N-Age-Play.exe VA 0x0055204A..0x00552495): [op u16][status u8=1][prop_id u32][count u8][45B * count]
                    nage64::PacketWriter ok(8 + chars.size() * 45);
                    ok.WriteU16(kLegacyLoginOk);
                    ok.WriteU8(1);
                    ok.WriteU32(prop_id);
                    ok.WriteU8(static_cast<uint8_t>(std::min<size_t>(chars.size(), 4)));
                    for (size_t c = 0; c < std::min<size_t>(chars.size(), 4); ++c) {
                        ok.WriteBytes(chars[c].raw);
                    }
                    SendFrame(s, ok.payload());

                    // Immediately send 0x0009 version check (FUN_00405330)
                    nage64::PacketWriter ver(6);
                    ver.WriteU16(kLegacyVerCheck);
                    ver.WriteU32(kLegacyServerVer);
                    SendFrame(s, ver.payload());
                } else if (op == kLegacyVerOk) {
                    version_ok = true;
                } else if (op == kLegacyVerBad) {
                    version_ok = false;
                } else if (op == kLegacyNewCharReq) {
                    if (!logged_in || !version_ok || plain.size() < 15) {
                        send_u16_code(kLegacyNewCharErr, logged_in ? 4 : 1000);
                        continue;
                    }
                    nage64::NewCharRequest req{};
                    uint16_t code = nage64::ParseNewChar(plain, req) ? nage64::CheckNewChar(req) : nage64::kCharBadRequest;
                    std::string error;
                    if (code == nage64::kCharOk && !g_store) code = nage64::kCharBadRequest; // nowhere to keep it
                    if (code == nage64::kCharOk) code = g_store->Create(prop_id, req, error);
                    std::printf("[login-64:legacy] new character account=%u slot=%u code=%u %s\n", prop_id, req.slot, code, error.c_str());
                    if (code != nage64::kCharOk) {
                        send_u16_code(kLegacyNewCharErr, code);
                        continue;
                    }
                    selected = nullptr;
                    BuildCharList(prop_id, chars);
                    nage64::PacketWriter w(2);
                    w.WriteU16(kLegacyNewCharOk);
                    SendFrame(s, w.payload());
                } else if (op == kLegacySelCharReq) {
                    if (!logged_in || !version_ok || plain.size() < 3) {
                        send_u16_code(kLegacySelCharErr, 1001);
                        continue;
                    }
                    // FUN_004032c0 -> 0x0BCB -> FUN_004044b0: answer with the map number only. The client
                    // loads that map and then asks for the agent ticket with 0x0BBC (VA 0x0055054D).
                    const uint8_t slot = plain[2]; // 1-based, same value as raw[6] in 0x2712
                    selected = nullptr;
                    for (const auto& c : chars) {
                        if (c.raw[6] == slot) selected = &c;
                    }
                    const auto map_pkt = selected ? nage64::EncodeSelCharMap271A(selected->map_number)
                                                  : std::vector<uint8_t>{};
                    if (map_pkt.empty()) {
                        selected = nullptr;
                        send_u16_code(kLegacySelCharErr, 1001);
                        continue;
                    }
                    std::printf("[login-64:legacy] SEND op=0x271A slot=%u map=%u\n", slot, map_pkt[2]);
                    std::fflush(stdout);
                    SendFrame(s, map_pkt);
                } else if (op == kLegacyEnterGameReq) {
                    if (!selected) {
                        send_u16_code(kLegacyEnterGameErr, 1012); // 0x3F4: no character selected yet
                        continue;
                    }
                    const uint32_t char_id = selected->char_id;
                    selected = nullptr; // one ticket per selection
                    std::array<uint32_t, 4> keys{};
                    for (uint32_t& k : keys) k = static_cast<uint32_t>(NextSessionToken() & 0xFFFFFFFFu);
                    NotifyHubHandoff(cfg, prop_id, char_id, keys);
                    g_legacy_sel.fetch_add(1);

                    // Exact 37B 0x0BBD reply matching login_server FUN_00405230
                    nage64::PacketWriter sel(37);
                    sel.WriteU16(kLegacySelCharOk);
                    sel.WriteU32(char_id);
                    for (uint32_t k : keys) sel.WriteU32(k);
                    sel.WriteFixedString(cfg.agent_host, 15);
                    SendFrame(s, sel.payload());
                } else if (op == kLegacyDelCharReq) {
                    if (!logged_in || !version_ok || plain.size() < 3 || !g_store) {
                        send_u16_code(kLegacyDelCharErr, 1000);
                        continue;
                    }
                    std::string error;
                    const uint16_t code = g_store->Delete(prop_id, plain[2], error);
                    std::printf("[login-64:legacy] delete character account=%u slot=%u code=%u %s\n", prop_id, plain[2], code, error.c_str());
                    if (code != nage64::kCharOk) {
                        send_u16_code(kLegacyDelCharErr, code);
                        continue;
                    }
                    selected = nullptr;
                    BuildCharList(prop_id, chars);
                    nage64::PacketWriter w(2);
                    w.WriteU16(kLegacyDelCharOk);
                    SendFrame(s, w.payload());
                }
            }
            rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
        }
    }
    ::closesocket(s);
}

int RunSelfTest() {
    LoginConfig cfg{};
    const auto ok = VerifyCredentials(cfg, "test64", "test64");
    const auto bad = VerifyCredentials(cfg, "test64", "wrong");

    // Verify full legacy crypto handshake + encrypted 0x2711 round-trip
    nage64::LegacyClientCrypto srv, cli;
    srv.InitServerRandom(0x1337u, 0, true);
    const auto hs = srv.BuildHandshakePacket();
    const bool hs_ok = cli.InitFromDescriptor(std::span<const uint8_t>(hs.data() + 2, 64));
    std::vector<uint8_t> req(36, 0), env, dec;
    req[0] = 0x11; req[1] = 0x27; req[2] = 6; req[3] = 6;
    std::memcpy(req.data() + 4, "test64", 6);
    std::memcpy(req.data() + 20, "test64", 6);
    const bool enc_ok = hs_ok && cli.SealEnvelope(req, env) && srv.OpenEnvelope(env, dec) && dec == req;

    const bool pass = ok.ok && ok.prop_id == 400016 && ok.session_token != 0 && !bad.ok && enc_ok;
    std::printf("[LOGIN-SERVER SELFTEST] %s (offline_auth=%d reject_bad=%d legacy_crypto_2711=%d)\n",
                pass ? "PASS" : "FAIL", ok.ok ? 1 : 0, (!bad.ok) ? 1 : 0, enc_ok ? 1 : 0);
    return pass ? 0 : 1;
}

bool RecvOneFrame(SOCKET s, std::vector<uint8_t>& rx, std::vector<uint8_t>& out_payload, int attempts = 50) {
    uint8_t tmp[2048]{};
    nage64::PacketView one_view[1]{};
    for (int attempt = 0; attempt < attempts; ++attempt) {
        if (!rx.empty()) {
            const auto ex = nage64::ExtractFrames(rx, one_view, true);
            if (ex.packet_count > 0) {
                out_payload.assign(one_view[0].payload, one_view[0].payload + one_view[0].payload_size);
                rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
                return true;
            }
        }
        fd_set fds{};
        FD_ZERO(&fds);
        FD_SET(s, &fds);
        timeval tv{0, 100000};
        if (::select(0, &fds, nullptr, nullptr, &tv) <= 0) continue;
        const int n = ::recv(s, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
        if (n <= 0) return false;
        rx.insert(rx.end(), tmp, tmp + n);
    }
    return false;
}

// Walks into every portal box it can get to, by way of the station attendants where no portal leads. A box must
// either take it to the right map or be refused with the right reason, and nothing may be shown on the way.
bool TourMaps(const std::function<bool(const std::vector<uint8_t>&)>& send, SOCKET s, std::vector<uint8_t>& rx, uint8_t at,
              uint16_t level, uint8_t trade) {
    const auto read = [](const char* file) {
        std::ifstream f(std::filesystem::path(g_probe_tour) / file, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    nage64::MapTable maps;
    std::string error;
    if (!maps.Parse(read("maps.tsv"), read("portals.tsv"), read("stations.tsv"), error)) {
        std::printf("[LEGACY-PROBE-TOUR] FAIL tables: %s\n", error.c_str());
        return false;
    }
    const auto u16 = [](const std::vector<uint8_t>& f, size_t o) { return static_cast<uint16_t>(f[o] | (f[o + 1] << 8)); };
    const auto packet = [](std::initializer_list<std::pair<int, uint32_t>> list) {
        nage64::PacketWriter w(32);
        for (const auto& [n, v] : list) n == 1 ? w.WriteU8(static_cast<uint8_t>(v)) : n == 2 ? w.WriteU16(static_cast<uint16_t>(v)) : w.WriteU32(v);
        return std::vector<uint8_t>(w.payload().begin(), w.payload().end());
    };
    const auto coord = [](float v) { return static_cast<uint32_t>(std::lround(v * 20.0f)); };
    std::map<uint32_t, uint8_t> seen; // entity -> role, on this map
    int npcs = 0, monsters = 0, players = 0;
    const auto note = [&](const std::vector<uint8_t>& f) {
        if (f.size() != nage64::kEntityAppearSize || u16(f, 0) != nage64::kOpEntityAppear) return;
        uint32_t id = 0;
        std::memcpy(&id, f.data() + 4, 4);
        seen[id] = f[0x41];
        ++((f[13] & 0xF0) == 0 ? players : f[13] == 0x1F ? npcs : monsters);
    };
    // Waits for one of two packets; what else arrives is counted.
    const auto wait = [&](uint16_t a, uint16_t b, std::vector<uint8_t>& f) {
        const auto stop = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (std::chrono::steady_clock::now() < stop) {
            if (!RecvOneFrame(s, rx, f, 1) || f.size() < 2) continue;
            if (u16(f, 0) == a || u16(f, 0) == b) return true;
            note(f);
        }
        return false;
    };
    const auto look = [&](int ms) {
        int frames = 0;
        std::vector<uint8_t> f;
        const auto stop = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < stop) {
            if (!RecvOneFrame(s, rx, f, 1)) continue;
            note(f);
            ++frames;
        }
        return frames;
    };
    std::set<uint8_t> visited{at};
    std::set<std::pair<uint8_t, uint8_t>> todo;
    for (const auto& p : maps.portals()) todo.emplace(p.map, p.no);
    int refused = 0, passed = 0, trips = 0;
    const auto fail = [&](const std::string& why) {
        std::printf("[LEGACY-PROBE-TOUR] FAIL on map %u: %s\n", at, why.c_str());
        return false;
    };
    const auto walk = [&](float x, float z) { return send(packet({{2, nage64::kOpClientWalk}, {2, 0}, {2, coord(x)}, {2, coord(z)}, {2, coord(x)}, {2, coord(z)}, {2, 0}})); };
    const auto arrive = [&](uint16_t ready, uint16_t arrived, uint8_t map) {
        std::vector<uint8_t> f;
        seen.clear();
        npcs = monsters = players = 0;
        if (const int early = look(250); early != 0) return fail(std::to_string(early) + " packets while loading map " + std::to_string(map));
        if (!send(packet({{2, ready}})) || !wait(arrived, arrived, f)) return fail("no arrival on map " + std::to_string(map));
        if (!seen.empty()) return fail("things shown before arriving on map " + std::to_string(map));
        at = map;
        visited.insert(at);
        look(300); // one look around by the server
        std::printf("[LEGACY-PROBE-TOUR] map=%u npcs=%d monsters=%d players=%d\n", at, npcs, monsters, players);
        return true;
    };
    const auto enter = [&](const nage64::Portal& p) {
        const float x = (p.min_x + p.max_x) / 2, z = (p.min_z + p.max_z) / 2;
        std::vector<uint8_t> f;
        if (!walk(x, z) || !send(packet({{2, nage64::kOpUsePortal}, {1, p.no}, {2, coord(x)}, {2, coord(z)}})) ||
            !wait(nage64::kOpPortalGo, nage64::kOpPortalReject, f) || f.size() != 4) return fail("no answer from box " + std::to_string(p.no));
        todo.erase({p.map, p.no});
        const uint16_t why = maps.Open(p) ? maps.EntryReject(p.target, level, trade) : uint16_t{0x17A0};
        if (u16(f, 0) == nage64::kOpPortalReject) {
            ++refused;
            return why == u16(f, 2) || fail("box " + std::to_string(p.no) + " refused for " + std::to_string(u16(f, 2)));
        }
        if (why != 0 || f[2] != p.target || f[3] != p.arrival) return fail("box " + std::to_string(p.no) + " leads elsewhere");
        ++passed;
        return arrive(nage64::kOpPortalReady, nage64::kOpPortalArrived, p.target);
    };
    const auto ride = [&](uint8_t row, const nage64::Station& to) {
        constexpr std::array<std::array<float, 3>, 3> attendants{{{1, 272, 498}, {3, 149, 335}, {8, 444, 661}}};
        for (const auto& a : attendants) {
            if (a[0] == at && !walk(a[1], a[2])) return false;
        }
        look(500);
        const auto find = [&] { return std::find_if(seen.begin(), seen.end(), [](const auto& e) { return e.second == nage64::kStationRole; }); };
        auto npc = find();
        if (npc == seen.end()) { // it was shown before the tour began: leave and come back
            for (const auto& a : attendants) {
                if (a[0] != at || !walk(a[1] + 100, a[2] + 100)) continue;
                look(500);
                if (!walk(a[1], a[2])) return false;
                look(500);
            }
            npc = find();
        }
        if (npc == seen.end()) return fail("no station attendant in sight");
        std::vector<uint8_t> f;
        if (!send(packet({{2, nage64::kOpStationList}, {4, npc->first}})) || !wait(nage64::kOpStationListOk, nage64::kOpStationListReject, f) ||
            f.size() != 3u + 12u * f[2] || f[2] <= row || f[3 + 12 * row] != to.target) return fail("bad list of trips");
        if (!send(packet({{2, nage64::kOpStationTravel}, {4, npc->first}, {1, row}})) || !wait(nage64::kOpStationGo, nage64::kOpStationReject, f) ||
            f.size() != 7 || f[2] != to.target) return fail("the trip was refused");
        ++trips;
        return arrive(nage64::kOpStationReady, nage64::kOpStationArrived, to.target);
    };
    const auto usable = [&](const nage64::Portal& p) { return maps.Open(p) && maps.EntryReject(p.target, level, trade) == 0; };
    if (g_probe_ride_to != 0) {
        uint8_t row = 0;
        const nage64::Station* match = nullptr;
        for (const auto& st : maps.stations()) {
            if (st.map != at) continue;
            if (st.target == g_probe_ride_to) { match = &st; break; }
            ++row;
        }
        if (match == nullptr) return fail("no station trip to map " + std::to_string(g_probe_ride_to));
        if (!ride(row, *match)) return false;
        std::printf("[LEGACY-PROBE-TOUR] PASS level=%u passed=0 refused=0 trips=%d at=%u maps=%u untried=-\n", level, trips, at, at);
        return true;
    }
    for (;;) {
        // The nearest box not tried yet, by portals alone, or else with one trip somewhere on the way.
        const nage64::Portal* box = nullptr;
        const nage64::Station* trip = nullptr;
        uint8_t trip_row = 0;
        for (const bool stations : {false, true}) {
            struct Step { uint8_t map; const nage64::Portal* box; const nage64::Station* trip; uint8_t row; };
            std::vector<Step> queue{{at, nullptr, nullptr, 0}};
            std::set<uint8_t> known{at};
            for (size_t i = 0; i < queue.size() && box == nullptr && trip == nullptr; ++i) {
                const Step now = queue[i];
                const auto next = std::find_if(todo.begin(), todo.end(), [&](const auto& t) { return t.first == now.map; });
                if (next != todo.end()) {
                    box = now.trip ? nullptr : now.box ? now.box : maps.Box(next->first, next->second);
                    trip = now.trip;
                    trip_row = now.row;
                    break;
                }
                for (const auto& p : maps.portals()) {
                    if (p.map == now.map && usable(p) && known.insert(p.target).second) queue.push_back({p.target, now.box || now.trip ? now.box : &p, now.trip, now.row});
                }
                uint8_t row = 0;
                for (const auto& t : maps.stations()) {
                    if (t.map != now.map) continue;
                    if (stations && known.insert(t.target).second) queue.push_back({t.target, now.box, now.box || now.trip ? now.trip : &t, now.box || now.trip ? now.row : row});
                    ++row;
                }
            }
            if (box != nullptr || trip != nullptr) break;
        }
        if (box == nullptr && trip == nullptr) break;
        if (!(box != nullptr ? enter(*box) : ride(trip_row, *trip))) return false;
    }
    std::string list, left;
    for (const uint8_t m : visited) list += (list.empty() ? "" : ",") + std::to_string(m);
    for (const auto& [m, no] : todo) left += (left.empty() ? "" : ",") + std::to_string(m) + ":" + std::to_string(no);
    std::printf("[LEGACY-PROBE-TOUR] PASS level=%u passed=%d refused=%d trips=%d at=%u maps=%s untried=%s\n", level, passed, refused, trips, at, list.c_str(),
                left.empty() ? "-" : left.c_str());
    return true;
}

int RunLegacyProbe(const std::string& host, uint16_t port, const std::string& user, const std::string& pass,
                   uint16_t agent_port = 0) {
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (s == INVALID_SOCKET ||
        ::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1 ||
        ::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::fprintf(stderr, "[LEGACY-PROBE] FAIL connect %s:%u\n", host.c_str(), port);
        if (s != INVALID_SOCKET) ::closesocket(s);
        return 2;
    }

    std::vector<uint8_t> rx, pkt;
    if (!RecvOneFrame(s, rx, pkt) || pkt.size() != 66 || pkt[0] != 0x2B || pkt[1] != 0x29) {
        std::fprintf(stderr, "[LEGACY-PROBE] FAIL expected 66B 0x292B handshake (got %zu)\n", pkt.size());
        ::closesocket(s);
        return 3;
    }
    nage64::LegacyClientCrypto cli;
    if (!cli.InitFromDescriptor(std::span<const uint8_t>(pkt.data() + 2, 64))) {
        std::fprintf(stderr, "[LEGACY-PROBE] FAIL init crypto from 0x292B\n");
        ::closesocket(s);
        return 4;
    }

    // Encrypted 0x2711 LOGIN_REQ
    std::vector<uint8_t> req(36, 0), env;
    req[0] = 0x11; req[1] = 0x27;
    req[2] = static_cast<uint8_t>(std::min<size_t>(user.size(), 16));
    req[3] = static_cast<uint8_t>(std::min<size_t>(pass.size(), 16));
    std::memcpy(req.data() + 4, user.data(), req[2]);
    std::memcpy(req.data() + 20, pass.data(), req[3]);
    const bool sealed = cli.SealEnvelope(req, env);
    SecureZeroMemory(req.data(), req.size());
    if (!sealed || !SendFrame(s, env)) {
        std::fprintf(stderr, "[LEGACY-PROBE] FAIL send encrypted 0x2711\n");
        ::closesocket(s);
        return 5;
    }

    // Expect 0x2712 (char list) then 0x0009 (version check)
    std::vector<uint8_t> login_ok, ver_pkt;
    if (!RecvOneFrame(s, rx, login_ok) || login_ok.size() < 8 ||
        login_ok[0] != 0x12 || login_ok[1] != 0x27) {
        std::fprintf(stderr, "[LEGACY-PROBE] FAIL expected 0x2712 login ok (got %zu)\n", login_ok.size());
        ::closesocket(s);
        return 6;
    }
    uint32_t prop_id = 0;
    std::memcpy(&prop_id, login_ok.data() + 3, 4);
    const uint8_t char_count = login_ok[7];

    if (!RecvOneFrame(s, rx, ver_pkt) || ver_pkt.size() != 6 ||
        ver_pkt[0] != 0x09 || ver_pkt[1] != 0x00) {
        std::fprintf(stderr, "[LEGACY-PROBE] FAIL expected 6B 0x0009 version check (got %zu)\n", ver_pkt.size());
        ::closesocket(s);
        return 7;
    }

    // Send encrypted 0x000A (version OK) + encrypted 0x2717 (SEL_CHAR slot 0)
    const uint8_t ver_ok[2] = {0x0A, 0x00};
    const uint8_t sel_req[3] = {0x17, 0x27, g_probe_slot}; // 1-based slot
    bool ver_sent = cli.SealEnvelope(ver_ok, env) && SendFrame(s, env);
    if (ver_sent && (!g_probe_create.empty() || g_probe_delete)) {
        std::vector<uint8_t> ask, ans;
        if (g_probe_delete) {
            ask = {0x1B, 0x27, g_probe_slot};
        } else { // the values of a fist fighter with 20/20/15
            ask = {0x14, 0x27, g_probe_slot, 1, 0, 0x10, 0x20, 0x20, 0x20, 20, 20, 15, 0, 0, 2, static_cast<uint8_t>(g_probe_create.size())};
            ask.insert(ask.end(), g_probe_create.begin(), g_probe_create.end());
            ask.resize(std::max<size_t>(ask.size(), 32), 0);
        }
        ver_sent = cli.SealEnvelope(ask, env) && SendFrame(s, env) && RecvOneFrame(s, rx, ans) && ans.size() >= 2;
        const bool good = ver_sent && ans[1] == 0x27 && ans[0] == (g_probe_delete ? 0x1D : 0x15);
        std::printf("[LEGACY-PROBE-%s] %s chars_before=%u slot=%u code=%d\n", g_probe_delete ? "DELETE" : "CREATE", good ? "PASS" : "FAIL",
                    char_count, g_probe_slot, ver_sent && ans.size() >= 4 ? ans[2] | (ans[3] << 8) : 0);
        if (!good || g_probe_delete) {
            ::closesocket(s);
            return good ? 0 : 18;
        }
    }
    if (!ver_sent ||
        !cli.SealEnvelope(sel_req, env) || !SendFrame(s, env)) {
        std::fprintf(stderr, "[LEGACY-PROBE] FAIL send 0x000A/0x2717\n");
        ::closesocket(s);
        return 8;
    }

    // Same order as N-Age-Play.exe: 0x271A (map number) -> load map -> 0x0BBC -> 0x0BBD
    std::vector<uint8_t> sel_map;
    if (!RecvOneFrame(s, rx, sel_map) || sel_map.size() != 3 || sel_map[0] != 0x1A || sel_map[1] != 0x27 ||
        sel_map[2] == 0 || sel_map[2] > nage64::kLegacyMapCount) {
        std::fprintf(stderr, "[LEGACY-PROBE] FAIL expected 3B 0x271A map number (got %zu)\n", sel_map.size());
        ::closesocket(s);
        return 16;
    }
    const uint8_t enter_req[3] = {0xBC, 0x0B, 0x02};
    if (!cli.SealEnvelope(enter_req, env) || !SendFrame(s, env)) {
        std::fprintf(stderr, "[LEGACY-PROBE] FAIL send 0x0BBC\n");
        ::closesocket(s);
        return 17;
    }

    std::vector<uint8_t> sel_ok;
    if (!RecvOneFrame(s, rx, sel_ok) || sel_ok.size() != 37 ||
        sel_ok[0] != 0xBD || sel_ok[1] != 0x0B) {
        std::fprintf(stderr, "[LEGACY-PROBE] FAIL expected 37B 0x0BBD sel char ok (got %zu)\n", sel_ok.size());
        ::closesocket(s);
        return 9;
    }
    uint32_t char_id = 0;
    std::array<uint32_t, 4> handoff_keys{};
    std::memcpy(&char_id, sel_ok.data() + 2, 4);
    std::memcpy(handoff_keys.data(), sel_ok.data() + 6, 16);
    std::string agent_ip(reinterpret_cast<const char*>(sel_ok.data() + 22), 15);
    while (!agent_ip.empty() && agent_ip.back() == '\0') agent_ip.pop_back();

    ::closesocket(s);
    if (agent_port == 0) {
        std::printf("[LEGACY-PROBE] PASS variant=0x%02X prop_id=%u chars=%u char_id=%u agent_ip=%s\n",
                    cli.variant(), prop_id, char_count, char_id, agent_ip.c_str());
        return 0;
    }

    // Full end-to-end phase 2: connect to peer_hub/agent_server, send 0x0BC2, verify 0x0BC3,
    // send encrypted 0xFE01 (Move/AOI) + 0x0D2E/0xFF01 through peer_hub -> map_server -> reply!
    SOCKET as = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in aaddr{};
    aaddr.sin_family = AF_INET;
    aaddr.sin_port = htons(agent_port);
    if (as == INVALID_SOCKET ||
        ::inet_pton(AF_INET, agent_ip.c_str(), &aaddr.sin_addr) != 1 ||
        ::connect(as, reinterpret_cast<sockaddr*>(&aaddr), sizeof(aaddr)) != 0) {
        std::fprintf(stderr, "[LEGACY-PROBE] FAIL connect agent %s:%u\n", agent_ip.c_str(), agent_port);
        if (as != INVALID_SOCKET) ::closesocket(as);
        return 10;
    }
    nage64::PacketWriter bc2(22);
    bc2.WriteU16(0x0BC2u);
    bc2.WriteU32(char_id);
    for (uint32_t k : handoff_keys) bc2.WriteU32(k);
    if (!SendFrame(as, bc2.payload())) {
        ::closesocket(as);
        return 11;
    }
    std::vector<uint8_t> arx, bc3;
    if (!RecvOneFrame(as, arx, bc3) || bc3.size() != 66 || bc3[0] != 0xC3 || bc3[1] != 0x0B) {
        std::fprintf(stderr, "[LEGACY-PROBE] FAIL expected 66B 0x0BC3 agent crypto handshake (got %zu)\n", bc3.size());
        ::closesocket(as);
        return 12;
    }
    nage64::LegacyClientCrypto acli;
    if (!acli.InitFromDescriptor(std::span<const uint8_t>(bc3.data() + 2, 64))) {
        ::closesocket(as);
        return 13;
    }
    // Expect exact N-Age 9.0 0x0C32 (2760B) enter-world packet pushed by peer_hub after map_server 0x0BD1 + 0x0CB2!
    std::vector<uint8_t> ew_c32;
    const bool got_ew = RecvOneFrame(as, arx, ew_c32) &&
                        ew_c32.size() == nage64::kLegacyEnterWorldSize &&
                        ew_c32[0] == 0x32 && ew_c32[1] == 0x0C;
    if (!got_ew) {
        std::fprintf(stderr, "[LEGACY-PROBE-FULL] FAIL enter-world expected %zuB 0x0C32 (got %zu)\n",
                     nage64::kLegacyEnterWorldSize, ew_c32.size());
        ::closesocket(as);
        return 14;
    }
    const uint8_t ew_map = sel_map[2];
    uint16_t ew_lv = 0;
    std::memcpy(&ew_lv, ew_c32.data() + 0x1A, 2);
    uint8_t ew_nlen = std::min<uint8_t>(ew_c32[0x6F], 16);
    std::string ew_name(reinterpret_cast<const char*>(ew_c32.data() + 0x70), ew_nlen);

    if (g_probe_state) {
        const auto n16 = [&](size_t o) { return static_cast<unsigned>(ew_c32[o] | (ew_c32[o + 1] << 8)); };
        const auto n32 = [&](size_t o) { return n16(o) | (n16(o + 2) << 16); };
        std::string items;
        for (size_t i = 0; i < 9 + 18 + 1; ++i) {
            const size_t o = i < 9 ? 0xBB + i * 60 : i < 27 ? 0x2E7 + (i - 9) * 60 : 0x9EF;
            if (n16(o) == 0) continue;
            items += (i < 9 ? " worn" : i < 27 ? " bag" : " hand") + std::to_string(i < 9 ? i + 1 : i < 27 ? i - 9 : 0) + "=" +
                     std::to_string(n16(o)) + "x" + std::to_string(n16(o + 56)) + "#" + std::to_string(n32(o + 2));
        }
        std::printf("[LEGACY-PROBE-STATE] money=%u lv=%u exp=%u map=%u x=%.2f z=%.2f hp=%u str=%u%s\n", n32(0x16), n16(0x1A), n32(0x1C),
                    ew_c32[0x0D], n16(7) / 20.0, n16(9) / 20.0, n32(0x2E), n16(0x24), items.c_str());
    }

    const auto go = [&]() {
        if (g_probe_walk[0] < 0.0f) return true;
        nage64::PacketWriter walk(14);
        walk.WriteU16(nage64::kOpClientWalk);
        walk.WriteU16(0);
        for (int i = 0; i < 2; ++i) {
            for (const float v : g_probe_walk) walk.WriteU16(static_cast<uint16_t>(v * 20.0f));
        }
        walk.WriteU16(0);
        std::vector<uint8_t> wenv;
        const bool sent = acli.SealEnvelope(walk.payload(), wenv) && SendFrame(as, wenv);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return sent;
    };
    go();

    // Send encrypted 0x0C20 (direct ack op in map_server) through agent -> map_server
    nage64::PacketWriter ping(6);
    ping.WriteU16(0x0C20u);
    ping.WriteU32(0u);
    std::vector<uint8_t> aenv, mrep;
    if (!acli.SealEnvelope(ping.payload(), aenv) || !SendFrame(as, aenv)) {
        ::closesocket(as);
        return 14;
    }
    // Presence packets arrive on the same stream; count them while waiting for the reply.
    bool got_rep = false;
    int npcs = 0, monsters = 0, players = 0, moves = 0;
    uint32_t monster_id = 0;
    uint32_t seen_player_id = 0;
    uint32_t banner_seller_id = 0;
    std::map<uint8_t, std::array<uint32_t, 3>> shop_npcs; // role -> id, x, z
    uint16_t monster_x = 0, monster_z = 0;
    int early_buffs = 0;
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(6);
    while (std::chrono::steady_clock::now() < until && !(got_rep && npcs + monsters > 0 && moves > 0 && (!g_probe_combat || monster_id != 0))) {
        std::vector<uint8_t> f;
        if (!RecvOneFrame(as, arx, f) || f.size() < 2) break;
        const uint16_t op = static_cast<uint16_t>(f[0] | (f[1] << 8));
        if (op == 0x0C20u) {
            mrep = f;
            got_rep = f.size() == 4 && f[2] == 0x01 && f[3] == 0x00;
        } else if (op == nage64::kOpEntityAppear && f.size() == nage64::kEntityAppearSize) {
            if ((f[13] & 0xF0) == 0) {
                ++players;
                std::memcpy(&seen_player_id, f.data() + 4, 4);
            }
            else if (f[13] == 0x1F) {
                ++npcs;
                std::array<uint32_t, 3> n{};
                std::memcpy(&n[0], f.data() + 4, 4);
                std::memcpy(&n[1], f.data() + 18, 2);
                std::memcpy(&n[2], f.data() + 20, 2);
                shop_npcs.emplace(f[0x41], n);
            }
            else {
                ++monsters;
                std::memcpy(&monster_id, f.data() + 4, 4);
                std::memcpy(&monster_x, f.data() + 18, 2);
                std::memcpy(&monster_z, f.data() + 20, 2);
            }
        } else if (op == nage64::kOpPersonalShopBanner && f.size() >= 7u) {
            std::memcpy(&banner_seller_id, f.data() + 2, 4);
        } else if (op == nage64::kOpBuffOn && f.size() == 26) {
            ++early_buffs;
        } else if (op == nage64::kOpEntityWalk || op == nage64::kOpEntityStop) {
            ++moves;
        }
    }
    if (g_probe_shop) {
        // Visit every shop, read its whole list, buy the first item, then wear or eat it and sell another.
        const auto ask = [&](std::initializer_list<std::pair<int, uint32_t>> fields, uint16_t want_op, std::vector<uint8_t>& out) {
            nage64::PacketWriter w(16);
            for (const auto& [size, v] : fields) {
                if (size == 1) w.WriteU8(static_cast<uint8_t>(v));
                else if (size == 2) w.WriteU16(static_cast<uint16_t>(v));
                else w.WriteU32(v);
            }
            std::vector<uint8_t> env;
            if (!acli.SealEnvelope(w.payload(), env) || !SendFrame(as, env)) return false;
            if (want_op == 0) return true;
            const auto stop = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            while (std::chrono::steady_clock::now() < stop) {
                if (!RecvOneFrame(as, arx, out) || out.size() < 2) return false;
                const uint16_t op = static_cast<uint16_t>(out[0] | (out[1] << 8));
                if (op == want_op) return true;
                if (op == want_op + 1) return false; // the matching refusal
            }
            return false;
        };
        const auto u16 = [](const std::vector<uint8_t>& b, size_t o) { return static_cast<uint32_t>(b[o] | (b[o + 1] << 8)); };
        const auto u32 = [&](const std::vector<uint8_t>& b, size_t o) { return u16(b, o) | (u16(b, o + 2) << 16); };
        const auto is_shop_role = [](uint8_t role) noexcept {
            return role == 1u || role == 3u || role == 5u || role == 6u ||
                   role == 7u || role == 8u || role == 9u || role == 10u;
        };
        uint32_t shops = 0;
        bool ok = true;
        for (const auto& [role, n] : shop_npcs) {
            if (!is_shop_role(role)) continue;
            ++shops;
            std::vector<uint8_t> f;
            bool good = ask({{2, nage64::kOpClientWalk}, {2, 0}, {2, n[1]}, {2, n[2]}, {2, n[1]}, {2, n[2]}, {2, 0}}, 0, f) &&
                        ask({{2, nage64::kOpEnterStore}, {4, n[0]}}, nage64::kOpEnterStoreOk, f) && f.size() == 11;
            const uint32_t total = good ? u16(f, 2) : 0;
            uint32_t seen = 0, item = 0;
            while (good && seen < total) {
                good = ask({{2, nage64::kOpStoreList}, {4, n[0]}, {2, seen}}, nage64::kOpStoreListOk, f) &&
                       f[2] > 0 && f.size() == 3u + 9u * f[2];
                if (good && seen == 0) item = u16(f, 3);
                if (good) seen += f[2];
            }
            good = good && ask({{2, nage64::kOpTalkNpc}, {4, n[0]}}, nage64::kOpTalkNpcOk, f);
            uint32_t serial = 0, money = 0, sold = 0;
            good = good && ask({{2, nage64::kOpBuyItem}, {4, n[0]}, {2, item}, {1, 1}, {1, 0}, {1, 10}}, nage64::kOpBuyItemOk, f) && f.size() == 10;
            if (good) { serial = u32(f, 2); money = u32(f, 6); }
            good = good && ask({{2, nage64::kOpDetachBag}, {1, 10}}, nage64::kOpDetachBag + nage64::kBagAcceptOffset, f) &&
                   (role != 10 || ew_c32[0xBB + 2 * 60] + ew_c32[0xBC + 2 * 60] == 0 || (ask({{2, nage64::kOpSwapHand}, {1, 0}, {1, 3}}, nage64::kOpSwapHandOk, f) &&
                                   ask({{2, nage64::kOpSwapHand}, {1, 0}, {1, 3}}, nage64::kOpSwapHandOk, f))) &&
                   ask({{2, nage64::kOpAttachBag}, {1, 5}}, nage64::kOpAttachBag + nage64::kBagAcceptOffset, f) &&
                   ask({{2, nage64::kOpSellItem}, {4, n[0]}, {2, item}, {4, serial}, {1, 1}, {1, 0}, {1, 5}}, nage64::kOpSellItemOk, f) && f.size() == 6;
            if (good) sold = u32(f, 2);
            if (good && g_probe_keep) {
                good = ask({{2, nage64::kOpBuyItem}, {4, n[0]}, {2, item}, {1, 1}, {1, 0}, {1, 10u + shops}}, nage64::kOpBuyItemOk, f);
                if (good) std::printf("[LEGACY-PROBE-KEEP] bag%u=%ux1#%u money=%u\n", 10u + shops, item, u32(f, 2), u32(f, 6));
            }
            good = good && sold >= money && ask({{2, nage64::kOpExitStore}, {4, n[0]}}, 0, f);
            std::printf("[LEGACY-PROBE-SHOP] %s role=%u items=%u/%u bought=%u money=%u->%u\n", good ? "PASS" : "FAIL",
                        role, seen, total, item, money, sold);
            ok = ok && good;
        }
        if (g_probe_keep && ok && shops > 0) { // one item stays on the cursor
            std::vector<uint8_t> f;
            ok = ask({{2, nage64::kOpDetachBag}, {1, 11}}, nage64::kOpDetachBag + nage64::kBagAcceptOffset, f);
        }
        got_rep = got_rep && ok && shops > 0;
    }
    if (g_probe_combat) {
        // Fights like a player would: takes the weapon from the bag, kills g_probe_kills monsters one after the
        // other, picks up what they drop, spends stat points, and with --die lets the next one win and revives.
        const auto send = [&](const nage64::PacketWriter& w) {
            std::vector<uint8_t> env;
            return acli.SealEnvelope(w.payload(), env) && SendFrame(as, env);
        };
        const auto fields = [&](std::initializer_list<std::pair<int, uint32_t>> list) {
            nage64::PacketWriter w(32);
            for (const auto& [n, v] : list) n == 1 ? w.WriteU8(static_cast<uint8_t>(v)) : n == 2 ? w.WriteU16(static_cast<uint16_t>(v)) : w.WriteU32(v);
            return send(w);
        };
        const auto u16 = [](const std::vector<uint8_t>& f, size_t o) { return static_cast<uint32_t>(f[o] | (f[o + 1] << 8)); };
        const auto u32 = [&](const std::vector<uint8_t>& f, size_t o) { return u16(f, o) | (u16(f, o + 2) << 16); };
        const auto clock = [] { return std::chrono::steady_clock::now(); };
        std::map<uint32_t, std::array<uint32_t, 2>> mobs; // id -> x, z
        if (monster_id != 0) mobs[monster_id] = {monster_x, monster_z};
        if (u16(ew_c32, 0xBB + 2 * 60) == 0 && u16(ew_c32, 0x2E7) != 0) { // the starting weapon is in the first bag slot
            fields({{2, nage64::kOpDetachBag}, {1, 0}});
            fields({{2, nage64::kOpAttachBody}, {1, 3}});
        }
        const uint32_t job = ew_c32[0x8F];
        const uint32_t plain_act = job == 2 ? 60 : 36;
        bool special_turn = false; // with --act it uses that special until one lands
        int special_hits = 0;
        std::map<uint32_t, int> notices, skills; // announcements by kind, and special acts of monsters
        uint32_t lowest_hp = u32(ew_c32, 0x2E);
        int learned = 0, buffs = early_buffs, marks = 0, faded = 0, points_told = 0;
        uint32_t sp_now = u16(ew_c32, 0x32);
        if (g_probe_learn != 0) fields({{2, nage64::kOpLearnSpecial}, {1, static_cast<uint32_t>(g_probe_learn)}});
        bool key_set = false;
        if (g_probe_learn != 0) fields({{2, nage64::kOpSetKey}, {1, static_cast<uint32_t>(g_probe_learn)}, {1, 2}});
        if (g_probe_self != 0) fields({{2, nage64::kOpClientHit}, {4, char_id}, {2, static_cast<uint32_t>(g_probe_self)}, {4, 0}, {4, 0}, {2, 0}, {1, 0}});
        int hits = 0, misses = 0, kills = 0, hurt = 0, levels = 0, picked = 0, points = 0, refused = 0;
        uint64_t exp = 0;
        uint32_t target = 0, hp = u32(ew_c32, 0x2E), slot = 1;
        bool died = false, revived = false;
        const int seconds = 15 + 15 * g_probe_kills + (g_probe_die ? 40 : 0);
        const auto stop = clock() + std::chrono::seconds(seconds);
        auto next = clock(), done = stop;
        bool ok = true;
        while (ok && clock() < std::min(stop, done) && !(died && !g_probe_die)) {
            if (kills >= g_probe_kills && done == stop && (!g_probe_die || revived)) done = clock() + std::chrono::milliseconds(2500); // late drops
            const bool fighting = kills < g_probe_kills, dying = !fighting && g_probe_die && !died;
            if ((fighting || dying) && clock() >= next) {
                next = clock() + std::chrono::milliseconds(300);
                if (target == 0 && !mobs.empty()) target = mobs.begin()->first;
                if (const auto at = mobs.find(target); at != mobs.end()) { // stays beside it
                    const auto [x, z] = at->second;
                    ok = fields({{2, nage64::kOpClientWalk}, {2, 0}, {2, x}, {2, z}, {2, x}, {2, z}, {2, 0}});
                }
                special_turn = g_probe_act != 0 && special_hits == 0;
                const uint32_t act = special_turn ? static_cast<uint32_t>(g_probe_act) : plain_act;
                if (target != 0 && ok) ok = fields({{2, nage64::kOpClientHit}, {4, target}, {2, act}, {4, 0}, {4, 0}, {2, 0}, {1, 0}});
                if (dying && target != 0) next = stop; // one blow to make it angry
            }
            std::vector<uint8_t> f;
            if (!RecvOneFrame(as, arx, f) || f.size() < 2) break;
            const uint32_t op = u16(f, 0);
            if (op == nage64::kOpEntityAppear && f.size() == nage64::kEntityAppearSize && (f[13] & 0xF0) != 0 && f[13] != 0x1F) {
                mobs[u32(f, 4)] = {u16(f, 18), u16(f, 20)};
            } else if (op == nage64::kOpEntityWalk && f.size() == 18 && mobs.contains(u32(f, 2))) {
                mobs[u32(f, 2)] = {u16(f, 12), u16(f, 14)};
            } else if (op == nage64::kOpEntityStop && f.size() == 11 && mobs.contains(u32(f, 2))) {
                mobs[u32(f, 2)] = {u16(f, 7), u16(f, 9)};
            } else if (op == nage64::kOpEntityRemove && f.size() >= 6) {
                mobs.erase(u32(f, 2));
                if (u32(f, 2) == target) target = 0;
            } else if (op == nage64::kOpSpecialLearned && f.size() == 4) {
                learned = f[3];
            } else if (op == nage64::kOpKeySet) {
                key_set = true;
            } else if (op == nage64::kOpLearnReject) {
                learned = -static_cast<int>(u16(f, 2));
            } else if (op == nage64::kOpSpecialPoints) {
                ++points_told;
            } else if (op == nage64::kOpPersonalShopBanner && f.size() >= 7u) {
            std::memcpy(&banner_seller_id, f.data() + 2, 4);
        } else if (op == nage64::kOpBuffOn && f.size() == 26) {
                ++(u32(f, 6) == char_id ? buffs : marks);
            } else if (op == nage64::kOpBuffOff && f.size() == 13) {
                ++faded;
            } else if (op == nage64::kOpHitResult && f.size() == 26 && u32(f, 2) == char_id) {
                sp_now = u16(f, 23);
            } else if (op == nage64::kOpHitResult && f.size() == 26) {
                sp_now = u16(f, 23);
                if (g_probe_act != 0 && u16(f, 6) == static_cast<uint32_t>(g_probe_act)) ++special_hits;
                ++hits;
                if (u32(f, 17) == 0) {
                    ++kills;
                    mobs.erase(u32(f, 2));
                    target = 0;
                }
            } else if (op == nage64::kOpMissResult) {
                ++misses;
            } else if (op == nage64::kOpPlayerHit && f.size() == 17) {
                ++hurt;
                hp = u32(f, 9);
                lowest_hp = std::min(lowest_hp, hp);
                if (u16(f, 6) >= 40) ++skills[u16(f, 6)]; // 36 to 39 are plain blows
            } else if (op == nage64::kOpAnnounce && f.size() >= 5 && f.size() == 5 + u16(f, 3)) {
                ++notices[f[2]];
            } else if (op == nage64::kOpExpGained || op == nage64::kOpExpBonus) {
                exp += u32(f, 2);
            } else if (op == nage64::kOpLevelUp) {
                ++levels;
                ok = fields({{2, nage64::kOpAddStr}});
            } else if (op == nage64::kOpAddStr + 1u) {
                ++points;
            } else if (op == nage64::kOpMoneyAppear && f.size() == 14) {
                ok = fields({{2, nage64::kOpPickUpMoney}, {4, u32(f, 6)}, {4, u32(f, 2)}});
            } else if (op == nage64::kOpItemAppear && f.size() == 17) {
                ok = fields({{2, nage64::kOpPickUpToBag}, {2, u16(f, 2)}, {4, u32(f, 4)}, {1, slot++}, {4, u32(f, 8)}});
            } else if (op == 0x2749u || op == 0x2754u) {
                ++picked;
            } else if (op == 0x274Bu || op == 0x2755u) {
                ++refused;
            } else if (op == nage64::kOpPlayerDied && f.size() == 14) {
                died = true;
                ok = fields({{2, nage64::kOpReviveInTown}});
            } else if (op == nage64::kOpRevived && f.size() == 14) {
                revived = true;
                hp = u32(f, 6);
            } else if (op == nage64::kOpReviveGo && f.size() == 11) { // wakes up on another map
                std::printf("[LEGACY-PROBE-REVIVE] map=%u lost=%u\n", f[2], u32(f, 7));
                mobs.clear();
                target = 0;
                ok = fields({{2, nage64::kOpReviveReady}});
            } else if (op == nage64::kOpReviveArrived) {
                revived = true;
                hp = 1;
            }
        }
        const bool won = ok && kills >= g_probe_kills && (!g_probe_die || (died && revived && hp > 0));
        got_rep = got_rep && won;
        std::string told = "notices=";
        for (const auto& [kind, n] : notices) told += std::to_string(kind) + "x" + std::to_string(n) + ",";
        told += " skills=";
        for (const auto& [act, n] : skills) told += std::to_string(act) + "x" + std::to_string(n) + ",";
        std::printf("[LEGACY-PROBE-BOSS] %s lowest_hp=%u\n", told.c_str(), lowest_hp);
        std::printf("[LEGACY-PROBE-COMBAT] %s kills=%d hits=%d misses=%d hurt=%d exp=%llu levels=%d points=%d picked=%d refused=%d died=%d revived=%d hp=%u\n",
                    won ? "PASS" : "FAIL", kills, hits, misses, hurt, static_cast<unsigned long long>(exp), levels, points, picked, refused,
                    died ? 1 : 0, revived ? 1 : 0, hp);
        std::printf("[LEGACY-PROBE-SPECIAL] job=%u learned=%d key_set=%d buffs=%d marks=%d faded=%d points_told=%d special_hits=%d sp=%u->%u\n", job, learned, key_set ? 1 : 0, buffs, marks,
                    faded, points_told, special_hits, u16(ew_c32, 0x32), sp_now);
    }
    if (!g_probe_tour.empty()) {
        const auto send = [&](const std::vector<uint8_t>& plain) {
            std::vector<uint8_t> env;
            return acli.SealEnvelope(plain, env) && SendFrame(as, env);
        };
        got_rep = TourMaps(send, as, arx, ew_map, ew_lv, ew_c32[0x84]) && got_rep;
    }
    got_rep = got_rep && go();
    if (!g_probe_chat_to.empty()) {
        const auto send = [&](const std::vector<uint8_t>& plain) {
            std::vector<uint8_t> env;
            return acli.SealEnvelope(plain, env) && SendFrame(as, env);
        };
        const auto wait_op = [&](uint16_t want1, uint16_t want2, std::vector<uint8_t>& out) {
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            while (std::chrono::steady_clock::now() < end) {
                if (!RecvOneFrame(as, arx, out)) return false;
                if (out.size() < 2) continue;
                const auto op = static_cast<uint16_t>(out[0] | (out[1] << 8));
                if (op == want1 || op == want2) return true;
            }
            return false;
        };
        const auto make_str_chat = [](uint16_t op, std::string_view msg) {
            std::vector<uint8_t> p{static_cast<uint8_t>(op & 0xFFu), static_cast<uint8_t>(op >> 8u), static_cast<uint8_t>(msg.size())};
            p.insert(p.end(), msg.begin(), msg.end());
            return p;
        };
        const auto make_whisper = [](std::string_view to, std::string_view msg) {
            std::vector<uint8_t> p{static_cast<uint8_t>(nage64::kOpWhisperSend & 0xFFu), static_cast<uint8_t>(nage64::kOpWhisperSend >> 8u),
                                   static_cast<uint8_t>(std::min<size_t>(to.size(), 16u)), static_cast<uint8_t>(msg.size())};
            p.insert(p.end(), to.begin(), to.begin() + static_cast<std::ptrdiff_t>(p[2]));
            p.resize(20u, 0u);
            p.insert(p.end(), msg.begin(), msg.end());
            return p;
        };
        std::vector<uint8_t> f;
        const bool ok_local = send(make_str_chat(nage64::kOpLocalChat, "hi-all")) &&
                              wait_op(nage64::kOpLocalChat, 0xFFFFu, f) && f.size() == 13u &&
                              std::string_view(reinterpret_cast<const char*>(f.data() + 7u), f[6]) == "hi-all";
        const bool ok_party = send(make_str_chat(nage64::kOpPartyChat, "hi-pt")) &&
                              wait_op(nage64::kOpPartyChat, 0xFFFFu, f) && f.size() == 12u;
        const bool ok_union = send(make_str_chat(nage64::kOpUnionChatSend, "hi-un")) &&
                              wait_op(nage64::kOpUnionChatRej, 0xFFFFu, f) && f.size() == 4u &&
                              static_cast<uint16_t>(f[2] | (f[3] << 8)) == nage64::kUnionNoGuild;
        const bool ok_wh_self = send(make_whisper(ew_name, "me")) &&
                                wait_op(nage64::kOpWhisperReject, 0xFFFFu, f) && f.size() == 4u &&
                                static_cast<uint16_t>(f[2] | (f[3] << 8)) == nage64::kWhisperBlocked;
        const bool ok_wh_miss = send(make_whisper("NoSuchGuy", "yo")) &&
                                wait_op(nage64::kOpWhisperReject, 0xFFFFu, f) && f.size() == 4u &&
                                static_cast<uint16_t>(f[2] | (f[3] << 8)) == nage64::kWhisperNotFound;
        const bool ok_wh_ok = send(make_whisper(g_probe_chat_to, "secret")) &&
                              wait_op(nage64::kOpWhisperOk, nage64::kOpWhisperReject, f) && f.size() == 2u;
        const bool chat_pass = ok_local && ok_party && ok_union && ok_wh_self && ok_wh_miss && ok_wh_ok;
        std::printf("[LEGACY-PROBE-CHAT] %s local=%d party=%d union=%d self=%d miss=%d whisper=%d\n",
                    chat_pass ? "PASS" : "FAIL", ok_local, ok_party, ok_union, ok_wh_self, ok_wh_miss, ok_wh_ok);
        std::fflush(stdout);
        got_rep = got_rep && chat_pass;
    }
    if (g_probe_party) {
        const auto send = [&](const std::vector<uint8_t>& plain) {
            std::vector<uint8_t> env;
            return acli.SealEnvelope(plain, env) && SendFrame(as, env);
        };
        const auto wait_op = [&](uint16_t want1, uint16_t want2, std::vector<uint8_t>& out) {
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            while (std::chrono::steady_clock::now() < end) {
                if (!RecvOneFrame(as, arx, out)) return false;
                if (out.size() < 2) continue;
                const auto op = static_cast<uint16_t>(out[0] | (out[1] << 8));
                if (op == want1 || op == want2) return true;
            }
            return false;
        };
        const uint32_t target_id = (char_id == 400016u) ? 400017u : 400016u;
        std::vector<uint8_t> inv{0xA5, 0x27, 0, 0, 0, 0};
        std::memcpy(inv.data() + 2, &target_id, 4);
        std::vector<uint8_t> f;
        const bool ok_inv = send(inv) && wait_op(nage64::kOpPartyCreated, nage64::kOpPartyRejected, f) &&
                            f.size() == 31u && f[0] == 0xA4 && f[1] == 0x27;
        const std::string pmsg = "party-yo";
        std::vector<uint8_t> pc{0xB5, 0x0C, static_cast<uint8_t>(pmsg.size())};
        pc.insert(pc.end(), pmsg.begin(), pmsg.end());
        const bool ok_chat = ok_inv && send(pc) && wait_op(nage64::kOpPartyChat, 0xFFFFu, f) &&
                             f.size() == 7u + pmsg.size();
        const bool ok_leave = ok_inv && send({0xAF, 0x27}) &&
                              wait_op(nage64::kOpPartyLeaveOk, nage64::kOpPartyLeaveRej, f) && f.size() == 2u;
        const bool party_pass = ok_inv && ok_chat && ok_leave;
        std::printf("[LEGACY-PROBE-PARTY] %s formed=%d chat=%d leave=%d\n", party_pass ? "PASS" : "FAIL", ok_inv, ok_chat, ok_leave);
        std::fflush(stdout);
        got_rep = got_rep && party_pass;
    }
    if (g_probe_warehouse) {
        const auto send = [&](const std::vector<uint8_t>& plain) {
            std::vector<uint8_t> env;
            return acli.SealEnvelope(plain, env) && SendFrame(as, env);
        };
        const auto wait_op = [&](uint16_t want1, uint16_t want2, std::vector<uint8_t>& out) {
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            while (std::chrono::steady_clock::now() < end) {
                if (!RecvOneFrame(as, arx, out)) return false;
                if (out.size() < 2) continue;
                const auto op = static_cast<uint16_t>(out[0] | (out[1] << 8));
                if (op == want1 || op == want2) return true;
            }
            return false;
        };
        const auto amt = [](uint16_t op, uint32_t v) {
            return std::vector<uint8_t>{
                static_cast<uint8_t>(op & 0xFFu), static_cast<uint8_t>((op >> 8u) & 0xFFu),
                static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8u) & 0xFFu),
                static_cast<uint8_t>((v >> 16u) & 0xFFu), static_cast<uint8_t>((v >> 24u) & 0xFFu)
            };
        };
        std::vector<uint8_t> f;
        const bool ok_bal = send({0x32, 0x28}) && wait_op(nage64::kOpBankBalanceOk, nage64::kOpBankBalanceRej, f) &&
                            f.size() == 6u && f[0] == 0x33;
        const bool ok_dep = send(amt(nage64::kOpBankDepositReq, 25000u)) &&
                            wait_op(nage64::kOpBankDepositOk, nage64::kOpBankDepositRej, f) && f[0] == 0x39;
        const bool ok_atm = send(amt(nage64::kOpAtmWithdrawReq, 5000u)) &&
                            wait_op(nage64::kOpAtmWithdrawOk, nage64::kOpAtmWithdrawRej, f) && f[0] == 0x48;
        // Move slot 0 item from bag -> hand (0x2727), put into warehouse slot 0 (0x2872), take back (0x2875), put back to bag (0x2726)
        const bool ok_det = send({0x27, 0x27, 0}) && wait_op(0x2727u + 20u, 0x2727u + 10u, f) && f[0] == 0x3B;
        const bool ok_put = ok_det && send({0x72, 0x28, 0}) &&
                            wait_op(nage64::kOpWarehousePutOk, nage64::kOpWarehousePutRej, f) && f[0] == 0x73;
        const bool ok_take = ok_put && send({0x75, 0x28, 0}) &&
                             wait_op(nage64::kOpWarehouseTakeOk, nage64::kOpWarehouseTakeRej, f) && f[0] == 0x76;
        const bool ok_att = ok_take && send({0x26, 0x27, 0}) && wait_op(0x2726u + 20u, 0x2726u + 10u, f) && f[0] == 0x3A;
        // Leave one item in warehouse slot 1 if bag slot 1 exists? Caller controls DB check via bankmoney=20000.
        const bool wh_pass = ok_bal && ok_dep && ok_atm && ok_put && ok_take && ok_att;
        std::printf("[LEGACY-PROBE-WAREHOUSE] %s bal=%d dep=%d atm=%d put=%d take=%d att=%d\n",
                    wh_pass ? "PASS" : "FAIL", ok_bal, ok_dep, ok_atm, ok_put, ok_take, ok_att);
        std::fflush(stdout);
        got_rep = got_rep && wh_pass;
    }
    if (g_probe_trade) {
        const auto send = [&](const std::vector<uint8_t>& plain) {
            std::vector<uint8_t> env;
            return acli.SealEnvelope(plain, env) && SendFrame(as, env);
        };
        const auto wait_op = [&](uint16_t want1, uint16_t want2, std::vector<uint8_t>& out) {
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < end) {
                if (!RecvOneFrame(as, arx, out)) return false;
                if (out.size() < 2) continue;
                const auto op = static_cast<uint16_t>(out[0] | (out[1] << 8));
                if (op == want1 || op == want2) return true;
            }
            return false;
        };
        std::vector<uint8_t> f;
        uint32_t target_id = seen_player_id;
        const auto scan_end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (target_id == 0 && std::chrono::steady_clock::now() < scan_end) {
            if (!RecvOneFrame(as, arx, f)) break;
            if (f.size() == nage64::kEntityAppearSize && f.size() >= 14u &&
                static_cast<uint16_t>(f[0] | (f[1] << 8)) == nage64::kOpEntityAppear && (f[13] & 0xF0) == 0) {
                std::memcpy(&target_id, f.data() + 4, 4);
                break;
            }
        }
        bool ok_start = false, ok_item = false, ok_money = false, ok_done = false;
        if (target_id != 0) {
            std::vector<uint8_t> treq{0x71, 0x27, 0, 0, 0, 0};
            std::memcpy(treq.data() + 2, &target_id, 4);
            ok_start = send(treq) && wait_op(nage64::kOpTradeStartOk, nage64::kOpTradeStartRej, f) && f[0] == 0x72;
            const bool ok_det = ok_start && send({0x27, 0x27, 0}) && wait_op(0x2727u + 20u, 0x2727u + 10u, f) && f[0] == 0x3B;
            ok_item = ok_det && send({0x80, 0x27, 0, 0, 0}) &&
                      wait_op(nage64::kOpTradeAddItemOk, nage64::kOpTradeAddItemRej, f) && f[0] == 0x81;
            const uint32_t offer = 10000u;
            std::vector<uint8_t> mreq{0x8A, 0x27, 0, 0, 0, 0};
            std::memcpy(mreq.data() + 2, &offer, 4);
            ok_money = ok_item && send(mreq) &&
                       wait_op(nage64::kOpTradeSetMoneyOk, nage64::kOpTradeSetMoneyRej, f) && f[0] == 0x8B;
            ok_done = ok_money && send({0x79, 0x27}) &&
                      wait_op(nage64::kOpTradeComplete, nage64::kOpTradeCheckOnRej, f) && f[0] == 0x70;
        }
        const bool trade_pass = ok_start && ok_item && ok_money && ok_done;
        std::printf("[LEGACY-PROBE-TRADE] %s start=%d item=%d money=%d done=%d\n",
                    trade_pass ? "PASS" : "FAIL", ok_start, ok_item, ok_money, ok_done);
        std::fflush(stdout);
        got_rep = got_rep && trade_pass;
    }
    if (g_probe_upgrade) {
        std::vector<uint8_t> ureq{0xB2, 0x29, 0, 0, 0, 0, 0, 1}, uenv, f;
        bool ok_send = acli.SealEnvelope(ureq, uenv) && SendFrame(as, uenv);
        bool ok_ans = false;
        uint16_t ans_op = 0;
        uint16_t ans_code = 0;
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (ok_send && std::chrono::steady_clock::now() < end) {
            if (!RecvOneFrame(as, arx, f)) break;
            if (f.size() < 4u) continue;
            const auto op = static_cast<uint16_t>(f[0] | (f[1] << 8));
            if (op == nage64::kOpUpgradeOk || op == nage64::kOpUpgradeRej) {
                ans_op = op;
                ans_code = op == nage64::kOpUpgradeOk ? f[2] : static_cast<uint16_t>(f[2] | (f[3] << 8));
                ok_ans = (op == nage64::kOpUpgradeOk) || (ans_code == nage64::kUpgradeErrBroken);
                break;
            }
        }
        std::printf("[LEGACY-PROBE-UPGRADE] %s op=0x%04X code=%u\n", ok_ans ? "PASS" : "FAIL", ans_op, ans_code);
        std::fflush(stdout);
        got_rep = got_rep && ok_ans;
    }
    if (!g_probe_union.empty()) {
        const auto send = [&](const std::vector<uint8_t>& plain) {
            std::vector<uint8_t> uenv;
            return acli.SealEnvelope(plain, uenv) && SendFrame(as, uenv);
        };
        const auto wait_op = [&](uint16_t want1, uint16_t want2, std::vector<uint8_t>& out) {
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            while (std::chrono::steady_clock::now() < end) {
                if (!RecvOneFrame(as, arx, out)) return false;
                if (out.size() < 2) continue;
                const auto op = static_cast<uint16_t>(out[0] | (out[1] << 8));
                if (op == want1 || op == want2) return true;
            }
            return false;
        };
        const auto mk = [](uint16_t op, std::string_view s) {
            std::vector<uint8_t> b{static_cast<uint8_t>(op & 0xFFu), static_cast<uint8_t>(op >> 8u), static_cast<uint8_t>(s.size())};
            b.insert(b.end(), s.begin(), s.end());
            return b;
        };
        std::vector<uint8_t> f;
        const bool ok_cr = send(mk(nage64::kOpUnionCreateReq, g_probe_union)) &&
                           wait_op(nage64::kOpUnionCreateOk, nage64::kOpUnionCreateRej, f) && f[0] == 0x0A;
        const bool ok_info = ok_cr && send({0xE9, 0x27}) &&
                             wait_op(nage64::kOpUnionInfoOk, nage64::kOpUnionInfoRej, f) && f[0] == 0xEA && f.size() == 73u;
        const bool ok_list = ok_info && send({0xEC, 0x27, 0}) &&
                             wait_op(nage64::kOpUnionListOk, nage64::kOpUnionListRej, f) && f[0] == 0xED && f[2] == 1;
        const bool ok_chat = ok_list && send(mk(nage64::kOpUnionChatReq, "hello-union")) &&
                             wait_op(nage64::kOpUnionChatMsg, nage64::kOpUnionChatFail, f) && f[0] == 0x0D;
        const bool ok_leave = ok_chat && send({0xFD, 0x27}) &&
                              wait_op(nage64::kOpUnionLeaveOk, nage64::kOpUnionLeaveRej, f) && f[0] == 0xFF;
        const bool upass = ok_cr && ok_info && ok_list && ok_chat && ok_leave;
        std::printf("[LEGACY-PROBE-UNION] %s create=%d info=%d list=%d chat=%d leave=%d\n",
                    upass ? "PASS" : "FAIL", ok_cr, ok_info, ok_list, ok_chat, ok_leave);
        std::fflush(stdout);
        got_rep = got_rep && upass;
    }
    if (g_probe_gm) {
        const auto send_chat = [&](std::string_view msg) {
            std::vector<uint8_t> plain{0xF9, 0x0B, static_cast<uint8_t>(msg.size())};
            plain.insert(plain.end(), msg.begin(), msg.end());
            std::vector<uint8_t> genv;
            return acli.SealEnvelope(plain, genv) && SendFrame(as, genv);
        };
        const auto wait_reply = [&](std::string_view needle) {
            std::vector<uint8_t> f;
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            while (std::chrono::steady_clock::now() < end) {
                if (!RecvOneFrame(as, arx, f)) return false;
                if (f.size() >= 7u && f[0] == 0xF9 && f[1] == 0x0B) {
                    const std::string_view txt(reinterpret_cast<const char*>(f.data() + 7),
                                               std::min<size_t>(f[6], f.size() - 7u));
                    if (txt.find(needle) != std::string_view::npos) return true;
                }
            }
            return false;
        };
        const bool ok_m = send_chat("/money 77777") && wait_reply("money=77777");
        const bool ok_l = send_chat("/lv 55") && wait_reply("lv=55");
        const bool ok_i = send_chat("/item 21001 1") && wait_reply("gave 21001");
        const bool ok_n = send_chat("/notice ServerTest") && wait_reply("[NOTICE] ServerTest");
        const bool gpass = ok_m && ok_l && ok_i && ok_n;
        std::printf("[LEGACY-PROBE-GM] %s money=%d lv=%d item=%d notice=%d\n",
                    gpass ? "PASS" : "FAIL", ok_m, ok_l, ok_i, ok_n);
        std::fflush(stdout);
        got_rep = got_rep && gpass;
    }
    if (g_probe_bitem_titem) {
        const auto send = [&](const std::vector<uint8_t>& plain) {
            std::vector<uint8_t> benv;
            return acli.SealEnvelope(plain, benv) && SendFrame(as, benv);
        };
        const auto wait_op = [&](uint16_t want1, uint16_t want2, std::vector<uint8_t>& out) {
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            while (std::chrono::steady_clock::now() < end) {
                if (!RecvOneFrame(as, arx, out)) return false;
                if (out.size() < 2) continue;
                const auto op = static_cast<uint16_t>(out[0] | (out[1] << 8));
                if (op == want1 || op == want2) return true;
            }
            return false;
        };
        const auto u16 = [](const std::vector<uint8_t>& b, size_t o) { return static_cast<uint16_t>(b[o] | (b[o + 1] << 8)); };
        const auto u32 = [&](const std::vector<uint8_t>& b, size_t o) {
            return static_cast<uint32_t>(u16(b, o)) | (static_cast<uint32_t>(u16(b, o + 2)) << 16u);
        };
        uint32_t npc_id = 0, npc_x = 0, npc_z = 0;
        for (const auto& [role, n] : shop_npcs) {
            if (role == 1u || role == 6u) {
                npc_id = n[0]; npc_x = n[1]; npc_z = n[2];
                break;
            }
        }
        bool ok_buy_t = false, ok_sell_t = false, ok_buy_ft = false, ok_open_b = false, ok_rej = false;
        if (npc_id != 0) {
            std::vector<uint8_t> walk{0xC2, 0x28, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            std::memcpy(walk.data() + 4, &npc_x, 2); std::memcpy(walk.data() + 6, &npc_z, 2);
            std::memcpy(walk.data() + 8, &npc_x, 2); std::memcpy(walk.data() + 10, &npc_z, 2);
            (void)send(walk);
            std::this_thread::sleep_for(std::chrono::milliseconds(150));

            const auto mk10 = [&](uint16_t op, uint16_t item_id, uint8_t s_slot, uint8_t d_slot) {
                std::vector<uint8_t> p(10, 0);
                std::memcpy(p.data(), &op, 2);
                std::memcpy(p.data() + 2, &npc_id, 4);
                std::memcpy(p.data() + 6, &item_id, 2);
                p[8] = s_slot; p[9] = d_slot;
                return p;
            };
            std::vector<uint8_t> f;
            ok_buy_t = send(mk10(nage64::kOpBuyTItm, 42501u, 0u, 0u)) &&
                       wait_op(nage64::kOpBuyTItmOk, nage64::kOpBuyTItmReject, f) &&
                       f.size() == 6u && u16(f, 0) == nage64::kOpBuyTItmOk;
            ok_sell_t = ok_buy_t && send(mk10(nage64::kOpSellTItm, 42501u, 0u, 0u)) &&
                        wait_op(nage64::kOpSellTItmOk, nage64::kOpSellTItmReject, f) &&
                        f.size() == 6u && u16(f, 0) == nage64::kOpSellTItmOk;
            ok_buy_ft = ok_sell_t && send(mk10(nage64::kOpBuyFTItm, 42502u, 0u, 1u)) &&
                        wait_op(nage64::kOpBuyFTItmOk, nage64::kOpBuyFTItmReject, f) &&
                        f.size() == 66u && u16(f, 0) == nage64::kOpBuyFTItmOk &&
                        u16(f, 2) == 42502u && u16(f, 4) != 0 && u32(f, 18) != 0;
            if (ok_buy_ft) {
                std::vector<uint8_t> ob(112, 0);
                ob[0] = static_cast<uint8_t>(nage64::kOpOpenBItem & 0xFFu);
                ob[1] = static_cast<uint8_t>(nage64::kOpOpenBItem >> 8u);
                ob[2] = 1u; // src_slot in storage
                ob[3] = 2u; // split 5 + 5 into bag[10] and bag[11]
                for (size_t i = 0; i < 10u; ++i) {
                    std::memcpy(ob.data() + 4u + i * 6u, f.data() + 18u + i * 4u, 4u);
                }
                ob[4u + 4u] = 10u; ob[4u + 5u] = 5u;
                ob[10u + 4u] = 11u; ob[10u + 5u] = 5u;
                ok_open_b = send(ob) && wait_op(nage64::kOpOpenBItemOk, nage64::kOpOpenBItemReject, f) &&
                            f.size() == 2u && u16(f, 0) == nage64::kOpOpenBItemOk;
                ok_rej = ok_open_b && send(ob) && wait_op(nage64::kOpOpenBItemOk, nage64::kOpOpenBItemReject, f) &&
                         f.size() == 4u && u16(f, 0) == nage64::kOpOpenBItemReject;
            }
        }
        const bool bpass = ok_buy_t && ok_sell_t && ok_buy_ft && ok_open_b && ok_rej;
        std::printf("[LEGACY-PROBE-BITEM] %s buyt=%d sellt=%d buyft=%d openb=%d rej=%d\n",
                    bpass ? "PASS" : "FAIL", ok_buy_t, ok_sell_t, ok_buy_ft, ok_open_b, ok_rej);
        std::fflush(stdout);
        got_rep = got_rep && bpass;
    }
    if (g_probe_personal_shop) {
        const auto send = [&](const std::vector<uint8_t>& plain) {
            std::vector<uint8_t> penv;
            return acli.SealEnvelope(plain, penv) && SendFrame(as, penv);
        };
        const auto wait_op = [&](uint16_t want1, uint16_t want2, std::vector<uint8_t>& out) {
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(6);
            while (std::chrono::steady_clock::now() < end) {
                if (!RecvOneFrame(as, arx, out)) return false;
                if (out.size() < 2) continue;
                const auto op = static_cast<uint16_t>(out[0] | (out[1] << 8));
                if (op == want1 || op == want2) return true;
            }
            return false;
        };
        std::vector<uint8_t> f;
        uint32_t seller_id = banner_seller_id;
        const auto scan_end = std::chrono::steady_clock::now() + std::chrono::seconds(6);
        while (seller_id == 0 && std::chrono::steady_clock::now() < scan_end) {
            if (!RecvOneFrame(as, arx, f)) break;
            if (f.size() >= 7u && (f[0] | (f[1] << 8)) == nage64::kOpPersonalShopBanner) {
                std::memcpy(&seller_id, f.data() + 2, 4);
                break;
            }
        }
        bool ok_inspect = false, ok_buy_bag = false, ok_buy_titm = false, ok_end = false;
        if (seller_id != 0) {
            std::vector<uint8_t> ireq{0x84, 0x2A, 0, 0, 0, 0};
            std::memcpy(ireq.data() + 2, &seller_id, 4);
            ok_inspect = send(ireq) && wait_op(nage64::kOpPersonalShopListOk, nage64::kOpPersonalShopListRej, f) &&
                         f.size() == nage64::kPersonalShopListSize && f[0] == 0x85 && f[2] >= 1u;
            const uint8_t listed_count = ok_inspect ? f[2] : 0u;
            if (ok_inspect) {
                std::vector<uint8_t> breq{0x8A, 0x2A, 0, 0, 0, 0, 0u, nage64::kPersonalShopContainerBag, 1u};
                std::memcpy(breq.data() + 2, &seller_id, 4);
                std::vector<uint8_t> bf;
                ok_buy_bag = send(breq) && wait_op(nage64::kOpPersonalShopBuyOk, nage64::kOpPersonalShopBuyRej, bf) &&
                             bf.size() == 68u && bf[0] == 0x8B;
                if (ok_buy_bag && listed_count >= 2u) {
                    std::vector<uint8_t> treq{0x8A, 0x2A, 0, 0, 0, 0, 1u, nage64::kPersonalShopContainerTItm, 1u};
                    std::memcpy(treq.data() + 2, &seller_id, 4);
                    ok_buy_titm = send(treq) && wait_op(nage64::kOpPersonalShopBuyOk, nage64::kOpPersonalShopBuyRej, bf) &&
                                  bf.size() == 68u && bf[0] == 0x8B;
                    ok_end = ok_buy_titm && wait_op(nage64::kOpPersonalShopEndArea, 0xFFFFu, bf) && bf.size() == 6u;
                } else if (ok_buy_bag) {
                    ok_buy_titm = true;
                    std::vector<uint8_t> ureq{0x87, 0x2A, 0, 0, 0, 0};
                    std::memcpy(ureq.data() + 2, &seller_id, 4);
                    ok_end = send(ureq) && wait_op(nage64::kOpPersonalShopUnviewOk, nage64::kOpPersonalShopUnviewRej, bf) &&
                             bf.size() == 2u;
                }
            }
        }
        const bool ppass = ok_inspect && ok_buy_bag && ok_buy_titm && ok_end;
        std::printf("[LEGACY-PROBE-PSHOP] %s inspect=%d buy_bag=%d buy_titm=%d end=%d\n",
                    ppass ? "PASS" : "FAIL", ok_inspect, ok_buy_bag, ok_buy_titm, ok_end);
        std::fflush(stdout);
        got_rep = got_rep && ppass;
    }
    if (g_probe_personal_shop_seller) {
        const auto send = [&](const std::vector<uint8_t>& plain) {
            std::vector<uint8_t> penv;
            return acli.SealEnvelope(plain, penv) && SendFrame(as, penv);
        };
        const auto wait_op = [&](uint16_t want1, uint16_t want2, std::vector<uint8_t>& out) {
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            while (std::chrono::steady_clock::now() < end) {
                if (!RecvOneFrame(as, arx, out)) return false;
                if (out.size() < 2) continue;
                const auto op = static_cast<uint16_t>(out[0] | (out[1] << 8));
                if (op == want1 || op == want2) return true;
            }
            return false;
        };
        std::vector<uint8_t> f;
        const bool ok_su_open = send({0x8E, 0x2A}) && wait_op(nage64::kOpPersonalShopSetupOpenOk, nage64::kOpPersonalShopSetupOpenRej, f) && f[0] == 0x8F;
        const bool ok_su_end = ok_su_open && send({0x91, 0x2A}) && wait_op(nage64::kOpPersonalShopSetupEndOk, nage64::kOpPersonalShopSetupEndRej, f) && f[0] == 0x92;

        const bool has_titm = (ew_c32[0x71F] | ew_c32[0x720]) != 0;
        std::vector<uint8_t> oreq(104, 0);
        oreq[0] = 0x7D; oreq[1] = 0x2A;
        const std::string title = "Shop64Test";
        oreq[2] = static_cast<uint8_t>(title.size());
        std::memcpy(oreq.data() + 3, title.data(), title.size());
        oreq[43] = has_titm ? 2u : 1u;
        oreq[44] = nage64::kPersonalShopContainerBag; oreq[45] = 0u;
        const uint32_t p0 = 5000u;
        std::memcpy(oreq.data() + 46, &p0, 4);
        if (has_titm) {
            oreq[50] = nage64::kPersonalShopContainerTItm; oreq[51] = 0u;
            const uint32_t p1 = 7000u;
            std::memcpy(oreq.data() + 52, &p1, 4);
        }
        const bool ok_open = ok_su_end && send(oreq) && wait_op(nage64::kOpPersonalShopOpenOk, nage64::kOpPersonalShopOpenRej, f) && f[0] == 0x7E;
        const bool ok_lock = ok_open && send({0x27, 0x27, 0u}) && wait_op(0x2731u, 0x273Bu, f) && f[0] == 0x31;
        std::printf("[LEGACY-PROBE-PSHOP-SELLER] %s setup=%d open=%d lock=%d has_titm=%d\n",
                    (ok_su_open && ok_su_end && ok_open && ok_lock) ? "PASS" : "FAIL",
                    (ok_su_open && ok_su_end) ? 1 : 0, ok_open ? 1 : 0, ok_lock ? 1 : 0, has_titm ? 1 : 0);
        std::fflush(stdout);
        got_rep = got_rep && ok_su_open && ok_su_end && ok_open && ok_lock;
    }
    if (g_probe_hold_sec > 0) {
        std::printf("[LEGACY-PROBE-HOLD] staying connected\n");
        std::fflush(stdout);
        const auto stop = std::chrono::steady_clock::now() + std::chrono::seconds(g_probe_hold_sec);
        std::vector<uint8_t> f;
        bool open = true;
        std::map<uint32_t, std::string> others; // players in sight
        while (open && std::chrono::steady_clock::now() < stop) {
            open = RecvOneFrame(as, arx, f);
            if (!open || f.size() < 2) continue;
            const auto op = static_cast<uint16_t>(f[0] | (f[1] << 8));
            uint32_t id = 0;
            if (op == nage64::kOpEntityAppear && f.size() == nage64::kEntityAppearSize && (f[13] & 0xF0) == 0) {
                std::memcpy(&id, f.data() + 4, 4);
                others[id].assign(reinterpret_cast<const char*>(f.data() + 0x43), std::min<size_t>(f[0x42], 16));
                std::printf("[LEGACY-PROBE-SEEN] appears %s\n", others[id].c_str());
            } else if (op == nage64::kOpEntityRemove && f.size() >= 6) {
                std::memcpy(&id, f.data() + 2, 4);
                if (others.contains(id)) std::printf("[LEGACY-PROBE-SEEN] leaves %s\n", others[id].c_str());
                others.erase(id);
            } else if (op == nage64::kOpLocalChat && f.size() >= 7 && 7u + f[6] <= f.size()) {
                std::printf("[LEGACY-PROBE-CHAT] local %.*s\n", static_cast<int>(f[6]), reinterpret_cast<const char*>(f.data() + 7));
            } else if (op == nage64::kOpWhisper && f.size() >= 24 && 24u + f[7] <= f.size()) {
                std::printf("[LEGACY-PROBE-CHAT] whisper %.*s: %.*s\n",
                            static_cast<int>(std::min<uint8_t>(f[6], 16u)), reinterpret_cast<const char*>(f.data() + 8),
                            static_cast<int>(f[7]), reinterpret_cast<const char*>(f.data() + 24));
            } else if (op == nage64::kOpPartyInquire && f.size() >= 6) {
                uint32_t inv_id = 0;
                std::memcpy(&inv_id, f.data() + 2, 4);
                std::vector<uint8_t> acc{0xA8, 0x27, f[2], f[3], f[4], f[5]};
                std::vector<uint8_t> acc_env;
                if (acli.SealEnvelope(acc, acc_env) && SendFrame(as, acc_env)) {
                    std::printf("[LEGACY-PROBE-PARTY] accepted %u\n", inv_id);
                }
            } else if (op == nage64::kOpPartyCreated && f.size() == 31u) {
                std::printf("[LEGACY-PROBE-PARTY] joined\n");
            } else if (op == nage64::kOpPartyChat && f.size() >= 7 && 7u + f[6] <= f.size()) {
                std::printf("[LEGACY-PROBE-PARTY] chat %.*s\n", static_cast<int>(f[6]), reinterpret_cast<const char*>(f.data() + 7));
            } else if (op == nage64::kOpPartyLeft && f.size() == 6u) {
                std::printf("[LEGACY-PROBE-PARTY] left\n");
            } else if (g_probe_trade_auto && op == nage64::kOpTradePeerItem && f.size() == 64u) {
                std::vector<uint8_t> ack{0x87, 0x27, 0}, tenv;
                if (acli.SealEnvelope(ack, tenv) && SendFrame(as, tenv)) {
                    std::printf("[LEGACY-PROBE-TRADE] peer_item acked\n");
                }
            } else if (g_probe_trade_auto && op == nage64::kOpTradePeerMoney && f.size() == 6u) {
                std::vector<uint8_t> ok{0x79, 0x27}, tenv;
                if (acli.SealEnvelope(ok, tenv) && SendFrame(as, tenv)) {
                    std::printf("[LEGACY-PROBE-TRADE] check_on sent\n");
                }
            } else if (g_probe_trade_auto && op == nage64::kOpTradeComplete && f.size() == 2u) {
                std::printf("[LEGACY-PROBE-TRADE] completed\n");
            } else if (g_probe_personal_shop_seller && op == nage64::kOpPersonalShopSoldNotify && f.size() == 15u) {
                std::printf("[LEGACY-PROBE-PSHOP-SELLER] sold slot=%u\n", f[10]);
            } else if (g_probe_personal_shop_seller && op == nage64::kOpPersonalShopCloseOk && f.size() == 2u) {
                std::printf("[LEGACY-PROBE-PSHOP-SELLER] auto_closed\n");
            } else if (g_probe_personal_shop_seller && op == nage64::kOpPersonalShopEndArea && f.size() == 6u) {
                std::printf("[LEGACY-PROBE-PSHOP-SELLER] end_area\n");
            }
            std::fflush(stdout);
        }
        std::printf("[LEGACY-PROBE-HOLD] %s\n", open ? "still connected" : "connection closed");
    }
    ::closesocket(as);
    std::printf("[LEGACY-PROBE-FULL] %s login_var=0x%02X agent_var=0x%02X prop_id=%u char_id=%u name=%s lv=%u map=%u c32_bytes=%zu agent=%s:%u map_reply_bytes=%zu npcs=%d monsters=%d players=%d moves=%d\n",
                got_rep ? "PASS" : "FAIL",
                cli.variant(), acli.variant(), prop_id, char_id, ew_name.c_str(),
                ew_lv, ew_map, ew_c32.size(), agent_ip.c_str(), agent_port, mrep.size(), npcs, monsters, players, moves);
    return got_rep ? 0 : 15;
}

} // namespace

int main(int argc, char* argv[]) {
    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;

    LoginConfig cfg{};
    bool selftest = false;
    bool probe_legacy = false;
    std::string probe_host = "127.0.0.1";
    uint16_t probe_port = 16300;
    uint16_t probe_agent_port = 0;
    std::string probe_user, probe_pass;
    int run_sec = 0;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--selftest") selftest = true;
        else if (arg == "--learn" && i + 1 < argc) g_probe_learn = std::atoi(argv[++i]);
        else if (arg == "--act" && i + 1 < argc) g_probe_act = std::atoi(argv[++i]);
        else if (arg == "--self-act" && i + 1 < argc) g_probe_self = std::atoi(argv[++i]);
        else if (arg == "--combat") g_probe_combat = true; // with --probe-full
        else if (arg == "--shop") g_probe_shop = true;     // with --probe-full
        else if (arg == "--kills" && i + 1 < argc) g_probe_kills = std::stoi(argv[++i]);
        else if (arg == "--die") g_probe_die = true;
        else if (arg == "--tour" && i + 1 < argc) g_probe_tour = argv[++i]; // with --probe-full
        else if (arg == "--ride-to" && i + 1 < argc) g_probe_ride_to = static_cast<uint8_t>(std::stoul(argv[++i]));
        else if (arg == "--chat" && i + 1 < argc) g_probe_chat_to = argv[++i];
        else if (arg == "--party") g_probe_party = true;
        else if (arg == "--warehouse") g_probe_warehouse = true;
        else if (arg == "--trade") g_probe_trade = true;
        else if (arg == "--trade-auto") g_probe_trade_auto = true;
        else if (arg == "--upgrade") g_probe_upgrade = true;
        else if (arg == "--union" && i + 1 < argc) g_probe_union = argv[++i];
        else if (arg == "--gm-test") g_probe_gm = true;
        else if (arg == "--bitem-titem") g_probe_bitem_titem = true;
        else if (arg == "--personal-shop") g_probe_personal_shop = true;
        else if (arg == "--personal-shop-seller") g_probe_personal_shop_seller = true;
        else if (arg == "--soak-test") cfg.soak_test = true;
        else if (arg == "--state") g_probe_state = true;
        else if (arg == "--keep") g_probe_keep = true;
        else if (arg == "--delete") g_probe_delete = true;
        else if (arg == "--create" && i + 1 < argc) g_probe_create = std::string(argv[++i]).substr(0, 16);
        else if (arg == "--slot" && i + 1 < argc) g_probe_slot = static_cast<uint8_t>(std::stoul(argv[++i]));
        else if (arg == "--hold" && i + 1 < argc) g_probe_hold_sec = std::stoi(argv[++i]);
        else if (arg == "--walk" && i + 2 < argc) {
            g_probe_walk[0] = std::stof(argv[++i]);
            g_probe_walk[1] = std::stof(argv[++i]);
        }
        else if (arg == "--probe-legacy" && i + 4 < argc) {
            probe_legacy = true;
            probe_host = argv[++i];
            probe_port = static_cast<uint16_t>(std::stoul(argv[++i]));
            probe_user = argv[++i];
            probe_pass = argv[++i];
        }
        else if (arg == "--probe-full" && i + 5 < argc) {
            probe_legacy = true;
            probe_host = argv[++i];
            probe_port = static_cast<uint16_t>(std::stoul(argv[++i]));
            probe_agent_port = static_cast<uint16_t>(std::stoul(argv[++i]));
            probe_user = argv[++i];
            probe_pass = argv[++i];
        }
        else if (arg == "--host" && i + 1 < argc) cfg.host = argv[++i];
        else if (arg == "--port" && i + 1 < argc) cfg.port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--legacy-port" && i + 1 < argc) cfg.legacy_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--agent-host" && i + 1 < argc) cfg.agent_host = argv[++i];
        else if (arg == "--agent-port" && i + 1 < argc) cfg.agent_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--hub-agent-port" && i + 1 < argc) cfg.hub_agent_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--connstr" && i + 1 < argc) cfg.odbc_conn = argv[++i];
        else if (arg == "--game-connstr" && i + 1 < argc) cfg.game_odbc_conn = argv[++i];
        else if (arg == "--duration-sec" && i + 1 < argc) run_sec = std::stoi(argv[++i]);
    }

    if (selftest) {
        const int rc = RunSelfTest();
        ::WSACleanup();
        return rc;
    }
    if (probe_legacy) {
        const int rc = RunLegacyProbe(probe_host, probe_port, probe_user, probe_pass, probe_agent_port);
        SecureZeroMemory(probe_pass.data(), probe_pass.size());
        ::WSACleanup();
        return rc;
    }

    if (cfg.soak_test && !IsLoopbackHost(cfg.host)) {
        std::fprintf(stderr, "[login-64] FAIL --soak-test is only permitted on loopback hosts\n");
        ::WSACleanup();
        return 5;
    }

    if (!cfg.game_odbc_conn.empty()) { // never fall back to made-up characters when a database was asked for
        g_store = std::make_unique<nage64::GameStore>(cfg.game_odbc_conn);
        std::string error;
        if (!g_store->Prepare(error)) {
            std::fprintf(stderr, "[login-64] FAIL database: %s\n", error.c_str());
            ::WSACleanup();
            return 4;
        }
    }

    SOCKET ls = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int yes = 1;
    ::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(cfg.port);
    if (::inet_pton(AF_INET, cfg.host.c_str(), &addr.sin_addr) != 1 ||
        ::bind(ls, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(ls, 64) != 0) {
        std::fprintf(stderr, "[login-64] FAIL bind %s:%u\n", cfg.host.c_str(), cfg.port);
        ::closesocket(ls);
        ::WSACleanup();
        return 2;
    }

    SOCKET ls_legacy = INVALID_SOCKET;
    if (cfg.legacy_port != 0) {
        ls_legacy = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        ::setsockopt(ls_legacy, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
        sockaddr_in laddr{};
        laddr.sin_family = AF_INET;
        laddr.sin_port = htons(cfg.legacy_port);
        if (::inet_pton(AF_INET, cfg.host.c_str(), &laddr.sin_addr) != 1 ||
            ::bind(ls_legacy, reinterpret_cast<sockaddr*>(&laddr), sizeof(laddr)) != 0 ||
            ::listen(ls_legacy, 64) != 0) {
            std::fprintf(stderr, "[login-64] FAIL bind legacy %s:%u\n", cfg.host.c_str(), cfg.legacy_port);
            ::closesocket(ls_legacy);
            ::closesocket(ls);
            ::WSACleanup();
            return 3;
        }
    }

    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);
    std::printf("[login-64] READY listen=%s:%u legacy=%u agent=%s:%u sql=%s game_sql=%s\n",
                cfg.host.c_str(), cfg.port, cfg.legacy_port,
                cfg.agent_host.c_str(), cfg.agent_port,
                cfg.odbc_conn.empty() ? "offline_test" : "odbc_nagemember",
                g_store ? "nage_test" : "synthetic");
    std::fflush(stdout);

    const auto start = std::chrono::steady_clock::now();
    while (!g_stop.load()) {
        fd_set fds{};
        FD_ZERO(&fds);
        FD_SET(ls, &fds);
        if (ls_legacy != INVALID_SOCKET) FD_SET(ls_legacy, &fds);
        timeval tv{0, 200000};
        if (::select(0, &fds, nullptr, nullptr, &tv) > 0) {
            if (FD_ISSET(ls, &fds)) {
                SOCKET c = ::accept(ls, nullptr, nullptr);
                if (c != INVALID_SOCKET) {
                    std::thread([c, cfg]() { HandleClient(c, cfg); }).detach();
                }
            }
            if (ls_legacy != INVALID_SOCKET && FD_ISSET(ls_legacy, &fds)) {
                SOCKET c = ::accept(ls_legacy, nullptr, nullptr);
                if (c != INVALID_SOCKET) {
                    std::thread([c, cfg]() { HandleLegacyClient(c, cfg); }).detach();
                }
            }
        }
        if (run_sec > 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count();
            if (elapsed >= run_sec) break;
        }
    }
    g_stop.store(true);
    if (ls_legacy != INVALID_SOCKET) ::closesocket(ls_legacy);
    ::closesocket(ls);
    std::printf("[login-64] SUMMARY auth_ok=%llu auth_fail=%llu legacy_ok=%llu legacy_sel=%llu\n",
                static_cast<unsigned long long>(g_auth_ok.load()),
                static_cast<unsigned long long>(g_auth_fail.load()),
                static_cast<unsigned long long>(g_legacy_ok.load()),
                static_cast<unsigned long long>(g_legacy_sel.load()));
    ::WSACleanup();
    return 0;
}
