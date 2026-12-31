#include "nage64/config.hpp"
#include "nage64/database_odbc.hpp"
#include "nage64/game_data.hpp"
#include "nage64/logger.hpp"
#include "nage64/map_server_app.hpp"
#include "nage64/opcodes_generated.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <string>
#include <thread>
#include <unordered_map>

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
