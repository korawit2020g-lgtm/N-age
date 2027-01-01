#include "nage64/config.hpp"
#include "nage64/database_odbc.hpp"
#include "nage64/game_data.hpp"
#include "nage64/legacy_char_codec.hpp"
#include "nage64/logger.hpp"
#include "nage64/map_server_app.hpp"
#include "nage64/opcodes_generated.hpp"
#include "nage64/packet_framing.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

std::atomic<bool> g_shutdown{false};

void OnSignal(int) {
    g_shutdown.store(true);
}

int DumpOpcodes() {
    std::unordered_map<uint8_t, size_t> groups;
    for (const auto& entry : nage64::registry::kLegacyOpcodes) {
        groups[static_cast<uint8_t>(entry.opcode >> 8)]++;
    }
    std::printf("N-Age 9.0 map_server.exe verified opcode count: %zu\n", nage64::registry::kLegacyOpcodeCount);
    for (uint16_t g = 0; g <= 0xFF; ++g) {
        if (const auto it = groups.find(static_cast<uint8_t>(g)); it != groups.end()) {
            std::printf("  group 0x%02X: %zu opcodes\n", g, it->second);
        }
    }
    if (const auto* c12 = nage64::registry::FindLegacyOpcode(0x0C12)) {
        std::printf("Sample: 0x%04X -> legacy VA 0x%08X (%s)\n", c12->opcode, c12->legacy_handler_va, c12->name);
    }
    return 0;
}

int RunTickBench() {
    nage64::MapServerConfig cfg;
    cfg.log_to_console = false;
    cfg.log_file.clear();
    nage64::MapServerApp app(cfg);

    for (uint32_t i = 1; i <= 200; ++i) {
        nage64::PlayerEntity p;
        p.char_id = i;
        p.session_id = i;
        p.level = 200;
        p.pos = {static_cast<float>((i % 20) * 16), 0.0f, static_cast<float>((i / 20) * 16)};
        app.world().AddOrMovePlayer(std::move(p));
    }
    nage64::NpcTemplate boss{};
    boss.prop_id = 39502;
    boss.e_name = "HellBerman II";
    boss.hp = 25'000'000;
    boss.level = 300;
    boss.self_regen = false;
    app.bosses().SpawnBoss(boss, {100.0f, 0.0f, 100.0f});

    for (uint32_t i = 1; i <= 100; ++i) {
        nage64::ItemInstance it{};
        it.item_id = 22501;
        it.count = 1;
        app.drops().Spawn(it, i, 0, static_cast<uint16_t>(i), static_cast<uint16_t>(i), 60'000);
    }

    const auto t0 = std::chrono::steady_clock::now();
    constexpr int kTicks = 1000;
    for (int i = 0; i < kTicks; ++i) {
        app.StepSimulation(50);
    }
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("[BENCH] %d ticks (200 players, 1 boss, 100 drops) in %.2f ms (%.3f us/tick)\n",
                kTicks, static_cast<double>(us) / 1000.0, static_cast<double>(us) / kTicks);
    return 0;
}

int RunSoakBench() {
    nage64::MapServerConfig cfg{};
    cfg.log_to_console = false;
    cfg.log_file.clear();
    cfg.max_packets_per_sec = 0; // Measure raw IOCP throughput in soak bench
    nage64::MapServerApp app(cfg);
    if (!app.Start(true)) {
        std::fprintf(stderr, "[SOAK] FAIL could not start server\n");
        return 1;
    }

    constexpr int kClients = 16;
    constexpr int kPktsPerClient = 200;
    std::atomic<int> ok_pkts{0};
    std::atomic<int> fail_pkts{0};
    const auto t0 = std::chrono::steady_clock::now();

    std::vector<std::thread> threads;
    threads.reserve(kClients);
    for (int i = 0; i < kClients; ++i) {
        threads.emplace_back([&, i]() {
            SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(app.bound_port());
            ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
            if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
                fail_pkts.fetch_add(kPktsPerClient);
                ::closesocket(s);
                return;
            }
            DWORD tv = 2000;
            ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
            const uint32_t cid = static_cast<uint32_t>(80000 + i);
            nage64::PacketWriter login;
            login.WriteU16(0x0BD1); login.WriteU32(cid); login.WriteU16(100);
            std::vector<uint8_t> frame;
            login.BuildFrame(frame);
            ::send(s, reinterpret_cast<const char*>(frame.data()), static_cast<int>(frame.size()), 0);
            uint8_t buf[64]{};
            ::recv(s, reinterpret_cast<char*>(buf), sizeof(buf), 0);

            for (int p = 0; p < kPktsPerClient; ++p) {
                nage64::PacketWriter ping;
                ping.WriteU16(0xFF01); ping.WriteU32(cid); ping.WriteU32(static_cast<uint32_t>(p));
                ping.BuildFrame(frame);
                if (::send(s, reinterpret_cast<const char*>(frame.data()), static_cast<int>(frame.size()), 0) != static_cast<int>(frame.size())) {
                    fail_pkts.fetch_add(1);
                    continue;
                }
                int got = 0;
                while (got < static_cast<int>(frame.size())) {
                    int n = ::recv(s, reinterpret_cast<char*>(buf + got), static_cast<int>(frame.size()) - got, 0);
                    if (n <= 0) break;
                    got += n;
                }
                if (got == static_cast<int>(frame.size())) ok_pkts.fetch_add(1);
                else fail_pkts.fetch_add(1);
            }
            ::closesocket(s);
        });
    }
    for (auto& t : threads) t.join();
    for (int i = 0; i < 1000; ++i) app.StepSimulation(50);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    app.Stop();

    const bool pass = (fail_pkts.load() == 0 && ok_pkts.load() == kClients * kPktsPerClient);
    std::printf("[SOAK] %s clients=%d pkts=%d/%d fail=%d sim_ticks=1000 elapsed_ms=%lld\n",
                pass ? "PASS" : "FAIL", kClients, ok_pkts.load(), kClients * kPktsPerClient,
                fail_pkts.load(), static_cast<long long>(ms));
    return pass ? 0 : 2;
}

