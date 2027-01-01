#include "nage64/packet_framing.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <sql.h>
#include <sqlext.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

constexpr uint16_t kOpAuthRequest = 0xFE10u;
constexpr uint16_t kOpAuthReply   = 0xFE11u;

std::atomic<bool> g_stop{false};
std::atomic<uint64_t> g_auth_ok{0};
std::atomic<uint64_t> g_auth_fail{0};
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
    std::string agent_host = "127.0.0.1";
    uint16_t agent_port = 17200;
    std::string odbc_conn; // Empty = offline test-account mode
    bool allow_test_accounts = true;
};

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
        res.prop_id = 400016;
        res.session_token = NextSessionToken();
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

int RunSelfTest() {
    LoginConfig cfg{};
    const auto ok = VerifyCredentials(cfg, "test64", "test64");
    const auto bad = VerifyCredentials(cfg, "test64", "wrong");
    const bool pass = ok.ok && ok.prop_id == 400016 && ok.session_token != 0 && !bad.ok;
    std::printf("[LOGIN-SERVER SELFTEST] %s (offline_auth=%d reject_bad=%d)\n",
                pass ? "PASS" : "FAIL", ok.ok ? 1 : 0, (!bad.ok) ? 1 : 0);
    return pass ? 0 : 1;
}

} // namespace

int main(int argc, char* argv[]) {
    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;

    LoginConfig cfg{};
    bool selftest = false;
    int run_sec = 0;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--selftest") selftest = true;
        else if (arg == "--host" && i + 1 < argc) cfg.host = argv[++i];
        else if (arg == "--port" && i + 1 < argc) cfg.port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--agent-host" && i + 1 < argc) cfg.agent_host = argv[++i];
        else if (arg == "--agent-port" && i + 1 < argc) cfg.agent_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--connstr" && i + 1 < argc) cfg.odbc_conn = argv[++i];
        else if (arg == "--duration-sec" && i + 1 < argc) run_sec = std::stoi(argv[++i]);
    }

    if (selftest) {
        const int rc = RunSelfTest();
        ::WSACleanup();
        return rc;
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

    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);
    std::printf("[login-64] READY listen=%s:%u agent=%s:%u sql=%s\n",
                cfg.host.c_str(), cfg.port, cfg.agent_host.c_str(), cfg.agent_port,
                cfg.odbc_conn.empty() ? "offline_test" : "odbc_nagemember");
    std::fflush(stdout);

    const auto start = std::chrono::steady_clock::now();
    while (!g_stop.load()) {
        fd_set fds{};
        FD_ZERO(&fds);
        FD_SET(ls, &fds);
        timeval tv{0, 200000};
        if (::select(0, &fds, nullptr, nullptr, &tv) > 0) {
            SOCKET c = ::accept(ls, nullptr, nullptr);
            if (c != INVALID_SOCKET) {
                std::thread([c, cfg]() { HandleClient(c, cfg); }).detach();
            }
        }
        if (run_sec > 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count();
            if (elapsed >= run_sec) break;
        }
    }
    g_stop.store(true);
    ::closesocket(ls);
    std::printf("[login-64] SUMMARY auth_ok=%llu auth_fail=%llu\n",
                static_cast<unsigned long long>(g_auth_ok.load()),
                static_cast<unsigned long long>(g_auth_fail.load()));
    ::WSACleanup();
    return 0;
}
