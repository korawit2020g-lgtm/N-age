#pragma once

#include <cstdint>
#include <string>

namespace nage64 {

struct MapServerConfig {
    uint32_t    map_id               = 1;
    std::string map_name             = "borbon";
    std::string bind_address         = "127.0.0.1";
    uint16_t    listen_port          = 17001;
    uint32_t    max_clients          = 500;
    uint32_t    tick_rate_hz         = 20;
    uint32_t    max_packets_per_sec  = 200; // Anti-flood per-session guard
    uint32_t    idle_timeout_sec     = 120; // Matches production heartbeat timeout pattern

    // Peer servers in existing N-Age 9.0 topology (used in Phase 2+)
    std::string system_server_host   = "127.0.0.1";
    uint16_t    system_server_port   = 0;
    std::string agent_server_host    = "127.0.0.1";
    uint16_t    agent_server_port    = 0;
    std::string npc_server_host      = "127.0.0.1";
    uint16_t    npc_server_port      = 0;

    // SQL Server ODBC connection string (kept out of git; never hardcode passwords)
    std::string odbc_conn_string     = "";
    // Explicit write guard: defaults to false (read-only) to prevent accidental live DB writes.
    bool        odbc_allow_writes    = false;

    // Gameplay rules (64-bit uncapped design — no hardcoded +7 or max-map-level walls)
    uint16_t    max_upgrade_level    = 10;
    bool        unlock_max_map_level = true;
    bool        bulk_stack_enabled   = true;
    bool        legacy_drop_compat   = true;
    uint32_t    drop_multiplier      = 1;

    // Logging
    std::string log_file             = "logs/nage64_map.log";
    bool        log_to_console       = true;
};

// Loads key=value INI file. Missing keys keep defaults; comments start with # or ;.
bool LoadConfigFile(const std::string& path, MapServerConfig& out_cfg, std::string& out_error);

} // namespace nage64
