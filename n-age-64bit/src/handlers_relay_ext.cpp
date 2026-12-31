#include "nage64/handlers.hpp"

#include "nage64/packet_framing.hpp"

#include <array>
#include <cstring>

namespace nage64 {
namespace {

// Verified shared VA 0x0048DA63 (23 opcodes) and 0x0048DAAE (2 opcodes):
// Incoming: [op:u16][char_id:u32][code:u8][text:16B] -> Replies 19 bytes (0x13) to char_id.
constexpr std::array<uint16_t, 25> kReply19Opcodes = {
    0x0C87, 0x0C88, 0x0C8A, 0x0C8B, 0x0C8C, 0x0C8D, 0x0C8F, 0x0C90,
    0x0C91, 0x0C93, 0x0C9C, 0x0C9E, 0x0CAB, 0x0CAC, 0x0CAD, 0x0CAF,
    0x0CB0, 0x0CB8, 0x0CBA, 0x0CBC, 0x0CBE, 0x0CC0, 0x0CC2,
    0x0CCC, 0x0CF3,
};

// Verified shared VA 0x0046C46D (12 opcodes): forwards full packet to system_server (0x1389).
constexpr std::array<uint16_t, 12> kSystemRelayOpcodes = {
    0x0F2C, 0x0F2E, 0x0F30, 0x0F32, 0x0F35, 0x0F36,
    0x0F37, 0x0F38, 0x0F39, 0x0F3C, 0x0F3F, 0x0F40,
};

// Verified shared VA 0x0048DA0C (2 opcodes): forwards packet straight to peer server.
constexpr std::array<uint16_t, 2> kRawPeerForwardOpcodes = {
    0x0CC9, 0x0CCA,
};

// Verified shared VAs 0x00497FB4 (7), 0x00497FC8 (7), 0x0048D7C8 (7): world-level relays.
constexpr std::array<uint16_t, 21> kWorldGroupRelayOpcodes = {
    0x0BE9, 0x0BEA, 0x0BEB, 0x0BEC, 0x0BED, 0x0BEE, 0x0C59,
    0x0BEF, 0x0BF0, 0x0BF1, 0x0BF2, 0x0BF3, 0x0BF4, 0x0C5A,
    0x0C6B, 0x0C6C, 0x0C6D, 0x0C6E, 0x0C6F, 0x0C70, 0x0C71,
};

void HandleReply19(HandlerServices& svc, SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
    PacketReader r(body);
    uint32_t char_id = 0;
    uint8_t flag = 0;
    uint8_t text[16]{};
    if (!r.ReadU32(char_id) || !r.ReadU8(flag)) return;
    if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
    if (r.remaining() > 0) {
        const size_t n = r.remaining() < 16 ? r.remaining() : 16;
        r.ReadBytes(std::span<uint8_t>(text, n));
    }

    PacketWriter out(19);
    out.WriteU16(op);
    out.WriteU8(flag);
    out.WriteBytes(std::span<const uint8_t>(text, 16));

    PlayerEntity p{};
    if (svc.world.GetPlayerCopy(char_id, p) && p.session_id != 0) {
        svc.net.SendToSession(p.session_id, out.payload());
    }
}

void HandleSystemForward(HandlerServices& svc, uint16_t op, std::span<const uint8_t> body) {
    PacketWriter w(2 + body.size());
    w.WriteU16(op);
    w.WriteBytes(body);
    if (!svc.peers.ForwardToType(server_type::kSystem, w.payload())) {
        svc.logger.Debug("relay", "No system_server for opcode=0x" + std::to_string(op));
    }
}

void HandleWorldGroupRelay(HandlerServices& svc, SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
    PacketReader r(body);
    uint32_t char_id = 0;
    if (r.ReadU32(char_id) && char_id != 0) {
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
        PlayerEntity p{};
        if (svc.world.GetPlayerCopy(char_id, p)) {
            PacketWriter w(2 + body.size());
            w.WriteU16(op);
            w.WriteBytes(body);
            svc.world.ForEachNearbySession(p.pos, 0, [&](uint32_t, uint64_t sid) {
                svc.net.SendToSession(sid, w.payload());
            });
            return;
        }
    }
    HandleSystemForward(svc, op, body);
}

} // namespace

void RegisterExtendedRelayHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    for (uint16_t op : kReply19Opcodes) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            HandleReply19(svc, ctx, code_op, body);
        });
    }
    for (uint16_t op : kSystemRelayOpcodes) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext&, uint16_t code_op, std::span<const uint8_t> body) {
            HandleSystemForward(svc, code_op, body);
        });
    }
    for (uint16_t op : kRawPeerForwardOpcodes) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext&, uint16_t code_op, std::span<const uint8_t> body) {
            HandleSystemForward(svc, code_op, body);
        });
    }
    for (uint16_t op : kWorldGroupRelayOpcodes) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            HandleWorldGroupRelay(svc, ctx, code_op, body);
        });
    }
}

} // namespace nage64
