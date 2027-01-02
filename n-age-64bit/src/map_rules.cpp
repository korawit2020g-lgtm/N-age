#include "nage64/map_rules.hpp"

#include "nage64/game_store.hpp"
#include "nage64/tsv.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace nage64 {
namespace {

constexpr float kBoxMargin = 5.0f; // the player walks on while the packet is under way

Packet Make(uint16_t op, size_t size) {
    Packet b(size, 0);
    b[0] = static_cast<uint8_t>(op & 0xFFu);
    b[1] = static_cast<uint8_t>(op >> 8u);
    return b;
}
void Put16(Packet& b, size_t at, uint16_t v) {
    b[at] = static_cast<uint8_t>(v & 0xFFu);
    b[at + 1] = static_cast<uint8_t>(v >> 8u);
}
void Put32(Packet& b, size_t at, uint32_t v) {
    Put16(b, at, static_cast<uint16_t>(v & 0xFFFFu));
    Put16(b, at + 2, static_cast<uint16_t>(v >> 16u));
}
uint16_t Get16(std::span<const uint8_t> b, size_t at) { return static_cast<uint16_t>(b[at] | (b[at + 1] << 8)); }
uint16_t Coord(float v) { return static_cast<uint16_t>(std::clamp(std::lround(v * 20.0f), 0L, 65535L)); }
Packet Reject(uint16_t op, uint16_t reason) {
    Packet b = Make(op, 4);
    Put16(b, 2, reason);
    return b;
}
bool ReadCoord(std::string_view s, float& out) {
    double v = 0;
    if (!TsvReal(s, 3000.0, v) || v < 0) return false;
    out = static_cast<float>(v);
    return true;
}

} // namespace