int RunVerifyWriteTest(uint32_t char_id, const std::string& conn) {
    // HARD SAFETY GUARD: refuse to run writes against any database other than NAGE_TEST!
    std::string lower = conn;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower.find("database=nage_test") == std::string::npos) {
        std::fprintf(stderr, "[VERIFY-WRITE] REFUSED: connection string MUST target DATABASE=NAGE_TEST\n");
        return 10;
    }

    nage64::Logger log;
    log.Init("", true, nage64::LogLevel::kInfo);
    nage64::DatabaseOdbc db(log);
    db.set_allow_writes(true);
    db.Start(conn, 1);

    std::string err;
    nage64::CharacterRecord orig{};
    if (!db.LoadCharacter(char_id, orig, err)) {
        std::fprintf(stderr, "[VERIFY-WRITE] FAIL load orig: %s\n", err.c_str());
        db.Stop();
        return 3;
    }

    // 1. Modify scalar, save, reload, verify, then restore original value
    nage64::CharacterRecord mod = orig;
    mod.cr_pnt = orig.cr_pnt + 7;
    if (!db.SaveCharacterScalars(mod, err) || !db.SaveCharacterBlobs(mod, err)) {
        std::fprintf(stderr, "[VERIFY-WRITE] FAIL save mod: %s\n", err.c_str());
        db.Stop();
        return 4;
    }
    nage64::CharacterRecord check{};
    if (!db.LoadCharacter(char_id, check, err)) {
        std::fprintf(stderr, "[VERIFY-WRITE] FAIL reload mod: %s\n", err.c_str());
        db.Stop();
        return 5;
    }
    const bool scalar_ok = (check.cr_pnt == orig.cr_pnt + 7);
    const bool blob_ok = (std::memcmp(check.blobs.iitem.data(), orig.blobs.iitem.data(), orig.blobs.iitem.size()) == 0) &&
                         (std::memcmp(check.blobs.eitem.data(), orig.blobs.eitem.data(), orig.blobs.eitem.size()) == 0) &&
                         (std::memcmp(check.blobs.titem.data(), orig.blobs.titem.data(), orig.blobs.titem.size()) == 0) &&
                         (std::memcmp(check.blobs.hitem.data(), orig.blobs.hitem.data(), orig.blobs.hitem.size()) == 0);
    // Restore original scalar row immediately
    (void)db.SaveCharacterScalars(orig, err);

    // 2. Sidecar dbo.Nage64CharExt CharSnapshotV1 (64-bit economy + +10 item + CRC32) round-trip
    if (!db.EnsureCharExtTable(err)) {
        std::fprintf(stderr, "[VERIFY-WRITE] FAIL EnsureCharExtTable: %s\n", err.c_str());
        db.Stop();
        return 6;
    }
    nage64::CharSnapshotV1 snap{};
    snap.char_id = char_id;
    snap.timestamp_ms = 1798776000000ULL;
    snap.level = orig.level;
    snap.money = 9'999'999'999ULL; // exceeds int32!
    snap.bank_money = 12'345'678'901ULL;
    snap.bag.push_back({5000000001ULL, 22501, 100, 10, 500, 500, 0xCAFEBABEu});
    snap.buffs[0] = {char_id, 12, 7, 31, 5, 1.5f, 120000, 0};
    if (!db.SaveCharExtSnapshot(snap, err)) {
        std::fprintf(stderr, "[VERIFY-WRITE] FAIL SaveCharExtSnapshot: %s\n", err.c_str());
        db.Stop();
        return 7;
    }
    nage64::CharSnapshotV1 reloaded{};
    if (!db.LoadCharExtSnapshot(char_id, reloaded, err)) {
        std::fprintf(stderr, "[VERIFY-WRITE] FAIL LoadCharExtSnapshot: %s\n", err.c_str());
        db.Stop();
        return 8;
    }
    const bool ext_ok = (reloaded.money == 9'999'999'999ULL &&
                         reloaded.bank_money == 12'345'678'901ULL &&
                         reloaded.bag.size() == 1 && reloaded.bag[0].upgrade_level == 10 &&
                         reloaded.buffs[0].remain_ms == 120000);
    db.Stop();

    const bool pass = scalar_ok && blob_ok && ext_ok;
    std::printf("[VERIFY-WRITE] %s char_id=%u scalar_ok=%d blob_4356B_exact=%d ext_64bit_plus10_ok=%d\n",
                pass ? "PASS" : "FAIL", char_id, scalar_ok ? 1 : 0, blob_ok ? 1 : 0, ext_ok ? 1 : 0);
    return pass ? 0 : 9;
}

