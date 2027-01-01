#pragma once

#include "nage64/buff_manager.hpp"
#include "nage64/combat_boss.hpp"
#include "nage64/config.hpp"
#include "nage64/database_odbc.hpp"
#include "nage64/game_data.hpp"
#include "nage64/handlers.hpp"
#include "nage64/inventory.hpp"
#include "nage64/logger.hpp"
#include "nage64/net_server.hpp"
#include "nage64/packet_dispatcher.hpp"
#include "nage64/peer_client.hpp"
#include "nage64/peer_registry.hpp"
#include "nage64/social_manager.hpp"
#include "nage64/upgrade_engine.hpp"
#include "nage64/world_grid.hpp"

#include <atomic>
#include <cstdint>
#include <thread>

namespace nage64 {

// Top-level orchestrator owning all subsystems of nage64_map_server.exe.
class MapServerApp {
public:
    explicit MapServerApp(MapServerConfig cfg);
    ~MapServerApp();

    MapServerApp(const MapServerApp&) = delete;
    MapServerApp& operator=(const MapServerApp&) = delete;

    bool Start(bool test_ephemeral_port = false);
    void Stop();

    // Runs a single deterministic simulation tick (buffs, ground drops, boss AI).
    void StepSimulation(int32_t delta_ms);

    [[nodiscard]] uint16_t bound_port() const noexcept { return net_.bound_port(); }
    [[nodiscard]] uint64_t ticks_completed() const noexcept { return ticks_.load(); }
    [[nodiscard]] size_t registered_handlers() const noexcept { return dispatcher_.handler_count(); }

    GameDataStore& data() noexcept { return data_; }
    PeerRegistry& peers() noexcept { return peers_; }
    HandlerServices& services() noexcept { return services_; }
    SpatialWorld& world() noexcept { return world_; }
    GroundDropManager& drops() noexcept { return drops_; }
    BossManager& bosses() noexcept { return bosses_; }
    UpgradeEngine& upgrades() noexcept { return upgrades_; }
    BuffManager& buffs() noexcept { return buffs_; }
    SocialManager& social() noexcept { return social_; }

private:
    void RegisterHandlers();
    void TickLoop();

    MapServerConfig cfg_;
    Logger logger_;
    GameDataStore data_;
    DatabaseOdbc db_;
    PeerRegistry peers_;
    SpatialWorld world_;
    BuffManager buffs_;
    GroundDropManager drops_;
    UpgradeEngine upgrades_;
    BossManager bosses_;
    SocialManager social_;
    PacketDispatcher dispatcher_;
    NetServer net_;
    HandlerServices services_;

    TcpPeerClient system_peer_;
    TcpPeerClient agent_peer_;
    TcpPeerClient npc_peer_;

    std::atomic<bool> running_{false};
    std::atomic<bool> stop_{false};
    std::atomic<uint64_t> ticks_{0};
    std::thread tick_thread_;
};

} // namespace nage64
