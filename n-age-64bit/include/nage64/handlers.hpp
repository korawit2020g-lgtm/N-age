#pragma once

#include "nage64/config.hpp"
#include "nage64/inventory.hpp"
#include "nage64/logger.hpp"
#include "nage64/net_server.hpp"
#include "nage64/packet_dispatcher.hpp"
#include "nage64/peer_registry.hpp"
#include "nage64/world_grid.hpp"

#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace nage64 {

struct HandlerServices {
    const MapServerConfig& cfg;
    Logger& logger;
    PeerRegistry& peers;
    SpatialWorld& world;
    GroundDropManager& drops;
    NetServer& net;

    // Session/char-bound inventory containers for live atomic inventory/bulk operations
    mutable std::mutex inv_mutex;
    std::unordered_map<uint32_t, InventoryContainer> bags;
    std::unordered_map<uint32_t, InventoryContainer> storages;
    std::unordered_map<uint32_t, InventoryContainer> equips;
    std::unordered_map<uint32_t, InventoryContainer> qinv;
    std::unordered_map<uint32_t, std::optional<ItemInstance>> hand_items;
    std::unordered_map<uint32_t, int32_t> crime_scores;

    InventoryContainer& GetOrCreateBag(uint32_t char_id);
    InventoryContainer& GetOrCreateStorage(uint32_t char_id);
    InventoryContainer& GetOrCreateEquip(uint32_t char_id);
    InventoryContainer& GetOrCreateQInv(uint32_t char_id);
};

// Verified system/peer opcodes (0x0004, 0x0005, 0x0401, 0x0BD1, 0x0BD2, 0x0BE4, 0xFF01)
// plus all 16 verified noop_or_tiny opcodes from map_server.exe.
void RegisterSystemHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Verified world/broadcast opcodes (0x0C22, 0x0CF6, 0x0CF9, 0x0D29, 0x0D2A).
void RegisterWorldHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

// Verified inventory/bulk-stack opcodes (0x0C11, 0x0C12, 0x0C13, 0x0C14, 0x0C15, 0x0C17, 0x0C18).
void RegisterInventoryHandlers(PacketDispatcher& dispatcher, HandlerServices& svc);

} // namespace nage64
