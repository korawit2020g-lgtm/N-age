#include "nage64/game_store.hpp"
#include "nage64/boss_rules.hpp"
#include "nage64/chat_rules.hpp"
#include "nage64/gm_commands.hpp"
#include "nage64/party_rules.hpp"
#include "nage64/trade_rules.hpp"
#include "nage64/union_rules.hpp"
#include "nage64/upgrade_rules.hpp"
#include "nage64/warehouse_rules.hpp"
#include "nage64/buff_manager.hpp"
#include "nage64/character_store.hpp"
#include "nage64/combat_boss.hpp"
#include "nage64/config.hpp"
#include "nage64/database_odbc.hpp"
#include "nage64/drop_engine.hpp"
#include "nage64/game_data.hpp"
#include "nage64/inventory.hpp"
#include "nage64/player_rules.hpp"
#include "nage64/legacy_char_codec.hpp"
#include "nage64/legacy_client_crypto.hpp"
#include "nage64/legacy_enter_world.hpp"
#include "nage64/map_rules.hpp"
#include "nage64/logger.hpp"
#include "nage64/map_server_app.hpp"
#include "nage64/net_server.hpp"
#include "nage64/opcodes.hpp"
#include "nage64/opcodes_generated.hpp"
#include "nage64/packet_dispatcher.hpp"
#include "nage64/packet_framing.hpp"
#include "nage64/peer_client.hpp"
#include "nage64/npc_shop.hpp"
#include "nage64/personal_shop.hpp"
#include "nage64/special_rules.hpp"
#include "nage64/spawn_world.hpp"
#include "nage64/upgrade_engine.hpp"
#include "nage64/world_grid.hpp"
#include "nage64/world_types.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef NAGE64_HAS_ORIGINAL_ORACLES
#define NAGE9_SERVER_STATIC 1
#include "server_framing_oracle.h"
#include "server_drop_oracle.h"
#endif

namespace {

int g_checks = 0;
int g_fails  = 0;

void Check(bool cond, const char* msg) {
    ++g_checks;
    if (!cond) {
        ++g_fails;
        std::fprintf(stderr, "[FAIL] %s\n", msg);
    }
}

std::vector<uint8_t> HexToBytes(std::string_view hex) {
    std::vector<uint8_t> out;
    out.reserve(hex.size() / 2);
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = nib(hex[i]);
        const int lo = nib(hex[i + 1]);
        if (hi < 0 || lo < 0) break;
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return out;
}

std::string BytesToHex(std::span<const uint8_t> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string s;
    s.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) {
        s.push_back(kHex[(b >> 4) & 0xFu]);
        s.push_back(kHex[b & 0xFu]);
    }
    return s;
}

void TestArchitectureAndWireLayouts() {
    Check(sizeof(void*) == 8, "Pointer size must be 8 bytes (x64)");
    Check(sizeof(nage64::wire::BuffSlotWire) == 21, "BuffSlotWire == 21 bytes");
    Check(sizeof(nage64::wire::BuffPacketWire) == 26, "BuffPacketWire == 26 bytes");
    Check(sizeof(nage64::wire::BulkReplyWire) == 4, "BulkReplyWire == 4 bytes");
    Check(sizeof(nage64::wire::DbSlotWire) == 7, "DbSlotWire == 7 bytes");
    Check(sizeof(nage64::wire::DbDropWire) == 10, "DbDropWire == 10 bytes");
    Check(sizeof(nage64::wire::AreaDropWire) == 17, "AreaDropWire == 17 bytes");
}

void TestGeneratedOpcodeRegistry() {
    Check(nage64::registry::kLegacyOpcodeCount == 676, "Extracted 676 real map_server opcodes");
    for (size_t i = 1; i < nage64::registry::kLegacyOpcodeCount; ++i) {
        Check(nage64::registry::kLegacyOpcodes[i - 1].opcode < nage64::registry::kLegacyOpcodes[i].opcode,
              "Opcode registry strictly sorted for binary search");
    }
    const auto* c12 = nage64::registry::FindLegacyOpcode(0x0C12);
    Check(c12 != nullptr && c12->legacy_handler_va == 0x004993C7u, "0x0C12 matches VA 0x004993C7");
    Check(nage64::registry::FindLegacyOpcode(0xFFFF) == nullptr, "Unknown opcode lookup returns nullptr");
}

void TestPacketReaderWriterRoundTrip() {
    nage64::PacketWriter w;
    w.WriteU16(0x2898);
    w.WriteU8(0x7F);
    w.WriteU32(0x12345678u);
    w.WriteI32(-42);
    w.WriteU64(0x0102030405060708ull);
    w.WriteFloat(3.5f);
    w.WriteFixedString("N-Age64", 12);

    std::vector<uint8_t> frame;
    Check(w.BuildFrame(frame), "BuildFrame succeeds");

    nage64::PacketView pv{};
    const auto ex = nage64::ExtractFrames(frame, std::span<nage64::PacketView>(&pv, 1));
    Check(ex.packet_count == 1 && ex.consumed_bytes == frame.size(), "ExtractFrames parsed 1 exact frame");

    nage64::PacketReader r(std::span<const uint8_t>(pv.payload, pv.payload_size));
    uint16_t op = 0; uint8_t u8 = 0; uint32_t u32 = 0; int32_t i32 = 0; uint64_t u64 = 0; float f = 0.0f;
    uint8_t name[12]{};
    Check(r.ReadU16(op) && op == 0x2898, "Round-trip U16");
    Check(r.ReadU8(u8) && u8 == 0x7F, "Round-trip U8");
    Check(r.ReadU32(u32) && u32 == 0x12345678u, "Round-trip U32");
    Check(r.ReadI32(i32) && i32 == -42, "Round-trip I32");
    Check(r.ReadU64(u64) && u64 == 0x0102030405060708ull, "Round-trip U64");
    Check(r.ReadFloat(f) && std::fabs(f - 3.5f) < 1e-6f, "Round-trip Float");
    Check(r.ReadBytes(name) && std::string(reinterpret_cast<const char*>(name)) == "N-Age64", "Round-trip FixedString");
    Check(r.remaining() == 0 && r.ok() && !r.ReadU8(u8) && !r.ok(), "Reader rejects overrun");
}

#ifdef NAGE64_HAS_ORIGINAL_ORACLES
void TestOriginalFramingOracles() {
    for (size_t i = 0; i < NAGE9LAB_SERVER_FRAMING_ORACLE_COUNT; ++i) {
        const auto& tc = nage9lab_server_framing_oracles[i];
        const auto input = HexToBytes(tc.input_hex);
        std::vector<nage64::PacketView> out(tc.capacity > 0 ? tc.capacity : 1);
        std::span<nage64::PacketView> out_span = tc.capacity > 0
            ? std::span<nage64::PacketView>(out.data(), tc.capacity)
            : std::span<nage64::PacketView>();

        const auto res = nage64::ExtractFrames(input, out_span, true);
        Check(res.consumed_bytes == tc.consumed, "framing oracle consumed_bytes mismatch");
        Check(res.payload_bytes == tc.payload_bytes, "framing oracle payload_bytes mismatch");
        Check(res.packet_count == tc.count, "framing oracle packet_count mismatch");
        for (uint32_t k = 0; k < tc.count; ++k) {
            Check(out_span[k].payload_size == tc.frames[k].payload_size, "framing oracle frame payload_size");
            const size_t offset = static_cast<size_t>(out_span[k].payload - input.data());
            Check(offset == tc.frames[k].payload_offset, "framing oracle frame offset");
            const std::string got_hex = BytesToHex(std::span<const uint8_t>(out_span[k].payload, out_span[k].payload_size));
            Check(got_hex == tc.frames[k].payload_hex, "framing oracle frame payload hex");
        }
        const std::string rem_hex = BytesToHex(std::span<const uint8_t>(input.data() + res.consumed_bytes, input.size() - res.consumed_bytes));
        Check(rem_hex == tc.remaining_hex, "framing oracle remaining hex");
    }
    std::printf("[INFO ] Verified %zu original INetwork.dll (0x60001495) framing oracles\n",
                static_cast<size_t>(NAGE9LAB_SERVER_FRAMING_ORACLE_COUNT));
}

void TestOriginalDropOracles() {
    for (size_t i = 0; i < NAGE9LAB_SERVER_RNG_ORACLE_COUNT; ++i) {
        const auto& tc = nage9lab_server_rng_oracles[i];
        nage64::LegacyDropRng rng(tc.seed);
        Check(rng.Next() == tc.raw_draw, "drop RNG raw_draw mismatch");
        Check(rng.state() == tc.seed_after, "drop RNG seed_after mismatch");
    }
    for (size_t i = 0; i < NAGE9LAB_SERVER_PICK_ORACLE_COUNT; ++i) {
        const auto& tc = nage9lab_server_pick_oracles[i];
        std::vector<nage64::DropCumulativeEntry> entries;
        entries.reserve(tc.count);
        for (uint32_t k = 0; k < tc.count; ++k) {
            entries.push_back({tc.entries[k].item_id, tc.entries[k].cumulative_weight});
        }
        nage64::LegacyDropRng rng(tc.seed);
        nage64::DropPickResult got{};
        Check(nage64::PickDropLegacy(entries, rng, got) == nage64::DropError::kOk, "pick oracle ok");
        Check(got.raw_draw == tc.raw_draw && got.roll == tc.roll && rng.state() == tc.seed_after, "pick oracle draw/roll/state");
        Check(got.matched == (tc.matched != 0), "pick oracle matched");
        if (tc.matched != 0) {
            Check(got.entry_index == tc.entry_index && got.item_id == tc.item_id, "pick oracle index/item");
        }
    }
    for (size_t i = 0; i < NAGE9LAB_SERVER_X2_ORACLE_COUNT; ++i) {
        const auto& tc = nage9lab_server_x2_oracles[i];
        std::vector<nage64::DropWeightEntry> weights;
        weights.reserve(tc.count);
        for (uint32_t k = 0; k < tc.count; ++k) {
            weights.push_back({tc.weights[k].item_id, tc.weights[k].weight});
        }
        std::vector<nage64::DropCumulativeEntry> built;
        uint64_t total = 0;
        const auto err = nage64::BuildDropTable(weights, 2, true, built, total);
        if (tc.status == 0) {
            Check(err == nage64::DropError::kOk && total == tc.total && built.size() == tc.count, "x2 oracle ok");
            for (uint32_t k = 0; k < tc.count; ++k) {
                Check(built[k].item_id == tc.entries[k].item_id && built[k].cumulative_weight == tc.entries[k].cumulative_weight, "x2 oracle entry");
            }
        } else if (tc.status == -1) {
            Check(err == nage64::DropError::kTooManyEntries || err == nage64::DropError::kInvalidArgument, "x2 oracle too many");
        } else {
            Check(err == nage64::DropError::kWeightOverflow, "x2 oracle overflow");
        }
    }
    std::printf("[INFO ] Verified %zu RNG + %zu pick + %zu x2 drop oracles\n",
                static_cast<size_t>(NAGE9LAB_SERVER_RNG_ORACLE_COUNT),
                static_cast<size_t>(NAGE9LAB_SERVER_PICK_ORACLE_COUNT),
                static_cast<size_t>(NAGE9LAB_SERVER_X2_ORACLE_COUNT));
}
#endif