int RunZoneSmoke(uint32_t char_id, const std::string& conn) {
    // HARD SAFETY GUARD: refuse to run against any database other than NAGE_TEST!
    std::string lower = conn;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower.find("database=nage_test") == std::string::npos) {
        std::fprintf(stderr, "[ZONE-SMOKE] REFUSED: connection string MUST target DATABASE=NAGE_TEST\n");
        return 10;
    }

    nage64::Logger log;
    log.Init("", false, nage64::LogLevel::kWarn);
    nage64::DatabaseOdbc db(log);
    db.set_allow_writes(true);
    db.Start(conn, 1);

    std::string err;
    nage64::CharacterRecord rec{};
    if (!db.LoadCharacter(char_id, rec, err) || !db.EnsureCharExtTable(err)) {
        std::fprintf(stderr, "[ZONE-SMOKE] FAIL load/ddl: %s\n", err.c_str());
        db.Stop();
        return 2;
    }

    nage64::MapServerConfig cfg{};
    cfg.log_to_console = false;
    cfg.log_file.clear();
    cfg.max_upgrade_level = 10;
    nage64::MapServerApp app(cfg);
    if (!app.Start(true)) {
        db.Stop();
        return 3;
    }

    // Load real SQL catalog from NAGE_TEST into MapServerApp
    if (!db.LoadCatalog(app.data(), err)) {
        std::fprintf(stderr, "[ZONE-SMOKE] FAIL LoadCatalog: %s\n", err.c_str());
        app.Stop();
        db.Stop();
        return 4;
    }

    // 1. Decode real CharInfo legacy blobs into live server containers
    nage64::LegacyDecodeStats ds{};
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        ds = nage64::DecodeCharacterBlobsToRuntime(
            rec.blobs,
            app.services().GetOrCreateBag(char_id),
            app.services().GetOrCreateStorage(char_id),
            app.services().GetOrCreateEquip(char_id),
            app.services().hand_items[char_id],
            app.services().player_buffs[char_id]);
        app.services().money_balances[char_id] = 5'000'000'000ULL;
        app.services().GetOrCreateBag(char_id).Place(25, {9990000001ULL, 40100, 1, 9});
    }
    app.data().SetUpgradeProbs({{9, 100, 0, 100, 101, 101, 102, 102, 1000}});
    app.data().SetDropRows({{55, 22501, 10000000, 0, 0, 0}});
    nage64::NpcTemplate boss_tpl{};
    boss_tpl.prop_id = 39502; boss_tpl.hp = 100; boss_tpl.dp = 0; boss_tpl.exp = 2500; boss_tpl.drop_group_id = 55;
    const uint32_t boss_id = app.bosses().SpawnBoss(boss_tpl, {100.0f, 0.0f, 100.0f});

    // 2. Drive real TCP IOCP lifecycle: Login -> Move -> Kill Boss -> Buff -> Upgrade +9->+10 -> Logout
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(app.bound_port());
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::closesocket(s); app.Stop(); db.Stop(); return 5;
    }
    DWORD tv = 2000;
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    auto send_pw = [&](const nage64::PacketWriter& pw) {
        std::vector<uint8_t> f; pw.BuildFrame(f);
        return ::send(s, reinterpret_cast<const char*>(f.data()), static_cast<int>(f.size()), 0) == static_cast<int>(f.size());
    };
    auto recv_op = [&](uint16_t want, std::vector<uint8_t>& out) {
        for (int tries = 0; tries < 20; ++tries) {
            uint8_t hdr[2]{}; int g = 0;
            while (g < 2) { int n = ::recv(s, reinterpret_cast<char*>(hdr + g), 2 - g, 0); if (n <= 0) return false; g += n; }
            const uint16_t len = static_cast<uint16_t>(hdr[0]) | (static_cast<uint16_t>(hdr[1]) << 8);
            out.assign(len, 0); g = 0;
            while (g < len) { int n = ::recv(s, reinterpret_cast<char*>(out.data() + g), len - g, 0); if (n <= 0) return false; g += n; }
            if (out.size() >= 2 && (static_cast<uint16_t>(out[0]) | (static_cast<uint16_t>(out[1]) << 8)) == want) return true;
        }
        return false;
    };

    std::vector<uint8_t> rep;
    nage64::PacketWriter login; login.WriteU16(0x0BD1); login.WriteU32(char_id); login.WriteU16(rec.level);
    login.WriteFloat(100.0f); login.WriteFloat(0.0f); login.WriteFloat(100.0f);
    nage64::PacketWriter mv; mv.WriteU16(0xFE01); mv.WriteU32(char_id); mv.WriteFloat(104.0f); mv.WriteFloat(0.0f); mv.WriteFloat(104.0f);
    nage64::PacketWriter atk; atk.WriteU16(0xFE02); atk.WriteU32(char_id); atk.WriteU32(boss_id); atk.WriteI32(500); atk.WriteFloat(1.0f); atk.WriteU32(0);
    nage64::PacketWriter bf; bf.WriteU16(0xFE03); bf.WriteU32(char_id); bf.WriteU32(char_id); bf.WriteU8(12); bf.WriteU8(7); bf.WriteU8(31); bf.WriteU8(5); bf.WriteFloat(1.5f); bf.WriteI32(5000);
    nage64::PacketWriter upg; upg.WriteU16(0xFE04); upg.WriteU32(char_id); upg.WriteU8(25); upg.WriteU32(42);

    const bool s_login = send_pw(login) && recv_op(0x0BD1, rep);
    const bool s_mv    = s_login && send_pw(mv) && recv_op(0xFE01, rep);
    const bool s_atk   = s_mv && send_pw(atk) && recv_op(0xFE02, rep) && rep.size() == 26 && rep[12] == 1;
    const bool s_bf    = s_atk && send_pw(bf) && recv_op(0x2898, rep) && rep.size() == 26;
    const bool s_upg   = s_bf && send_pw(upg) && recv_op(0xFE04, rep) && rep.size() == 20 && rep[7] == 0;
    const bool flow_ok = s_login && s_mv && s_atk && s_bf && s_upg;
    if (!flow_ok) {
        std::printf("[ZONE-SMOKE] STEPS login=%d mv=%d atk=%d bf=%d upg=%d last_len=%zu last_b7=%u\n",
                    s_login ? 1 : 0, s_mv ? 1 : 0, s_atk ? 1 : 0, s_bf ? 1 : 0, s_upg ? 1 : 0,
                    rep.size(), rep.size() > 7 ? static_cast<unsigned>(rep[7]) : 0u);
    }
    ::closesocket(s);

    // 3. Snapshot live runtime state into NAGE_TEST.dbo.Nage64CharExt & reload
    nage64::CharSnapshotV1 snap{};
    snap.char_id = char_id;
    snap.level = rec.level;
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        snap.money = app.services().money_balances[char_id];
        snap.exp = rec.exp + app.services().exp_balances[char_id];
        snap.buffs = app.services().player_buffs[char_id];
        auto& bag = app.services().GetOrCreateBag(char_id);
        for (size_t i = 0; i < bag.capacity(); ++i) {
            if (const auto* it = bag.Get(i)) snap.bag.push_back(*it);
        }
    }
    const bool save_ok = db.SaveCharExtSnapshot(snap, err);
    nage64::CharSnapshotV1 reloaded{};
    const bool load_ok = save_ok && db.LoadCharExtSnapshot(char_id, reloaded, err);
    bool has_plus10 = false;
    for (const auto& it : reloaded.bag) {
        if (it.serial == 9990000001ULL && it.upgrade_level == 10) has_plus10 = true;
    }

    app.Stop();
    db.Stop();

    const bool pass = flow_ok && load_ok && has_plus10 && reloaded.exp == rec.exp + 2500;
    std::printf("[ZONE-SMOKE] %s char_id=%u lv=%u items=%zu wh=%zu eq=%zu hand=%zu buffs=%zu flow=%d save_reload=%d plus10=%d\n",
                pass ? "PASS" : "FAIL", char_id, rec.level,
                ds.inventory_items, ds.warehouse_items, ds.equip_items, ds.hand_items, ds.active_buffs,
                flow_ok ? 1 : 0, load_ok ? 1 : 0, has_plus10 ? 1 : 0);
    return pass ? 0 : 6;
}

} // namespace

