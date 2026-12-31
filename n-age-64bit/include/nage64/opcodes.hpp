#pragma once

#include <cstddef>
#include <cstdint>

namespace nage64::wire {

// Verified opcodes observed in map_server.exe (SHA-256 e9722a2f...) & live NageBuff.dll.
// Unknown opcodes should be added here only after binary verification from map_server.exe
// (especially the main dispatcher gap at VA 0x004679D0..0x004AC3E0).
namespace opcode {
    // Internal test / ping (new in n-age 64bit for loopback/health probes; never collides with 9.0)
    inline constexpr uint16_t kPingEcho     = 0xFF01;

    // Client <-> Map / Inventory & Item movement (verified in NageBuff.cpp)
    inline constexpr uint16_t kMoveDropReq  = 0x0C12; // VA 0x004993C7 (also carries bulk stack request extension)
    inline constexpr uint16_t kInvDetach    = 0x0C0C;
    inline constexpr uint16_t kInvAttach    = 0x0C0B;
    inline constexpr uint16_t kInvDrop      = 0x0C0A;
    inline constexpr uint16_t kInvRemove    = 0x0C05;
    inline constexpr uint16_t kOffiDetach   = 0x0E0D;
    inline constexpr uint16_t kOffiAttach   = 0x0E0B;

    // Map -> Client replies (verified in NageBuff.cpp)
    inline constexpr uint16_t kBulkReply    = 0x272F; // code = 0xE000 | (seq << 8) | moved
    inline constexpr uint16_t kBuffSync     = 0x2898; // 26-byte active buff broadcast packet
} // namespace opcode

#pragma pack(push, 1)

// Server's native 21-byte active buff slot (verified by NageBuff.cpp static_assert)
struct BuffSlotWire {
    uint32_t caster_id;
    uint8_t  skill_no;
    uint8_t  effect;
    uint8_t  level;
    uint8_t  skill_type;
    uint8_t  pad;
    float    value;
    int32_t  remain_ms;
    int32_t  last_sync_ms;
};

// Opcode 0x2898 (26 bytes)
struct BuffPacketWire {
    uint16_t op;
    uint32_t caster_id;
    uint32_t target_id;
    uint8_t  effect;
    uint8_t  skill_type;
    uint8_t  skill_no;
    float    value;
    int32_t  duration_ms;
    uint16_t x;
    uint16_t z;
    uint8_t  level;
};

// Opcode 0x272F (4 bytes)
struct BulkReplyWire {
    uint16_t op;
    uint16_t code;
};

// DB slot sync packet (7 bytes)
struct DbSlotWire {
    uint16_t op;
    uint32_t char_id;
    uint8_t  slot;
};

// DB drop packet (10 bytes)
struct DbDropWire {
    uint16_t op;
    uint32_t char_id;
    uint32_t serial;
};

// Area ground-drop broadcast packet (17 bytes)
struct AreaDropWire {
    uint16_t op;
    uint16_t item_id;
    uint32_t extra;
    uint32_t serial;
    uint8_t  floor;
    uint16_t tile_x;
    uint16_t tile_z;
};

#pragma pack(pop)

static_assert(sizeof(BuffSlotWire) == 21, "BuffSlotWire must stay 21 bytes for N-Age 9.0 compat");
static_assert(sizeof(BuffPacketWire) == 26, "BuffPacketWire must stay 26 bytes for N-Age 9.0 compat");
static_assert(sizeof(BulkReplyWire) == 4, "BulkReplyWire must stay 4 bytes");
static_assert(sizeof(DbSlotWire) == 7, "DbSlotWire must stay 7 bytes");
static_assert(sizeof(DbDropWire) == 10, "DbDropWire must stay 10 bytes");
static_assert(sizeof(AreaDropWire) == 17, "AreaDropWire must stay 17 bytes");

} // namespace nage64::wire
