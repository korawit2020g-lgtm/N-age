#include "nage64/handlers.hpp"

#include "nage64/packet_framing.hpp"

#include <array>

namespace nage64 {
namespace {

// 10 verified agent_server relays (debug: "err Not Found Agent Server!!")
constexpr std::array<uint16_t, 10> kAgentRelays0E = {
    0x0E5B, 0x0E5C, 0x0E5D, 0x0E5E, 0x0E5F,
    0x0E60, 0x0E61, 0x0E83, 0x0E9F, 0x0EA0,
};

// 6 exact 51-insn player-removal handlers (SEND_ONE -> RemovePlayer)
constexpr std::array<uint16_t, 6> kRemovePlayer0E = {
    0x0E14, 0x0E6A, 0x0E70, 0x0E91, 0x0E92, 0x0EC8,
};

// 12 verified system_server/table/event relays
constexpr std::array<uint16_t, 12> kSystemRelays0E = {
    0x0E39, 0x0E3A, 0x0E7C, 0x0E84, 0x0E8C, 0x0EAE,
    0x0ED6, 0x0ED7, 0x0EDB, 0x0EDE, 0x0EE3, 0x0EF0,
};

void ForwardType(HandlerServices& svc, uint8_t peer_type, uint16_t op, std::span<const uint8_t> body) {
    PacketWriter w(2 + body.size());
    w.WriteU16(op);
    w.WriteBytes(body);
    svc.peers.ForwardToType(peer_type, w.payload());
}

void HandleRemovePlayer(HandlerServices& svc, SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
    PacketReader r(body);
    uint32_t char_id = 0;
    if (!r.ReadU32(char_id) || char_id == 0) return;
    if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

    PlayerEntity p{};
    if (svc.world.GetPlayerCopy(char_id, p)) {
        PacketWriter out(2 + body.size());
        out.WriteU16(op);
        out.WriteBytes(body);
        if (p.session_id != 0) svc.net.SendToSession(p.session_id, out.payload());
        svc.world.RemovePlayer(char_id);
        svc.CleanupPlayerState(char_id);
    }
}

} // namespace

void RegisterGroup0EHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 10 agent_server (type=8) relays
    for (uint16_t op : kAgentRelays0E) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext&, uint16_t code_op, std::span<const uint8_t> body) {
            ForwardType(svc, server_type::kAgent, code_op, body);
        });
    }

    // 6 player-removal handlers
    for (uint16_t op : kRemovePlayer0E) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            HandleRemovePlayer(svc, ctx, code_op, body);
        });
    }

    // 0x0E08 — Officetel info reject log
    dispatcher.RegisterHandler(0x0E08, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        svc.logger.Warn("officetel", "0x0E08 OFFICETEL_INFO_REJECT (" + std::to_string(body.size()) + "B)");
    });

    // 0x0E07, 0x0E1F — player-checked relays to system_server
    for (uint16_t op : std::array<uint16_t, 2>{0x0E07, 0x0E1F}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id)) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            ForwardType(svc, server_type::kSystem, code_op, body);
        });
    }

    // 0x0E97, 0x0E98 — UserInfo acks (2-byte ack)
    for (uint16_t op : std::array<uint16_t, 2>{0x0E97, 0x0E98}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id)) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            if (ctx.send_payload) {
                PacketWriter ack(2);
                ack.WriteU16(code_op);
                ctx.send_payload(ack.payload());
            }
        });
    }

    // 12 system_server/table/event relays
    for (uint16_t op : kSystemRelays0E) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext&, uint16_t code_op, std::span<const uint8_t> body) {
            ForwardType(svc, server_type::kSystem, code_op, body);
        });
    }
}

} // namespace nage64