bool MapTable::Parse(std::string_view maps, std::string_view portals, std::string_view stations, std::string& error) {
    MapTable t;
    const auto map_row = [&](const std::vector<std::string_view>& f) -> const char* {
        MapInfo m{};
        if (!TsvNumber(f[0], 1, kLegacyMapCount, m.map) || t.Find(m.map) != nullptr) return "bad map";
        m.city = f[1] == "city";
        m.dungeon = f[1].ends_with("dungeon");
        if (!TsvNumber(f[2], 0, 65535, m.min_level) || !TsvNumber(f[3], 0, 65535, m.max_level) ||
            !TsvNumber(f[4], 0, 65535, m.min_trade) || !TsvNumber(f[5], 0, 65535, m.max_trade)) return "bad level";
        if (!TsvNumber(f[6], 0, kLegacyMapCount, m.dead_map) || !ReadCoord(f[7], m.dead_x) || !ReadCoord(f[8], m.dead_z)) return "bad place for the dead";
        t.maps_.push_back(m);
        return nullptr;
    };
    const auto portal_row = [&](const std::vector<std::string_view>& f) -> const char* {
        Portal p{};
        if (!TsvNumber(f[0], 1, kLegacyMapCount, p.map) || !TsvNumber(f[1], 1, 255, p.no) || t.Box(p.map, p.no) != nullptr) return "bad box";
        if (!TsvNumber(f[2], 0, 255, p.target) || !TsvNumber(f[3], 0, 255, p.arrival)) return "bad target";
        float* const at[] = {&p.x, &p.z, &p.min_x, &p.min_z, &p.max_x, &p.max_z};
        for (size_t i = 0; i < std::size(at); ++i) {
            if (!ReadCoord(f[4 + i], *at[i])) return "bad position";
        }
        if (p.min_x > p.max_x || p.min_z > p.max_z) return "the box is inside out";
        t.portals_.push_back(p);
        return nullptr;
    };
    const auto station_row = [&](const std::vector<std::string_view>& f) -> const char* {
        Station s{};
        s.npc = f[0];
        if (s.npc.empty() || !TsvNumber(f[1], 1, kLegacyMapCount, s.map) || !TsvNumber(f[2], 1, kLegacyMapCount, s.target)) return "bad station";
        if (!ReadCoord(f[3], s.x) || !ReadCoord(f[4], s.z)) return "bad position";
        if (!TsvNumber(f[5], 0, 2'000'000'000, s.cost) || !TsvNumber(f[6], 0, 255, s.need_trade) || !TsvNumber(f[7], 0, 65535, s.need_level)) return "bad terms";
        t.stations_.push_back(std::move(s));
        return nullptr;
    };
    if (!ReadTsv(maps, "map\ttype\tmin_level\tmax_level\tmin_trade\tmax_trade\tdead_map\tdead_x\tdead_z", 9, error, map_row)) return false;
    if (!ReadTsv(portals, "map\tno\ttarget\tarrival\tx\tz\tmin_x\tmin_z\tmax_x\tmax_z", 10, error, portal_row)) return false;
    if (!ReadTsv(stations, "npc\tmap\ttarget\tx\tz\tcost\tneed_trade\tneed_level", 8, error, station_row)) return false;
    *this = std::move(t);
    return true;
}

const MapInfo* MapTable::Find(uint8_t map) const noexcept {
    const auto it = std::find_if(maps_.begin(), maps_.end(), [&](const MapInfo& m) { return m.map == map; });
    return it == maps_.end() ? nullptr : &*it;
}

const Portal* MapTable::Box(uint8_t map, uint8_t no) const noexcept {
    const auto it = std::find_if(portals_.begin(), portals_.end(), [&](const Portal& p) { return p.map == map && p.no == no; });
    return it == portals_.end() ? nullptr : &*it;
}

bool MapTable::Open(const Portal& p) const noexcept { return Find(p.target) != nullptr && Box(p.target, p.arrival) != nullptr; }

bool MapTable::IsStation(std::string_view npc, uint8_t map) const noexcept {
    return std::any_of(stations_.begin(), stations_.end(), [&](const Station& s) { return s.map == map && s.npc == npc; });
}

uint16_t MapTable::EntryReject(uint8_t map, uint16_t level, uint8_t trade_level) const noexcept {
    const MapInfo* m = Find(map);
    if (m == nullptr) return 0x17A0;
    if (level < m->min_level && trade_level < m->min_trade) return 0x179D; // one of the two is enough
    if (level > m->max_level || trade_level > m->max_trade) return 0x17FE;
    return 0;
}

TravelReply MapTable::UsePortal(const Traveller& who, std::span<const uint8_t> packet) const {
    if (packet.size() < 7) return {Reject(kOpPortalReject, 0x179C), std::nullopt, 0};
    if (Get16(packet, 0) != kOpUsePortal) return {Reject(kOpPortalReject, 0x17A8), std::nullopt, 0}; // no vehicles yet
    const Portal* p = Box(who.map, packet[2]);
    if (p == nullptr) return {Reject(kOpPortalReject, 0x179C), std::nullopt, 0};
    if (!Open(*p)) return {Reject(kOpPortalReject, 0x17A0), std::nullopt, 0};
    if (const uint16_t why = EntryReject(p->target, who.level, who.trade_level); why != 0) return {Reject(kOpPortalReject, why), std::nullopt, 0};
    const float x = static_cast<float>(Get16(packet, 3)) * 0.05f, z = static_cast<float>(Get16(packet, 5)) * 0.05f;
    if (x < p->min_x - kBoxMargin || x > p->max_x + kBoxMargin || z < p->min_z - kBoxMargin || z > p->max_z + kBoxMargin)
        return {Reject(kOpPortalReject, 0x179F), std::nullopt, 0};
    const Portal* to = Box(p->target, p->arrival);
    Packet go = Make(kOpPortalGo, 4);
    go[2] = p->target;
    go[3] = p->arrival;
    return {std::move(go), Journey{p->target, to->x, to->z, kOpPortalReady, kOpPortalArrived}, 0};
}

Packet MapTable::StationList(uint8_t map) const {
    Packet b = Make(kOpStationListOk, 3);
    for (const Station& s : stations_) {
        if (s.map != map || b[2] == 100) continue;
        const size_t o = b.size();
        b.resize(o + 12, 0);
        b[o] = s.target;
        Put16(b, o + 1, Coord(s.x));
        Put16(b, o + 3, Coord(s.z));
        Put32(b, o + 5, s.cost);
        b[o + 9] = s.need_trade;
        Put16(b, o + 10, s.need_level);
        ++b[2];
    }
    return b;
}

TravelReply MapTable::UseStation(const Traveller& who, uint32_t money, uint8_t row) const {
    const Station* s = nullptr;
    for (const Station& x : stations_) {
        if (x.map == who.map && row-- == 0) {
            s = &x;
            break;
        }
    }
    if (s == nullptr) return {Reject(kOpStationReject, 2), std::nullopt, 0};
    if (money < s->cost) return {Reject(kOpStationReject, 9), std::nullopt, 0};
    if (who.license < s->need_trade && who.level < s->need_level) return {Reject(kOpStationReject, 3), std::nullopt, 0};
    if (Find(s->target) == nullptr) return {Reject(kOpStationReject, 4), std::nullopt, 0};
    Packet go = Make(kOpStationGo, 7);
    go[2] = s->target;
    Put16(go, 3, Coord(s->x));
    Put16(go, 5, Coord(s->z));
    return {std::move(go), Journey{s->target, s->x, s->z, kOpStationReady, kOpStationArrived}, s->cost};
}

std::optional<Journey> MapTable::AfterDeath(uint8_t map) const noexcept {
    const MapInfo* m = Find(map);
    if (m == nullptr || !m->dungeon || Find(m->dead_map) == nullptr) return std::nullopt;
    Journey j{m->dead_map, m->dead_x, m->dead_z, kOpReviveReady, kOpReviveArrived};
    // The original wakes them up in the hospital of a city; the city's own place stands in for it.
    if (Find(j.map)->city) BaseLoginPos(j.map, j.x, j.z);
    return j;
}

Packet EncodeStationReject(uint16_t op, uint16_t reason) { return Reject(op, reason); }

Packet EncodeReviveGo(const Journey& j, uint32_t money_lost) {
    Packet b = Make(kOpReviveGo, 11);
    b[2] = j.map;
    Put16(b, 3, Coord(j.x));
    Put16(b, 5, Coord(j.z));
    Put32(b, 7, money_lost);
    return b;
}

} // namespace nage64