void TestUncapped64BitDropMode() {
    std::vector<nage64::DropWeightEntry> weights;
    for (uint32_t i = 0; i < 120; ++i) {
        weights.push_back({100000u + i, 5'000'000'000ull});
    }
    std::vector<nage64::DropCumulativeEntry> built;
    uint64_t total = 0;
    Check(nage64::BuildDropTable(weights, 2, false, built, total) == nage64::DropError::kOk, "64-bit uncapped drop table ok");
    Check(built.size() == 120 && total == 120ull * 10'000'000'000ull, "64-bit uncapped drop total exact");
    nage64::LegacyDropRng rng(0xCAFEBABEu);
    nage64::DropPickResult pick{};
    Check(nage64::PickDrop64(built, total, rng, pick) == nage64::DropError::kOk && pick.matched && pick.item_id >= 100000u, "PickDrop64 ok");
}

void TestWorldGridAndMapLevelRules() {
    nage64::MapLevelRule crystal_cave{14, 150, 260};
    Check(nage64::CheckCanEnterMap(149, crystal_cave, true) == nage64::MapEnterResult::kTooLowLevel, "Min level enforced even when max unlocked");
    Check(nage64::CheckCanEnterMap(298, crystal_cave, false) == nage64::MapEnterResult::kTooHighLevel, "Max level blocks when locked");
    Check(nage64::CheckCanEnterMap(298, crystal_cave, true) == nage64::MapEnterResult::kAllowed, "Max level allowed when unlocked");

    nage64::SpatialWorld world(32.0f);
    nage64::PlayerEntity p1; p1.char_id = 1; p1.session_id = 101; p1.pos = {10, 0, 10};
    nage64::PlayerEntity p2; p2.char_id = 2; p2.session_id = 102; p2.pos = {40, 0, 10}; // adjacent cell
    nage64::PlayerEntity p3; p3.char_id = 3; p3.session_id = 103; p3.pos = {500, 0, 500}; // far away
    world.AddOrMovePlayer(p1);
    world.AddOrMovePlayer(p2);
    world.AddOrMovePlayer(p3);

    const auto near1 = world.QueryNearby({10, 0, 10}, 1);
    Check(near1.size() == 1 && near1[0] == 2, "AOI sees adjacent cell player only");
    world.UpdatePosition(3, {20, 0, 15});
    Check(world.QueryNearby({10, 0, 10}, 1).size() == 2, "AOI updates when player enters sector");
    Check(world.RemovePlayer(2) && world.player_count() == 2, "RemovePlayer cleans spatial index");
}

void TestBuffManagerAndCrossMapSnapshot() {
    nage64::BuffManager mgr;
    std::array<nage64::ActiveBuff, nage64::kMaxBuffSlots> slots{};

    nage64::ActiveBuff b{};
    b.caster_id = 400228; b.skill_type = 7; b.skill_no = 1; b.effect = 26; b.level = 5; b.value = 12.5f; b.remain_ms = 60'000;

    std::vector<nage64::ItemInstance> web_gun = {{1, 13439, 1, 0}};
    Check(mgr.ApplyBuff(slots, b, web_gun), "ApplyBuff web gun succeeded");
    Check(slots[0].remain_ms == 20'000 * 1000, "Web gun SH-Aegis scales buff to 20000s");

    std::vector<nage64::ItemInstance> plus10_gun = {{2, 12884, 1, 10}};
    Check(mgr.ApplyBuff(slots, b, plus10_gun) && slots[0].remain_ms == 13'000 * 1000, "+10 gun scales buff to 13000s and refreshes slot");

    const auto pkt = nage64::BuffManager::BuildBuffPacket(slots[0], 400228, 108, 475);
    Check(pkt.op == nage64::wire::opcode::kBuffSync && pkt.duration_ms == 13'000 * 1000, "0x2898 packet encoded");

    const auto blob = nage64::BuffManager::SerializeSnapshot(slots);
    std::array<nage64::ActiveBuff, nage64::kMaxBuffSlots> restored{};
    Check(nage64::BuffManager::DeserializeSnapshot(blob, restored), "Buff snapshot round-trip");
    Check(restored[0].effect == 26 && restored[0].remain_ms == 13'000 * 1000, "Restored buff preserves effect and duration");

    const auto exp = mgr.Tick(restored, 13'000 * 1000);
    Check(exp.size() == 1 && exp[0] == 26 && restored[0].remain_ms == 0, "Buff expires accurately on tick");
}

void TestInventoryBulkStackAndGroundDrops() {
    nage64::InventoryContainer bag(10), storage(3);
    for (uint64_t i = 0; i < 5; ++i) {
        Check(bag.Place(i, {100 + i, 50001, 1, 0}), "Placed gem into bag");
    }
    // Storage only has 3 free slots — moves 3 cleanly, leaves 2 intact in bag.
    const auto mv = nage64::InventoryContainer::BulkMoveAtomic(bag, storage, 50001, 5, 0x07);
    Check(mv.ok && mv.moved_count == 3, "BulkMoveAtomic moved 3 up to dst capacity");
    Check(mv.EncodeReplyCode() == 0xE703u, "BulkReply code matches 0xE000|(seq<<8)|moved");
    Check(bag.CountByItemId(50001) == 2 && storage.CountByItemId(50001) == 3, "Item conservation verified");

    std::vector<nage64::ItemInstance> dropped;
    const auto dr = bag.BulkDropAtomic(50001, 10, 0x02, dropped);
    Check(dr.ok && dr.moved_count == 2 && dropped.size() == 2 && bag.CountByItemId(50001) == 0, "BulkDropAtomic drained remaining 2");

    nage64::GroundDropManager gdm;
    const uint64_t s1 = gdm.Spawn(dropped[0], 400228, 0, 108, 475, 5000);
    Check(gdm.count() == 1, "GroundDrop spawned");
    Check(gdm.Tick(4999) == 0 && gdm.count() == 1, "GroundDrop alive before TTL");
    nage64::GroundDropItem picked{};
    Check(gdm.Pickup(s1, picked) && picked.serial == s1 && gdm.count() == 0, "GroundDrop picked up");
    const auto area_pkt = nage64::GroundDropManager::BuildAreaDropPacket(picked);
    Check(area_pkt.op == nage64::wire::opcode::kInvDrop && area_pkt.tile_x == 108 && area_pkt.tile_z == 475, "AreaDropWire encoded");
}

void TestUpgradeAndCombatBossEngines() {
    nage64::GameDataStore store;
    store.SeedDefaultUpgradeProbs();
    store.SetDropRows({{9001, 22501, 10'000'000, 0, 0, 0}});

    // Upgrade +0 -> +1 guaranteed (100% rate)
    nage64::UpgradeEngine upg(store, 10);
    nage64::ItemInstance gun{77, 12881, 1, 0};
    uint64_t money = 50'000;
    nage64::LegacyDropRng rng(42);
    const auto r1 = upg.Attempt(gun, money, rng);
    Check(r1.outcome == nage64::UpgradeOutcome::kSuccess && gun.upgrade_level == 1 && money == 40'000, "Upgrade +0->+1 guaranteed");

    // Verify configurable cap (+10 allowed when max=10, blocked when already at cap)
    gun.upgrade_level = 10;
    const auto rcap = upg.Attempt(gun, money, rng);
    Check(rcap.outcome == nage64::UpgradeOutcome::kMaxLevelReached, "Upgrade respects configurable max_upgrade_level=10");

    // Boss bSelfRegen=0 stays damaged; bSelfRegen=1 heals; kill spawns drop & respawns
    nage64::BossManager bosses(store, true, 1);
    nage64::NpcTemplate tpl{};
    tpl.prop_id = 33102; tpl.e_name = "Justice II"; tpl.hp = 1000; tpl.dp = 100; tpl.drop_group_id = 9001; tpl.self_regen = false;
    const uint32_t bid = bosses.SpawnBoss(tpl, {50, 0, 50}, 2000);
    bool killed = false;
    std::vector<uint32_t> drops;
    Check(bosses.ApplyDamage(bid, 400, rng, killed, drops) && !killed, "Boss took 400 dmg");
    bosses.Tick(500);
    nage64::BossInstance snap{};
    Check(bosses.GetBossCopy(bid, snap) && snap.hp == 600, "Boss with bSelfRegen=0 did NOT regenerate HP");

    Check(bosses.ApplyDamage(bid, 700, rng, killed, drops) && killed, "Boss killed");
    Check(drops.size() == 1 && drops[0] == 22501, "Boss death rolled guaranteed drop");
    bosses.Tick(2000);
    Check(bosses.GetBossCopy(bid, snap) && snap.alive && snap.hp == 1000, "Boss respawned after timer");

    const auto dmg = nage64::CombatEngine::ComputeAttack(500, 100, 2.0f, 0, rng);
    Check(dmg.hit && dmg.damage == 945, "CombatEngine damage formula deterministic");
}

void TestDatabaseOdbcQueryBuildersAndPool() {
    Check(std::strstr(nage64::DatabaseOdbc::SqlSelectItems(), "upgrade_flag") != nullptr, "SQL iteminfo uses verified column names");
    Check(std::strstr(nage64::DatabaseOdbc::SqlSelectNpcs(), "bSelfRegen") != nullptr, "SQL npcinfo includes bSelfRegen");
    Check(std::strstr(nage64::DatabaseOdbc::SqlSelectNpcDrops(), "prob") != nullptr, "SQL NpcDrop includes prob");
    Check(std::strstr(nage64::DatabaseOdbc::SqlSelectUpgradeProbs(), "lost_Max") != nullptr, "SQL UpgradeProb includes lost_Max");

    nage64::Logger logger;
    logger.Init("", false, nage64::LogLevel::kError);
    nage64::DatabaseOdbc db(logger);
    Check(db.Start("", 2), "DatabaseOdbc offline pool starts");
    std::atomic<int> ran{0};
    db.Enqueue([&]() { ran.fetch_add(1); });
    db.Enqueue([&]() { ran.fetch_add(1); });
    for (int i = 0; i < 50 && ran.load() < 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    Check(ran.load() == 2, "DatabaseOdbc async worker pool executed jobs");
    db.Stop();
}

void TestIocpMultiClientAndPeerClient() {
    nage64::Logger logger;
    logger.Init("", false, nage64::LogLevel::kError);
    nage64::PacketDispatcher dispatcher;
    std::atomic<int> hits{0};
    dispatcher.RegisterHandler(nage64::wire::opcode::kPingEcho, [&](nage64::SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        hits.fetch_add(1);
        nage64::PacketWriter w;
        w.WriteU16(op);
        w.WriteBytes(body);
        ctx.send_payload(w.payload());
    });

    nage64::NetServer server(logger, dispatcher);
    Check(server.Start("127.0.0.1", 0, 64, 4), "IOCP server started with 4 workers");
    const uint16_t port = server.bound_port();

    // 1. Multi-client concurrency test (8 simultaneous clients sending fragmented + coalesced frames)
    constexpr int kClients = 8;
    std::atomic<int> client_ok{0};
    std::vector<std::thread> threads;
    for (int c = 0; c < kClients; ++c) {
        threads.emplace_back([&, c]() {
            SOCKET cli = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (cli == INVALID_SOCKET) return;
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(port);
            ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
            if (::connect(cli, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
                ::closesocket(cli);
                return;
            }
            DWORD tmo = 2000;
            ::setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tmo), sizeof(tmo));

            nage64::PacketWriter w1, w2;
            w1.WriteU16(nage64::wire::opcode::kPingEcho);
            w1.WriteFixedString("CLI" + std::to_string(c), 5);
            w2.WriteU16(nage64::wire::opcode::kPingEcho);
            w2.WriteFixedString("END" + std::to_string(c), 5);
            std::vector<uint8_t> f1, f2, combined;
            w1.BuildFrame(f1);
            w2.BuildFrame(f2);
            combined.insert(combined.end(), f1.begin(), f1.end());
            combined.insert(combined.end(), f2.begin(), f2.end());

            ::send(cli, reinterpret_cast<const char*>(combined.data()), 3, 0);
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            ::send(cli, reinterpret_cast<const char*>(combined.data() + 3), static_cast<int>(combined.size() - 3), 0);

            std::vector<uint8_t> rx;
            while (rx.size() < combined.size()) {
                char buf[64]{};
                const int n = ::recv(cli, buf, sizeof(buf), 0);
                if (n <= 0) break;
                rx.insert(rx.end(), reinterpret_cast<uint8_t*>(buf), reinterpret_cast<uint8_t*>(buf) + n);
            }
            if (rx == combined) client_ok.fetch_add(1);
            ::closesocket(cli);
        });
    }
    for (auto& t : threads) t.join();
    Check(client_ok.load() == kClients, "All 8 concurrent IOCP clients received exact fragmented+coalesced echoes");
    Check(hits.load() == kClients * 2, "IOCP dispatched all 16 packets");

    // 2. TcpPeerClient round-trip
    nage64::TcpPeerClient peer("system_test", logger);
    std::atomic<bool> peer_got_reply{false};
    peer.SetPacketCallback([&](std::span<const uint8_t> payload) {
        if (payload.size() == 6) peer_got_reply.store(true);
    });
    Check(peer.Start("127.0.0.1", port), "TcpPeerClient started");
    for (int i = 0; i < 40 && !peer.is_connected(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    Check(peer.is_connected(), "TcpPeerClient connected to IOCP server");
    nage64::PacketWriter pw;
    pw.WriteU16(nage64::wire::opcode::kPingEcho);
    pw.WriteU32(0x11223344u);
    Check(peer.SendPayload(pw.payload()), "TcpPeerClient sent framed packet");
    for (int i = 0; i < 40 && !peer_got_reply.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    Check(peer_got_reply.load(), "TcpPeerClient received framed echo reply");
    peer.Stop();
    server.Stop();

    // 3. Anti-flood rate limiter test (Juver2010 CAddressChecker-inspired guard)
    server.SetRateLimit(3);
    Check(server.Start("127.0.0.1", 0, 16, 2), "Rate-limit test IOCP server started");
    SOCKET flood = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in faddr{};
    faddr.sin_family = AF_INET;
    faddr.sin_port = htons(server.bound_port());
    ::inet_pton(AF_INET, "127.0.0.1", &faddr.sin_addr);
    Check(::connect(flood, reinterpret_cast<sockaddr*>(&faddr), sizeof(faddr)) == 0, "Flood client connected");
    std::vector<uint8_t> burst;
    for (int i = 0; i < 8; ++i) {
        nage64::PacketWriter fw;
        fw.WriteU16(nage64::wire::opcode::kPingEcho);
        fw.WriteU32(static_cast<uint32_t>(i));
        std::vector<uint8_t> ff;
        fw.BuildFrame(ff);
        burst.insert(burst.end(), ff.begin(), ff.end());
    }
    ::send(flood, reinterpret_cast<const char*>(burst.data()), static_cast<int>(burst.size()), 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    Check(server.total_rate_limited_drops() == 5, "Anti-flood dropped 5 of 8 burst packets (limit=3/s)");
    ::closesocket(flood);
    server.Stop();
}

void TestFullMapServerAppBulkProbe() {
    nage64::MapServerConfig cfg;
    cfg.log_to_console = false;
    cfg.log_file.clear();
    nage64::MapServerApp app(cfg);
    Check(app.Start(/*test_ephemeral_port=*/true), "MapServerApp started cleanly");

    SOCKET cli = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(app.bound_port());
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    Check(::connect(cli, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0, "Client connected to MapServerApp");
    DWORD tmo = 2000;
    ::setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tmo), sizeof(tmo));

    // Send 0x0C12 bulk magic 0xB5 probe, expect 0x272F reply with seq=0x05 -> 0xE500
    nage64::PacketWriter w;
    w.WriteU16(nage64::wire::opcode::kMoveDropReq);
    w.WriteU8(0xB5);
    w.WriteU8(0x05);
    w.WriteU8(0x03);
    std::vector<uint8_t> frame;
    w.BuildFrame(frame);
    Check(::send(cli, reinterpret_cast<const char*>(frame.data()), static_cast<int>(frame.size()), 0) == static_cast<int>(frame.size()), "Sent 0x0C12 probe");

    uint8_t rx[16]{};
    const int n = ::recv(cli, reinterpret_cast<char*>(rx), sizeof(rx), 0);
    Check(n == 6, "Received 6-byte framed 0x272F reply");
    if (n == 6) {
        uint16_t len = 0, op = 0, code = 0;
        std::memcpy(&len, rx, 2);
        std::memcpy(&op, rx + 2, 2);
        std::memcpy(&code, rx + 4, 2);
        Check(len == 4 && op == nage64::wire::opcode::kBulkReply && code == 0xE500u, "0x272F reply exact");
    }

    ::closesocket(cli);
    app.Stop();
}

void TestVerifiedProtocolHandlersEndToEnd() {
    nage64::MapServerConfig cfg;
    cfg.log_to_console = false;
    cfg.log_file.clear();
    nage64::MapServerApp app(cfg);
    Check(app.registered_handlers() == 686, "Registered ALL 686 runtime handlers (676 legacy + 0x0CB2 + 0xFF01 + 8 v2)");
    Check(app.Start(/*test_ephemeral_port=*/true), "Protocol test MapServerApp started");

    auto connect_cli = [&]() -> SOCKET {
        SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(app.bound_port());
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            ::closesocket(s);
            return INVALID_SOCKET;
        }
        DWORD tmo = 2000;
        ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tmo), sizeof(tmo));
        return s;
    };
    auto send_pkt = [](SOCKET s, const nage64::PacketWriter& w) {
        std::vector<uint8_t> f;
        w.BuildFrame(f);
        return ::send(s, reinterpret_cast<const char*>(f.data()), static_cast<int>(f.size()), 0) == static_cast<int>(f.size());
    };
    auto recv_frame = [](SOCKET s, std::vector<uint8_t>& out_payload) -> bool {
        uint8_t hdr[2]{};
        if (::recv(s, reinterpret_cast<char*>(hdr), 2, 0) != 2) return false;
        const uint16_t len = static_cast<uint16_t>(hdr[0]) | static_cast<uint16_t>(static_cast<uint16_t>(hdr[1]) << 8);
        out_payload.resize(len);
        size_t got = 0;
        while (got < len) {
            const int n = ::recv(s, reinterpret_cast<char*>(out_payload.data() + got), static_cast<int>(len - got), 0);
            if (n <= 0) return false;
            got += static_cast<size_t>(n);
        }
        return true;
    };

    SOCKET agent = connect_cli();
    SOCKET p1 = connect_cli();
    SOCKET p2 = connect_cli();
    Check(agent != INVALID_SOCKET && p1 != INVALID_SOCKET && p2 != INVALID_SOCKET, "Connected agent, p1, p2");

    // 1. 0x0004 SERVER_STARTUP registers agent_server (type=8) + 0x0005 link check
    nage64::PacketWriter w_start;
    w_start.WriteU16(0x0004); w_start.WriteU16(88); w_start.WriteU8(nage64::server_type::kAgent);
    Check(send_pkt(agent, w_start), "Sent 0x0004 SERVER_STARTUP");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));

    nage64::PacketWriter w_chk;
    w_chk.WriteU16(0x0005); w_chk.WriteU16(88);
    Check(send_pkt(agent, w_chk), "Sent 0x0005 link check");
    std::vector<uint8_t> reply;
    Check(recv_frame(agent, reply) && reply.size() == 5 && reply[4] == 1, "0x0005 confirmed peer id=88");

    // 2. 0x0BD1 USER_INFO adds p1 (4001) and p2 (4002) nearby
    nage64::PacketWriter u1, u2;
    u1.WriteU16(0x0BD1); u1.WriteU32(4001); u1.WriteU16(250); u1.WriteFloat(100.0f); u1.WriteFloat(0.0f); u1.WriteFloat(100.0f);
    u2.WriteU16(0x0BD1); u2.WriteU32(4002); u2.WriteU16(260); u2.WriteFloat(110.0f); u2.WriteFloat(0.0f); u2.WriteFloat(105.0f);
    Check(send_pkt(p1, u1) && send_pkt(p2, u2), "Sent 0x0BD1 for p1 and p2");
    Check(recv_frame(p1, reply) && reply.size() == 7 && reply[6] == 1, "0x0BD1 accepted p1");
    Check(recv_frame(p2, reply) && reply.size() == 7 && reply[6] == 1, "0x0BD1 accepted p2");

    // 3. 0x0C22 AOI broadcast from p1 reaches nearby p2
    nage64::PacketWriter mv;
    mv.WriteU16(0x0C22); mv.WriteU32(4001); mv.WriteFloat(104.0f); mv.WriteFloat(0.0f); mv.WriteFloat(102.0f);
    Check(send_pkt(p1, mv), "Sent 0x0C22 sync from p1");
    Check(recv_frame(p2, reply) && reply.size() == 18 && reply[0] == 0x22 && reply[1] == 0x0C, "Nearby p2 received 0x0C22 AOI broadcast");

    // 4. 0x0BE4 relays to registered agent_server (type=8)
    nage64::PacketWriter relay;
    relay.WriteU16(0x0BE4); relay.WriteU32(0xDEADBEEFu);
    Check(send_pkt(p1, relay), "Sent 0x0BE4 agent relay");
    Check(recv_frame(agent, reply) && reply.size() == 6 && reply[0] == 0xE4 && reply[1] == 0x0B, "Agent server received 0x0BE4 relay");

    // 5. 0x0C12 bulk mode=1 (move 3 items bag->storage) & mode=2 (drop 1 item -> AreaDropWire broadcast)
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        auto& bag = app.services().GetOrCreateBag(4001);
        for (uint64_t i = 0; i < 4; ++i) bag.Place(i, {500 + i, 50001, 1, 0});
    }
    nage64::PacketWriter bm;
    bm.WriteU16(0x0C12); bm.WriteU8(0xB5); bm.WriteU8(0x03); bm.WriteU8(3); bm.WriteU8(1); bm.WriteU32(50001);
    Check(send_pkt(p1, bm), "Sent 0x0C12 bulk mode=1 move");
    Check(recv_frame(p1, reply) && reply.size() == 4, "Received 0x272F for mode=1");
    uint16_t rep_code = 0;
    std::memcpy(&rep_code, reply.data() + 2, 2);
    Check(rep_code == 0xE303u, "0x0C12 mode=1 moved 3 items (reply=0xE303)");

    nage64::PacketWriter bd;
    bd.WriteU16(0x0C12); bd.WriteU8(0xB5); bd.WriteU8(0x04); bd.WriteU8(2); bd.WriteU8(2); bd.WriteU32(50001);
    Check(send_pkt(p1, bd), "Sent 0x0C12 bulk mode=2 drop");
    Check(recv_frame(p1, reply) && reply.size() == sizeof(nage64::wire::AreaDropWire) && reply[0] == 0x0A && reply[1] == 0x0C,
          "p1 received 17B AreaDropWire broadcast");
    Check(recv_frame(p1, reply) && reply.size() == 4 && reply[0] == 0x2F && reply[1] == 0x27,
          "p1 received 0x272F for mode=2");
    Check(recv_frame(p2, reply) && reply.size() == sizeof(nage64::wire::AreaDropWire) && reply[0] == 0x0A && reply[1] == 0x0C,
          "Nearby p2 received 17B AreaDropWire broadcast");
    // Also verify 0x0C12 mode=2 dropped 2 items (we only have 1 left in bag after mode=1 moved 3 of 4!)
    Check(app.drops().count() == 1, "GroundDropManager holds 1 dropped item");

    // 6. 0x0C11 pickup -> 0x0C13 equip -> 0x0C14 unequip -> 0x0C15 bag -> 0x0C17 take -> 0x0C18 QInv
    uint64_t drop_serial = 0;
    {
        nage64::ItemInstance pot{900, 30001, 1, 0};
        drop_serial = app.drops().Spawn(pot, 4001, 0, 100, 100);
    }
    // Empty hand equip must reply 0x0FA3
    nage64::PacketWriter eq_empty; eq_empty.WriteU16(0x0C13); eq_empty.WriteU32(4001); eq_empty.WriteU8(0);
    Check(send_pkt(p1, eq_empty), "Sent 0x0C13 empty hand");
    Check(recv_frame(p1, reply) && reply.size() == 4 && reply[0] == 0xA3 && reply[1] == 0x0F, "0x0C13 empty hand replied 0x0FA3");

    // 0x0C11 pickup ground item into hand
    nage64::PacketWriter pk; pk.WriteU16(0x0C11); pk.WriteU32(4001); pk.WriteU16(30001); pk.WriteU32(static_cast<uint32_t>(drop_serial));
    Check(send_pkt(p1, pk), "Sent 0x0C11 pickup");
    Check(recv_frame(p1, reply) && reply.size() == 10 && reply[0] == 0x11 && reply[1] == 0x0C, "0x0C11 pickup ok");

    // 0x0C13 equip slot 2 -> 0x0C14 unequip slot 2 -> 0x0C15 bag slot 5 -> 0x0C17 take bag slot 5 -> 0x0C18 QInv slot 1
    nage64::PacketWriter eq; eq.WriteU16(0x0C13); eq.WriteU32(4001); eq.WriteU8(2);
    Check(send_pkt(p1, eq) && recv_frame(p1, reply) && reply[0] == 0x13 && reply[1] == 0x0C, "0x0C13 equip ok");
    nage64::PacketWriter ueq; ueq.WriteU16(0x0C14); ueq.WriteU32(4001); ueq.WriteU8(2);
    Check(send_pkt(p1, ueq) && recv_frame(p1, reply) && reply[0] == 0x14 && reply[1] == 0x0C, "0x0C14 unequip ok");
    nage64::PacketWriter put_bag; put_bag.WriteU16(0x0C15); put_bag.WriteU32(4001); put_bag.WriteU8(5);
    Check(send_pkt(p1, put_bag) && recv_frame(p1, reply) && reply[0] == 0x15 && reply[1] == 0x0C, "0x0C15 place in bag ok");
    nage64::PacketWriter take_bag; take_bag.WriteU16(0x0C17); take_bag.WriteU32(4001); take_bag.WriteU8(5);
    Check(send_pkt(p1, take_bag) && recv_frame(p1, reply) && reply[0] == 0x17 && reply[1] == 0x0C, "0x0C17 take from bag ok");
    nage64::PacketWriter qinv; qinv.WriteU16(0x0C18); qinv.WriteU32(4001); qinv.WriteU8(1);
    Check(send_pkt(p1, qinv) && recv_frame(p1, reply) && reply[0] == 0x18 && reply[1] == 0x0C, "0x0C18 assign QInv ok");

    // 7. 0x0CF6 reply + 0x0D29 crime + 0x0D2A crime decrement clamp at 0
    nage64::PacketWriter f6; f6.WriteU16(0x0CF6); f6.WriteU32(4001); f6.WriteU16(0x1234);
    Check(send_pkt(p1, f6) && recv_frame(p1, reply) && reply.size() == 4 && reply[2] == 0x34 && reply[3] == 0x12, "0x0CF6 echoed u16");

    nage64::PacketWriter c_add; c_add.WriteU16(0x0D29); c_add.WriteU32(4001); c_add.WriteU8(5);
    Check(send_pkt(p1, c_add) && recv_frame(p2, reply) && reply.size() == 10 && reply[0] == 0x29 && reply[1] == 0x0D, "0x0D29 crime broadcast");
    nage64::PacketWriter c_sub; c_sub.WriteU16(0x0D2A); c_sub.WriteU32(4001); c_sub.WriteU8(9);
    Check(send_pkt(p1, c_sub) && recv_frame(p2, reply) && reply.size() == 10 && reply[0] == 0x2A && reply[1] == 0x0D, "0x0D2A crime cleared broadcast");
    int32_t crime_after = -1;
    std::memcpy(&crime_after, reply.data() + 6, 4);
    Check(crime_after == 0, "0x0D2A clamped crime score to 0");
    // Drain p1's own copies of the 0x0D29 and 0x0D2A AOI broadcasts
    Check(recv_frame(p1, reply) && reply[0] == 0x29 && reply[1] == 0x0D, "p1 drained 0x0D29 broadcast");
    Check(recv_frame(p1, reply) && reply[0] == 0x2A && reply[1] == 0x0D, "p1 drained 0x0D2A broadcast");

    // 8. 0x0C29 enter building (err 0x1388) + 0x0C2D exit building + 0x0C55 mount + 0x0C57 dismount (err 0x03E8)
    nage64::PacketWriter b_bad; b_bad.WriteU16(0x0C29); b_bad.WriteU32(4001); b_bad.WriteU32(0);
    Check(send_pkt(p1, b_bad) && recv_frame(p1, reply) && reply.size() == 4 && reply[0] == 0x88 && reply[1] == 0x13, "0x0C29 invalid id replied 0x1388");
    nage64::PacketWriter b_in; b_in.WriteU16(0x0C29); b_in.WriteU32(4001); b_in.WriteU32(42);
    Check(send_pkt(p1, b_in) && recv_frame(p1, reply) && reply.size() == 10 && reply[0] == 0x29 && reply[1] == 0x0C, "0x0C29 enter building ok");
    nage64::PacketWriter b_out; b_out.WriteU16(0x0C2D); b_out.WriteU32(4001);
    Check(send_pkt(p1, b_out) && recv_frame(p1, reply) && reply.size() == 6 && reply[0] == 0x2D && reply[1] == 0x0C, "0x0C2D exit building ok");

    nage64::PacketWriter m_bad; m_bad.WriteU16(0x0C57); m_bad.WriteU32(4001);
    Check(send_pkt(p1, m_bad) && recv_frame(p1, reply) && reply.size() == 4 && reply[0] == 0xE8 && reply[1] == 0x03, "0x0C57 not mounted replied 0x03E8");
    nage64::PacketWriter m_in; m_in.WriteU16(0x0C55); m_in.WriteU32(4001); m_in.WriteU32(777);
    Check(send_pkt(p1, m_in) && recv_frame(p2, reply) && reply.size() == 10 && reply[0] == 0x55 && reply[1] == 0x0C, "0x0C55 mount broadcast ok");
    nage64::PacketWriter m_out; m_out.WriteU16(0x0C57); m_out.WriteU32(4001);
    Check(send_pkt(p1, m_out) && recv_frame(p2, reply) && reply.size() == 6 && reply[0] == 0x57 && reply[1] == 0x0C, "0x0C57 dismount broadcast ok");

    // 9. Regression tests for audited bugs:
    //  a) Duplicate 0x0BD1 login rejected (session hijack prevention)
    nage64::PacketWriter dup; dup.WriteU16(0x0BD1); dup.WriteU32(4001); dup.WriteU16(250);
    Check(send_pkt(p2, dup) && recv_frame(p2, reply) && reply.size() == 7 && reply[6] == 0,
          "Duplicate 0x0BD1 login rejected");

    //  b) Spoofed char_id packet from p2 claiming p1's char_id=4001 is ignored
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        app.services().mounts.erase(4001);
    }
    nage64::PacketWriter spoof; spoof.WriteU16(0x0C55); spoof.WriteU32(4001); spoof.WriteU32(999);
    Check(send_pkt(p2, spoof), "Sent spoofed 0x0C55 from p2");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        Check(!app.services().mounts.contains(4001), "Spoofed 0x0C55 did not mutate p1 mount state");
    }

    //  c) Hand-full 0x0C11 keeps exact original ground serial intact
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        app.services().hand_items[4001] = nage64::ItemInstance{1234, 30001, 1, 0};
    }
    const uint64_t keep_serial = app.drops().Spawn({0, 30002, 1, 0}, 4001, 0, 100, 100);
    nage64::PacketWriter pk_full; pk_full.WriteU16(0x0C11); pk_full.WriteU32(4001); pk_full.WriteU16(30002); pk_full.WriteU32(static_cast<uint32_t>(keep_serial));
    Check(send_pkt(p1, pk_full), "Sent 0x0C11 with full hand");
    // Drain p1's own 0x0C55/0x0C57 broadcasts first
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    nage64::GroundDropItem check_gd{};
    Check(app.drops().PickupMatching(keep_serial, 30002, check_gd) && check_gd.serial == keep_serial,
          "Hand-full 0x0C11 preserved exact original ground serial");

    //  c2) 0x0C35 money add + 0x0C36 money withdraw (and 0x1772 insufficient money error!)
    nage64::PacketWriter m_add; m_add.WriteU16(0x0C35); m_add.WriteU32(4001); m_add.WriteU32(0); m_add.WriteI32(50000);
    Check(send_pkt(p1, m_add), "Sent 0x0C35 add money 50000");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        Check(app.services().money_balances[4001] == 50000, "0x0C35 credited 50000");
    }
    nage64::PacketWriter m_sub; m_sub.WriteU16(0x0C36); m_sub.WriteU32(4001); m_sub.WriteI32(12000);
    Check(send_pkt(p1, m_sub), "Sent 0x0C36 withdraw 12000");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        Check(app.services().money_balances[4001] == 38000, "0x0C36 debited to 38000");
    }
    nage64::PacketWriter m_over; m_over.WriteU16(0x0C36); m_over.WriteU32(4001); m_over.WriteI32(999999);
    Check(send_pkt(p1, m_over), "Sent 0x0C36 overdraw");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        Check(app.services().money_balances[4001] == 38000, "0x0C36 rejected overdraw without mutating balance");
    }

    //  c3) 0x0C02 NPC spawn creates live entity in BossManager + 0x0C7E portal warp (err 0x179C)
    app.data().SetPortals({{0, 1, "Borbon Center", 222.5f, 333.5f}});
    nage64::PacketWriter npc_add;
    npc_add.WriteU16(0x0C02); npc_add.WriteU32(99001); npc_add.WriteU8(1);
    npc_add.WriteU16(120); npc_add.WriteU16(140); npc_add.WriteU16(39502);
    npc_add.WriteU16(0); npc_add.WriteU8(2); npc_add.WriteU32(550000);
    Check(send_pkt(agent, npc_add), "Sent 0x0C02 NPC_ADD");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    Check(app.bosses().boss_count() == 1, "0x0C02 spawned live entity in BossManager");

    // Verify exact TCP error frame 0x179C for invalid portal index + valid 0x0C7E warp reply
    auto recv_until_op = [&](SOCKET s, uint16_t want_op, std::vector<uint8_t>& out) -> bool {
        for (int tries = 0; tries < 20; ++tries) {
            if (!recv_frame(s, out)) return false;
            if (out.size() >= 2) {
                const uint16_t got_op = static_cast<uint16_t>(out[0]) | static_cast<uint16_t>(static_cast<uint16_t>(out[1]) << 8);
                if (got_op == want_op) return true;
            }
        }
        return false;
    };
    nage64::PacketWriter pt_bad; pt_bad.WriteU16(0x0C7E); pt_bad.WriteU32(4001); pt_bad.WriteU8(9);
    Check(send_pkt(p1, pt_bad) && recv_until_op(p1, 0x179C, reply) && reply.size() == 4,
          "0x0C7E invalid portal replied exact 0x179C frame");
    nage64::PacketWriter pt_ok; pt_ok.WriteU16(0x0C7E); pt_ok.WriteU32(4001); pt_ok.WriteU8(0);
    Check(send_pkt(p1, pt_ok) && recv_until_op(p1, 0x0C7E, reply), "0x0C7E valid portal replied 0x0C7E");
    nage64::PlayerEntity p1_after{};
    Check(app.world().GetPlayerCopy(4001, p1_after) && std::fabs(p1_after.pos.x - 222.5f) < 0.01f &&
          std::fabs(p1_after.pos.z - 333.5f) < 0.01f, "0x0C7E warped p1 to portal destination");

    // c4) 0x0C86 chmap with no system_server replies 0x03E8 + 0x0C9A ack + 0x0C9B two-player check
    nage64::PacketWriter chm; chm.WriteU16(0x0C86); chm.WriteU32(4001);
    Check(send_pkt(p1, chm) && recv_until_op(p1, 0x03E8, reply), "0x0C86 chmap without system_server replied 0x03E8");
    nage64::PacketWriter c9a; c9a.WriteU16(0x0C9A); c9a.WriteU32(4001);
    Check(send_pkt(p1, c9a) && recv_until_op(p1, 0x0C9A, reply) && reply.size() == 2, "0x0C9A replied 2-byte ack");
    nage64::PacketWriter c9b; c9b.WriteU16(0x0C9B); c9b.WriteU32(4001); c9b.WriteU32(4002);
    Check(send_pkt(p1, c9b) && recv_until_op(p1, 0x0C9B, reply) && reply.size() == 4 && reply[2] == 1,
          "0x0C9B validated both online players");

    // c5) Shared-VA 19-byte reply (0x0C87, VA 0x0048DA63)
    nage64::PacketWriter c87;
    c87.WriteU16(0x0C87); c87.WriteU32(4001); c87.WriteU8(7); c87.WriteFixedString("GUILD_OK", 16);
    Check(send_pkt(p1, c87) && recv_until_op(p1, 0x0C87, reply) && reply.size() == 19 && reply[2] == 7,
          "0x0C87 replied exact 19-byte (0x13) packet");

    // c6) 0x0D58/0x0D59 mode flag + 0x0D31 clean logout removes player & frees volatile maps
    nage64::PacketWriter d58; d58.WriteU16(0x0D58); d58.WriteU32(4001);
    Check(send_pkt(p1, d58) && recv_until_op(p1, 0x0D58, reply) && reply.size() == 2, "0x0D58 set mode flag ack");
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        Check(app.services().player_mode_flags[4001] == 1, "0x0D58 flag == 1");
    }
    nage64::PacketWriter d59; d59.WriteU16(0x0D59); d59.WriteU32(4001);
    Check(send_pkt(p1, d59) && recv_until_op(p1, 0x0D59, reply) && reply.size() == 2, "0x0D59 clear mode flag ack");
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        Check(app.services().player_mode_flags[4001] == 0, "0x0D59 flag == 0");
    }

    // c7) Move p2 back near p1's portal destination, then verify 0x0F44 broadcast + 2B ack + 0x4E21 broadcast
    app.world().UpdatePosition(4002, {225.0f, 0.0f, 335.0f});
    nage64::PacketWriter f44; f44.WriteU16(0x0F44); f44.WriteU32(4001); f44.WriteU16(0xABCD);
    Check(send_pkt(p1, f44) && recv_until_op(p2, 0x0F44, reply) && reply.size() == 8, "0x0F44 AOI broadcast reached p2");
    nage64::PacketWriter w4e; w4e.WriteU16(0x4E21); w4e.WriteU32(4001);
    Check(send_pkt(p1, w4e) && recv_until_op(p2, 0x4E21, reply) && reply.size() == 6, "0x4E21 AOI broadcast reached p2");

    // c8) 0x0FA8 without system_server returns 4B error code 2
    nage64::PacketWriter fa8; fa8.WriteU16(0x0FA8); fa8.WriteU32(4001);
    Check(send_pkt(p1, fa8) && recv_until_op(p1, 0x0FA8, reply) && reply.size() == 4 && reply[2] == 2,
          "0x0FA8 without system_server returned error code 2");

    // c9) 0x0E5B relays to registered agent_server (type=8) + 0x0E97 UserInfo 2B ack
    nage64::PacketWriter e5b; e5b.WriteU16(0x0E5B); e5b.WriteU32(4001);
    Check(send_pkt(p1, e5b) && recv_until_op(agent, 0x0E5B, reply) && reply.size() == 6, "0x0E5B relayed to agent_server");
    nage64::PacketWriter e97; e97.WriteU16(0x0E97); e97.WriteU32(4001);
    Check(send_pkt(p1, e97) && recv_until_op(p1, 0x0E97, reply) && reply.size() == 2, "0x0E97 returned 2B ack");

    // c10) 0x0CDF container lookup + 0x0D82 WORLD_ADD_DROP spawner
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        app.services().GetOrCreateBag(4001).Place(2, {801, 22501, 1, 0});
    }
    nage64::PacketWriter cdf; cdf.WriteU16(0x0CDF); cdf.WriteU32(4001); cdf.WriteU8(0); cdf.WriteU8(2);
    uint16_t got_item = 0;
    Check(send_pkt(p1, cdf) && recv_until_op(p1, 0x0CDF, reply) && reply.size() == 4, "0x0CDF container lookup replied");
    if (reply.size() == 4) std::memcpy(&got_item, reply.data() + 2, 2);
    Check(got_item == 22501, "0x0CDF returned exact item_id 22501");

    const size_t drops_before = app.drops().count();
    nage64::PacketWriter d82; d82.WriteU16(0x0D82); d82.WriteU16(22501); d82.WriteU16(225); d82.WriteU16(335); d82.WriteU32(5); d82.WriteU32(4001);
    Check(send_pkt(agent, d82) && recv_until_op(p2, 0x0C0A, reply) && reply.size() == 17, "0x0D82 spawned drop & broadcast 17B AreaDropWire");
    Check(app.drops().count() == drops_before + 1, "0x0D82 incremented GroundDropManager count");

    // c11) Promoted assembly-verified handlers (src/handlers_gameplay_core.cpp)
    //      Verify offline system_server error 0x03E8 on 0x0D2E / 0x0D24 / 0x0CE2 / 0x0C73, and 0x0C51 reason echo.
    {
        nage64::PacketWriter d2e; d2e.WriteU16(0x0D2E); d2e.WriteU32(4001);
        Check(send_pkt(p1, d2e) && recv_until_op(p1, 0x03E8, reply) && reply.size() == 4,
              "0x0D2E without system_server replied exact 0x03E8");

        nage64::PacketWriter c51; c51.WriteU16(0x0C51); c51.WriteU32(4001); c51.WriteU16(0x0055);
        uint16_t reason = 0;
        Check(send_pkt(p1, c51) && recv_until_op(p1, 0x0C51, reply) && reply.size() == 4,
              "0x0C51 buy reject replied 4B packet");
        if (reply.size() == 4) std::memcpy(&reason, reply.data() + 2, 2);
        Check(reason == 0x0055, "0x0C51 echoed exact reject reason 0x0055");

        nage64::PacketWriter d24; d24.WriteU16(0x0D24); d24.WriteU32(4001);
        Check(send_pkt(p1, d24) && recv_until_op(p1, 0x03E8, reply) && reply.size() == 4,
              "0x0D24 without system_server replied exact 0x03E8");

        nage64::PacketWriter c73; c73.WriteU16(0x0C73); c73.WriteU32(4001);
        Check(send_pkt(p1, c73) && recv_until_op(p1, 0x03E8, reply) && reply.size() == 4,
              "0x0C73 without system_server replied exact 0x03E8");

        nage64::PacketWriter ce2; ce2.WriteU16(0x0CE2); ce2.WriteU32(4001);
        Check(send_pkt(p1, ce2) && recv_until_op(p1, 0x03E8, reply) && reply.size() == 4,
              "0x0CE2 without system_server replied exact 0x03E8");

        // Register a mock system_server peer (type=1) and test 0x0D2E exact 6B fwd + 0x0D28 0x17A0 + 0x0C73 0x17A4
        SOCKET syssrv = connect_cli();
        Check(syssrv != INVALID_SOCKET, "Connected mock system_server");
        nage64::PacketWriter sys_reg;
        sys_reg.WriteU16(0x0004); sys_reg.WriteU16(77); sys_reg.WriteU8(nage64::server_type::kSystem);
        Check(send_pkt(syssrv, sys_reg), "Registered mock system_server");
        std::this_thread::sleep_for(std::chrono::milliseconds(30));

        nage64::PacketWriter d2e_extra; d2e_extra.WriteU16(0x0D2E); d2e_extra.WriteU32(4001); d2e_extra.WriteU32(0xDEADBEEF);
        Check(send_pkt(p1, d2e_extra) && recv_until_op(syssrv, 0x0D2E, reply) && reply.size() == 6,
              "0x0D2E forwarded exact 6B [0x0D2E][char_id] to system_server");

        nage64::PacketWriter d28_bad; d28_bad.WriteU16(0x0D28); d28_bad.WriteU32(4001); d28_bad.WriteU8(99);
        Check(send_pkt(p1, d28_bad) && recv_until_op(p1, 0x17A0, reply) && reply.size() == 4,
              "0x0D28 unknown targetmap replied exact 0x17A0");

        nage64::PacketWriter c73_short; c73_short.WriteU16(0x0C73); c73_short.WriteU32(4001);
        Check(send_pkt(p1, c73_short) && recv_until_op(p1, 0x17A4, reply) && reply.size() == 4,
              "0x0C73 short payload replied exact 0x17A4");

        nage64::PacketWriter c73_ok; c73_ok.WriteU16(0x0C73); c73_ok.WriteU32(4001); c73_ok.WriteU8(3);
        Check(send_pkt(p1, c73_ok) && recv_until_op(syssrv, 0x0C73, reply) && reply.size() == 7,
              "0x0C73 valid payload forwarded to system_server");

        nage64::PacketWriter ee9_short; ee9_short.WriteU16(0x0EE9); ee9_short.WriteU32(4001);
        Check(send_pkt(p1, ee9_short) && recv_until_op(p1, 0x17A4, reply) && reply.size() == 4,
              "0x0EE9 short payload replied exact 0x17A4");

        nage64::PacketWriter ee9_ok; ee9_ok.WriteU16(0x0EE9); ee9_ok.WriteU32(4001); ee9_ok.WriteU8(2);
        Check(send_pkt(p1, ee9_ok) && recv_until_op(syssrv, 0x0EE9, reply) && reply.size() == 7,
              "0x0EE9 valid payload forwarded to system_server");

        nage64::PacketWriter cc3_short; cc3_short.WriteU16(0x0CC3); cc3_short.WriteU32(4001);
        Check(send_pkt(p1, cc3_short) && recv_until_op(p1, 0x17CB, reply) && reply.size() == 4,
              "0x0CC3 short payload replied exact 0x17CB");

        nage64::PacketWriter d21; d21.WriteU16(0x0D21); d21.WriteU32(4001);
        Check(send_pkt(p1, d21) && recv_until_op(syssrv, 0x0D21, reply) && reply.size() == 6,
              "0x0D21 forwarded to system_server");

        ::closesocket(syssrv);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    // c12) Exact live wire replay from N-Age 9.0 map30/map31 captures
    //      0x0004 (4B port=5001/7001), 0x0CB2 -> 0x0BE0 (6B), 0x0005 (7B), 0x0006 (6B), 0x0BFB (4B)
    {
        SOCKET live_sys = connect_cli();
        SOCKET live_agt = connect_cli();
        Check(live_sys != INVALID_SOCKET && live_agt != INVALID_SOCKET, "Connected live-replay sys & agent peers");

        nage64::PacketWriter hs_sys; hs_sys.WriteU16(0x0004); hs_sys.WriteU16(5001);
        nage64::PacketWriter hs_agt; hs_agt.WriteU16(0x0004); hs_agt.WriteU16(7001);
        Check(send_pkt(live_sys, hs_sys) && send_pkt(live_agt, hs_agt), "Sent live 4B 0x0004 port handshakes");
        std::this_thread::sleep_for(std::chrono::milliseconds(30));

        nage64::PeerServerInfo pinfo{};
        Check(app.peers().FindById(5001, pinfo) && pinfo.type == nage64::server_type::kSystem,
              "Live 4B 0x0004(5001) inferred kSystem");
        Check(app.peers().FindById(7001, pinfo) && pinfo.type == nage64::server_type::kAgent,
              "Live 4B 0x0004(7001) inferred kAgent");

        // Exact captured 0x0CB2: b2 0c 94 1a 06 00 (char_id 400020) -> forwards exact 0x0BE0: e0 0b 94 1a 06 00
        const uint8_t raw_cb2[] = {0xB2, 0x0C, 0x94, 0x1A, 0x06, 0x00};
        const uint8_t exp_be0[] = {0xE0, 0x0B, 0x94, 0x1A, 0x06, 0x00};
        nage64::PacketWriter cb2; cb2.WriteBytes(raw_cb2);
        Check(send_pkt(live_sys, cb2) && recv_until_op(live_agt, 0x0BE0, reply) &&
              reply.size() == 6 && std::memcmp(reply.data(), exp_be0, 6) == 0,
              "Live 0x0CB2 relayed exact 6B 0x0BE0 (e00b941a0600) to agent_server");

        // Exact captured 0x0BFB: fb 0b 03 00 -> relays exact 4B to agent_server
        const uint8_t raw_bfb[] = {0xFB, 0x0B, 0x03, 0x00};
        nage64::PacketWriter bfb; bfb.WriteBytes(raw_bfb);
        Check(send_pkt(live_sys, bfb) && recv_until_op(live_agt, 0x0BFB, reply) &&
              reply.size() == 4 && std::memcmp(reply.data(), raw_bfb, 4) == 0,
              "Live 0x0BFB relayed exact 4B (fb0b0300) to agent_server");

        // Exact captured 0x0005: 05 00 01 94 1a 06 00 -> forwarded to system_server
        const uint8_t raw_005[] = {0x05, 0x00, 0x01, 0x94, 0x1A, 0x06, 0x00};
        nage64::PacketWriter w005; w005.WriteBytes(raw_005);
        Check(send_pkt(live_agt, w005) && recv_until_op(live_sys, 0x0005, reply) &&
              reply.size() == 7 && std::memcmp(reply.data(), raw_005, 7) == 0,
              "Live 0x0005 forwarded exact 7B (050001941a0600) to system_server");

        // Exact captured 0x0006: 06 00 94 1a 06 00 -> clears player & forwards to system_server
        app.world().AddOrMovePlayer({400020, 0, "oooooh", 100});
        const uint8_t raw_006[] = {0x06, 0x00, 0x94, 0x1A, 0x06, 0x00};
        nage64::PacketWriter w006; w006.WriteBytes(raw_006);
        Check(send_pkt(live_agt, w006) && recv_until_op(live_sys, 0x0006, reply) &&
              reply.size() == 6 && std::memcmp(reply.data(), raw_006, 6) == 0,
              "Live 0x0006 forwarded exact 6B (0600941a0600) to system_server");
        nage64::PlayerEntity gone{};
        Check(!app.world().GetPlayerCopy(400020, gone), "Live 0x0006 removed pending player 400020");

        ::closesocket(live_sys);
        ::closesocket(live_agt);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    // c13) Live system_server boot-table stream replay (exact captured headers + 758 x 0x0D5B)
    {
        SOCKET bsys = connect_cli();
        Check(bsys != INVALID_SOCKET, "Connected mock system_server for boot-table replay");

        // Register as system_server (type inferred kSystem -> rate-limit exempt for 758-frame boot burst!)
        nage64::PacketWriter bhs; bhs.WriteU16(0x0004); bhs.WriteU16(5001);
        Check(send_pkt(bsys, bhs), "Registered mock system_server via 4B 0x0004(5001)");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        // 0x0EF0 (758) + 758 x 0x0D5B (10B) + 0x0EF1 (2B)
        nage64::PacketWriter ef0; ef0.WriteBytes(std::array<uint8_t, 4>{0xF0, 0x0E, 0xF6, 0x02});
        Check(send_pkt(bsys, ef0), "Sent live 0x0EF0 (expected=758)");
        const uint8_t raw_d5b[] = {0x5B, 0x0D, 0x01, 0x00, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00};
        for (int i = 0; i < 758; ++i) {
            nage64::PacketWriter d5b; d5b.WriteBytes(raw_d5b);
            if (!send_pkt(bsys, d5b)) break;
        }
        nage64::PacketWriter ef1; ef1.WriteU16(0x0EF1);
        Check(send_pkt(bsys, ef1), "Sent live 0x0EF1 end marker");

        // Exact captured scalar headers
        nage64::PacketWriter e1a; e1a.WriteBytes(std::array<uint8_t, 4>{0x1A, 0x0E, 0x16, 0x49}); // 18710
        nage64::PacketWriter e85; e85.WriteBytes(std::array<uint8_t, 5>{0x85, 0x0E, 0x1F, 0x10, 0x49}); // 31, 18704
        nage64::PacketWriter d83; d83.WriteBytes(std::array<uint8_t, 3>{0x83, 0x0D, 0x11}); // 17 drop groups
        nage64::PacketWriter d85; d85.WriteU16(0x0D85);
        nage64::PacketWriter ed6; ed6.WriteBytes(std::array<uint8_t, 3>{0xD6, 0x0E, 0x06}); // 6 special drops
        nage64::PacketWriter ed8; ed8.WriteU16(0x0ED8);
        nage64::PacketWriter dfd; dfd.WriteBytes(std::array<uint8_t, 18>{
            0xFD, 0x0D, 0x40, 0x42, 0x0F, 0x00, 0x80, 0x84, 0x1E, 0x00, 0x40, 0x42, 0x0F, 0x00, 0xCC, 0xCC, 0xCC, 0xCC
        });
        nage64::PacketWriter d3c; d3c.WriteU16(0x0D3C); d3c.WriteU16(20);
        nage64::PacketWriter db5; db5.WriteU16(0x0DB5); db5.WriteU16(6);
        nage64::PacketWriter f96; f96.WriteU16(0x0F96); f96.WriteU16(200);
        nage64::PacketWriter d5c; d5c.WriteU16(0x0D5C); d5c.WriteU16(3);
        d5c.WriteU32(0); d5c.WriteU32(1'000'000); d5c.WriteU32(2'000'000);

        Check(send_pkt(bsys, e1a) && send_pkt(bsys, e85) && send_pkt(bsys, d83) && send_pkt(bsys, d85) &&
              send_pkt(bsys, ed6) && send_pkt(bsys, ed8) && send_pkt(bsys, dfd) && send_pkt(bsys, d3c) &&
              send_pkt(bsys, db5) && send_pkt(bsys, f96) && send_pkt(bsys, d5c),
              "Sent live boot-table headers");

        // Wait briefly for IOCP workers to process all 758 streaming chunks + trailing headers
        for (int wait = 0; wait < 80; ++wait) {
            bool done = false;
            {
                std::lock_guard<std::mutex> lock(app.services().inv_mutex);
                const auto& bt = app.services().boot_tables;
                done = bt.d5b_complete && bt.d5c_thresholds.size() == 3 &&
                       bt.round_exp_count == 200 && bt.crime_table_count == 20 && bt.license_table_count == 6;
            }
            if (done) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        {
            std::lock_guard<std::mutex> lock(app.services().inv_mutex);
            const auto& bt = app.services().boot_tables;
            Check(bt.expected_d5b_entries == 758 && bt.received_d5b_entries == 758 && bt.d5b_complete,
                  "Boot replay parsed all 758/758 0x0D5B chunks + 0x0EF1");
            Check(bt.expected_item_count == 18710 && bt.map_count == 31 && bt.prod_item_count == 18704,
                  "Boot replay matched SQL iteminfo=18710 and maps=31");
            Check(bt.drop_group_count == 17 && bt.drop_table_complete && bt.special_drop_count == 6 && bt.special_drop_complete,
                  "Boot replay matched drop_groups=17 and special_drops=6");
            Check(bt.crime_table_count == 20 && bt.license_table_count == 6 && bt.round_exp_count == 200,
                  "Boot replay parsed crime=20, license=6, round_exp=200");
            Check(bt.shout_costs[0] == 1'000'000 && bt.shout_costs[1] == 2'000'000 && bt.shout_costs[2] == 1'000'000,
                  "Boot replay parsed exact 0x0DFD shout costs (1M/2M/1M)");
            Check(bt.d5c_thresholds.size() == 3 && bt.d5c_thresholds[0] == 0 && bt.d5c_thresholds[2] == 2'000'000,
                  "Boot replay parsed exact 0x0D5C thresholds");
        }
        ::closesocket(bsys);
    }

    //  d) CleanupPlayerState releases all per-character volatile maps
    app.services().CleanupPlayerState(4001);
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        Check(!app.services().bags.contains(4001) && !app.services().hand_items.contains(4001) &&
              !app.services().crime_scores.contains(4001) && !app.services().mounts.contains(4001) &&
              !app.services().money_balances.contains(4001),
              "CleanupPlayerState freed volatile player state");
    }

    // 10. 0x0401 removes peer server
    nage64::PacketWriter rm;
    rm.WriteU16(0x0401); rm.WriteU16(88);
    Check(send_pkt(agent, rm), "Sent 0x0401 remove peer");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    Check(app.peers().count() == 0, "PeerRegistry removed server id=88");

    ::closesocket(agent);
    ::closesocket(p1);
    ::closesocket(p2);
    app.Stop();
}

void TestCharacterStoreAndSqlGuards() {
    // 1. Safe clamping helpers for legacy SQL int/smallint columns
    Check(nage64::ClampLegacyMoney(5'000'000'000ULL) == INT32_MAX, "ClampLegacyMoney clamps u64 > INT32_MAX");
    Check(nage64::ClampLegacyMoney(12345ULL) == 12345, "ClampLegacyMoney preserves in-range value");
    Check(nage64::ClampLegacyCoord(50000.0f) == 32767, "ClampLegacyCoord clamps positive overflow");
    Check(nage64::ClampLegacyCoord(-50000.0f) == -32768, "ClampLegacyCoord clamps negative overflow");
    Check(nage64::ClampLegacyCoord(std::numeric_limits<float>::quiet_NaN()) == 0, "ClampLegacyCoord handles NaN");

    // 2. CharacterRecord <-> PlayerEntity mapping
    nage64::CharacterRecord rec{};
    rec.char_id = 777;
    rec.char_name = "TestHero";
    rec.char_no = 2;
    rec.level = 298;
    rec.exp = 9'876'543'210ULL;
    rec.money = 5'000'000'000ULL;
    rec.hp = 12000;
    rec.sp = 4500;
    rec.cmap = 4;
    rec.x = 120; rec.y = 3; rec.z = 240;
    nage64::PlayerEntity pe{};
    nage64::ApplyRecordToPlayer(rec, pe);
    Check(pe.char_id == 777 && pe.level == 298 && pe.money == 5'000'000'000ULL && pe.map_id == 4,
          "ApplyRecordToPlayer mapped 64-bit economy and coordinates");
    pe.money += 250;
    pe.pos.x = 155.9f;
    nage64::UpdateRecordFromPlayer(pe, rec);
    Check(rec.money == 5'000'000'250ULL && rec.x == 155, "UpdateRecordFromPlayer preserved 64-bit money");

    // 3. Versioned CharSnapshotV1 round-trip + CRC32 tamper detection
    nage64::CharSnapshotV1 snap{};
    snap.char_id = 777;
    snap.timestamp_ms = 1798700000123ULL;
    snap.level = 298;
    snap.exp = 9'876'543'210ULL;
    snap.money = 8'888'888'888ULL;
    snap.bank_money = 12'345'678'901ULL;
    snap.hp = 12000; snap.max_hp = 15000;
    snap.sp = 4500; snap.max_sp = 6000;
    snap.map_id = 4;
    snap.pos = {155.5f, 3.0f, 240.25f};
    snap.buffs[0] = {777, 12, 7, 1, 5, 1.5f, 90000, 1000};
    snap.bag.push_back({1000000001ULL, 22501, 250, 10, 500, 500, 0xCAFEBABEu});
    snap.equip.push_back({1000000002ULL, 40100, 1, 10, 999, 999, 0x12345678u});
    snap.storage.push_back({1000000003ULL, 60010, 50, 9, 100, 100, 7});
    snap.qinv.push_back({1000000004ULL, 1001, 99, 0, 1, 1, 0});

    auto blob = nage64::SerializeCharSnapshot(snap);
    nage64::CharSnapshotV1 restored{};
    std::string err;
    Check(nage64::DeserializeCharSnapshot(blob, restored, err), "CharSnapshotV1 deserialized cleanly");
    Check(restored.char_id == 777 && restored.money == 8'888'888'888ULL && restored.bank_money == 12'345'678'901ULL,
          "CharSnapshotV1 preserved full 64-bit money & bankmoney");
    Check(restored.bag.size() == 1 && restored.bag[0].upgrade_level == 10 && restored.bag[0].serial == 1000000001ULL &&
          restored.bag[0].options == 0xCAFEBABEu && restored.equip[0].upgrade_level == 10 &&
          restored.buffs[0].remain_ms == 90000,
          "CharSnapshotV1 preserved +10 items, 64-bit serials, options, and buffs");

    // Corrupt one payload byte -> CRC32 must reject
    auto bad = blob;
    bad[14] ^= 0xFFu;
    Check(!nage64::DeserializeCharSnapshot(bad, restored, err), "CharSnapshotV1 rejected tampered CRC32");

    // File save/load round-trip
    const auto tmp = std::filesystem::temp_directory_path() / "nage64_test_char_777.ng64";
    Check(nage64::SaveCharSnapshotFile(tmp.string(), snap, err), "SaveCharSnapshotFile succeeded");
    nage64::CharSnapshotV1 from_file{};
    Check(nage64::LoadCharSnapshotFile(tmp.string(), from_file, err) && from_file.char_id == 777 &&
          from_file.storage.size() == 1 && from_file.qinv.size() == 1,
          "LoadCharSnapshotFile round-tripped cleanly");
    std::error_code ec;
    std::filesystem::remove(tmp, ec);

    // 4. SQL query builders + read-only write safety guard
    const std::string q_sel = nage64::DatabaseOdbc::SqlSelectCharacterById();
    const std::string q_upd = nage64::DatabaseOdbc::SqlUpdateCharacterScalars();
    const std::string q_blb = nage64::DatabaseOdbc::SqlUpdateCharacterBlobs();
    Check(q_sel.find("WITH (NOLOCK)") != std::string::npos && q_sel.find("[Int]") != std::string::npos &&
          q_sel.find("charPropID = ?") != std::string::npos && q_sel.find("iitem_") != std::string::npos,
          "SqlSelectCharacterById uses WITH (NOLOCK), [Int], parameter, and binary columns");
    Check(q_upd.find("[Int]=?") != std::string::npos && q_upd.find("WHERE charPropID = ?") != std::string::npos,
          "SqlUpdateCharacterScalars is parameterized and quotes [Int]");
    Check(q_blb.find("iitem_=?") != std::string::npos && q_blb.find("quest_in=?") != std::string::npos,
          "SqlUpdateCharacterBlobs is parameterized across all 17 binary columns");

    nage64::Logger log;
    nage64::DatabaseOdbc db(log);
    Check(!db.allow_writes(), "DatabaseOdbc defaults to read-only (allow_writes=false)");
    Check(!db.SaveCharacterScalars(rec, err) && err.find("read-only") != std::string::npos,
          "SaveCharacterScalars blocked while read-only");
    db.set_allow_writes(true);
    rec.has_blobs = false;
    Check(!db.SaveCharacterBlobs(rec, err) && err.find("has_blobs") != std::string::npos,
          "SaveCharacterBlobs refuses to overwrite binary columns when has_blobs=false");

    // Verify odbc_allow_writes default=false in config
    nage64::MapServerConfig cfg{};
    Check(!cfg.odbc_allow_writes, "MapServerConfig::odbc_allow_writes defaults to false");
}

void TestGameplayV2AndSocialEndToEnd() {
    // 1. Direct SocialManager atomic trade rollback test (insufficient funds -> zero state loss)
    {
        nage64::SocialManager sm;
        nage64::InventoryContainer ba(30), bb(30);
        ba.Place(0, {111, 22501, 1, 9});
        bb.Place(0, {222, 40100, 1, 10});
        uint64_t ma = 5'000'000'000ULL;
        uint64_t mb = 100ULL;
        const uint32_t tid = sm.OpenTrade(1, 2);
        bool both = false;
        Check(tid != 0 && sm.AddTradeOfferSlot(tid, 1, 0) && sm.SetTradeOfferMoney(tid, 1, 2'000'000'000ULL) &&
              sm.AddTradeOfferSlot(tid, 2, 0) && sm.SetTradeOfferMoney(tid, 2, 500ULL) &&
              sm.SetTradeReady(tid, 1, true, both) && sm.SetTradeReady(tid, 2, true, both) && both,
              "SocialManager trade setup & both-ready");
        std::string err;
        Check(!sm.CommitTradeAtomic(tid, ba, ma, bb, mb, err) && err.find("funds") != std::string::npos,
              "CommitTradeAtomic rejected insufficient funds");
        Check(ba.HasItem(0) && ba.Get(0)->serial == 111 && bb.HasItem(0) && bb.Get(0)->serial == 222 &&
              ma == 5'000'000'000ULL && mb == 100ULL,
              "CommitTradeAtomic rolled back with zero item/money loss");
        // Fix money -> commit succeeds atomically preserving 64-bit balances & +10 upgrade
        mb = 1000ULL;
        Check(sm.CommitTradeAtomic(tid, ba, ma, bb, mb, err), "CommitTradeAtomic succeeded");
        Check(ba.Get(0)->serial == 222 && ba.Get(0)->upgrade_level == 10 &&
              bb.Get(0)->serial == 111 && bb.Get(0)->upgrade_level == 9 &&
              ma == 3'000'000'500ULL && mb == 2'000'000'500ULL,
              "CommitTradeAtomic swapped +9/+10 items and 64-bit money cleanly");
    }

    // 2. Full IOCP TCP multi-client E2E: Move, Party, Boss Kill -> EXP share -> Drop, Buff 0x2898, Upgrade +10, Guild, Chat
    nage64::MapServerConfig cfg{};
    cfg.log_to_console = false;
    cfg.log_file.clear();
    cfg.max_upgrade_level = 10;
    nage64::MapServerApp app(cfg);
    Check(app.Start(true), "Started MapServerApp for Phase 2 gameplay E2E");

    auto connect_cli = [&]() -> SOCKET {
        SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(app.bound_port());
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            ::closesocket(s);
            return INVALID_SOCKET;
        }
        DWORD tv = 1500;
        ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
        return s;
    };
    auto send_pkt = [](SOCKET s, const nage64::PacketWriter& pw) -> bool {
        std::vector<uint8_t> frame;
        if (!pw.BuildFrame(frame)) return false;
        return ::send(s, reinterpret_cast<const char*>(frame.data()), static_cast<int>(frame.size()), 0) == static_cast<int>(frame.size());
    };
    auto recv_until = [](SOCKET s, uint16_t want_op, std::vector<uint8_t>& out) -> bool {
        for (int tries = 0; tries < 25; ++tries) {
            uint8_t hdr[2]{};
            int got = 0;
            while (got < 2) {
                int n = ::recv(s, reinterpret_cast<char*>(hdr + got), 2 - got, 0);
                if (n <= 0) return false;
                got += n;
            }
            const uint16_t len = static_cast<uint16_t>(hdr[0]) | (static_cast<uint16_t>(hdr[1]) << 8);
            out.assign(len, 0);
            got = 0;
            while (got < len) {
                int n = ::recv(s, reinterpret_cast<char*>(out.data() + got), len - got, 0);
                if (n <= 0) return false;
                got += n;
            }
            if (out.size() >= 2) {
                const uint16_t op = static_cast<uint16_t>(out[0]) | (static_cast<uint16_t>(out[1]) << 8);
                if (op == want_op) return true;
            }
        }
        return false;
    };

    SOCKET c1 = connect_cli();
    SOCKET c2 = connect_cli();
    Check(c1 != INVALID_SOCKET && c2 != INVALID_SOCKET, "Connected 2 gameplay E2E clients");
    std::vector<uint8_t> reply;

    nage64::PacketWriter l1; l1.WriteU16(0x0BD1); l1.WriteU32(9001); l1.WriteU16(200);
    l1.WriteFloat(100.0f); l1.WriteFloat(0.0f); l1.WriteFloat(100.0f);
    nage64::PacketWriter l2; l2.WriteU16(0x0BD1); l2.WriteU32(9002); l2.WriteU16(200);
    l2.WriteFloat(105.0f); l2.WriteFloat(0.0f); l2.WriteFloat(105.0f);
    Check(send_pkt(c1, l1) && recv_until(c1, 0x0BD1, reply), "Player 9001 entered world");
    Check(send_pkt(c2, l2) && recv_until(c2, 0x0BD1, reply), "Player 9002 entered world");

    // 0xFE01 Move AOI broadcast
    nage64::PacketWriter mv; mv.WriteU16(0xFE01); mv.WriteU32(9001);
    mv.WriteFloat(102.0f); mv.WriteFloat(0.0f); mv.WriteFloat(102.0f);
    Check(send_pkt(c1, mv) && recv_until(c2, 0xFE01, reply) && reply.size() == 18,
          "0xFE01 Move broadcast reached nearby player 9002");

    // 0xFE05 Party create & join
    nage64::PacketWriter pc; pc.WriteU16(0xFE05); pc.WriteU32(9001); pc.WriteU8(0);
    Check(send_pkt(c1, pc) && recv_until(c1, 0xFE05, reply) && reply.size() == 8 && reply[3] == 1,
          "0xFE05 Party created");
    uint32_t party_id = 0; std::memcpy(&party_id, reply.data() + 4, 4);
    nage64::PacketWriter pj; pj.WriteU16(0xFE05); pj.WriteU32(9002); pj.WriteU8(1); pj.WriteU32(party_id);
    Check(send_pkt(c2, pj) && recv_until(c2, 0xFE05, reply) && reply[3] == 1,
          "0xFE05 Player 9002 joined party");

    // 0xFE02 Boss attack -> kill -> shared EXP across 2 party members + 0x0C0A drop
    app.data().SetDropRows({{55, 22501, 10000000, 0, 0, 0}});
    nage64::NpcTemplate tpl{};
    tpl.prop_id = 39502; tpl.hp = 100; tpl.dp = 0; tpl.exp = 1000; tpl.drop_group_id = 55;
    const uint32_t boss_id = app.bosses().SpawnBoss(tpl, {102.0f, 0.0f, 102.0f});
    nage64::PacketWriter atk; atk.WriteU16(0xFE02); atk.WriteU32(9001); atk.WriteU32(boss_id);
    atk.WriteI32(500); atk.WriteFloat(1.0f); atk.WriteU32(0);
    Check(send_pkt(c1, atk) && recv_until(c2, 0xFE02, reply) && reply.size() == 26 && reply[12] == 1,
          "0xFE02 Boss kill broadcast reached party member 9002");
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        Check(app.services().exp_balances[9001] == 500 && app.services().exp_balances[9002] == 500,
              "0xFE02 split boss EXP 500/500 across party");
    }

    // 0xFE03 Buff cast -> exact 26B 0x2898 broadcast
    nage64::PacketWriter bf; bf.WriteU16(0xFE03); bf.WriteU32(9001); bf.WriteU32(9002);
    bf.WriteU8(12); bf.WriteU8(7); bf.WriteU8(31); bf.WriteU8(5); bf.WriteFloat(1.5f); bf.WriteI32(5000);
    Check(send_pkt(c1, bf) && recv_until(c2, 0x2898, reply) && reply.size() == 26,
          "0xFE03 Buff cast broadcast exact 26B 0x2898 packet");

    // 0xFE04 Upgrade +0 -> +10 rule test (guaranteed success seed)
    app.data().SetUpgradeProbs({{9, 100, 0, 100, 101, 101, 102, 102, 1000}});
    {
        std::lock_guard<std::mutex> lock(app.services().inv_mutex);
        app.services().GetOrCreateBag(9001).Place(3, {777, 40100, 1, 9});
        app.services().money_balances[9001] = 5000;
    }
    nage64::PacketWriter upg; upg.WriteU16(0xFE04); upg.WriteU32(9001); upg.WriteU8(3); upg.WriteU32(42);
    Check(send_pkt(c1, upg) && recv_until(c1, 0xFE04, reply) && reply.size() == 20 && reply[7] == 0,
          "0xFE04 Upgrade +9 -> +10 succeeded with zero +7 ceiling");
    uint16_t new_lv = 0; std::memcpy(&new_lv, reply.data() + 10, 2);
    Check(new_lv == 10, "0xFE04 returned new_level == 10");

    // 0xFE07 Guild create & join + 0xFE08 Chat AOI
    nage64::PacketWriter gc; gc.WriteU16(0xFE07); gc.WriteU32(9001); gc.WriteU8(0); gc.WriteU32(0);
    gc.WriteFixedString("Nage64Guild", 16);
    Check(send_pkt(c1, gc) && recv_until(c1, 0xFE07, reply) && reply[3] == 1, "0xFE07 Guild created");

    nage64::PacketWriter ch; ch.WriteU16(0xFE08); ch.WriteU32(9001); ch.WriteU8(2);
    ch.WriteBytes(std::array<uint8_t, 2>{'H', 'i'});
    Check(send_pkt(c1, ch) && recv_until(c2, 0xFE08, reply) && reply.size() == 9, "0xFE08 Chat AOI reached player 9002");

    ::closesocket(c1);
    ::closesocket(c2);
    app.Stop();
}

void TestLegacyCharCodecParity() {
    // 1. Exact 60-byte PackedCodec.cs slot round-trip preserving unknown bytes [6..7],[10..55]
    std::array<uint8_t, 60> slot{};
    slot.fill(0xAA); // Sentinel unknown bytes that must survive untouched
    nage64::ItemInstance it{};
    it.item_id = 22501;
    it.serial = 0x12345678ULL;
    it.durability = 500;
    it.count = 150;
    it.max_durability = 255;
    nage64::EncodeLegacyItemSlot(it, slot);
    Check(slot[6] == 0xAA && slot[10] == 0xAA && slot[55] == 0xAA,
          "EncodeLegacyItemSlot preserved unknown bytes [6..7],[10..55]");
    const auto decoded = nage64::DecodeLegacyItemArray(slot, 1);
    Check(decoded.size() == 1 && decoded[0].item.item_id == 22501 &&
          decoded[0].item.serial == 0x12345678ULL && decoded[0].item.durability == 500 &&
          decoded[0].item.count == 150 && decoded[0].item.max_durability == 255,
          "DecodeLegacyItemArray matched PackedCodec.cs 60B offsets exactly");

    // 2. Exact live NAGE_TEST cid=400016 buff bytes:
    //    b_att=[2,1], b_effect=[10,11], b_value=[10.0f,10.0f], b_spd=[714000,717156]
    nage64::LegacyCharBlobs blobs{};
    blobs.b_att[0] = 2; blobs.b_att[1] = 1;
    blobs.b_effect[0] = 10; blobs.b_effect[1] = 11;
    const uint8_t v0[] = {0x00, 0x00, 0x20, 0x41};
    const uint8_t s0[] = {0x10, 0xE5, 0x0A, 0x00};
    const uint8_t s1[] = {0x64, 0xF1, 0x0A, 0x00};
    std::memcpy(blobs.b_value.data() + 0, v0, 4);
    std::memcpy(blobs.b_value.data() + 4, v0, 4);
    std::memcpy(blobs.b_spd.data() + 0, s0, 4);
    std::memcpy(blobs.b_spd.data() + 4, s1, 4);

    std::array<nage64::ActiveBuff, nage64::kMaxBuffSlots> buffs{};
    nage64::DecodeLegacyBuffs(blobs, buffs);
    Check(buffs[0].skill_type == 2 && buffs[0].effect == 10 && std::fabs(buffs[0].value - 10.0f) < 0.001f &&
          buffs[0].remain_ms == 714000 && buffs[1].effect == 11 && buffs[1].remain_ms == 717156,
          "DecodeLegacyBuffs decoded live NAGE_TEST cid=400016 buffs exactly");

    nage64::LegacyCharBlobs reencoded{};
    nage64::EncodeLegacyBuffs(buffs, reencoded);
    Check(reencoded.b_att == blobs.b_att && reencoded.b_effect == blobs.b_effect &&
          reencoded.b_value == blobs.b_value && reencoded.b_spd == blobs.b_spd,
          "EncodeLegacyBuffs round-tripped live NAGE_TEST buff blobs byte-for-byte");
}

void TestLegacyClientCryptoParity() {
    std::printf("== LegacyClientCrypto (N-Age 9.0 Wire Cipher) ==\n");

    // 1. Round-trip ALL 4 variants (0x10/0x20/0x40/0x80) x BOTH modes (1/3)
    //    x BOTH shuffle flags (enabled/disabled) x lengths 1..48 (covers aligned, tail 1/2/3, <5 dwords, >=5 dwords).
    const uint32_t variants[] = {0x10u, 0x20u, 0x40u, 0x80u};
    const uint32_t modes[] = {1u, 3u};
    const bool shuffles[] = {false, true};
    const std::array<uint32_t, 12> key = {
        0x12345678u, 0x9ABCDEF0u, 0x0FEDCBA9u, 0x87654321u,
        0x00112233u, 0x01234567u, 0x09876543u, 0x05555555u,
        0x00010001u, 0x00030003u, 0x00050005u, 0x00070007u,
    };
    int roundtrip_ok = 0;
    int roundtrip_total = 0;
    for (uint32_t m : modes) {
        for (uint32_t v : variants) {
            for (bool sh : shuffles) {
                nage64::LegacyClientCrypto cli, srv;
                const uint32_t sh_flag = sh ? nage64::LegacyClientCrypto::kShuffleEnabled
                                            : nage64::LegacyClientCrypto::kShuffleDisabled;
                cli.Init(m, v, sh_flag, key);
                const auto desc = cli.ExportDescriptor();
                Check(srv.InitFromDescriptor(desc), "InitFromDescriptor accepted exported 64B descriptor");
                for (size_t len = 1; len <= 48; ++len) {
                    std::vector<uint8_t> plain(len);
                    for (size_t i = 0; i < len; ++i) {
                        plain[i] = static_cast<uint8_t>((i * 37u + len * 13u + v) & 0xFFu);
                    }
                    std::vector<uint8_t> env, dec;
                    const bool s_ok = cli.SealEnvelope(plain, env);
                    const bool o_ok = s_ok && srv.OpenEnvelope(env, dec);
                    ++roundtrip_total;
                    if (o_ok && dec == plain) ++roundtrip_ok;
                }
            }
        }
    }
    Check(roundtrip_ok == roundtrip_total && roundtrip_total == 2 * 4 * 2 * 48,
          "All 768 cipher/mode/shuffle/length combinations round-tripped with LCG+CRC parity");

    // 2. Handshake 0x292B layout + CRC tamper rejection
    nage64::LegacyClientCrypto srv_hs, cli_hs;
    Check(srv_hs.InitServerRandom(0x20270101u, 0x80u, true), "InitServerRandom succeeded");
    const auto hs = srv_hs.BuildHandshakePacket();
    Check(hs.size() == 66 && hs[0] == 0x2B && hs[1] == 0x29 &&
          hs[2] == 3 && hs[6] == 0x80 && hs[10] == 0 && hs[14] == 0x00 && hs[15] == 0x10,
          "0x292B handshake packet matched login_server FUN_004027A0 66B layout");
    Check(cli_hs.InitFromDescriptor(std::span<const uint8_t>(hs.data() + 2, 64)),
          "Client parsed 0x292B descriptor");

    // Simulate real 0x2711 LOGIN_REQ (36 bytes) -> flip 1 byte -> must reject CRC
    std::vector<uint8_t> login_req(36, 0);
    login_req[0] = 0x11; login_req[1] = 0x27;
    login_req[2] = 6;    login_req[3] = 6;
    std::memcpy(login_req.data() + 4, "test64", 6);
    std::memcpy(login_req.data() + 20, "test64", 6);
    std::vector<uint8_t> env, dec;
    Check(cli_hs.SealEnvelope(login_req, env), "SealEnvelope encrypted 0x2711 LOGIN_REQ");
    env[0] ^= 0xFFu; // Tamper CRC byte
    Check(!srv_hs.OpenEnvelope(env, dec), "OpenEnvelope rejected tampered CRC byte");
}

void TestLegacyEnterWorldSnapshot() {
    std::printf("== LegacyEnterWorldSnapshot (0x2C + 0x0BD1 + 0xFE20) ==\n");
    Check(nage64::IsSafeNageTestConnStr("DRIVER={SQL Server};SERVER=.\\NAGE;DATABASE=NAGE_TEST;Trusted_Connection=yes;"),
          "IsSafeNageTestConnStr accepted NAGE_TEST");
    Check(!nage64::IsSafeNageTestConnStr("DRIVER={SQL Server};SERVER=.\\NAGE;DATABASE=NAGE;Trusted_Connection=yes;"),
          "IsSafeNageTestConnStr rejected live NAGE");

    nage64::CharacterRecord rec{};
    rec.char_id = 400016;
    rec.char_name = "Test64Hero";
    rec.char_no = 2;
    rec.level = 300;
    rec.cmap = 30;
    rec.x = 206;
    rec.y = 0;
    rec.z = 161;
    rec.hp = 9999;
    rec.sp = 4444;
    rec.exp = 1234567890123ULL;
    rec.money = 9000000000ULL;
    rec.bank_money = 50000000000ULL;
    rec.has_blobs = true;
    nage64::ItemInstance eq{};
    eq.item_id = 22501; eq.serial = 111; eq.count = 1;
    nage64::EncodeLegacyItemSlot(eq, std::span<uint8_t>(rec.blobs.eitem.data(), 60));
    rec.blobs.b_att[0] = 2;
    rec.blobs.b_effect[0] = 10;
    const float bval = 10.0f;
    const int32_t bspd = 714000;
    std::memcpy(rec.blobs.b_value.data(), &bval, 4);
    std::memcpy(rec.blobs.b_spd.data(), &bspd, 4);

    const auto sum = nage64::BuildCharSummary45(rec, 1);
    uint16_t sum_lv = 0;
    std::memcpy(&sum_lv, sum.raw.data() + 0x19, 2);
    Check(sum.raw.size() == 45 && sum.raw[0] == 1 && sum.raw[1] == 2 && sum.raw[6] == 1 &&
          sum_lv == 300 && sum.raw[0x1B] == 0 && sum.raw[0x1C] == 10 &&
          std::memcmp(sum.raw.data() + 0x1D, "Test64Hero", 10) == 0,
          "BuildCharSummary45 matched N-Age-Play.exe VA 0x0055212E..0x00552495 45B slot fields");

    const auto snap = nage64::BuildEnterWorldSnapshot(rec, true);
    Check(snap.x == 206 / 20.0f && snap.z == 161 / 20.0f, "CharInfo positions are world units times 20");
    const auto c32 = nage64::EncodeLegacyEnterWorld0C32(snap);
    uint16_t c32_lv = 0;
    std::memcpy(&c32_lv, c32.data() + 0x1A, 2);
    Check(c32[0x84] == 1, "0x0C32 trade level is never 0");
    Check(c32.size() == nage64::kLegacyEnterWorldSize && c32[0] == 0x32 && c32[1] == 0x0C &&
          c32_lv == 300 && c32[0x6F] == 10 && std::memcmp(c32.data() + 0x70, "Test64Hero", 10) == 0,
          "EncodeLegacyEnterWorld0C32 built 0x0C32 enter-world packet with level and name");
    Check(c32.size() == 0x0AC8u &&
          std::all_of(c32.begin() + nage64::kLegacyEnterWorldServerBytes, c32.end(), [](uint8_t b) { return b == 0; }),
          "0x0C32 covers the client's reads up to +0x0AC7 with zeros");
    Check(c32[0x06] == 0, "0x0C32 +0x06 is the facing direction, not map 30");
    Check(c32[0x10] == 0x10 && c32[0x11] == 0x20 && c32[0x12] == 0x20 && c32[0x13] == 0x20,
          "0x0C32 appearance uses the live new-character values");
    const auto armed = nage64::BuildSyntheticEnterWorldSnapshot(400016);
    const auto armed_c32 = nage64::EncodeLegacyEnterWorld0C32(armed);
    Check(nage64::EquippedWeaponId(armed) == 21001 && nage64::EquippedWeaponDurability(armed) == 7770 &&
          armed_c32[0x133] == 0x09 && armed_c32[0x134] == 0x52 && armed_c32[0x13B] == 0x5A && armed_c32[0x13C] == 0x1E &&
          armed_c32[0xBB] == 0 && armed_c32[0xF7] == 0, "the offline character holds a weapon in equipment slot 2");
    Check(nage64::EncodeSelCharMap271A(8) == std::vector<uint8_t>({0x1A, 0x27, 0x08}),
          "EncodeSelCharMap271A built [0x271A][map number]");
    Check(nage64::EncodeSelCharMap271A(0).empty() && nage64::EncodeSelCharMap271A(31).size() == 3 &&
          nage64::EncodeSelCharMap271A(32).empty(),
          "EncodeSelCharMap271A rejected map numbers the client has no file for");
    Check(nage64::BuildSyntheticEnterWorldSnapshot(1).x == 278.0f && nage64::BuildSyntheticEnterWorldSnapshot(1).z == 500.0f,
          "synthetic hero spawns at the Borbon login position");
    Check(sum.map_number == 30 && nage64::BuildSyntheticEnterWorldSnapshot(1).map_id == nage64::kLegacyMapBorbon,
          "char summary keeps cmap and the synthetic hero starts in Borbon");
    const auto bd1 = nage64::EncodeMapRegister0BD1(snap);
    Check(bd1.size() == 20 && bd1[0] == 0xD1 && bd1[1] == 0x0B,
          "EncodeMapRegister0BD1 built exact 20B 0x0BD1 frame");

    const auto pkt = nage64::EncodeEnterWorldSnapshotPacket(snap);
    nage64::EnterWorldSnapshot back{};
    Check(nage64::DecodeEnterWorldSnapshotPacket(pkt, back) &&
          back.from_database && back.char_id == 400016 && back.level == 300 &&
          back.money == 9000000000ULL && back.bank_money == 50000000000ULL &&
          back.equip_count == 1 && back.buffs[0].effect == 10 && back.buffs[0].remain_ms == 714000,
          "EnterWorldSnapshot 0xFE20 round-tripped 64-bit stats, item counts, and buffs");
}

void TestSpawnWorld() {
    const std::string head = "kind\tmap\tmodel\tname\thp\tx\tz\tdir\tcount\tradius\tspeed\n";
    std::vector<nage64::SpawnDef> defs;
    std::string err;
    Check(nage64::ParseSpawnTable(head + "npc\t1\t48\tKane\t57\t272\t502\t8\t1\t0\t2\n"
                                         "monster\t1\t11\tKelly\t300\t280\t480\t0\t3\t8\t2\r\n", defs, err) &&
          defs.size() == 2 && !defs[0].monster && defs[1].count == 3, "ParseSpawnTable read npc and monster rows");
    for (const char* bad : {"npc\t1\t35\tX\t57\t1\t1\t0\t1\t0\t2\n", "npc\t2\t48\tX\t57\t1\t1\t0\t1\t0\t2\n",
                            "npc\t1\t48\tX\t0\t1\t1\t0\t1\t0\t2\n", "npc\t1\t48\tX\t57\tnan\t1\t0\t1\t0\t2\n",
                            "npc\t1\t48\tX\t57\t1\t1\t0\t1\t0\n"}) {
        Check(!nage64::ParseSpawnTable(head + bad, defs, err) && !err.empty() && defs.size() == 2,
              "ParseSpawnTable rejected a bad row and kept the old table");
    }
    nage64::SpawnWorld world(7);
    world.Reset(defs, 0);
    Check(world.entities().size() == 4 && world.entities()[0].id == nage64::kTownNpcIdBase &&
          world.entities()[1].id == nage64::kRoamerIdBase, "SpawnWorld created one NPC and three monsters");

    // First 42 bytes of the live 0x0BE5 for this NPC, apart from stale bytes at +0x10 and +0x22
    const auto pkt = nage64::EncodeEntityAppear(world.entities()[0]);
    const uint8_t live[] = {0xE5, 0x0B, 0xF5, 0x0B, 0x01, 0x94, 0x35, 0x77, 0, 0, 0, 0, 0x30, 0x1F, 0x08, 0, 0, 0,
                            0x40, 0x15, 0x38, 0x27, 0x40, 0x15, 0x38, 0x27, 0x39, 0, 0, 0, 0x39, 0, 0, 0, 0, 0x30};
    Check(pkt.size() == 135 && std::equal(std::begin(live), std::end(live), pkt.begin()) &&
          pkt[0x42] == 4 && std::memcmp(pkt.data() + 0x43, "Kane", 4) == 0, "0x0BE5 matches the live NPC layout");
    Check(nage64::ToClientName("\xE0\xB8\x81") == "\xA1" && nage64::ToClientName("12345678901234567890").size() == 16,
          "names become cp874, 16 bytes at most");

    bool inside = true;
    size_t moves = 0;
    for (int64_t t = 200; t < 120'000; t += 200) {
        moves += world.Tick(t).size();
        for (const auto& e : world.entities()) {
            inside = inside && std::hypot(e.x - e.home_x, e.z - e.home_z) <= e.radius + 2.1f;
        }
    }
    Check(moves > 20 && inside, "monsters roam and stay inside their area");

    // Combat: NPCs cannot be hit, distance counts, a monster dies, disappears and comes back.
    const int64_t t0 = 200'000;
    nage64::WorldEntity* m = nullptr;
    const uint32_t mob = world.entities()[1].id;
    const auto pos = [&] { return std::pair{world.entities()[1].x, world.entities()[1].z}; };
    using Out = nage64::SpawnWorld::HitOutcome;
    Check(world.Aim(world.entities()[0].id, 1, 272, 502, m) == Out::Ignored && world.Aim(mob, 1, 100, 100, m) == Out::OutOfRange &&
          world.Aim(mob, 2, pos().first, pos().second, m) == Out::Ignored && m == nullptr, "invalid hits do nothing");
    Check(world.Aim(mob, 1, pos().first, pos().second, m) == Out::Hit && m->hp == 300, "a monster in range can be hit");
    world.Damage(*m, 77, 100, t0);
    world.Damage(*m, 78, 50, t0);
    world.Damage(*m, 77, 500, t0);
    Check(m->hp == 0 && m->dealt == std::vector<std::pair<uint32_t, uint32_t>>{{77, 250}, {78, 50}} &&
          world.Aim(mob, 1, pos().first, pos().second, m) == Out::Ignored, "damage is counted per player, and the dead cannot be hit");
    world.Tick(t0 + 1000);
    const bool corpse = !world.entities()[1].gone;
    world.Tick(t0 + nage64::kCorpseMs);
    const bool gone_now = world.entities()[1].gone && world.entities()[1].hp == 0;
    const int64_t back = t0 + std::max<int64_t>(nage64::kRespawnMs, world.entities()[1].stats.respawn_ms);
    world.Tick(back);
    Check(corpse && gone_now && !world.entities()[1].gone && world.entities()[1].hp == 300, "the body goes, then the monster respawns");
    const nage64::HitTarget two[] = {{0x11223344u, 7, false}, {0x55667788u, 0, false}};
    const auto hr = nage64::EncodeHitResult(two[0], 36, 2000, 7770);
    const auto ar = nage64::EncodeAreaResult(two, 36, 2000, 7770);
    Check(hr.size() == 26 && hr[17] == 7 && hr[21] == 0x5A && hr[22] == 0x1E && ar[13] == 0x5A && ar[14] == 0x1E && hr[23] == 0xD0 && nage64::EncodeHitSeen(1, two[0], 36).size() == 18 &&
          nage64::EncodeMissResult(1, 36, 0).size() == 11 && ar.size() == 41 && ar[4] == 2 && ar[29] == 0x88 &&
          nage64::EncodeAreaSeen(1, two, 36).size() == 34, "combat packets have the client's layout");

    std::vector<const nage64::WorldEntity*> all;
    for (const auto& e : world.entities()) all.push_back(&e);
    nage64::EntityView view;
    Check(nage64::RefreshView(view, 1, 1, 278, 500, all).size() == 4 &&
          nage64::RefreshView(view, 1, 1, 278, 500, all).empty(), "nearby entities appear once");
    const auto gone = nage64::RefreshView(view, 1, 1, 100, 100, all);
    Check(gone.size() == 4 && gone[0].size() == 6 && gone[0][0] == 0xE6 && view.known.empty(), "far entities are removed");
}

// Small tables with the rows the checks below need; values are the game's own.
nage64::CombatTables CombatFixture() {
    nage64::CombatTables t;
    std::string e;
    std::string levels = "level\tnext_exp\n1\t19\n2\t26\n3\t60\n4\t100\n";
    std::string skills = "level\tgain_martial\tgain_dodge\tgain_brandish\tgain_tactic\tgain_chakra\tgain_prana\tgain_luck\t"
                         "prob_martial\tprob_brandish\tprob_chakra\tprob_prana\tprob_tactic\n";
    for (int i = 0; i <= 100; ++i) skills += std::to_string(i) + "\t30592\t57600\t42112\t4000\t23872\t23872\t100000\t15\t20\t20\t20\t15\n";
    Check(t.ParseMonsters("name\tmodel\thp\tlevel\texp\tap\tmax_addap\tdp\tdodge\tmartial\tfind\trun\tattack_ms\trespawn_ms\tflee\tdrops\tboss_drops\tno_counter\tskills\n"
                          "Wolf\t11\t300\t5\t40\t20\t5\t3\t10\t0\t10\t8\t2000\t15000\t0\t1\t0\t0\t-\n"
                          "Wolf\t11\t900\t9\t90\t20\t5\t3\t10\t0\t0\t0\t2000\t15000\t0\t2\t0\t0\t-\n"
                          "Boss\t48\t1000\t50\t90\t100\t5\t3\t10\t0\t10\t20\t1000\t11000000\t0\t0\t4\t1\t45:2:0:0:0:0:30:0,78:1:0:7:60:40:6:1,49:0:3:9:10:10:3:0\n", e) &&
          t.ParseLevels(levels, e) && t.ParseSkills(skills, e) &&
          t.ParseActs("act\tspecial\tskill\tneed_level\tadd_ap\tmin_ap\tcrit_bonus\tcrit_chance\n36\t0\t0\t0\t1\t85\t50\t20\n60\t0\t2\t0\t1\t100\t0\t0\n", e) &&
          t.ParseItemStats("item\tattack\tdefence\tstr\tdex\tint\tesp\tspt\thp\tsp\tstm\tap\tdp\tmartial\tbrandish\tdodge\ttactic\tchakra\tprana\t"
                           "hit_pct\tdef_pct\tap_pct\tratio\tuse_hp\tuse_sp\tuse_stm\n"
                           "21001\t10\t0\t2\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\n"
                           "11001\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t80\t0\t100\n", e) &&
          t.ParseDrops("group\titem\tprob\tmin\tmax\n1\t45001\t10000000\t50\t60\n2\t21001\t10000000\t0\t0\n", e), "combat tables load");
    Check(!t.ParseLevels("level\tnext_exp\n2\t5\n", e) && !t.ParseActs("act\n", e) && t.NextExp(3) == 60 && t.NextExp(5) == 0,
          "a bad combat table keeps the old one");
    return t;
}

void TestSpecialRules() {
    using namespace nage64;
    auto t = CombatFixture();
    std::string e;
    const std::string header =
        "skill\tno\tkind\tpassive\ttree\ttarget\tneed_level\tneed_blv\tblv_step\tmax_level\teffect\tmax_delay\tap\tap_up\tdp_up\tspeed_up\t"
        "sp\tsp_up\tcool\tcool_up\tlength\tlength_up\tscope\tscope_up\tdice\tdice_up\tneeds\teffects\n";
    const std::string rows =
        "2\t1\t0\t0\t0\t0\t20\t0\t1\t10\t11\t100000\t0\t1\t0\t0\t0\t5\t50000\t5000\t0\t0\t0\t0\t90\t0\t-\t-\n"
        "2\t3\t0\t0\t0\t0\t30\t0\t1\t2\t0\t0\t0\t0.09\t0\t0\t15\t3\t0\t0\t3\t0\t0\t0\t200\t5\t-\t-\n"
        "2\t4\t0\t0\t0\t0\t30\t0\t1\t10\t16\t0\t0\t0\t0\t0\t45\t0\t2000\t500\t1\t0\t0\t0\t80\t0\t-\t-\n"
        "6\t1\t0\t0\t1\t1\t20\t7\t1\t10\t0\t0\t41\t4\t0\t0\t35\t3\t1500\t0\t10\t0.2\t0\t0\t150\t5\t-\t-\n"
        "6\t2\t0\t0\t1\t1\t20\t9\t2\t10\t0\t0\t80\t5\t0\t0\t35\t3\t1000\t100\t10\t0.2\t6\t0\t10\t5\t1:2\t6:1:80:2:1:1:5000:1000:5,8:3:0:0:1:1:5000:1000:7\n"
        "6\t6\t0\t1\t1\t1\t20\t9\t2\t10\t0\t0\t0\t2\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t-\t-\n";
    Check(t.ParseSpecials(header + rows, e) && t.FindSpecial(6, 2)->effects.size() == 2 && t.FindSpecial(6, 2)->effects[0].clears == std::vector<uint8_t>{5} &&
          t.FindSpecial(6, 3) == nullptr, "specials load");
    Check(!t.ParseSpecials(header + rows + rows, e) && t.FindSpecial(2, 1) != nullptr, "a special listed twice keeps the old table");

    Progress p{};
    p.job = 2; p.level = 10; p.str = 20; p.dex = 20; p.hp = 50; p.sp = 40;
    p.skill_exp[2] = 20'000'000;
    Check(SpecialPointTotal(p) == 1 && GrantSpecialPoints(p) && p.sk_points == 1 && !GrantSpecialPoints(p), "the first point comes at weapon skill 20");
    p.skill_exp[2] = 41'000'000;
    Check(SpecialPointTotal(p) == 23, "a point a level, two for even ones from 40");
    p.skill_exp[2] = 100'000'000; p.level = 300; p.hero = 1;
    Check(SpecialPointTotal(p) == 232, "232 points are the most");
    p.skill_exp[2] = 20'000'000; p.level = 10; p.hero = 0;
    const auto learn = [&](uint8_t no) { return *HandleLearnSpecial(p, t, std::vector<uint8_t>{0x5E, 0x29, no}); };
    Check(learn(9) == Packet{0x60, 0x29, 1, 0} && learn(3) == Packet{0x60, 0x29, 6, 0} && learn(1) == Packet{0x5F, 0x29, 1, 1} &&
          learn(1) == Packet{0x60, 0x29, 3, 0} && p.specials[0] == 1 && p.sk_points == 0, "a special costs a point and needs the skill");
    p.skill_exp[2] = 30'000'000; GrantSpecialPoints(p);
    Check(p.sk_points == 10 && learn(3)[3] == 1 && learn(3)[3] == 2 && learn(3) == Packet{0x60, 0x29, 4, 0} && p.sk_points == 8, "a special has a highest level");
    auto wrong = p;
    wrong.sk_points = 50;
    CheckSpecialPoints(p);
    CheckSpecialPoints(wrong);
    Check(p.specials[2] == 2 && wrong.specials[2] == 0 && wrong.sk_points == 11, "points that do not add up are given back");

    const auto key = [&](std::vector<uint8_t> f) { return *HandleSpecialKey(p, f); };
    Check(key({0x76, 0x29, 3, 1}) == Packet{0x77, 0x29} && p.keys[0] == 3 && key({0x79, 0x29, 3, 1, 10}) == Packet{0x7A, 0x29} && p.keys[0] == 0 &&
          p.keys[9] == 3 && key({0x76, 0x29, 0, 10}) == Packet{0x77, 0x29} && p.keys[9] == 0, "a special goes on a key, moves and comes off");
    p.keys[1] = 1;
    Check(key({0x76, 0x29, 11, 2}) == Packet{0x78, 0x29, 3, 0} && key({0x76, 0x29, 1, 0}) == Packet{0x78, 0x29, 3, 0} &&
          key({0x76, 0x29, 1, 11}) == Packet{0x78, 0x29, 3, 0} && key({0x79, 0x29, 1, 2, 11}) == Packet{0x7B, 0x29, 3, 0} && p.keys[1] == 1 &&
          !HandleSpecialKey(p, std::vector<uint8_t>{0x79, 0x29, 1, 2}), "wrong keys and specials are refused");
    p.keys[1] = 0;

    Progress q{};
    q.job = 6; q.level = 9; q.hp = 50; q.sk_points = 9; q.skill_exp[6] = 30'000'000;
    const auto learn6 = [&](uint8_t no) { return *HandleLearnSpecial(q, t, std::vector<uint8_t>{0x5E, 0x29, no}); };
    Check(learn6(2)[2] == 7 && learn6(1)[3] == 1 && learn6(1)[3] == 2 && learn6(2)[3] == 1 && learn6(2)[2] == 4, "a mind special follows another one and the level");
    q.level = 8;
    q.specials[1] = 0;
    Check(learn6(2)[2] == 8, "a mind special needs a character level");

    // Numbers: base AP 22/5... see TestCombatRules; here 20/5 + 30/20 + 3
    const auto& act = *t.FindAct(60);
    const Fighter f{p, {}};
    const int base = f.BaseAp();
    Check(SpecialAp(f, t, *t.FindSpecial(2, 3), 2, act, 0) == static_cast<int>(base * 2 * 0.09) && SpecialCost(*t.FindSpecial(2, 3), 2) == 21 &&
          SpecialHitChance(f, *t.FindSpecial(2, 3), 2, {}, 5) == 210 && SpecialCooldown(*t.FindSpecial(2, 3), 2, {}) == 0 &&
          SpecialReach(*t.FindSpecial(2, 3), 2) == 7.0f, "a weapon special grows with its level");
    q.specials[1] = 1;
    Fighter m{q, {}};
    m.gear.attack = 10;
    BuffSums slow{};
    slow[kBuffSlower] = 50;
    Check(SpecialAp(m, t, *t.FindSpecial(6, 1), 2, {}, 0) == 41 + 8 + 10 && SpecialCooldown(*t.FindSpecial(6, 2), 2, slow) == 1800 &&
          SpecialReach(*t.FindSpecial(6, 2), 1) == 21.0f, "a chakra special adds the gear");
    q.specials[5] = 3;
    Check(SpecialAp({q, m.gear}, t, *t.FindSpecial(6, 1), 2, {}, 0) == 2 * (6 + 4) + 41 + 10, "the passive of its tree makes it stronger");

    // Buffs
    std::vector<Buff> buffs;
    Buff b = TimedBuff(*t.FindSpecial(2, 1), 3, 77, 10);
    Check(b.value == 3.0f && b.left_ms == 75'000 && AddTimedBuff(buffs, b, *t.FindSpecial(2, 1)), "a weapon buff lasts longer with both levels");
    Check(Fighter{p, {}, SumBuffs(buffs)}.BaseAp() == base + 3, "an AP buff adds to the attack");
    b = TimedBuff(*t.FindSpecial(2, 1), 5, 77, 10);
    Check(AddTimedBuff(buffs, b, *t.FindSpecial(2, 1)) && buffs.size() == 1 && buffs[0].left_ms == 100'000 && buffs[0].value == 3.0f, "casting again adds time up to a limit");
    const auto on = EncodeBuffOn(5, b, 10, 20), off = EncodeBuffOff(5, b);
    Check(on.size() == 26 && on[0] == 0x98 && on[2] == 77 && on[6] == 5 && on[10] == 11 && on[11] == 2 && on[12] == 1 && on[21] == 200 && on[25] == 5 &&
          off.size() == 13 && off[6] == 11 && EncodeGauges(300, 7) == Packet{0x85, 0x29, 0x2C, 1, 0, 0, 7, 0}, "buff packets have the client's layout");
    Check(TickBuffs(buffs, 99'999).empty() && TickBuffs(buffs, 1).size() == 1 && buffs.empty(), "a buff runs out");
    Buff stun = TimedBuff(*t.FindSpecial(2, 4), 2, 77, 10);
    Special stunning = *t.FindSpecial(2, 4);
    stunning.max_delay = 7000;
    Check(stun.left_ms == 3000 && AddTimedBuff(buffs, stun, stunning) && IsHeld(buffs) && !AddTimedBuff(buffs, stun, stunning), "a stun holds and cannot be made longer");
    const auto& s2 = *t.FindSpecial(6, 2);
    const Buff slower = EffectBuff(s2, s2.effects[0], 4, 77);
    Check(slower.kind == kBuffSpeedDown && slower.value == 5.0f && slower.left_ms == 9000 && !slower.aura, "an effect grows with the level");
    Rng rng(3);
    BuffSums strong{};
    strong[kBuffResistUp] = 200;
    int taken = 0, resisted = 0;
    for (int i = 0; i < 1000; ++i) {
        taken += EffectTakes(s2.effects[0], 2, {}, rng) ? 1 : 0;
        resisted += EffectTakes(s2.effects[0], 2, strong, rng) ? 0 : 1;
    }
    Check(taken > 800 && taken < 890 && resisted == 1000, "resistance keeps effects away");
}

void TestCombatRules() {
    const auto t = CombatFixture();
    nage64::Rng rng(5);
    const auto* wolf = t.FindMonster("Wolf", 11, 310);
    Check(wolf != nullptr && wolf->level == 5 && t.FindMonster("Wolf", 11, 800)->level == 9 && t.FindMonster("Wolf", 12, 300) == nullptr,
          "monsters are found by name, model and HP");

    nage64::Progress p{};
    p.level = 1; p.exp = 19; p.hp = 40; p.str = 20; p.dex = 20; p.intel = 15; p.job = 2;
    p.skill_exp[2] = 20'000'000; p.skill_exp[3] = 10'000'000;
    nage64::PlayerInventory inv{};
    inv.equipment[2][0] = 0x09; inv.equipment[2][1] = 0x52; inv.equipment[2][8] = 3;
    const nage64::Fighter f{p, nage64::SumGear(inv, t, p.job)};
    Check(f.Str() == 22 && f.MaxHp() == 66 && f.MaxSp() == 40 && f.MaxStm() == 47 && f.BaseAp() == 7 && f.Defence() == 9,
          "gauges, attack and defence follow the original formulas");
    const auto& brandish = *t.FindAct(60);
    // AP = 22/5 + 10/20 + 3 = 7, +1 act, +10 weapon, +5 for weapon acts
    Check(f.ApRange(brandish) == std::pair{23, 23} && nage64::RollDamage(f, brandish, *wolf, rng).amount == 20, "damage is attack minus defence");
    // (20+20)/(2*10+50) = 57%, and 4 levels below a monster take 70% of it away
    Check(nage64::HitChance(f, brandish, *wolf) == 18 && nage64::MonsterHitChance(*wolf, f) == 66, "hit chances follow skill, dodge and level");
    bool in_range = true;
    for (int i = 0; i < 500; ++i) {
        const auto d = nage64::RollMonsterDamage(*wolf, f, rng);
        in_range = in_range && d >= 11 && d <= 15;
    }
    Check(in_range, "a monster deals its AP plus a roll minus defence");

    Check(nage64::KillExp(*wolf, 300, 300, 5) == 40 && nage64::KillExp(*wolf, 300, 150, 5) == 20 && nage64::KillExp(*wolf, 300, 300, 9) == 28 &&
          nage64::KillExp(*wolf, 300, 300, 30) == 1 && nage64::LastHitBonus(*wolf, 1) == 0 && nage64::LastHitBonus(*t.FindMonster("Wolf", 11, 900), 1) == 18,
          "experience is shared by damage and falls with level");
    Check(!nage64::GainExp(p, t, 18) && p.exp == 1 && nage64::GainExp(p, t, 50) && p.level == 2 && p.exp == 26 && p.lv_points == 3,
          "experience counts down and a level gives three points");
    p.level = 4; p.exp = 5;
    Check(!nage64::GainExp(p, t, 50) && p.level == 4 && p.exp == 5, "the last level in the table is the end");
    nage64::LoseOnDeath(p, t, rng);
    Check(p.exp == 7, "dying costs two percent of a level");

    int gained = 0;
    for (int i = 0; i < 1000; ++i) {
        const int before = p.skill_exp[2];
        nage64::GainOnHit(p, {p, {}}, t, 2, 10, rng);
        gained += p.skill_exp[2] > before ? 1 : 0;
    }
    Check(gained > 600 && gained < 850 && p.skill_exp[3] > 10'000'000 && p.skill_exp[2] <= nage64::kSkillExpCap, "weapon skill grows on about 5 of 7 hits");

    nage64::Progress q{};
    q.lv_points = 1;
    const std::vector<uint8_t> add_esp = {0x24, 0x2A}, food = {0x22, 0x27};
    auto r = nage64::HandleAddStat(q, add_esp);
    const auto no = nage64::HandleAddStat(q, add_esp);
    Check(r && *r == nage64::Packet{0x25, 0x2A} && q.esp == 1 && q.lv_points == 0 && no && *no == nage64::Packet{0x26, 0x2A, 0xA4, 0x17} &&
          !nage64::HandleAddStat(q, food), "a stat point is spent once");

    uint32_t money = 1000;
    q.hp = 0;
    Check(nage64::Revive(q, 300, money) == 50 && money == 950 && q.hp == 30, "reviving costs 5% and gives a tenth of the HP");
    const std::vector<uint8_t> heal = {0x2C, 0x29};
    q.level = 6;
    Check(nage64::HandleHospitalHeal(q, 300, money, heal)->size() == 2 && q.hp == 300 && money == 350 &&
          nage64::HandleHospitalHeal(q, 300, money, heal)->at(2) == 2 && money == 350, "the hospital heals for twice the HP in money");
    p.hp = 10; p.stm = 0;
    nage64::Consume(p, {p, {}}, *t.FindItem(11001));
    Check(p.hp == 60 && p.stm == 68, "food fills HP and stamina up to the maximum");

    Check(nage64::WearItem(inv, 3, 2).left == 1 && !nage64::WearItem(inv, 1, 2).broken && nage64::WearItem(inv, 3, 2).broken && inv.equipment[2][0] == 0,
          "a worn out weapon is gone");

    // Picking things up
    nage64::ShopTable items;
    std::string e;
    Check(items.ParseItems("item\tname\tprice\tstack\tslot\tdurability\tusable\n21001\tStick\t200\t2\t3\t7770\t0\n", e), "items load");
    nage64::GroundItems ground;
    nage64::Drop d{};
    Check(t.RollDrop(1, rng, d) && d.item == nage64::kMoneyItem && d.money >= 50 && d.money <= 60 && !t.RollDrop(9, rng, d), "a drop group is rolled");
    ground.DropFrom({nage64::kMoneyItem, 55}, 0, 0, 1, 100, 100, {7}, 0, rng);
    for (int i = 0; i < 3; ++i) ground.DropFrom({21001, 0}, 7770, 900u + static_cast<uint32_t>(i), 1, 100, 100, {7}, 0, rng);
    std::unordered_map<uint32_t, nage64::Packet> known;
    const auto shown = ground.Refresh(known, 1, 100, 100);
    Check(shown.size() == 4 && shown[0].size() == 14 && shown[1].size() == 17 && shown[1][4] == 0x84 && shown[1][8] == 2 &&
          ground.Refresh(known, 1, 100, 100).empty(), "drops appear once");
    const auto pick = [&](uint32_t who, int64_t now, std::vector<uint8_t> p2) { return *ground.PickUp(inv, items, who, 1, 100, 100, now, p2); };
    const auto op = [](const nage64::Packet& x) { return x[0] | (x[1] << 8); };
    inv.money = 5;
    Check(op(pick(8, 1000, {0x47, 0x27, 1, 0, 0, 0, 55, 0, 0, 0})) == 0x274B && op(pick(7, 1000, {0x47, 0x27, 1, 0, 0, 0, 56, 0, 0, 0})) == 0x274B &&
          op(pick(7, 1000, {0x47, 0x27, 1, 0, 0, 0, 55, 0, 0, 0})) == 0x2749 && inv.money == 60, "money goes to its owner");
    const auto hand = pick(8, 5000, {0x24, 0x27, 0x09, 0x52, 0x84, 3, 0, 0, 2, 0, 0, 0});
    Check(hand.size() == 62 && op(hand) == 0x2738 && hand[2] == 0x09 && inv.hand[2] == 0x84 && inv.hand[56] == 1 &&
          op(pick(8, 5000, {0x24, 0x27, 0x09, 0x52, 0x85, 3, 0, 0, 3, 0, 0, 0})) == 0x272E, "one item fits on the cursor, after five seconds anyone's");
    Check(op(pick(7, 5000, {0x53, 0x27, 0x09, 0x52, 0x85, 3, 0, 0, 4, 3, 0, 0, 0})) == 0x2754 && inv.bag[4][0] == 0x09 &&
          op(pick(7, 5000, {0x56, 0x27, 0x09, 0x52, 0x86, 3, 0, 0, 4, 4, 0, 0, 0})) == 0x2757 && inv.bag[4][56] == 2 && ground.items().empty(),
          "the bag takes an item and a stack another");
    const auto taken = ground.Refresh(known, 1, 100, 100);
    Check(taken.size() == 4 && std::count_if(taken.begin(), taken.end(), [&](const auto& x) { return op(x) == 0x0C07 && x.size() == 12; }) == 3,
          "taken items leave the screen");

    // A monster chases, hits, and goes home again.
    nage64::SpawnWorld world(3);
    world.Reset({{true, 1, 11, "Wolf", 300, 200, 200, 0, 1, 5, 4}}, 0, nullptr, &t);
    const auto& w = world.entities()[0];
    nage64::PlayerPos me{42, 1, 5, 207, 200};
    std::vector<nage64::SpawnWorld::Swing> swings;
    int64_t now = 0;
    for (; now < 10'000; now += 200) world.Tick(now, std::span(&me, 1), &swings);
    Check(w.target == 42 && std::hypot(w.x - me.x, w.z - me.z) < 2.0f && swings.size() >= 3 && swings.size() <= 5, "an aggressive monster comes and attacks every two seconds");
    me.x = 260;
    world.Tick(now += 200, std::span(&me, 1), &swings);
    Check(w.target == 0 && w.returning, "it gives up when the player is far away");
    for (const int64_t end = now + 10'000; now < end; now += 200) world.Tick(now, std::span(&me, 1), &swings);
    Check(!w.returning && std::hypot(w.x - 200, w.z - 200) < 7.5f, "and walks home");
    me = {42, 1, 50, 205, 200};
    for (const int64_t end = now + 5000; now < end; now += 200) world.Tick(now, std::span(&me, 1), &swings);
    Check(w.target == 0, "it leaves players far above its level alone");
    nage64::WorldEntity* hit = nullptr;
    world.Aim(w.id, 1, 205, 200, hit);
    world.Damage(*hit, 42, 0, now);
    Check(w.target == 42, "until they attack it");
}

void TestBossRules() {
    using namespace nage64;
    const auto t = CombatFixture();
    const MonsterStats& boss = *t.FindMonster("Boss", 48, 1000);
    Check(boss.boss_drops == 4 && boss.no_counter && boss.skills.size() == 3 && boss.skills[1].act == 78 && boss.skills[1].kind == MonsterSkill::Around &&
          boss.skills[1].cool_ms == 6000 && boss.skills[1].no_counter && boss.skills[2].keep_off == 3, "monster skills load");
    CombatTables copy = t;
    std::string e;
    const std::string head = "name\tmodel\thp\tlevel\texp\tap\tmax_addap\tdp\tdodge\tmartial\tfind\trun\tattack_ms\trespawn_ms\tflee\tdrops\tboss_drops\tno_counter\tskills\n"
                             "B\t48\t1000\t50\t90\t100\t5\t3\t10\t0\t10\t20\t1000\t11000000\t0\t0\t4\t1\t";
    bool refused = true;
    for (const char* bad : {"", "78", "78:1:0:7:60:40:6", "78:1:0:7:60:40:6:1:1", "78:3:0:7:60:40:6:1", "0:1:0:7:60:40:6:1", "78:1:0:7:60:40:x:1"}) {
        if (*bad != 0) refused = refused && !copy.ParseMonsters(head + bad + "\n", e);
    }
    Check(refused && copy.monster_count() == 3, "bad monster skills keep the old table");

    Rng rng(9);
    Progress p{};
    p.hp = 100; p.str = 20; p.dex = 20; p.job = 2;
    const Fighter f{p, {}};
    bool right = true;
    for (int i = 0; i < 300; ++i) {
        const int around = static_cast<int>(RollMonsterDamage(boss, f, rng, {}, &boss.skills[1])) + f.Defence();
        const int same = static_cast<int>(RollMonsterDamage(boss, f, rng, {}, &boss.skills[2])) + f.Defence();
        right = right && around >= 140 && around < 160 && same == 100;
    }
    Check(right && MonsterHitChance(boss, f, {}, true) == 200, "a skill adds its share of AP, equal shares nothing, and it hits");

    SpawnWorld world(3);
    world.Reset({{true, 1, 48, "Boss", 1000, 200, 200, 0, 1, 0, 4}, {true, 1, 11, "Wolf", 300, 500, 500, 0, 1, 0, 4}}, 0, nullptr, &t);
    PlayerPos me{42, 1, 50, 206, 200};
    std::vector<SpawnWorld::Swing> swings;
    for (int64_t now = 0; now <= 4600; now += 200) world.Tick(now, std::span(&me, 1), &swings);
    Check(swings.size() >= 4 && swings[0].skill && swings[0].skill->act == 45 && swings[1].skill->act == 78 && swings[2].skill->act == 49 &&
          std::hypot(world.entities()[0].x - 206, world.entities()[0].z - 200) < 2.0f && swings[3].skill == nullptr, "a boss strengthens itself, strikes from afar, then walks up");
    me.x = world.entities()[0].x; me.z = world.entities()[0].z;
    swings.clear();
    for (int64_t now = 4800; now <= 12'000; now += 200) world.Tick(now, std::span(&me, 1), &swings);
    const auto times = [&](uint16_t act) { return std::count_if(swings.begin(), swings.end(), [&](const auto& s) { return s.skill && s.skill->act == act; }); };
    Check(times(45) == 0 && times(49) == 0 && times(78) >= 1 && times(78) <= 2, "skills wait for their time and a far one is not used close by");

    // The schedule: away, two announcements, here, and back to waiting after its death.
    std::vector<BossQuest> quests;
    const std::string quest_head = "name\tmodel\thp\tmap\trestart_s\tsoon_s\tlast_call_s\tnear_all\tnear_repeat\tnear\tsoon_all\tsoon_repeat\tsoon\t"
                                   "last_all\tlast_repeat\tlast\there_all\there_repeat\there\tfallen_all\tfallen_repeat\tfallen\n";
    Check(ParseBossQuests(quest_head + "Boss\t48\t1000\t1\t10\t120\t60\t1\t0\tcomes\t0\t60\tin <T>\t0\t0\tnow <T>\t0\t0\there\t1\t0\tfell to <UN>\n", quests, e) &&
          quests.size() == 1 && !ParseBossQuests(quest_head + "Boss\t48\n", quests, e) && quests.size() == 1, "boss quests load");
    BossSchedule plan;
    plan.Reset(quests, 0);
    plan.Attach(world);
    const WorldEntity& b = world.entities()[0];
    Check(b.hp == 0 && b.gone && world.entities()[1].hp == 300, "a boss on a schedule is away at first");
    std::vector<Announcement> news;
    std::vector<std::string> said;
    for (int64_t now = 0; now <= 200'000; now += 1000) {
        world.Tick(now);
        plan.Tick(world, now, news);
        for (const auto& n : news) said.push_back(std::to_string(now / 1000) + (n.all_maps ? "*" : " ") + std::to_string(n.packet[2]) + " " + std::string(n.packet.begin() + 5, n.packet.end()));
        news.clear();
        if (now == 189'000) Check(b.hp == 0, "the boss is not early");
    }
    Check(said == std::vector<std::string>{"10*0 comes", "10 3 in 3", "70 3 in 2", "130 2 now 1", "190 3 here"} && b.hp == 1000 && !b.gone, "it is announced and comes");
    BossSchedule again = plan;
    again.Attach(world);
    Check(b.hp == 1000, "a boss that is here survives a reload of the tables");
    world.Damage(*world.Find(b.id), 42, 5000, 201'000);
    Check(plan.Killed(b, "Me", 201'000, news) && news.size() == 1 && news[0].all_maps && news[0].packet == Packet{5, 0x2A, 4, 10, 0, 'f', 'e', 'l', 'l', ' ', 't', 'o', ' ', 'M', 'e'} &&
          !plan.Killed(b, "Me", 201'000, news) && !plan.Killed(world.entities()[1], "Me", 201'000, news), "its death is told once");
    for (int64_t now = 201'000; now <= 390'000; now += 1000) { world.Tick(now); plan.Tick(world, now, news); }
    Check(b.hp == 0 && b.gone, "it stays away in between");
    for (int64_t now = 391'000; now <= 392'000; now += 1000) plan.Tick(world, now, news);
    Check(b.hp == 1000, "and comes back");

    BossDrops drops;
    Check(drops.Parse("group\titem\tterm\tmin\tmax\n4\t100\t1\t0\t0\n4\t101\t5\t0\t0\n4\t45001\t2\t50\t60\n", e) && !drops.Parse("group\titem\tterm\tmin\tmax\n4\t100\t0\t0\t0\n", e) &&
          drops.Roll(3, rng).empty(), "boss drops load");
    int always = 0, fifth = 0, money = 0;
    for (int i = 0; i < 1000; ++i) {
        for (const Drop& d : drops.Roll(4, rng)) {
            always += d.item == 100;
            fifth += d.item == 101;
            money += d.item == 45001 && d.money >= 50 && d.money <= 60;
        }
    }
    Check(always == 1000 && fifth >= 180 && fifth <= 220 && money >= 450 && money <= 550, "a row falls once in its number of kills");
}

void TestMapRules() {
    using namespace nage64;
    const std::string maps = "map\ttype\tmin_level\tmax_level\tmin_trade\tmax_trade\tdead_map\tdead_x\tdead_z\n"
                             "1\tcity\t1\t1000\t1\t150\t1\t10\t20\n"
                             "2\tprison\t20\t1000\t10\t150\t1\t10\t20\n"
                             "11\tdungeon\t40\t89\t10\t150\t2\t735\t525\n"
                             "24\tround_dungeon\t31\t50\t1\t150\t1\t124\t227\n";
    const std::string portals = "map\tno\ttarget\tarrival\tx\tz\tmin_x\tmin_z\tmax_x\tmax_z\n"
                                "1\t1\t2\t1\t50\t60\t40\t60\t44\t66\n"
                                "1\t2\t11\t1\t70\t60\t80\t60\t84\t66\n"
                                "1\t3\t2\t7\t70\t60\t80\t60\t84\t66\n"
                                "1\t4\t3\t1\t70\t60\t80\t60\t84\t66\n"
                                "2\t1\t1\t1\t500.5\t600\t510\t600\t520\t610\n"
                                "11\t1\t1\t2\t5\t6\t1\t1\t2\t2\n";
    const std::string stations = "npc\tmap\ttarget\tx\tz\tcost\tneed_trade\tneed_level\n"
                                 "Gate\t1\t2\t150\t335\t10000\t2\t10\nGate\t2\t1\t79\t286\t5\t2\t10\nGate\t1\t11\t1\t2\t7\t0\t0\n";
    MapTable t;
    std::string err;
    Check(t.Parse(maps, portals, stations, err), "the map tables are read");
    Check(!t.Parse(maps + "2\tcity\t1\t1\t1\t1\t1\t1\t1\n", portals, stations, err) && !t.Parse(maps, portals + "1\t9\t2\t1\t1\t1\t9\t1\t2\t2\n", stations, err) &&
          t.portals().size() == 6, "a bad table changes nothing");

    const auto go = [&](Traveller who, uint8_t no, float x, float z, uint16_t op = kOpUsePortal) {
        const auto ux = static_cast<uint16_t>(x * 20), uz = static_cast<uint16_t>(z * 20);
        const std::vector<uint8_t> p{static_cast<uint8_t>(op & 0xFF), static_cast<uint8_t>(op >> 8), no, static_cast<uint8_t>(ux & 0xFF), static_cast<uint8_t>(ux >> 8),
                                     static_cast<uint8_t>(uz & 0xFF), static_cast<uint8_t>(uz >> 8)};
        return t.UsePortal(who, p);
    };
    const auto why = [](const TravelReply& r) { return r.journey || r.packet.size() != 4 ? 0 : r.packet[2] | (r.packet[3] << 8); };
    const Traveller lv20{1, 20, 1, 0};
    const auto ok = go(lv20, 1, 42, 63);
    Check(ok.packet == Packet{0x2C, 0x28, 2, 1} && ok.journey && ok.journey->map == 2 && ok.journey->x == 500.5f && ok.journey->z == 600.0f &&
          ok.journey->ready_op == 0x2828 && ok.journey->arrived_op == 0x2823, "a portal leads beside the box on the other map");
    Check(why(go({1, 19, 9, 0}, 1, 42, 63)) == 0x179D && go({1, 19, 10, 0}, 1, 42, 63).journey.has_value(), "either level opens a map");
    Check(why(go({1, 90, 10, 0}, 2, 82, 63)) == 0x17FE && go({1, 89, 10, 0}, 2, 82, 63).journey.has_value(), "a map can be too easy");
    Check(why(go(lv20, 9, 42, 63)) == 0x179C && why(go(lv20, 1, 60, 63)) == 0x179F && why(go(lv20, 4, 82, 63)) == 0x17A0 &&
          why(go(lv20, 1, 42, 63, kOpUsePortalRiding)) == 0x17A8, "unknown boxes, standing elsewhere, unknown maps and vehicles are refused");
    Check(why(go(lv20, 3, 82, 63)) == 0x17A0, "a portal to a box the client does not have is refused, it would crash");
    Check(why(t.UsePortal(lv20, std::vector<uint8_t>{0x25, 0x28, 1})) == 0x179C, "a short packet is refused");

    const auto list = t.StationList(1);
    Check(list.size() == 27 && list[2] == 2 && list[3] == 2 && (list[4] | list[5] << 8) == 3000 && (list[8] | list[9] << 8) == 10000 && list[12] == 2 && list[13] == 10 &&
          list[15] == 11, "the attendant lists its trips");
    const auto trip = t.UseStation({1, 10, 1, 0}, 10000, 0);
    Check(trip.cost == 10000 && trip.journey && trip.packet.size() == 7 && trip.packet[2] == 2 && trip.journey->x == 150.0f && trip.journey->ready_op == 0x2938,
          "a trip costs money");
    Check(why(t.UseStation(lv20, 9999, 0)) == 9 && why(t.UseStation(lv20, 10000, 2)) == 2 && why(t.UseStation({1, 9, 1, 1}, 10000, 0)) == 3 &&
          t.UseStation({1, 9, 1, 2}, 10000, 0).journey.has_value(), "trips need money, and a level or a licence");

    const auto woke = t.AfterDeath(11), home = t.AfterDeath(24);
    float bx = 0, bz = 0;
    BaseLoginPos(1, bx, bz);
    Check(!t.AfterDeath(1) && !t.AfterDeath(2) && woke && woke->map == 2 && woke->x == 735.0f && home && home->map == 1 && home->x == bx && home->z == bz,
          "only the dead of a dungeon wake up on another map");
    Check(EncodeReviveGo(*woke, 0x01020304u) == Packet{0xBC, 0x29, 2, 0x6C, 0x39, 0x04, 0x29, 4, 3, 2, 1}, "the client is told the money it lost");

    SpawnWorld w;
    std::vector<SpawnDef> defs;
    std::ifstream f("dist/data/world_spawns.tsv", std::ios::binary);
    const auto read = [](const char* path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    if (!f) return; // run from elsewhere
    MapTable real;
    Check(real.Parse(read("dist/data/maps.tsv"), read("dist/data/portals.tsv"), read("dist/data/stations.tsv"), err) && real.Find(31) != nullptr &&
          real.portals().size() == 63 && ParseSpawnTable(read("dist/data/world_spawns.tsv"), defs, err), "the shipped tables are read");
    w.Reset(defs, 0, nullptr, nullptr, &real);
    std::map<int, int> attendants;
    for (const auto& e : w.entities()) attendants[e.map_id] += e.role == kStationRole;
    Check(attendants[1] == 1 && attendants[3] == 1 && attendants[8] == 1, "the station attendants stand on maps 1, 3 and 8");
}
void TestNpcShop() {
    const std::string head = "npc\trole\titem\tname\tprice\tstack\tslot\tdurability\n";
    std::string rows = head + "Food\t1\t11001\tSandwich\t340\t50\t0\t0\nArms\t10\t21001\tStick\t200\t1\t3\t7770\r\n";
    for (int i = 0; i < 13; ++i) rows += "Food\t1\t" + std::to_string(11002 + i) + "\tX\t10\t50\t0\t0\n";
    nage64::ShopTable table;
    std::string err;
    Check(table.Parse(rows, err) && table.shops().size() == 2 && table.shops()[0].items.size() == 14 &&
          table.FindItem(21001)->body_slot == 3, "ShopTable read two shops");
    for (const char* bad : {"A\t2\t1\tX\t1\t1\t0\t0\n", "A\t1\t0\tX\t1\t1\t0\t0\n", "A\t1\t1\tX\t1\t0\t0\t0\n",
                            "A\t1\t1\tX\t1\t1\t10\t0\n", "A\t1\t1\tX\t1\t1\t0\n",
                            "A\t1\t1\tX\t1\t1\t0\t0\nA\t1\t1\tX\t1\t1\t0\t0\n",
                            "A\t1\t1\tX\t1\t1\t0\t0\nB\t1\t1\tX\t2\t1\t0\t0\n"}) {
        Check(!table.Parse(head + bad, err) && !err.empty() && table.shops().size() == 2, "ShopTable rejected a bad row and kept the old table");
    }

    nage64::EnterWorldSnapshot snap{};
    snap.money = 2000;
    nage64::ItemInstance stick{};
    stick.item_id = 21001;
    stick.serial = 77;
    stick.durability = 7770;
    nage64::EncodeLegacyItemSlot(stick, std::span(snap.equipment).subspan(2 * 60, 60));
    auto inv = nage64::PlayerInventory::From(snap);
    uint32_t serial = 500;
    const auto near_by = [&](uint32_t npc) { return npc == 1 ? &table.shops()[0] : npc == 2 ? &table.shops()[1] : nullptr; };
    const auto run = [&](std::vector<uint8_t> p) {
        const auto r = nage64::HandleShopPacket(inv, table, near_by, serial, p);
        return r ? r->packet : std::vector<uint8_t>{0xFF};
    };
    const auto op = [](const std::vector<uint8_t>& p) { return p.size() < 2 ? 0 : p[0] | (p[1] << 8); };
    const auto money = [&](const std::vector<uint8_t>& p, size_t o) { return p[o] | (p[o + 1] << 8) | (p[o + 2] << 16); };

    auto r = run({0xDD, 0x27, 1, 0, 0, 0});
    Check(op(r) == 0x27DE && r.size() == 11 && r[2] == 14, "0x27DD opens a shop with its item count");
    Check(op(run({0xDD, 0x27, 9, 0, 0, 0})) == 0x27DF && run({0xE0, 0x27, 1, 0, 0, 0}).empty() &&
          op(run({0xDD, 0x29, 1, 0, 0, 0})) == 0x29DE, "unknown NPC refused, leaving needs no answer, talking is answered");
    r = run({0xEB, 0x28, 1, 0, 0, 0, 0, 0});
    const auto r2 = run({0xEB, 0x28, 1, 0, 0, 0, 7, 0});
    const auto r3 = run({0xEB, 0x28, 1, 0, 0, 0, 14, 0});
    Check(op(r) == 0x28EC && r.size() == 66 && r[2] == 7 && r[3] == 0xF9 && r[4] == 0x2A && r[5] == 50 && r[6] == 100 && r[7] == 9 &&
          op(r2) == 0x28EC && r2[2] == 7 && op(r3) == 0x28ED && r3[2] == 10, "0x28EB pages of seven, then the end marker");

    r = run({0x4D, 0x27, 1, 0, 0, 0, 0xF9, 0x2A, 3, 0, 4});
    Check(op(r) == 0x274F && r.size() == 10 && money(r, 2) == 500 && money(r, 6) == 2000 - 3 * 340 && inv.bag[4][56] == 3, "bought three");
    Check(op(run({0x4D, 0x27, 1, 0, 0, 0, 0xF9, 0x2A, 9, 0, 4})) == 0x2750 && op(run({0x4D, 0x27, 2, 0, 0, 0, 0xF9, 0x2A, 1, 0, 5})) == 0x2750 &&
          op(run({0x4D, 0x27, 2, 0, 0, 0, 0x09, 0x52, 1, 0, 4})) == 0x2750 && op(run({0x4D, 0x27, 2, 0, 0, 0, 0x09, 0x52, 2, 0, 5})) == 0x2750 &&
          op(run({0x4D, 0x27, 1, 0, 0, 0, 0xF9, 0x2A, 1, 0, 18})) == 0x2750 && inv.money == 980,
          "no money, wrong shop, occupied slot, too many or a bad slot buys nothing");
    Check(op(run({0x22, 0x27, 4, 0})) == 0x2736 && inv.bag[4][56] == 2 && op(run({0x22, 0x27, 5, 0})) == 0x272C, "eating takes one from the stack");

    Check(op(run({0x27, 0x27, 4})) == 0x273B && inv.bag[4][56] == 1 && op(run({0x27, 0x27, 4})) == 0x2731 &&
          op(run({0x26, 0x27, 4})) == 0x273A && inv.bag[4][56] == 2 && op(run({0x26, 0x27, 4})) == 0x2730, "one piece moves to the cursor and back");
    Check(op(run({0x29, 0x27, 3})) == 0x273D && inv.equipment[2][0] == 0 && op(run({0x28, 0x27, 2})) == 0x2732 &&
          op(run({0x28, 0x27, 3})) == 0x273C && inv.equipment[2][0] == 0x09 && inv.equipment[2][8] == 0x5A, "the weapon comes off and goes on, only in its slot");
    // Swap the cursor item with a worn or carried one.
    const auto before = inv;
    Check(op(run({0x14, 0x29, 0, 3})) == 0x2916, "an empty cursor swaps nothing");
    Check(op(run({0x4D, 0x27, 2, 0, 0, 0, 0x09, 0x52, 1, 0, 6})) == 0x274F && op(run({0x27, 0x27, 6})) == 0x273B &&
          op(run({0x14, 0x29, 0, 2})) == 0x2916 && op(run({0x14, 0x29, 1, 3})) == 0x2916 && op(run({0x14, 0x29, 2, 4})) == 0x2916,
          "no swap into the wrong body slot, an unsupported place or a stack");
    Check(op(run({0x14, 0x29, 0, 3})) == 0x2915 && inv.equipment[2][2] == 0xF5 && inv.hand[2] == 77, "the cursor weapon replaces the worn one");
    Check(op(run({0x26, 0x27, 6})) == 0x273A && op(run({0x29, 0x27, 3})) == 0x273D && op(run({0x14, 0x29, 2, 6})) == 0x2915 &&
          inv.bag[6][2] == 0xF5 && inv.hand[2] == 77, "the cursor weapon replaces one in the bag");
    inv = before;
    Check(op(run({0x4E, 0x27, 2, 0, 0, 0, 0xF9, 0x2A, 0xF5, 1, 0, 0, 1, 0, 4})) == 0x2752, "selling with a wrong serial is refused");
    r = run({0x4E, 0x27, 2, 0, 0, 0, 0xF9, 0x2A, 0xF4, 1, 0, 0, 2, 0, 4});
    Check(op(r) == 0x2751 && r.size() == 6 && money(r, 2) == 980 + 340 && inv.bag[4][0] == 0, "sold two at half price");
    Check(op(run({0x53, 0x27})) == 0x2755 && op(run({0x25, 0x27})) == 0x272F && op(run({0xD7, 0x27})) == 0x27D9 && op(run({0x4D, 0x27})) == 0x2750 &&
          op(run({0x7B, 0x28})) == 0x287D && run({0x1B, 0x29}) == std::vector<uint8_t>{0xFF}, "unsupported and short requests are refused, others passed on");

    run({0x29, 0x27, 3}); // leave with the weapon on the cursor
    nage64::EnterWorldSnapshot back{};
    inv.ApplyTo(back);
    const auto c32 = nage64::EncodeLegacyEnterWorld0C32(back);
    Check(c32[0x2E7] == 0x09 && c32[0x2E7 + 8] == 0x5A && money(c32, 0x16) == 1320 && c32[0x133] == 0, "the next login shows the same bag and money");
}

} // namespace

void TestGameStore() {
    Check(nage64::CharIdFor(100004, 1) == 400016 && nage64::CharIdFor(20, 2) == 101 && nage64::CharIdFor(199001, 4) == 796007 &&
          nage64::CharIdFor(90000, 1) == 0 && nage64::CharIdFor(100004, 0) == 0 && nage64::CharIdFor(100004, 5) == 0,
          "character ids follow the original account rule");

    std::vector<uint8_t> p = {0x14, 0x27, 2, 1, 3, 0x10, 0x20, 0x40, 0x60, 20, 20, 15, 0, 0, 2, 4, 'N', 'e', 'w', '1'};
    nage64::NewCharRequest r{};
    Check(nage64::ParseNewChar(p, r) && r.slot == 2 && r.char_no == 3 && r.appearance[3] == 0x60 && r.name == "New1" &&
          nage64::CheckNewChar(r) == nage64::kCharOk, "0x2714 is read and accepted");
    Check(!nage64::ParseNewChar(std::span(p).first(18), r), "a name longer than the packet is refused");
    const auto refused = [&](auto change) {
        auto bad = r;
        change(bad);
        return nage64::CheckNewChar(bad);
    };
    nage64::ParseNewChar(p, r);
    Check(refused([](auto& b) { b.slot = 5; }) == nage64::kCharBadSlot && refused([](auto& b) { b.str = 21; }) == nage64::kCharBadStats &&
          refused([](auto& b) { b.dex = 9; }) == nage64::kCharBadStats && refused([](auto& b) { b.char_no = 9; }) == nage64::kCharBadRequest &&
          refused([](auto& b) { b.name = "a b"; }) == nage64::kCharBadRequest && refused([](auto& b) { b.name = "x'y"; }) == nage64::kCharBadRequest &&
          refused([](auto& b) { b.name = "\xA1\xD2"; }) == nage64::kCharOk && refused([](auto& b) { b.base_skill = 7; }) == nage64::kCharBadStats,
          "bad slot, stats, body model and name are refused, Thai names pass");

    const auto fighter = nage64::BuildNewCharacter(796005, r, 0x80000001u);
    const auto inv = nage64::PlayerInventory::From(fighter);
    Check(fighter.x == 278.0f && fighter.z == 500.0f && fighter.hp == 40 && fighter.sp == 30 && fighter.stm == 47 && fighter.sk_points == 1 &&
          fighter.skill_exp[2] == 20'000'000 && fighter.skill_exp[3] == 10'000'000 && inv.bag[0][0] == 0x09 && inv.bag[0][1] == 0x52 &&
          inv.bag[0][5] == 0x80 && inv.money == 0, "a new fighter starts with the original values and a stick");
    r.base_skill = 4;
    const auto shooter = nage64::BuildNewCharacter(1, r, 1);
    Check(shooter.base_skill == 0 && shooter.sk_points == 0 && shooter.skill_exp[4] == 20'000'000, "base skill 4 is stored as 0");

    auto held = fighter;
    std::copy_n(held.bag.begin(), 60, held.hand.begin());
    for (size_t i = 0; i < 18; ++i) std::copy_n(held.hand.begin(), 60, held.bag.begin() + static_cast<std::ptrdiff_t>(i * 60));
    auto full = nage64::PlayerInventory::From(held);
    full.ApplyTo(held);
    const auto c32 = nage64::EncodeLegacyEnterWorld0C32(held);
    Check(c32[0x9EF] == 0x09 && c32[0x9F0] == 0x52 && c32[0x38] == 20 && c32[0x39] == 10 && c32[0x8F] == 2 && c32[0x85] == 32,
          "with a full bag the held item stays on the cursor, and skills reach the client");

    nage64::GameStore live("Driver={SQL Server};Server=.;Database=NAGE;Trusted_Connection=Yes");
    std::string err;
    nage64::EnterWorldSnapshot out{};
    Check(!live.Prepare(err) && live.Load(1, out, err) == nage64::StoreResult::Error && live.ReserveSerials(1, err) == 0 &&
          live.Create(199001, nage64::NewCharRequest{}, err) != nage64::kCharOk && live.Delete(199001, 1, err) == nage64::kCharDbError,
          "the store refuses any database but NAGE_TEST");

    nage64::ShopTable table;
    Check(table.Parse("npc\trole\titem\tname\tprice\tstack\tslot\tdurability\nAndy\t1\t11001\tX\t5\t9\t0\t0\nAndy@3\t1\t11002\tX\t5\t9\t0\t0\n", err) &&
          table.ParseItems("item\tname\tprice\tstack\tslot\tdurability\tusable\n30000\tOre\t7\t9\t0\t0\t0\n30001\tPill\t7\t9\t0\t0\t1\n", err) &&
          table.FindForSpawn("Andy", 3)->items[0].id == 11002 && table.FindForSpawn("Andy", 1)->items[0].id == 11001 &&
          table.FindForSpawn("Bob", 1) == nullptr && !table.FindItem(30000)->usable && table.FindItem(30001)->usable &&
          !table.ParseItems("item\tname\tprice\tstack\tslot\tdurability\tusable\n1\tA\t1\t1\t0\t0\t2\n", err) && table.item_count() == 2,
          "the item list covers things no shop sells, and a map can have its own stock");
}

void TestChatRules() {
    using namespace nage64;
    Check(IsChatOpcode(Packet{0xF9, 0x0B}) && IsChatOpcode(Packet{0xB5, 0x0C}) &&
          IsChatOpcode(Packet{0x44, 0x27}) && IsChatOpcode(Packet{0x0A, 0x2A}) &&
          !IsChatOpcode(Packet{0x01, 0x00}), "chat opcode filter matches N-Age 9.0");

    const Packet local_c2s{0xF9, 0x0B, 5, 'h', 'e', 'l', 'l', 'o'};
    const auto lr = ParseChatRequest(local_c2s);
    Check(lr.kind == ChatKind::Local && lr.text == "hello", "parse local chat 0x0BF9");
    const auto ls = EncodeLocalChat(0x12345678u, "hello");
    Check(ls.size() == 12u && ls[0] == 0xF9 && ls[1] == 0x0B && ls[2] == 0x78 && ls[5] == 0x12 && ls[6] == 5u &&
          ls[7] == 'h' && ls[11] == 'o', "encode local chat 0x0BF9 matches client offsets");

    const Packet party_c2s{0xB5, 0x0C, 2, 'o', 'k'};
    const auto pr = ParseChatRequest(party_c2s);
    const auto ps = EncodePartyChat(9u, pr.text);
    Check(pr.kind == ChatKind::Party && ps.size() == 9u && ps[0] == 0xB5 && ps[1] == 0x0C && ps[6] == 2u, "party chat 0x0CB5 round-trip");

    Packet wh_c2s{0x44, 0x27, 4, 2, 'B', 'o', 'b', '1'};
    wh_c2s.resize(20u, 0u);
    wh_c2s.push_back('h'); wh_c2s.push_back('i');
    const auto wr = ParseChatRequest(wh_c2s);
    Check(wr.kind == ChatKind::Whisper && wr.target == "Bob1" && wr.text == "hi", "parse whisper 0x2744");
    const auto ws = EncodeWhisper(42u, "Alice", "hi");
    Check(ws.size() == 26u && ws[0] == 0x43 && ws[1] == 0x27 && ws[2] == 42u && ws[6] == 5u && ws[7] == 2u &&
          ws[8] == 'A' && ws[12] == 'e' && ws[24] == 'h' && ws[25] == 'i', "encode whisper 0x2743 matches FUN_00429b70");
    Check(EncodeWhisperOk() == Packet{0x45, 0x27} &&
          EncodeWhisperReject(kWhisperNotFound) == Packet{0x46, 0x27, 0xD5, 0x07}, "whisper ok/reject encodings");

    const Packet un_c2s{0x0A, 0x2A, 3, 'y', 'o', '!'};
    const auto ur = ParseChatRequest(un_c2s);
    const auto us = EncodeUnionChat("Alice", ur.text);
    Check(ur.kind == ChatKind::Union && us.size() == 23u && us[0] == 0x0D && us[1] == 0x2A && us[2] == 5u &&
          us[3] == 'A' && us[19] == 3u && us[20] == 'y' && EncodeUnionReject(kUnionNoGuild) == Packet{0x0C, 0x2A, 2, 0},
          "union chat 0x2A0A/0x2A0D/0x2A0C match client");

    Check(SameChatName("TestNew1", "testnew1") && !SameChatName("Bob", "Bobby"), "case-insensitive ASCII name match");
    Check(ParseChatRequest(Packet{0xF9, 0x0B, 0}).kind == ChatKind::None &&
          ParseChatRequest(Packet{0xF9, 0x0B, 5, 'a'}).kind == ChatKind::None &&
          ParseChatRequest(Packet{0x44, 0x27, 17, 1}).kind == ChatKind::None, "malformed chat packets rejected");
    Check(EncodeLocalChat(1u, std::string(300u, 'x')).size() == 7u + kMaxChatBytes, "oversized chat clamped safely");
}

void TestPartyRules() {
    using namespace nage64;
    Check(IsPartyOpcode(Packet{0xA5, 0x27}) && IsPartyOpcode(Packet{0xA6, 0x27}) &&
          IsPartyOpcode(Packet{0xA8, 0x27}) && IsPartyOpcode(Packet{0xAC, 0x27}) &&
          IsPartyOpcode(Packet{0xAF, 0x27}) && !IsPartyOpcode(Packet{0xA4, 0x27}),
          "party opcode filter matches N-Age 9.0");

    PartyTable pt;
    const PartyMemberInfo m1{101u, 1u, 50u, "Alice", 10.0f, 20.0f, 1u};
    const PartyMemberInfo m2{102u, 2u, 52u, "Bob",   12.0f, 22.0f, 1u};
    const PartyMemberInfo m3{103u, 3u, 54u, "Carol", 14.0f, 24.0f, 1u};
    const PartyMemberInfo m4{104u, 4u, 56u, "Dave",  16.0f, 26.0f, 1u};
    const PartyMemberInfo m5{105u, 5u, 58u, "Eve",   18.0f, 28.0f, 1u};

    auto n = pt.Invite(101u, 102u, false);
    Check(n.size() == 1u && n[0].to_char_id == 101u && n[0].packet == Packet{0xAD, 0x27, 5, 0}, "offline invite rejected");

    n = pt.Invite(101u, 102u, true);
    Check(n.size() == 1u && n[0].to_char_id == 102u && n[0].packet == Packet{0xA7, 0x27, 101, 0, 0, 0}, "invite sends 0x27A7");
    n = pt.Cancel(101u, 102u);
    Check(n.size() == 1u && n[0].to_char_id == 102u && n[0].packet == Packet{0xAB, 0x27}, "cancel sends 0x27AB");

    Check(pt.Invite(101u, 102u, true).size() == 1u, "re-invite succeeds");
    n = pt.Reject(101u, 102u);
    Check(n.size() == 1u && n[0].to_char_id == 101u && n[0].packet == Packet{0xAD, 0x27, 1, 0}, "reject sends 0x27AD");

    Check(pt.Invite(101u, 102u, true).size() == 1u, "invite again");
    n = pt.Accept(101u, 102u, {m1, m2});
    Check(n.size() == 2u && pt.InParty(101u) && pt.InParty(102u) && pt.LeaderOf(102u) == 101u &&
          n[0].to_char_id == 101u && n[0].packet.size() == 31u && n[0].packet[0] == 0xA4 && n[0].packet[2] == 102u &&
          n[1].to_char_id == 102u && n[1].packet.size() == 31u && n[1].packet[0] == 0xA4 && n[1].packet[2] == 101u,
          "accept forms 2-person party with exact 31B 0x27A4");

    // Non-leader cannot invite
    n = pt.Invite(102u, 103u, true);
    Check(n.size() == 1u && n[0].packet == Packet{0xAD, 0x27, 2, 0}, "non-leader invite refused");

    // 3rd member receives 0x27AA (7 + 3 * 35 = 112B), existing 2 receive 0x27A9 (31B)
    Check(pt.Invite(101u, 103u, true).size() == 1u, "invite 3rd member");
    n = pt.Accept(101u, 103u, {m1, m2, m3});
    Check(n.size() == 3u && n[0].packet[0] == 0xA9 && n[1].packet[0] == 0xA9 &&
          n[2].to_char_id == 103u && n[2].packet[0] == 0xAA && n[2].packet.size() == 7u + 3u * 35u &&
          n[2].packet[6] == 3u && n[2].packet[7] == 101u,
          "3rd member gets 0x27AA (35B stride) and members get 0x27A9");

    // 4th member fills party; 5th rejected
    Check(pt.Invite(101u, 104u, true).size() == 1u && pt.Accept(101u, 104u, {m1, m2, m3, m4}).size() == 4u, "4th member joins");
    n = pt.Invite(101u, 105u, true);
    Check(n.size() == 1u && n[0].packet == Packet{0xAD, 0x27, 2, 0}, "5th member refused when party full");

    // Leader leaves -> leadership transfers to 102
    n = pt.Leave(101u, true);
    Check(!pt.InParty(101u) && pt.LeaderOf(103u) == 102u && pt.MembersOf(102u).size() == 3u &&
          n[0].to_char_id == 101u && n[0].packet == Packet{0xB0, 0x27}, "leader leave transfers leadership");

    // Leave down to 1 -> auto-disband
    pt.Leave(102u, true);
    pt.Leave(103u, true);
    Check(!pt.InParty(103u) && !pt.InParty(104u) && pt.MembersOf(104u).empty(), "party disbands when < 2 remain");
    Check(pt.Leave(104u, true)[0].packet == Packet{0xB1, 0x27, 4, 0}, "solo leave returns 0x27B1");
}

void TestWarehouseRules() {
    using namespace nage64;
    Check(IsWarehouseOpcode(Packet{0x32, 0x28}) && IsWarehouseOpcode(Packet{0x35, 0x28}) &&
          IsWarehouseOpcode(Packet{0x38, 0x28}) && IsWarehouseOpcode(Packet{0x44, 0x28}) &&
          IsWarehouseOpcode(Packet{0x47, 0x28}) && IsWarehouseOpcode(Packet{0x4A, 0x28}) &&
          IsWarehouseOpcode(Packet{0x72, 0x28}) && IsWarehouseOpcode(Packet{0x75, 0x28}) &&
          !IsWarehouseOpcode(Packet{0x73, 0x28}), "warehouse/bank/ATM opcode filter matches N-Age 9.0");

    PlayerInventory inv{};
    inv.money = 100000u;
    inv.bank_money = 50000u;
    auto amt = [](uint16_t op, uint32_t v) {
        return Packet{
            static_cast<uint8_t>(op & 0xFFu), static_cast<uint8_t>((op >> 8u) & 0xFFu),
            static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8u) & 0xFFu),
            static_cast<uint8_t>((v >> 16u) & 0xFFu), static_cast<uint8_t>((v >> 24u) & 0xFFu)
        };
    };

    Check(*HandleWarehousePacket(inv, Packet{0x32, 0x28}) == amt(kOpBankBalanceOk, 50000u), "bank balance reply");
    Check(*HandleWarehousePacket(inv, amt(kOpBankDepositReq, 25000u)) == Packet{0x39, 0x28} &&
          inv.money == 75000u && inv.bank_money == 75000u, "bank deposit moves money -> bank");
    Check(*HandleWarehousePacket(inv, amt(kOpAtmWithdrawReq, 15000u)) == Packet{0x48, 0x28} &&
          inv.money == 90000u && inv.bank_money == 60000u, "ATM withdraw moves bank -> money");
    Check(*HandleWarehousePacket(inv, Packet{0x44, 0x28}) == amt(kOpAtmBalanceOk, 60000u), "ATM balance reflects update");
    Check(*HandleWarehousePacket(inv, amt(kOpBankDepositReq, 0u)) == Packet{0x3A, 0x28, 0xE8, 0x17} &&
          *HandleWarehousePacket(inv, amt(kOpBankDepositReq, 999999u)) == Packet{0x3A, 0x28, 0xEA, 0x17} &&
          *HandleWarehousePacket(inv, amt(kOpAtmWithdrawReq, 999999u)) == Packet{0x49, 0x28, 0xEA, 0x17},
          "invalid/insufficient bank & ATM requests rejected safely");

    inv.money = kMaxSafeMoney;
    Check(*HandleWarehousePacket(inv, amt(kOpBankWithdrawReq, 1u)) == Packet{0x37, 0x28, 0xEB, 0x17},
          "bank withdraw overflow rejected safely");

    // Warehouse item put/take (hand <-> storage[0..11])
    inv.hand[0] = 0x09; inv.hand[1] = 0x52; // item 21001
    Check(*HandleWarehousePacket(inv, Packet{0x72, 0x28, 12}) == Packet{0x74, 0x28, 1, 0}, "out-of-range slot refused");
    Check(*HandleWarehousePacket(inv, Packet{0x72, 0x28, 3}) == Packet{0x73, 0x28} &&
          inv.hand[0] == 0 && inv.storage[3][0] == 0x09 && inv.storage[3][1] == 0x52, "put hand -> warehouse slot 3");
    inv.hand[0] = 1;
    Check(*HandleWarehousePacket(inv, Packet{0x72, 0x28, 3}) == Packet{0x74, 0x28, 1, 0} &&
          *HandleWarehousePacket(inv, Packet{0x75, 0x28, 3}) == Packet{0x77, 0x28, 1, 0},
          "occupied target / non-empty cursor refused");
    inv.hand.fill(0);
    Check(*HandleWarehousePacket(inv, Packet{0x75, 0x28, 3}) == Packet{0x76, 0x28} &&
          inv.storage[3][0] == 0 && inv.hand[0] == 0x09 && inv.hand[1] == 0x52, "take warehouse slot 3 -> hand");

    EnterWorldSnapshot snap{};
    inv.ApplyTo(snap);
    snap.hand.fill(0);
    snap.storage[5 * 60] = 0xAA;
    snap.bank_money = 12345u;
    const auto back = PlayerInventory::From(snap);
    Check(back.storage[5][0] == 0xAA && back.bank_money == 12345u, "PlayerInventory round-trips storage & bank_money");
}

void TestPartyExpAndStatus() {
    using namespace nage64;
    Check(CalcPartyExpShare(1000u, 1u) == 1000u, "solo party exp unchanged");
    Check(CalcPartyExpShare(1000u, 2u) == 550u, "2-player party exp share (+10% bonus split 2 ways)");
    Check(CalcPartyExpShare(1000u, 4u) == 325u, "4-player party exp share (+30% bonus split 4 ways)");
    PartyMemberInfo m{};
    m.char_id = 777u; m.char_no = 2; m.level = 55; m.name = "Healer"; m.x = 12.0f; m.z = 34.0f; m.map_id = 1;
    const auto st = EncodePartyStatus(kPartyStatusDead, m, 0u);
    Check(st.size() == 38u && st[0] == 0xBE && st[1] == 0x27 && st[2] == kPartyStatusDead &&
          st[3] == (777u & 0xFFu) && st[7] == 2 && st[8] == 55 && st[31] == 1,
          "0x27BE party status packet matches 38B legacy layout");
}

void TestTradeRules() {
    using namespace nage64;
    TradeTable tr;
    PlayerInventory a{}, b{};
    a.money = 50000u; b.money = 20000u;
    a.hand[0] = 0x09; a.hand[1] = 0x52; a.hand[6] = 1; // item 21001
    b.hand[0] = 0x0A; b.hand[1] = 0x52; b.hand[6] = 1; // item 21002

    auto r = tr.Start(1, 2, true, false);
    Check(!r.notices.empty() && r.notices[0].packet[0] == 0x73 && r.notices[0].packet[2] == kTradeReasonTooFar,
          "trade rejects out-of-range target");
    tr.SetAllowTrade(2, false);
    r = tr.Start(1, 2, true, true);
    Check(!r.notices.empty() && r.notices[0].packet[2] == kTradeReasonRefused, "trade respects allow flag");
    tr.SetAllowTrade(2, true);
    r = tr.Start(1, 2, true, true);
    Check(tr.InTrade(1) && tr.PeerOf(1) == 2 && r.notices.size() == 2 &&
          r.notices[0].packet[0] == 0x72 && r.notices[1].packet[0] == 0x6E, "trade starts with 0x2772 + 0x276E");

    r = tr.AddItem(1, a, 0, 1, 2);
    Check(a.hand[0] == 0 && r.save_a == 1 && r.notices.size() == 2 && r.notices[1].packet.size() == 64u &&
          r.notices[1].packet[0] == 0x7F && r.notices[1].packet[62] == 1 && r.notices[1].packet[63] == 2,
          "trade add item moves hand -> staged & notifies peer 0x277F");
    (void)tr.AttachAck(2, true, 5);
    r = tr.AddItem(2, b, 0, 0, 0);
    Check(b.hand[0] == 0 && r.save_a == 2, "peer adds item");

    r = tr.SetMoney(1, a, 100000u);
    Check(r.notices[0].packet[0] == 0x8C, "trade rejects money > balance");
    r = tr.SetMoney(1, a, 10000u);
    Check(r.notices[0].packet[0] == 0x8B && r.notices[1].packet[0] == 0x89, "trade sets money & notifies peer");

    // Overflow guard
    b.money = kMaxTradeMoney;
    (void)tr.CheckOn(2, b, a);
    r = tr.CheckOn(1, a, b);
    Check(!r.completed && r.notices[0].packet[0] == 0x7B && r.notices[0].packet[2] == kTradeReasonOverflow,
          "trade refuses money overflow before committing");
    b.money = 20000u;

    // Atomic swap
    r = tr.CheckOn(1, a, b);
    Check(r.completed && !tr.InTrade(1) && a.money == 40000u && b.money == 30000u &&
          b.bag[5][0] == 0x09 && b.bag[5][1] == 0x52 && a.bag[0][0] == 0x0A && a.bag[0][1] == 0x52,
          "trade atomically swaps money and items into preferred bag slot");

    // Disconnect returns items cleanly
    a.hand[0] = 0x0B; a.hand[1] = 0x52;
    (void)tr.Start(1, 2, true, true);
    (void)tr.AddItem(1, a, 0, 0, 0);
    r = tr.Disconnect(2, &b, &a);
    Check(!tr.InTrade(1) && !tr.InTrade(2) && r.save_b == 1 && a.bag[1][0] == 0x0B && a.bag[1][1] == 0x52,
          "trade disconnect returns staged items to owner");
}

void TestUpgradeRules() {
    using namespace nage64;
    UpgradeTable ut;
    std::string err;
    Check(ut.ParseProbs("level\trating\tup_min\tup_max\tsame_min\tsame_max\tlost_min\tlost_max\tcost\n"
                        "0\t100\t0\t95\t96\t99\t100\t100\t0\n"
                        "3\t100\t0\t60\t61\t85\t86\t100\t450000\n"
                        "9\t100\t0\t10\t11\t38\t39\t100\t8000000\n", err), "upgrade probs parse");
    Check(ut.ParseChains("item_id\tnext_id\tcur_level\n21001\t51501\t0\n51503\t51504\t3\n51509\t51510\t9\n", err), "upgrade chains parse");
    Check(ut.ParseStones("item_id\tstone_type\n45501\t2\n45516\t3\n", err), "upgrade stones parse");

    PlayerInventory inv{};
    inv.money = 10000000u;
    inv.bag[0][0] = 0x09; inv.bag[0][1] = 0x52; inv.bag[0][6] = 1; // 21001 Square Stick
    inv.bag[1][0] = 0xC5; inv.bag[1][1] = 0xB1; inv.bag[1][6] = 2; // 45516? wait: 45501 = 0xB1BD
    inv.bag[1][0] = 0xBD; inv.bag[1][1] = 0xB1; inv.bag[1][6] = 2; // 45501 NanoGem A (type 2)

    const std::vector<uint8_t> req{0xB2, 0x29, 0, 0, 0, 0, 0, 1};
    // +0 -> +1 success (roll 10)
    auto r = HandleUpgradePacket(inv, ut, "Hero", req, 10u);
    Check(r && r->changed && r->packet.size() == 68u && r->packet[0] == 0xB3 && r->packet[2] == 0 &&
          (inv.bag[0][0] | (inv.bag[0][1] << 8)) == 51501u && inv.bag[1][6] == 1 && r->broadcast.empty(),
          "upgrade +0->+1 replaces item ID and consumes 1 NanoGem");

    // Wrong stone for +3 (NanoGem type 2 refused)
    inv.bag[0][0] = static_cast<uint8_t>(51503u & 0xFFu); inv.bag[0][1] = static_cast<uint8_t>(51503u >> 8u);
    r = HandleUpgradePacket(inv, ut, "Hero", req, 10u);
    Check(r && !r->changed && r->packet[0] == 0xB4 && r->packet[2] == kUpgradeErrBadGem,
          "NanoGem refused for +3 upgrade");

    // High stone (45516 AttoGold Gem = 0xB1CC) +3 -> +4 same (roll 70)
    inv.bag[1][0] = 0xCC; inv.bag[1][1] = 0xB1; inv.bag[1][6] = 3;
    r = HandleUpgradePacket(inv, ut, "Hero", req, 70u);
    Check(r && r->changed && r->packet[0] == 0xB3 && r->packet[2] == 1 &&
          (inv.bag[0][0] | (inv.bag[0][1] << 8)) == 51503u && inv.money == 9550000u,
          "upgrade same keeps item ID and charges money");

    // +9 -> +10 success triggers 0x29B5 broadcast!
    inv.bag[0][0] = static_cast<uint8_t>(51509u & 0xFFu); inv.bag[0][1] = static_cast<uint8_t>(51509u >> 8u);
    r = HandleUpgradePacket(inv, ut, "Hero", req, 5u);
    Check(r && r->changed && r->packet[0] == 0xB3 && r->packet[2] == 0 &&
          (inv.bag[0][0] | (inv.bag[0][1] << 8)) == 51510u && !r->broadcast.empty() && r->broadcast[0] == 0xB5,
          "upgrade +9->+10 produces 51510 and emits 0x29B5 broadcast");

    // Broken (roll 90 on +3) destroys item and emits 0x29B4 reason 0x0B
    inv.bag[0][0] = static_cast<uint8_t>(51503u & 0xFFu); inv.bag[0][1] = static_cast<uint8_t>(51503u >> 8u);
    r = HandleUpgradePacket(inv, ut, "Hero", req, 90u);
    Check(r && r->changed && r->packet[0] == 0xB4 && r->packet[2] == kUpgradeErrBroken && inv.bag[0][0] == 0,
          "upgrade break destroys item and replies 0x29B4 reason 0x0B");
}

void TestUnionRules() {
    using namespace nage64;
    UnionTable ut;
    auto r = ut.Chat(1, "Lead", "hi");
    Check(r.notices.size() == 1 && r.notices[0].packet[0] == 0x0C && r.notices[0].packet[2] == kUnionErrNoUnion,
          "solo union chat rejected with 0x2A0C reason=2");

    r = ut.Create(1, "Lead", 50, "TestGuild");
    Check(r.db_dirty && r.changed_union_id >= 3000u && r.notices[0].packet[0] == 0x0A, "union create ok");
    const uint16_t uid = r.changed_union_id;
    Check(ut.Create(2, "Two", 10, "TestGuild").notices[0].packet[0] == 0x0B, "duplicate union name rejected");
    (void)ut.JoinDirect(uid, 2, "Mem", 20);

    r = ut.Info(1);
    Check(r.notices[0].packet.size() == 73u && r.notices[0].packet[0] == 0xEA && r.notices[0].packet[2] == 2, "union info 73B with 2 members");
    r = ut.MemberList(1, 0, {1});
    Check(r.notices[0].packet.size() == 3u + 2u * 44u && r.notices[0].packet[0] == 0xED && r.notices[0].packet[2] == 2, "union list 3+44*N");

    r = ut.Chat(1, "Lead", "guild-hi");
    Check(r.notices.size() == 3 && r.notices[0].packet[0] == 0x0B &&
          r.notices[1].packet[0] == 0x0D && r.notices[1].packet[2] == 4 && r.notices[1].packet[19] == 8,
          "union chat fans out exact 0x2A0D to all members");

    r = ut.ChangeRank(1, 2, kUnionGradeVice);
    Check(r.db_dirty && ut.FindMember(2)->grade == kUnionGradeVice, "union rank updated");
    r = ut.ChangeNickname(1, 2, "Ace");
    Check(r.db_dirty && ut.FindMember(2)->nickname == "Ace", "union nickname updated");
    r = ut.Leave(1);
    Check(r.db_dirty && !r.union_deleted && ut.FindById(uid)->owner_id == 2, "leader leave transfers ownership");
    r = ut.Leave(2);
    Check(r.db_dirty && r.union_deleted && ut.FindById(uid) == nullptr, "last member leave disbands union");

    // Apply / AppList / AcceptApp / RejectApp
    r = ut.Create(10, "Boss", 80, "Alpha");
    const uint16_t a_uid = r.changed_union_id;
    r = ut.Apply(11, "App1", 30, "Alpha");
    Check(r.notices[0].packet[0] == 0xF1, "union apply accepted into pending queue");
    r = ut.AppList(10, 0);
    Check(r.notices[0].packet[0] == 0xF4 && r.notices[0].packet.size() == 3u + 33u && r.notices[0].packet[2] == 1,
          "union applicant list returns exact 3+33*N");
    r = ut.AcceptApp(10, 11);
    Check(r.db_dirty && ut.UnionIdOf(11) == a_uid && r.notices[0].packet[0] == 0xFA,
          "union accept adds member and emits 0x27FA");
    (void)ut.Apply(12, "App2", 25, "Alpha");
    r = ut.RejectApp(10, 12);
    Check(ut.UnionIdOf(12) == 0 && r.notices[0].packet[0] == 0xFC, "union reject removes pending applicant");
}

void TestGmCommands() {
    using namespace nage64;
    GmAllowList gms;
    gms.Add("AdminHero");
    Check(gms.IsGm("adminhero") && !gms.IsGm("Player1"), "GM allowlist is case-insensitive");
    const auto c1 = ParseGmCommand("/item 21001 3");
    Check(c1.kind == GmCommandKind::Item && c1.arg1 == 21001u && c1.arg2 == 3u, "parse /item command");
    const auto c2 = ParseGmCommand("/warp 7 100 150");
    Check(c2.kind == GmCommandKind::Warp && c2.arg1 == 7u && c2.has_coords && c2.fx == 100.0f && c2.fz == 150.0f,
          "parse /warp command");
    const auto c3 = ParseGmCommand("/notice Hello World");
    Check(c3.kind == GmCommandKind::Notice && c3.text == "Hello World", "parse /notice command");
    Progress p{}; p.level = 1; p.hp = 1;
    PlayerInventory inv{}; ShopTable shops; uint32_t serial = 500u; bool dirty = false;
    (void)ApplyGmSelfCommand(ParseGmCommand("/money 99999"), p, inv, 100, 50, 50, serial, shops, dirty);
    Check(dirty && inv.money == 99999u, "GM /money sets balance");
    (void)ApplyGmSelfCommand(ParseGmCommand("/lv 120"), p, inv, 500, 100, 100, serial, shops, dirty);
    Check(dirty && p.level == 120u && p.hp == 500, "GM /lv sets level and refills HP");
    (void)ApplyGmSelfCommand(ParseGmCommand("/item 21001 1"), p, inv, 500, 100, 100, serial, shops, dirty);
    Check(dirty && (inv.bag[0][0] | (inv.bag[0][1] << 8)) == 21001u, "GM /item spawns item into bag");
}

void TestBItemTItm() {
    using namespace nage64;
    ShopTable table;
    std::string err;
    Check(table.Parse("npc\trole\titem\tname\tprice\tstack\tslot\tdurability\n"
                      "Chef\t1\t11001\tSandwich\t340\t255\t0\t0\n", err), "parse shop for BItem/TItm");
    Check(table.ParseItems("item\tname\tprice\tstack\tslot\tdurability\tusable\n"
                           "11001\tSandwich\t340\t255\t0\t0\t1\n"
                           "42501\tEmpty Box\t100\t1\t0\t0\t0\n"
                           "42502\tFood Box\t100\t1\t0\t0\t0\n", err), "parse items for BItem/TItm");

    PlayerInventory inv{};
    inv.money = 10000u;
    uint32_t serial = 9000u;
    const auto near_by = [&](uint32_t npc) { return npc == 1u ? &table.shops()[0] : nullptr; };
    const auto run = [&](std::vector<uint8_t> p) {
        const auto r = HandleShopPacket(inv, table, near_by, serial, p);
        return r ? r->packet : std::vector<uint8_t>{0xFFu};
    };
    const auto u16 = [](const std::vector<uint8_t>& p, size_t o = 0) {
        return static_cast<uint16_t>(p[o] | (static_cast<uint16_t>(p[o + 1]) << 8u));
    };
    const auto u32 = [&](const std::vector<uint8_t>& p, size_t o) {
        return static_cast<uint32_t>(u16(p, o)) | (static_cast<uint32_t>(u16(p, o + 2)) << 16u);
    };
    const auto mk10 = [](uint16_t op, uint32_t npc, uint16_t item, uint8_t ss, uint8_t ds) {
        std::vector<uint8_t> p(10, 0);
        std::memcpy(p.data(), &op, 2);
        std::memcpy(p.data() + 2, &npc, 4);
        std::memcpy(p.data() + 6, &item, 2);
        p[8] = ss; p[9] = ds;
        return p;
    };

    // BuyTItm (0x287E -> 0x287F / 0x2880)
    auto r = run(mk10(kOpBuyTItm, 1u, 42501u, 0u, 0u));
    Check(u16(r) == kOpBuyTItmOk && r.size() == 6u && u32(r, 2) == 9900u &&
          (inv.storage[0][0] | (inv.storage[0][1] << 8)) == 42501u, "0x287E BuyTItm places box in storage[0]");
    Check(u16(run(mk10(kOpBuyTItm, 99u, 42501u, 0u, 1u))) == kOpBuyTItmReject &&
          u16(run(mk10(kOpBuyTItm, 1u, 42501u, 0u, 0u))) == kOpBuyTItmReject &&
          u16(run(mk10(kOpBuyTItm, 1u, 42501u, 0u, 12u))) == kOpBuyTItmReject,
          "0x287E rejects far NPC, occupied slot, and out-of-range storage slot");

    // SellTItm (0x2881 -> 0x2882 / 0x2883)
    r = run(mk10(kOpSellTItm, 1u, 42501u, 0u, 0u));
    Check(u16(r) == kOpSellTItmOk && r.size() == 6u && u32(r, 2) == 9950u && inv.storage[0][0] == 0,
          "0x2881 SellTItm sells storage[0] at 50%");
    Check(u16(run(mk10(kOpSellTItm, 1u, 42501u, 0u, 0u))) == kOpSellTItmReject,
          "0x2881 rejects empty storage slot");

    // Overflow guard on SellTItm
    inv.money = 1'999'999'990u;
    inv.storage[0][0] = static_cast<uint8_t>(42501u & 0xFFu);
    inv.storage[0][1] = static_cast<uint8_t>(42501u >> 8u);
    r = run(mk10(kOpSellTItm, 1u, 42501u, 0u, 0u));
    Check(u16(r) == kOpSellTItmReject && u16(r, 2) == 0x14u && inv.storage[0][0] != 0,
          "0x2881 rejects money overflow cleanly");
    inv.storage[0].fill(0);
    inv.money = 10000u;

    // BuyFTItm (0x287B -> 0x287C 66B / 0x287D)
    r = run(mk10(kOpBuyFTItm, 1u, 11001u, 0u, 2u));
    Check(u16(r) == kOpBuyFTItmOk && r.size() == 66u && u16(r, 2) == 42502u && u16(r, 4) == 11001u &&
          u16(r, 8) == 10u && u16(r, 10) == 100u && u32(r, 18) == 9001u && u32(r, 54) == 9010u &&
          u32(r, 62) == 10000u - 3400u,
          "0x287B BuyFTItm returns 66B 0x287C with inner_id=11001 and 10 sub-serials");
    Check(u16(run(mk10(kOpBuyFTItm, 1u, 42501u, 0u, 3u))) == kOpBuyFTItmReject &&
          u16(run(mk10(kOpBuyFTItm, 1u, 42503u, 0u, 3u))) == kOpBuyFTItmReject &&
          u16(run(mk10(kOpBuyFTItm, 1u, 11001u, 0u, 2u))) == kOpBuyFTItmReject,
          "0x287B rejects Empty Box, unmatched box type (42503 at Chef), and occupied storage slot");

    // OpenBItem rejects box-in-box (IsBoxItemId(inner_id))
    inv.storage[3].fill(0);
    inv.storage[3][0] = static_cast<uint8_t>(42502u & 0xFFu);
    inv.storage[3][1] = static_cast<uint8_t>(42502u >> 8u);
    inv.storage[3][2] = static_cast<uint8_t>(42502u & 0xFFu);
    inv.storage[3][3] = static_cast<uint8_t>(42502u >> 8u);
    inv.storage[3][6] = 1u;
    inv.storage[3][16] = 77u;
    std::vector<uint8_t> ob_box(112, 0);
    ob_box[0] = static_cast<uint8_t>(kOpOpenBItem & 0xFFu);
    ob_box[1] = static_cast<uint8_t>(kOpOpenBItem >> 8u);
    ob_box[2] = 3u; ob_box[3] = 1u;
    ob_box[4 + 4] = 5u; ob_box[4 + 5] = 1u;
    Check(u16(run(ob_box)) == kOpOpenBItemReject && (inv.storage[3][0] | (inv.storage[3][1] << 8)) == 42502u &&
          inv.bag[5][0] == 0,
          "0x2878 rejects box-in-box (IsBoxItemId(inner_id))");
    inv.storage[3].fill(0);

    // OpenBItem (0x2878 112B -> 0x2879 2B / 0x287A 4B)
    std::vector<uint8_t> ob(112, 0);
    ob[0] = static_cast<uint8_t>(kOpOpenBItem & 0xFFu);
    ob[1] = static_cast<uint8_t>(kOpOpenBItem >> 8u);
    ob[2] = 2u; // storage[2]
    ob[3] = 2u; // 2 entries: 4 + 6
    for (size_t i = 0; i < 10u; ++i) std::memcpy(ob.data() + 4u + i * 6u, r.data() + 18u + i * 4u, 4u);
    ob[4u + 4u] = 0u; ob[4u + 5u] = 3u; // bad sum (3+6 != 10) first
    ob[10u + 4u] = 1u; ob[10u + 5u] = 6u;
    Check(u16(run(ob)) == kOpOpenBItemReject && (inv.storage[2][0] | (inv.storage[2][1] << 8)) == 42502u,
          "0x2878 rejects mismatched total qty without clearing box");

    ob[4u + 5u] = 4u; // 4 + 6 = 10
    r = run(ob);
    Check(u16(r) == kOpOpenBItemOk && r.size() == 2u && inv.storage[2][0] == 0 &&
          (inv.bag[0][0] | (inv.bag[0][1] << 8)) == 11001u && inv.bag[0][56] == 4u &&
          (inv.bag[1][0] | (inv.bag[1][1] << 8)) == 11001u && inv.bag[1][56] == 6u &&
          std::memcmp(inv.bag[0].data() + 2, inv.bag[1].data() + 2, 4) != 0,
          "0x2878 unpacks box into bag[0]=4 and bag[1]=6 with distinct serials and clears storage[2]");
    Check(u16(run(ob)) == kOpOpenBItemReject, "0x2878 rejects already-unpacked storage slot");

    // OpenBItem ignores client hint_serial when stored sub-serial is 0
    inv.storage[4].fill(0);
    inv.storage[4][0] = static_cast<uint8_t>(42502u & 0xFFu);
    inv.storage[4][1] = static_cast<uint8_t>(42502u >> 8u);
    inv.storage[4][2] = static_cast<uint8_t>(11001u & 0xFFu);
    inv.storage[4][3] = static_cast<uint8_t>(11001u >> 8u);
    inv.storage[4][6] = 2u;
    inv.storage[4][16] = 10u; // sub-serial[0] = 10, sub-serial[1] = 0
    std::vector<uint8_t> ob_hint(112, 0);
    ob_hint[0] = static_cast<uint8_t>(kOpOpenBItem & 0xFFu);
    ob_hint[1] = static_cast<uint8_t>(kOpOpenBItem >> 8u);
    ob_hint[2] = 4u; ob_hint[3] = 2u;
    const uint32_t forged_serial = 0xDEADBEEFu;
    std::memcpy(ob_hint.data() + 10u, &forged_serial, 4u);
    ob_hint[4u + 4u] = 6u; ob_hint[4u + 5u] = 1u;
    ob_hint[10u + 4u] = 7u; ob_hint[10u + 5u] = 1u;
    const uint32_t serial_before_hint = serial;
    Check(u16(run(ob_hint)) == kOpOpenBItemOk &&
          u32(std::vector<uint8_t>(inv.bag[6].begin(), inv.bag[6].end()), 2) == 10u &&
          u32(std::vector<uint8_t>(inv.bag[7].begin(), inv.bag[7].end()), 2) == serial_before_hint &&
          u32(std::vector<uint8_t>(inv.bag[7].begin(), inv.bag[7].end()), 2) != forged_serial,
          "0x2878 ignores client hint_serial when stored sub-serial is 0");
}

void TestPersonalShop() {
    using namespace nage64;
    ShopTable shop_table;
    std::string err;
    Check(shop_table.ParseItems("item\tname\tprice\tstack\tslot\tdurability\tusable\n"
                                "11001\tSandwich\t340\t255\t0\t0\t1\n"
                                "21001\tStick\t500\t1\t3\t7770\t0\n"
                                "42502\tFood Box\t100\t1\t0\t0\t0\n", err), "parse items for personal shop");

    PersonalShopTable ps;
    PlayerInventory seller{}, buyer{};
    seller.money = 1000u;
    buyer.money = 50000u;
    // Seller bag[0] = 3x Sandwich (11001), storage[0] = Food Box (42502)
    seller.bag[0][0] = static_cast<uint8_t>(11001u & 0xFFu);
    seller.bag[0][1] = static_cast<uint8_t>(11001u >> 8u);
    seller.bag[0][2] = 11u;
    seller.bag[0][8] = 10u;
    seller.bag[0][56] = 3u;
    seller.bag[0][58] = 20u;

    seller.storage[0][0] = static_cast<uint8_t>(42502u & 0xFFu);
    seller.storage[0][1] = static_cast<uint8_t>(42502u >> 8u);
    seller.storage[0][2] = static_cast<uint8_t>(11001u & 0xFFu);
    seller.storage[0][3] = static_cast<uint8_t>(11001u >> 8u);
    seller.storage[0][4] = 10u;
    seller.storage[0][6] = 10u;
    seller.storage[0][8] = 100u;
    seller.storage[0][16] = 77u;
    seller.storage[0][56] = 10u;
    seller.storage[0][58] = 100u;

    auto o = ps.SetupOpen(100u, false, true);
    Check(ps.InSetup(100u) && o.notices[0].packet[0] == 0x8Fu, "0x2A8E setup open succeeds");
    o = ps.SetupClose(100u);
    Check(!ps.InSetup(100u) && o.notices[0].packet[0] == 0x92u, "0x2A91 setup cancel succeeds");

    struct OpenEntry { uint8_t c; uint8_t s; uint32_t p; };
    auto mk_open = [](std::string_view title, std::initializer_list<OpenEntry> items) {
        std::vector<uint8_t> p(104, 0);
        p[0] = static_cast<uint8_t>(kOpPersonalShopOpenReq & 0xFFu);
        p[1] = static_cast<uint8_t>(kOpPersonalShopOpenReq >> 8u);
        p[2] = static_cast<uint8_t>(title.size());
        std::memcpy(p.data() + 3u, title.data(), title.size());
        p[43] = static_cast<uint8_t>(items.size());
        size_t i = 0;
        for (const auto& it : items) {
            p[44u + i * 6u] = it.c;
            p[45u + i * 6u] = it.s;
            std::memcpy(p.data() + 46u + i * 6u, &it.p, 4u);
            ++i;
        }
        return p;
    };

    // Overflow & bad input checks
    Check(ps.Open(100u, 1u, seller, false, true, mk_open("", {OpenEntry{2u, 0u, 500u}})).notices[0].packet[0] == 0x7Fu &&
          ps.Open(100u, 1u, seller, false, true, mk_open("Shop", {OpenEntry{2u, 0u, 2'000'000'000u}})).notices[0].packet[0] == 0x7Fu &&
          ps.Open(100u, 1u, seller, true, true, mk_open("Shop", {OpenEntry{2u, 0u, 500u}})).notices[0].packet[0] == 0x7Fu &&
          !ps.InShop(100u),
          "0x2A7D rejects empty title, money overflow, and active P2P trade");

    o = ps.Open(100u, 1u, seller, false, true, mk_open("MyShop", {OpenEntry{2u, 0u, 1500u}, OpenEntry{3u, 0u, 2500u}}));
    Check(ps.InShop(100u) && o.notices[0].packet[0] == 0x7Eu && o.area_is_open &&
          o.area_packet.size() == 13u && o.area_packet[0] == 0x7Cu,
          "0x2A7D opens Personal Shop with 0x2A7E + 0x2A7C banner");

    // Inspect (0x2A84 -> fixed 653B 0x2A85) + 20 viewer cap
    Check(ps.Inspect(200u, 100u, true, false).notices[0].packet[0] == 0x86u, "0x2A84 rejects out-of-range");
    o = ps.Inspect(200u, 100u, true, true);
    Check(o.notices[0].packet.size() == kPersonalShopListSize && o.notices[0].packet[0] == 0x85u &&
          o.notices[0].packet[2] == 2u && o.notices[0].packet[3 + 10] == 20u && o.notices[0].packet[3 + 64] == 0u,
          "0x2A84 returns exact 653B 0x2A85 with max_durability and sold=0");
    for (uint32_t v = 201u; v < 220u; ++v) (void)ps.Inspect(v, 100u, true, true);
    Check(ps.Inspect(299u, 100u, true, true).notices[0].packet[0] == 0x86u, "0x2A84 enforces 20-viewer cap");

    // Buy validation failures
    uint32_t serial = 50000u;
    Check(ps.Buy(200u, 100u, 0u, 3u, 0u, true, true, buyer, seller, serial, &shop_table).notices[0].packet[0] == 0x8Cu &&
          ps.Buy(100u, 100u, 0u, 2u, 0u, true, true, seller, seller, serial, &shop_table).notices[0].packet[0] == 0x8Cu,
          "0x2A8A rejects mismatched container and self-buy");

    // Buy bag stack split (3 -> 2 on seller, 1 on buyer with fresh serial)
    o = ps.Buy(200u, 100u, 0u, kPersonalShopContainerBag, 4u, true, true, buyer, seller, serial, &shop_table);
    Check(o.save_buyer == 200u && o.save_seller == 100u && buyer.money == 48500u && seller.money == 2500u &&
          seller.bag[0][56] == 2u && buyer.bag[4][56] == 1u &&
          (buyer.bag[4][2] | (buyer.bag[4][3] << 8)) == (50000u & 0xFFFFu) &&
          o.notices[0].packet.size() == 68u && o.notices[0].packet[0] == 0x8Bu &&
          o.notices[1].packet.size() == 15u && o.notices[1].packet[0] == 0x8Du &&
          o.notices.size() >= 21u && ps.InShop(100u),
          "0x2A8A stack split assigns fresh serial, updates money, and notifies seller + viewers");

    // Buy last item (TItm box) -> auto-closes shop and emits 0x2A80 + 0x2A82
    o = ps.Buy(200u, 100u, 1u, kPersonalShopContainerTItm, 1u, true, true, buyer, seller, serial, &shop_table);
    Check(o.save_buyer == 200u && o.save_seller == 100u && buyer.money == 46000u && seller.money == 5000u &&
          seller.storage[0][0] == 0 && (buyer.storage[1][0] | (buyer.storage[1][1] << 8)) == 42502u &&
          !ps.InShop(100u) && !o.area_is_open && o.area_packet.size() == 6u && o.area_packet[0] == 0x80u &&
          o.notices.back().packet[0] == 0x82u,
          "0x2A8A buying TItm transfers box and auto-closes shop on last item sold");

    // Reopen and verify Close + ForceClose cleanup
    (void)ps.Open(100u, 1u, seller, false, true, mk_open("Shop2", {OpenEntry{2u, 0u, 500u}}));
    Check(ps.InShop(100u), "reopen succeeds");
    o = ps.Close(100u);
    Check(!ps.InShop(100u) && o.notices[0].packet[0] == 0x82u && o.area_packet[0] == 0x80u,
          "0x2A81 closes shop and emits 0x2A80");
    (void)ps.Open(100u, 1u, seller, false, true, mk_open("Shop3", {OpenEntry{2u, 0u, 500u}}));
    o = ps.ForceClose(100u, false);
    Check(!ps.InShop(100u) && o.area_packet.size() == 6u && o.area_packet[0] == 0x80u,
          "ForceClose on disconnect/death/travel closes shop and emits 0x2A80");
}

int main() {
    TestArchitectureAndWireLayouts();
    TestGeneratedOpcodeRegistry();
    TestPacketReaderWriterRoundTrip();
#ifdef NAGE64_HAS_ORIGINAL_ORACLES
    TestOriginalFramingOracles();
    TestOriginalDropOracles();
#endif
    TestUncapped64BitDropMode();
    TestWorldGridAndMapLevelRules();
    TestBuffManagerAndCrossMapSnapshot();
    TestInventoryBulkStackAndGroundDrops();
    TestUpgradeAndCombatBossEngines();
    TestDatabaseOdbcQueryBuildersAndPool();
    TestCharacterStoreAndSqlGuards();
    TestIocpMultiClientAndPeerClient();
    TestFullMapServerAppBulkProbe();
    TestVerifiedProtocolHandlersEndToEnd();
    TestGameplayV2AndSocialEndToEnd();
    TestLegacyCharCodecParity();
    TestLegacyClientCryptoParity();
    TestLegacyEnterWorldSnapshot();
    TestSpawnWorld();
    TestCombatRules();
    TestSpecialRules();
    TestBossRules();
    TestChatRules();
    TestPartyRules();
    TestPartyExpAndStatus();
    TestTradeRules();
    TestUnionRules();
    TestGmCommands();
    TestUpgradeRules();
    TestWarehouseRules();
    TestMapRules();
    TestNpcShop();
    TestBItemTItm();
    TestPersonalShop();
    TestGameStore();

    std::printf("[RESULT] checks=%d fails=%d\n", g_checks, g_fails);
    return g_fails == 0 ? 0 : 1;
}
