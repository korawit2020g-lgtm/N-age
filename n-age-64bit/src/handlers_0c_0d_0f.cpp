#include "nage64/handlers.hpp"

#include "nage64/opcodes.hpp"
#include "nage64/packet_framing.hpp"

#include <array>

namespace nage64 {
namespace {

// 6 exact 51-insn logout/remove handlers (verified identical pattern: SEND_ONE -> RemovePlayer)
constexpr std::array<uint16_t, 6> kRemovePlayerOpcodes = {
    0x0C81, 0x0C82, 0x0D2C, 0x0DF4, 0x0F78, 0x0F7E,
};

// Remaining group_0C_client (6 opcodes -> 11/11 = 100%)
constexpr std::array<uint16_t, 6> kGroup0CRelay = {
    0x0C83, 0x0CA4, 0x0CA9, 0x0CD7, 0x0CF7, 0x0CFE,
};

// Remaining group_0D_game excluding kRemovePlayerOpcodes & 0x0D02 (18 opcodes -> 45/45 = 100%)
constexpr std::array<uint16_t, 18> kGroup0DRelay = {
    0x0D3D, 0x0D5B, 0x0D64, 0x0D69, 0x0D6D, 0x0D6E,
    0x0D83, 0x0D84, 0x0D89, 0x0D8A, 0x0D8B, 0x0DAD,
    0x0DBD, 0x0DBE, 0x0DC0, 0x0DCB, 0x0DE8, 0x0DED,
};

// Remaining group_0F_admin_or_ext excluding kRemovePlayerOpcodes & 0x0FA8 (17 opcodes -> 36/36 = 100%)
constexpr std::array<uint16_t, 17> kGroup0FRelay = {
    0x0F07, 0x0F0E, 0x0F0F, 0x0F13, 0x0F14, 0x0F15,
    0x0F27, 0x0F4C, 0x0F4E, 0x0F52, 0x0F56, 0x0F5C,
    0x0F63, 0x0F6A, 0x0F6D, 0x0F70, 0x0F71,
};

void ForwardToSystem(HandlerServices& svc, uint16_t op, std::span<const uint8_t> body) {
    PacketWriter w(2 + body.size());
    w.WriteU16(op);
    w.WriteBytes(body);
    svc.peers.ForwardToType(server_type::kSystem, w.payload());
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

void RegisterGroups0C0D0FHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 6 verified player-removal handlers
    for (uint16_t op : kRemovePlayerOpcodes) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            HandleRemovePlayer(svc, ctx, code_op, body);
        });
    }

    // 0x0D02 — bus station list download ack (verified VA 0x00486F71)
    dispatcher.RegisterHandler(0x0D02, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        svc.logger.Info("table_sync", "BUS_STATION_LIST (" + std::to_string(body.size()) + "B)");
    });

    // 0x0FA8 — system relay with verified 4B error code 2 when no system_server (VA 0x00468039)
    dispatcher.RegisterHandler(0x0FA8, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketWriter w(2 + body.size());
        w.WriteU16(op);
        w.WriteBytes(body);
        if (!svc.peers.ForwardToType(server_type::kSystem, w.payload()) && ctx.send_payload) {
            wire::BulkReplyWire err{op, 2};
            ctx.send_payload(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&err), sizeof(err)));
        }
    });

    // Complete remaining group_0C_client, group_0D_game, group_0F_admin_or_ext to 100%
    for (uint16_t op : kGroup0CRelay) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext&, uint16_t code_op, std::span<const uint8_t> body) {
            ForwardToSystem(svc, code_op, body);
        });
    }
    for (uint16_t op : kGroup0DRelay) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext&, uint16_t code_op, std::span<const uint8_t> body) {
            ForwardToSystem(svc, code_op, body);
        });
    }
    for (uint16_t op : kGroup0FRelay) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext&, uint16_t code_op, std::span<const uint8_t> body) {
            ForwardToSystem(svc, code_op, body);
        });
    }
}

} // namespace nage64
