#pragma once

#include "nage64/buff_manager.hpp"
#include "nage64/combat_boss.hpp"
#include "nage64/config.hpp"
#include "nage64/game_data.hpp"
#include "nage64/inventory.hpp"
#include "nage64/logger.hpp"
#include "nage64/net_server.hpp"
#include "nage64/packet_dispatcher.hpp"
#include "nage64/peer_registry.hpp"
#include "nage64/social_manager.hpp"
#include "nage64/upgrade_engine.hpp"
#include "nage64/world_grid.hpp"

#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace nage64 {

// Live-verified metadata parsed from system_server startup table stream (map30/map31 captures).
struct BootTableSyncState {
    uint16_t expected_item_count   = 0; // 0x0E1A (live: 18710 == SQL iteminfo)
    uint8_t  map_count             = 0; // 0x0E85 (live: 31 == SQL mapPortal)
    uint16_t prod_item_count       = 0; // 0x0E85 (live: 18704)
    uint8_t  drop_group_count      = 0; // 0x0D83 (live: 17 == SQL NpcDrop groups)
    uint8_t  special_drop_count    = 0; // 0x0ED6 (live: 6)
    uint16_t expected_d5b_entries  = 0; // 0x0EF0 (live: 758)
    uint32_t received_d5b_entries  = 0; // 0x0D5B frames received (live: 758)
    bool     d5b_complete          = false; // 0x0EF1 received
    bool     drop_table_complete   = false; // 0x0D85 received
    bool     special_drop_complete = false; // 0x0ED8 received
    uint16_t crime_table_count     = 0; // 0x0D3C (live: 20)
    uint16_t license_table_count   = 0; // 0x0DB5 (live: 6)
    uint16_t round_exp_count       = 0; // 0x0F96 (live: 200)
    uint32_t shout_costs[3]{};          // 0x0DFD (live: 1000000, 2000000, 1000000)
    std::vector<uint32_t> d5c_thresholds; // 0x0D5C (live: count=150, step=1,000,000)
};

struct HandlerServices {
    const MapServerConfig& cfg;
    Logger& logger;
    GameDataStore& data;
    BossManager& bosses;
    PeerRegistry& peers;
    SpatialWorld& world;
    GroundDropManager& drops;
    NetServer& net;
    BuffManager& buffs;
    UpgradeEngine& upgrades;
    SocialManager& social;

    // Session/char-bound inventory containers for live atomic inventory/bulk operations
    mutable std::mutex inv_mutex;
    std::unordered_map<uint32_t, InventoryContainer> bags;
    std::unordered_map<uint32_t, InventoryContainer> storages;
    std::unordered_map<uint32_t, InventoryContainer> equips;
    std::unordered_map<uint32_t, InventoryContainer> qinv;
    std::unordered_map<uint32_t, std::optional<ItemInstance>> hand_items;
    std::unordered_map<uint32_t, int32_t> crime_scores;
    std::unordered_map<uint32_t, uint32_t> mounts;    // char_id -> vehicle/mount driver/id
    std::unordered_map<uint32_t, uint32_t> buildings; // char_id -> current building id
    std::unordered_map<uint32_t, uint64_t> money_balances; // char_id -> 64-bit money (no 32-bit overflow!)
    std::unordered_map<uint32_t, uint64_t> exp_balances;   // char_id -> 64-bit exp (party-shared on kill)
    std::unordered_map<uint32_t, std::array<ActiveBuff, kMaxBuffSlots>> player_buffs;
    std::unordered_map<uint32_t, uint8_t> player_mode_flags; // char_id -> flag 0x1A1 (0x0D58/0x0D59)
    BootTableSyncState boot_tables{}; // Protected by inv_mutex

    InventoryContainer& GetOrCreateBag(uint32_t char_id);
    InventoryContainer& GetOrCreateStorage(uint32_t char_id);
    InventoryContainer& GetOrCreateEquip(uint32_t char_id);
    InventoryContainer& GetOrCreateQInv(uint32_t char_id);
    // Anti-spoof guard: ensures client session actually owns `claimed_char_id`
    // (registered peer servers bypass this check for cross-server packets).
    bool SessionAuthorizedForChar(uint64_t session_id, uint32_t claimed_char_id) const;
    // Releases per-character volatile maps when a player disconnects cleanly.
    void CleanupPlayerState(uint32_t char_id);
};

// Verified system/peer opcodes (0x0004, 0x0005, 0x0401, 0x0BD1, 0x0BD2, 0x0BE4, 0xFF01)
// plus all 16 verified noop_or_tiny opcodes from map_server.exe.
void RegisterSystemHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Verified world/broadcast opcodes (0x0C22, 0x0C29, 0x0C2D, 0x0C55, 0x0C57, 0x0CF6, 0x0CF9, 0x0D29, 0x0D2A).
void RegisterWorldHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Verified inventory/bulk-stack opcodes (0x0C11, 0x0C12, 0x0C13, 0x0C14, 0x0C15, 0x0C17, 0x0C18).
void RegisterInventoryHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Verified economy, NPC spawn, and system_server table-download opcodes (0x0C02, 0x0C35, 0x0C36 + 32 table syncs).
void RegisterEconomyAndTableHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Verified store & portalbox opcodes (0x0C54, 0x0C7E..0x0C80, 0x0D6C, 0x0DB4, 0x0DB7..0x0DB9).
void RegisterStoreAndPortalHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Verified chmap, shared direct-reply, container lookup, and peer-relay opcodes (20 handlers).
void RegisterChMapAndRelayHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Verified shared-VA 19B reply, system_server relay, and world-group relay opcodes (60 handlers).
void RegisterExtendedRelayHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Verified lifecycle, liberation, tile-pickup (0x0D51), mode flag (0x0D58/0x0D59), and 10 system relays (22 handlers).
void RegisterLifecycleAndExtHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Completes world_broadcast, group_0B_sys, db_or_peer_relay, other, and special_4e21 to 100% (18 handlers).
void RegisterWorldCompleteHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Completes group_0C_client, group_0D_game, and group_0F_admin_or_ext to 100% (49 handlers).
void RegisterGroups0C0D0FHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Completes group_0E_misc to 100% (33 handlers -> 10/12 categories at 100%).
void RegisterGroup0EHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Completes inventory_item to 100% (92 handlers -> 11/12 categories at 100%, 376/676 legacy).
void RegisterInventoryExtHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Completes direct_reply to 100% (258 remaining baseline handlers -> 12/12 categories, 676/676 legacy opcodes registered).
void RegisterDirectReplyHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Assembly-verified handlers promoted from direct_reply (42 opcodes total).
void RegisterGameplayCoreHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Live-verified system_server boot-table parsers (from map30/map31 real wire capture).
void RegisterBootTableHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Native n-age 64bit gameplay handlers (0xFE01..0xFE08: move/AOI, combat/boss/EXP/drop, buff, upgrade +10, party, trade, guild, chat).
void RegisterGameplayV2Handlers(PacketDispatcher& dispatcher, HandlerServices& svc);

} // namespace nage64
