#include "nage64/handlers.hpp"

#include "nage64/packet_framing.hpp"

#include <array>

namespace nage64 {
namespace {

void SendAck2(SessionContext& ctx, uint16_t op) {
    if (!ctx.send_payload) return;
    PacketWriter w(2);
    w.WriteU16(op);
    ctx.send_payload(w.payload());
}

void ForwardSystem(HandlerServices& svc, uint16_t op, std::span<const uint8_t> body) {
    PacketWriter w(2 + body.size());
    w.WriteU16(op);
    w.WriteBytes(body);
    svc.peers.ForwardToType(server_type::kSystem, w.payload());
}

void BroadcastFromPlayer(HandlerServices& svc, SessionContext& ctx, uint16_t op, std::span<const uint8_t> body, bool send_ack2) {
    PacketReader r(body);
    uint32_t char_id = 0;
    if (!r.ReadU32(char_id) || char_id == 0) return;
    if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

    PlayerEntity p{};
    if (!svc.world.GetPlayerCopy(char_id, p)) return;

    PacketWriter w(2 + body.size());
    w.WriteU16(op);
    w.WriteBytes(body);
    svc.world.ForEachNearbySession(p.pos, 0, [&](uint32_t, uint64_t sid) {
        svc.net.SendToSession(sid, w.payload());
    });
    if (send_ack2) {
        SendAck2(ctx, op);
    }
}

} // namespace

void RegisterWorldCompleteHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // Complete world_broadcast (12/12 = 100%): 0x0CD8, 0x0CFC, 0x0EE6, 0x0F43, 0x0F44
    for (uint16_t op : std::array<uint16_t, 5>{0x0CD8, 0x0CFC, 0x0EE6, 0x0F43, 0x0F44}) {
        const bool ack2 = (op == 0x0F44); // Verified VA 0x0046C055 (push 2 -> SEND_ONE)
        dispatcher.RegisterHandler(op, [&svc, ack2](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            BroadcastFromPlayer(svc, ctx, code_op, body, ack2);
        });
    }

    // Complete group_0B_sys (19/19 = 100%): 0x0BE5, 0x0BF5, 0x0BF7, 0x0BF9 (0x0BFB moved to handlers_system.cpp)
    for (uint16_t op : std::array<uint16_t, 4>{0x0BE5, 0x0BF5, 0x0BF7, 0x0BF9}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext&, uint16_t code_op, std::span<const uint8_t> body) {
            ForwardSystem(svc, code_op, body);
        });
    }

    // Complete db_or_peer_relay (23/23 = 100%): 0x0F7F, 0x0F94, 0x0FA2
    for (uint16_t op : std::array<uint16_t, 3>{0x0F7F, 0x0F94, 0x0FA2}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext&, uint16_t code_op, std::span<const uint8_t> body) {
            ForwardSystem(svc, code_op, body);
        });
    }

    // Complete other (6/6 = 100%): 0x000E, 0x043E, 0x043F (0x0006 moved to handlers_system.cpp)
    for (uint16_t op : std::array<uint16_t, 3>{0x000E, 0x043E, 0x043F}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            ForwardSystem(svc, code_op, body);
            SendAck2(ctx, code_op);
        });
    }

    // Complete special_4e21 (1/1 = 100%): 0x4E21 (verified VA 0x0048D405)
    dispatcher.RegisterHandler(0x4E21, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        BroadcastFromPlayer(svc, ctx, op, body, false);
    });
}

} // namespace nage64
