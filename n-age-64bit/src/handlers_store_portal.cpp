#include "nage64/handlers.hpp"

#include "nage64/opcodes.hpp"
#include "nage64/packet_framing.hpp"

#include <array>

namespace nage64 {
namespace {

constexpr uint16_t kErrPortalNotFound = 0x179C; // Verified VA 0x00490FA4 / 0x004914EB / 0x00491B4B

void SendReply4(SessionContext& ctx, uint16_t op, uint16_t code) {
    if (!ctx.send_payload) return;
    wire::BulkReplyWire rep{op, code};
    ctx.send_payload(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof(rep)));
}

void HandlePortalBox(HandlerServices& svc, SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
    PacketReader r(body);
    uint32_t char_id = 0;
    uint8_t portal_idx = 0;
    if (!r.ReadU32(char_id) || !r.ReadU8(portal_idx)) return;
    if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

    PlayerEntity p{};
    if (!svc.world.GetPlayerCopy(char_id, p)) return;

    const auto portals = svc.data.GetPortalsForMap(svc.cfg.map_id);
    if (portal_idx >= portals.size()) {
        SendReply4(ctx, kErrPortalNotFound, portal_idx);
        return;
    }

    const auto& dest = portals[portal_idx];
    svc.world.UpdatePosition(char_id, {dest.fx, p.pos.y, dest.fz});

    PacketWriter out(15);
    out.WriteU16(op);
    out.WriteU32(char_id);
    out.WriteU8(portal_idx);
    out.WriteFloat(dest.fx);
    out.WriteFloat(dest.fz);
    if (ctx.send_payload) ctx.send_payload(out.payload());
}

} // namespace

void RegisterStoreAndPortalHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 0x0C7E, 0x0C7F, 0x0C80 — PortalBox warp family (verified error 0x179C)
    for (uint16_t portal_op : std::array<uint16_t, 3>{0x0C7E, 0x0C7F, 0x0C80}) {
        dispatcher.RegisterHandler(portal_op, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
            HandlePortalBox(svc, ctx, op, body);
        });
    }

    // 0x0C54 — Sell item reject relay from DB/System server (verified VA 0x0048C850: [char_id:u32][code:u16])
    dispatcher.RegisterHandler(0x0C54, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        uint16_t code = 0;
        if (!r.ReadU32(char_id) || !r.ReadU16(code)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        PlayerEntity p{};
        if (svc.world.GetPlayerCopy(char_id, p) && p.session_id != 0) {
            wire::BulkReplyWire rep{op, code};
            svc.net.SendToSession(p.session_id, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof(rep)));
        } else {
            SendReply4(ctx, op, code);
        }
    });

    // 0x0D6C — Union weapon store info reject (verified VA 0x0047FC96)
    dispatcher.RegisterHandler(0x0D6C, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        svc.logger.Warn("store", "0x0D6C UNION_WEAPON_STORE_REJECT (" + std::to_string(body.size()) + "B)");
    });

    // 0x0DB4, 0x0DB7, 0x0DB8, 0x0DB9 — Store manager requests/responses
    dispatcher.RegisterHandler(0x0DB4, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        uint16_t store_id = 0;
        if (!r.ReadU32(char_id) || !r.ReadU16(store_id)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
        SendReply4(ctx, op, store_id);
    });

    dispatcher.RegisterHandler(0x0DB7, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        if (!r.ReadU32(char_id)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
        SendReply4(ctx, op, 0);
    });

    dispatcher.RegisterHandler(0x0DB8, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        if (!r.ReadU32(char_id)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
        SendReply4(ctx, op, 0);
    });

    dispatcher.RegisterHandler(0x0DB9, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        if (!r.ReadU32(char_id)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
        SendReply4(ctx, op, 0);
    });
}

} // namespace nage64
