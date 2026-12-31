#include "nage64/handlers.hpp"

#include "nage64/opcodes.hpp"
#include "nage64/packet_framing.hpp"

#include <array>

namespace nage64 {
namespace {

constexpr uint16_t kErrNoSysServer   = 0x03E8;
constexpr uint16_t kErrItemNotFound  = 0x178E;
constexpr uint16_t kErrHandFull      = 0x0FA3;

// 10 verified db_or_peer_relay opcodes -> system_server (0x1389) from docs/OPCODE-CATALOG.csv
constexpr std::array<uint16_t, 10> kSysRelayExtra = {
    0x0E1A, 0x0E1E, 0x0E58, 0x0E59, 0x0E66,
    0x0E71, 0x0E7F, 0x0E85, 0x0E88, 0x0F74,
};

void SendAck2(SessionContext& ctx, uint16_t op) {
    if (!ctx.send_payload) return;
    PacketWriter w(2);
    w.WriteU16(op);
    ctx.send_payload(w.payload());
}

void SendReply4(SessionContext& ctx, uint16_t op, uint16_t code) {
    if (!ctx.send_payload) return;
    wire::BulkReplyWire rep{op, code};
    ctx.send_payload(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof(rep)));
}

void ForwardSysOrErr(HandlerServices& svc, SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
    PacketWriter w(2 + body.size());
    w.WriteU16(op);
    w.WriteBytes(body);
    if (!svc.peers.ForwardToType(server_type::kSystem, w.payload())) {
        SendReply4(ctx, kErrNoSysServer, 0);
    }
}

void HandlePlayerLogout(HandlerServices& svc, SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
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
        svc.logger.Info("world", "Player removed opcode=0x" + std::to_string(op) + " char_id=" + std::to_string(char_id));
    }
}

} // namespace

void RegisterLifecycleAndExtHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 0x0D31 (logout) & 0x0D36 (PTCL_MC_LIBERATION)
    for (uint16_t op : std::array<uint16_t, 2>{0x0D31, 0x0D36}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            HandlePlayerLogout(svc, ctx, code_op, body);
        });
    }

    // 0x0D32, 0x0D33, 0x0D37, 0x0D38, 0x0D3B — chmap / map-login / liberation relays
    for (uint16_t op : std::array<uint16_t, 5>{0x0D32, 0x0D33, 0x0D37, 0x0D38, 0x0D3B}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            ForwardSysOrErr(svc, ctx, code_op, body);
        });
    }

    // 0x0D35 & 0x0D3A — UserInfo confirm / liberation response (2-byte ack)
    for (uint16_t op : std::array<uint16_t, 2>{0x0D35, 0x0D3A}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id)) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            SendAck2(ctx, code_op);
        });
    }

    // 0x0D51 — Pickup item from tile (verified VA 0x00480941: [char_id:u32][item_id:u16][serial:u32])
    dispatcher.RegisterHandler(0x0D51, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0, serial = 0;
        uint16_t item_id = 0;
        if (!r.ReadU32(char_id) || !r.ReadU16(item_id) || !r.ReadU32(serial)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        {
            std::lock_guard<std::mutex> lock(svc.inv_mutex);
            if (svc.hand_items[char_id].has_value()) {
                SendReply4(ctx, kErrHandFull, 1);
                return;
            }
            GroundDropItem picked{};
            if (!svc.drops.PickupMatching(serial, item_id, picked)) {
                SendReply4(ctx, kErrItemNotFound, 0);
                return;
            }
            svc.hand_items[char_id] = picked.item;
        }
        PacketWriter ok(10);
        ok.WriteU16(op);
        ok.WriteU32(char_id);
        ok.WriteU32(serial);
        if (ctx.send_payload) ctx.send_payload(ok.payload());
    });

    // 0x0D58 (mode flag 0x1A1 = 1) & 0x0D59 (mode flag 0x1A1 = 0) — verified VAs 0x004804C7 / 0x00480578
    for (uint16_t op : std::array<uint16_t, 2>{0x0D58, 0x0D59}) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id)) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            {
                std::lock_guard<std::mutex> lock(svc.inv_mutex);
                svc.player_mode_flags[char_id] = (code_op == 0x0D58) ? 1 : 0;
            }
            SendAck2(ctx, code_op);
        });
    }

    // 10 verified db_or_peer_relay opcodes
    for (uint16_t op : kSysRelayExtra) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            ForwardSysOrErr(svc, ctx, code_op, body);
        });
    }
}

} // namespace nage64
