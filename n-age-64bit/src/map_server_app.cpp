#include "nage64/map_server_app.hpp"

#include "nage64/opcodes.hpp"
#include "nage64/opcodes_generated.hpp"
#include "nage64/packet_framing.hpp"

#include <chrono>
#include <cstdio>

namespace nage64 {

MapServerApp::MapServerApp(MapServerConfig cfg)
    : cfg_(std::move(cfg)),
      db_(logger_),
      world_(32.0f),
      buffs_(BuffDurationConfig{}),
      upgrades_(data_, cfg_.max_upgrade_level),
      bosses_(data_, cfg_.legacy_drop_compat, cfg_.drop_multiplier),
      net_(logger_, dispatcher_),
      services_{cfg_, logger_, data_, bosses_, peers_, world_, drops_, net_, buffs_, upgrades_, social_, {}, {}, {}},
      system_peer_("system_server", logger_),
      agent_peer_("agent_server", logger_),
      npc_peer_("npc_server", logger_) {
    data_.SeedDefaultUpgradeProbs();
    RegisterHandlers();
}

MapServerApp::~MapServerApp() {
    Stop();
}

void MapServerApp::RegisterHandlers() {
    RegisterSystemHandlers(dispatcher_, services_);
    RegisterWorldHandlers(dispatcher_, services_);
    RegisterInventoryHandlers(dispatcher_, services_);
    RegisterEconomyAndTableHandlers(dispatcher_, services_);
    RegisterStoreAndPortalHandlers(dispatcher_, services_);
    RegisterChMapAndRelayHandlers(dispatcher_, services_);
    RegisterExtendedRelayHandlers(dispatcher_, services_);
    RegisterLifecycleAndExtHandlers(dispatcher_, services_);
    RegisterWorldCompleteHandlers(dispatcher_, services_);
    RegisterGroups0C0D0FHandlers(dispatcher_, services_);
    RegisterGroup0EHandlers(dispatcher_, services_);
    RegisterInventoryExtHandlers(dispatcher_, services_);
    RegisterDirectReplyHandlers(dispatcher_, services_);
    RegisterGameplayCoreHandlers(dispatcher_, services_);
    RegisterBootTableHandlers(dispatcher_, services_);
    RegisterGameplayV2Handlers(dispatcher_, services_);

    // Disconnect cleanup hook (removes player & peer registry entries)
    net_.SetDisconnectCallback([this](uint64_t session_id) {
        peers_.RemoveBySession(session_id);
        uint32_t char_id = 0;
        if (world_.FindBySession(session_id, char_id)) {
            world_.RemovePlayer(char_id);
            services_.CleanupPlayerState(char_id);
        }
    });

    // Unknown opcode logger enriched with extracted map_server.exe handler VA
    dispatcher_.SetUnknownHandler([this](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        const auto* meta = registry::FindLegacyOpcode(op);
        char buf[160]{};
        if (meta) {
            std::snprintf(buf, sizeof(buf),
                          "Unimplemented opcode=0x%04X (legacy VA=0x%08X %s) body=%zuB session=%llu",
                          op, meta->legacy_handler_va, meta->name, body.size(),
                          static_cast<unsigned long long>(ctx.session_id));
        } else {
            std::snprintf(buf, sizeof(buf),
                          "Unknown opcode=0x%04X body=%zuB session=%llu",
                          op, body.size(), static_cast<unsigned long long>(ctx.session_id));
        }
        logger_.Debug("dispatch", buf);
    });
}

bool MapServerApp::Start(bool test_ephemeral_port) {
    if (running_.load()) return false;

    logger_.Init(test_ephemeral_port ? "" : cfg_.log_file, cfg_.log_to_console, LogLevel::kInfo);
    logger_.Info("boot", "N-Age 64bit Map Server v0.2.0 (x64, C++20, IOCP + ODBC x64)");
    logger_.Info("boot", "map_id=" + std::to_string(cfg_.map_id) +
        " name=" + cfg_.map_name +
        " legacy_opcodes=" + std::to_string(registry::kLegacyOpcodeCount) +
        " max_upgrade=+" + std::to_string(cfg_.max_upgrade_level) +
        " unlock_max_map_lv=" + (cfg_.unlock_max_map_level ? "1" : "0") +
        " bulk_stack=" + (cfg_.bulk_stack_enabled ? "1" : "0") +
        " legacy_drop_compat=" + (cfg_.legacy_drop_compat ? "1" : "0"));

    db_.set_allow_writes(cfg_.odbc_allow_writes);
    db_.Start(test_ephemeral_port ? "" : cfg_.odbc_conn_string, 2);
    if (!test_ephemeral_port && db_.is_configured()) {
        std::string err;
        if (!db_.LoadCatalog(data_, err)) {
            logger_.Warn("db", "SQL catalog load failed (continuing with empty/default catalog): " + err);
        }
    }

    const uint16_t port = test_ephemeral_port ? 0 : cfg_.listen_port;
    const std::string bind = test_ephemeral_port ? "127.0.0.1" : cfg_.bind_address;
    net_.SetRateLimit(cfg_.max_packets_per_sec);
    if (!net_.Start(bind, port, cfg_.max_clients)) {
        db_.Stop();
        return false;
    }

    if (!test_ephemeral_port) {
        auto wire_peer = [this](TcpPeerClient& client, uint8_t type, uint16_t peer_id, uint64_t synthetic_sid) {
            client.SetConnectCallback([this, &client, type, peer_id, synthetic_sid]() {
                PeerServerInfo info{};
                info.server_id = peer_id;
                info.type = type;
                info.session_id = synthetic_sid;
                info.send_payload = [&client](std::span<const uint8_t> pl) { return client.SendPayload(pl); };
                peers_.Register(std::move(info));
                // Send exact live N-Age 9.0 4-byte 0x0004 [listen_port u16] startup handshake
                PacketWriter hs(4);
                hs.WriteU16(0x0004);
                hs.WriteU16(net_.bound_port());
                (void)client.SendPayload(hs.payload());
            });
            client.SetPacketCallback([this, &client, synthetic_sid](std::span<const uint8_t> pl) {
                if (pl.size() < 2) return;
                SessionContext ctx{};
                ctx.session_id = synthetic_sid;
                ctx.send_payload = [&client](std::span<const uint8_t> out) { return client.SendPayload(out); };
                dispatcher_.Dispatch(ctx, pl);
            });
        };
        if (cfg_.system_server_port > 0) {
            wire_peer(system_peer_, server_type::kSystem, cfg_.system_server_port, 0xFFFF'0000'0000'0001ULL);
            system_peer_.Start(cfg_.system_server_host, cfg_.system_server_port);
        }
        if (cfg_.agent_server_port > 0) {
            wire_peer(agent_peer_, server_type::kAgent, cfg_.agent_server_port, 0xFFFF'0000'0000'0002ULL);
            agent_peer_.Start(cfg_.agent_server_host, cfg_.agent_server_port);
        }
        if (cfg_.npc_server_port > 0) {
            wire_peer(npc_peer_, server_type::kNpc, cfg_.npc_server_port, 0xFFFF'0000'0000'0003ULL);
            npc_peer_.Start(cfg_.npc_server_host, cfg_.npc_server_port);
        }
    }

    stop_.store(false);
    running_.store(true);
    tick_thread_ = std::thread([this]() { TickLoop(); });
    return true;
}

void MapServerApp::Stop() {
    if (!running_.exchange(false)) return;
    stop_.store(true);
    if (tick_thread_.joinable()) {
        tick_thread_.join();
    }
    npc_peer_.Stop();
    agent_peer_.Stop();
    system_peer_.Stop();
    net_.Stop();
    db_.Stop();
}

void MapServerApp::StepSimulation(int32_t delta_ms) {
    drops_.Tick(delta_ms);
    bosses_.Tick(delta_ms);
    ticks_.fetch_add(1);
}

void MapServerApp::TickLoop() {
    const int32_t tick_ms = cfg_.tick_rate_hz > 0 ? static_cast<int32_t>(1000u / cfg_.tick_rate_hz) : 50;
    uint64_t sweep_accum_ms = 0;
    while (!stop_.load()) {
        StepSimulation(tick_ms);
        sweep_accum_ms += static_cast<uint64_t>(tick_ms);
        if (cfg_.idle_timeout_sec > 0 && sweep_accum_ms >= 10'000) {
            sweep_accum_ms = 0;
            const size_t swept = net_.SweepIdleSessions(static_cast<uint64_t>(cfg_.idle_timeout_sec) * 1000ULL);
            if (swept > 0) {
                logger_.Info("iocp", "Swept " + std::to_string(swept) + " idle session(s)");
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(tick_ms));
    }
}

} // namespace nage64