int main(int argc, char* argv[]) {
    static_assert(sizeof(void*) == 8, "n-age 64bit must be compiled as x64");

    std::string config_path;
    bool self_test = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--version") {
            std::printf("nage64_map_server 0.2.0 (x64, C++20, opcodes=%zu)\n", nage64::registry::kLegacyOpcodeCount);
            return 0;
        } else if (arg == "--dump-opcodes") {
            return DumpOpcodes();
        } else if (arg == "--tick-bench") {
            return RunTickBench();
        } else if (arg == "--soak-bench") {
            return RunSoakBench();
        } else if (arg == "--verify-write-test") {
            if (i + 2 >= argc || std::string(argv[i + 1]).empty() || std::string(argv[i + 2]).empty()) {
                std::fprintf(stderr, "Usage: nage64_map_server --verify-write-test <charPropID> \"<ODBC conn targeting DATABASE=NAGE_TEST>\"\n");
                return 1;
            }
            const uint32_t cid = static_cast<uint32_t>(std::stoul(argv[++i]));
            const std::string conn = argv[++i];
            return RunVerifyWriteTest(cid, conn);
        } else if (arg == "--zone-smoke") {
            if (i + 2 >= argc || std::string(argv[i + 1]).empty() || std::string(argv[i + 2]).empty()) {
                std::fprintf(stderr, "Usage: nage64_map_server --zone-smoke <charPropID> \"<ODBC conn targeting DATABASE=NAGE_TEST>\"\n");
                return 1;
            }
            const uint32_t cid = static_cast<uint32_t>(std::stoul(argv[++i]));
            const std::string conn = argv[++i];
            return RunZoneSmoke(cid, conn);
        } else if (arg == "--self-test") {
            self_test = true;
        } else if (arg == "--check-sql") {
            if (i + 1 >= argc || std::string(argv[i + 1]).empty()) {
                std::fprintf(stderr, "Usage: nage64_map_server --check-sql \"<ODBC connection string>\"\n");
                return 1;
            }
            const std::string conn = argv[++i];
            nage64::Logger log;
            log.Init("", true, nage64::LogLevel::kInfo);
            nage64::DatabaseOdbc db(log);
            db.Start(conn, 1);
            nage64::GameDataStore store;
            std::string err;
            const bool ok = db.LoadCatalog(store, err);
            db.Stop();
            if (!ok) {
                std::fprintf(stderr, "[CHECK-SQL] FAIL: %s\n", err.c_str());
                return 3;
            }
            std::printf("[CHECK-SQL] PASS items=%zu npcs=%zu drop_groups=%zu upgrades=%zu portals=%zu\n",
                        store.item_count(), store.npc_count(), store.drop_group_count(),
                        store.upgrade_row_count(), store.portal_count());
            return 0;
        } else if (arg == "--check-char") {
            if (i + 2 >= argc || std::string(argv[i + 1]).empty() || std::string(argv[i + 2]).empty()) {
                std::fprintf(stderr, "Usage: nage64_map_server --check-char <charPropID> \"<ODBC connection string>\"\n");
                return 1;
            }
            uint32_t char_id = 0;
            try {
                char_id = static_cast<uint32_t>(std::stoul(argv[++i]));
            } catch (...) {
                std::fprintf(stderr, "Invalid charPropID\n");
                return 1;
            }
            const std::string conn = argv[++i];
            nage64::Logger log;
            log.Init("", true, nage64::LogLevel::kInfo);
            nage64::DatabaseOdbc db(log);
            db.set_allow_writes(false); // strictly read-only probe
            db.Start(conn, 1);
            nage64::CharacterRecord rec{};
            std::string err;
            const bool ok = db.LoadCharacter(char_id, rec, err);
            db.Stop();
            if (!ok) {
                std::fprintf(stderr, "[CHECK-CHAR] FAIL: %s\n", err.c_str());
                return 3;
            }
            // Non-PII summary only (no character name printed to stdout logs)
            std::printf("[CHECK-CHAR] PASS char_id=%u lv=%u map=%u pos=(%d,%d,%d) blobs=%zuB has_blobs=%d\n",
                        rec.char_id, rec.level, static_cast<unsigned>(rec.cmap),
                        rec.x, rec.y, rec.z, rec.blobs.TotalBytes(), rec.has_blobs ? 1 : 0);
            return 0;
        } else if (arg == "--config" && i + 1 < argc) {
            config_path = argv[++i];
        }
    }

    nage64::MapServerConfig cfg;
    if (!config_path.empty()) {
        std::string err;
        if (!nage64::LoadConfigFile(config_path, cfg, err)) {
            std::fprintf(stderr, "Config error: %s\n", err.c_str());
            return 1;
        }
    }

    nage64::MapServerApp app(cfg);
    if (!app.Start(self_test)) {
        return 2;
    }

    if (self_test) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::printf("[SELF-TEST] PASS port=%u ticks=%llu handlers=%zu opcodes=%zu\n",
                    app.bound_port(),
                    static_cast<unsigned long long>(app.ticks_completed()),
                    app.registered_handlers(),
                    nage64::registry::kLegacyOpcodeCount);
        app.Stop();
        return 0;
    }

    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

    std::printf("N-Age 64bit Map Server running on port %u. Press Ctrl+C to stop.\n", app.bound_port());
    while (!g_shutdown.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    app.Stop();
    return 0;
}
