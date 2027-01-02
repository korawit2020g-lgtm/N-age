#pragma once
// Going from one map to another: portal boxes, station attendants and waking up elsewhere after dying.
// The client is told where to go (0x282C, 0x2937 or 0x29BC), loads the map, reports that it is ready and is
// then placed there. Until it is ready it is nowhere: nobody sees it and it sees nothing.

#include "nage64/player_rules.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nage64 {

inline constexpr uint16_t kOpUsePortal        = 0x2825u; // client, 7B: box no u8, x u16, z u16
inline constexpr uint16_t kOpUsePortalDriving = 0x2826u;
inline constexpr uint16_t kOpUsePortalRiding  = 0x2827u;
inline constexpr uint16_t kOpPortalReady      = 0x2828u; // client, 2B, the new map is loaded
inline constexpr uint16_t kOpPortalArrived    = 0x2823u; // 2B
inline constexpr uint16_t kOpPortalReject     = 0x2824u; // 4B, the client steps back to the box's own place
inline constexpr uint16_t kOpPortalGo         = 0x282Cu; // 4B: map u8, box no on that map u8
inline constexpr uint16_t kOpStationList      = 0x2931u; // client, 6B: npc u32
inline constexpr uint16_t kOpStationListOk    = 0x2932u; // count u8, then 12B each
inline constexpr uint16_t kOpStationListReject = 0x2933u;
inline constexpr uint16_t kOpStationTravel    = 0x2934u; // client, 7B: npc u32, row u8
inline constexpr uint16_t kOpStationReject    = 0x2935u;
inline constexpr uint16_t kOpStationArrived   = 0x2936u;
inline constexpr uint16_t kOpStationGo        = 0x2937u; // 7B: map u8, x u16, z u16
inline constexpr uint16_t kOpStationReady     = 0x2938u; // client
inline constexpr uint16_t kOpReviveGo         = 0x29BCu; // 11B: map u8, x u16, z u16, money lost u32
inline constexpr uint16_t kOpReviveArrived    = 0x29BEu;
inline constexpr uint16_t kOpReviveReady      = 0x29C0u; // client

inline constexpr uint8_t kStationRole = 4; // the client opens the station window for this role
inline constexpr float kStationRange = 30.0f;

struct MapInfo {
    uint8_t map = 0;
    bool city = false;
    bool dungeon = false; // the dead wake up on another map
    uint16_t min_level = 1, max_level = 1000;
    uint16_t min_trade = 1, max_trade = 150;
    uint8_t dead_map = 0;
    float dead_x = 0.0f, dead_z = 0.0f;
};

struct Portal {
    uint8_t map = 0, no = 0;
    uint8_t target = 0, arrival = 0; // arrival is a box no on the target map
    float x = 0.0f, z = 0.0f;        // beside the box, where one arrives
    float min_x = 0.0f, min_z = 0.0f, max_x = 0.0f, max_z = 0.0f;
};

struct Station {
    std::string npc;
    uint8_t map = 0, target = 0;
    float x = 0.0f, z = 0.0f;
    uint32_t cost = 0;
    uint8_t need_trade = 0;
    uint16_t need_level = 0;
};

// A change of map under way.
struct Journey {
    uint8_t map = 0;
    float x = 0.0f, z = 0.0f;
    uint16_t ready_op = 0, arrived_op = 0; // what the client reports, and what it is then told
};

struct Traveller {
    uint8_t map = 0;
    uint16_t level = 1;
    uint8_t trade_level = 1, license = 0;
};

struct TravelReply {
    Packet packet;
    std::optional<Journey> journey; // set when the player leaves now
    uint32_t cost = 0;
};

class MapTable {
public:
    // Replaces everything, or leaves it alone and explains itself in `error`.
    bool Parse(std::string_view maps, std::string_view portals, std::string_view stations, std::string& error);

    const MapInfo* Find(uint8_t map) const noexcept;
    const Portal* Box(uint8_t map, uint8_t no) const noexcept;
    // Leads to a map the client has, and to a box it knows there.
    bool Open(const Portal& p) const noexcept;
    bool IsStation(std::string_view npc, uint8_t map) const noexcept;
    const std::vector<Portal>& portals() const noexcept { return portals_; }
    const std::vector<Station>& stations() const noexcept { return stations_; }

    // 0, or the reason the client shows.
    uint16_t EntryReject(uint8_t map, uint16_t level, uint8_t trade_level) const noexcept;
    TravelReply UsePortal(const Traveller& who, std::span<const uint8_t> packet) const;
    Packet StationList(uint8_t map) const;
    // The attendants ask for a level of their own and not for that of the map.
    TravelReply UseStation(const Traveller& who, uint32_t money, uint8_t row) const;
    // Where the dead of a dungeon wake up. Empty on other maps, where they stay.
    std::optional<Journey> AfterDeath(uint8_t map) const noexcept;

private:
    std::vector<MapInfo> maps_;
    std::vector<Portal> portals_;
    std::vector<Station> stations_;
};

Packet EncodeStationReject(uint16_t op, uint16_t reason);
Packet EncodeReviveGo(const Journey& j, uint32_t money_lost);

} // namespace nage64
