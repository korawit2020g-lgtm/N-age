#include "nage64/handlers.hpp"

#include "nage64/opcodes.hpp"
#include "nage64/packet_framing.hpp"

#include <array>

namespace nage64 {
namespace {

constexpr uint16_t kErrChMapNoServer = 0x03E8; // Verified VA 0x004923A6 / 0x004929C9

void SendReply4(SessionContext& ctx, uint16_t op, uint16_t code) {
    if (!ctx.send_payload) return;
    wire::BulkReplyWire rep{op, code};
    ctx.send_payload(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof(rep)));
}

void HandleChMapRelay(HandlerServices& svc, SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
    PacketReader r(body);
    uint32_t char_id = 0;
    if (!r.ReadU32(char_id)) return;
    if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

    PlayerEntity p{};
    if (!svc.world.GetPlayerCopy(char_id, p)) return;

    // Relay to system_server if connected; otherwise return verified 0x03E8 error.
    PacketWriter w(2 + body.size());
    w.WriteU16(op);
    w.WriteBytes(body);
    if (!svc.peers.ForwardToType(server_type::kSystem, w.payload())) {
        SendReply4(ctx, kErrChMapNoServer, 0);
    }
}

void HandleDirectCodeRelay(HandlerServices& svc, SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
    PacketReader r(body);
    uint32_t char_id = 0;
    uint16_t code = 0;
    if (!r.ReadU32(char_id) || !r.ReadU16(code)) return;
    if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

    PlayerEntity p{};
    if (svc.world.GetPlayerCopy(char_id, p) && p.session_id != 0) {
        wire::BulkReplyWire rep{op, code};
        svc.net.SendToSession(p.session_id, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof(rep)));
    }
}

void HandleContainerQuery(HandlerServices& svc, SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
    PacketReader r(body);
    uint32_t char_id = 0;
    uint8_t container_type = 0, slot = 0;
    if (!r.ReadU32(char_id) || !r.ReadU8(container_type) || !r.ReadU8(slot)) return;
    if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

    uint32_t found_item_id = 0;
    {
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        const ItemInstance* it = nullptr;
        if (container_type == 0) it = svc.GetOrCreateBag(char_id).Get(slot);
        else if (container_type == 2) it = svc.GetOrCreateQInv(char_id).Get(slot);
        if (it) found_item_id = it->item_id;
    }
    SendReply4(ctx, op, static_cast<uint16_t>(found_item_id & 0xFFFFu));
}

} // namespace

void RegisterChMapAndRelayHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 8 chmap request opcodes (verified shared VA 0x00492932 + 0x0C84 + 0x0C85)
    for (uint16_t op : std::array<uint16_t, 8>{0x0C84, 0x0C85, 0x0C86, 0x0CCE, 0x0CD2, 0x0CD6, 0x0CDA, 0x0CDE}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            HandleChMapRelay(svc, ctx, code_op, body);
        });
    }

    // 5 direct 4-byte reply relays (verified shared VA 0x00488EA7)
    for (uint16_t op : std::array<uint16_t, 5>{0x0CCD, 0x0CD1, 0x0CD5, 0x0CD9, 0x0CDD}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            HandleDirectCodeRelay(svc, ctx, code_op, body);
        });
    }

    // 2 container item lookups (verified shared VA 0x0048D030)
    for (uint16_t op : std::array<uint16_t, 2>{0x0CCB, 0x0CDB}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            HandleContainerQuery(svc, ctx, code_op, body);
        });
    }

    // 3 agent/system peer link relays (0x0C89, 0x0C8E, 0x0C92)
    for (uint16_t op : std::array<uint16_t, 3>{0x0C89, 0x0C8E, 0x0C92}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketWriter w(2 + body.size());
            w.WriteU16(code_op);
            w.WriteBytes(body);
            if (!svc.peers.ForwardToType(server_type::kAgent, w.payload())) {
                SendReply4(ctx, code_op, 0);
            }
        });
    }

    // 0x0C9A — UserInfo pending-flag clear + 2-byte ack (verified VA 0x00497829)
    dispatcher.RegisterHandler(0x0C9A, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        if (!r.ReadU32(char_id)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
        PacketWriter ack(2);
        ack.WriteU16(op);
        if (ctx.send_payload) ctx.send_payload(ack.payload());
    });

    // 0x0C9B — Two-player lookup validation (verified VA 0x004979D2)
    dispatcher.RegisterHandler(0x0C9B, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t id1 = 0, id2 = 0;
        if (!r.ReadU32(id1) || !r.ReadU32(id2)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, id1)) return;
        PlayerEntity p1{}, p2{};
        const bool ok = svc.world.GetPlayerCopy(id1, p1) && svc.world.GetPlayerCopy(id2, p2);
        SendReply4(ctx, op, ok ? 1 : 0);
    });
}

} // namespace nage64
