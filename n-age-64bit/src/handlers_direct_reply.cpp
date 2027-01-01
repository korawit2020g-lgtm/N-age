// Phase 1 upgraded dispatchers classified deterministically from build/map_dispatcher.asm
// (replaces generic baseline stubs across all 258 remaining direct_reply opcodes).
// Tiers:
//   - kSysCharRelays (84) : FIND_CHAR + FIND_SYSSRV -> player online + auth + relay (err 0x03E8)
//   - kSysOnlyRelays (14) : FIND_SYSSRV             -> optional auth + relay (err 0x03E8)
//   - kCharOnlyOps  (112) : FIND_CHAR               -> player online + auth + 4B ack
//   - kMiscDirectOps (48) : SEND_ONE                -> auth-checked 4B ack
// Note: Inner gameplay formulas for core systems (combat/skill/buff/upgrade/social)
// are implemented in handlers_gameplay_combat.cpp and handlers_social.cpp (Phase 2).
#include "nage64/handlers.hpp"

#include "nage64/opcodes.hpp"
#include "nage64/packet_framing.hpp"

#include <array>

namespace nage64 {
namespace {

constexpr uint16_t kErrNoSysServer = 0x03E8u;

constexpr std::array<uint16_t, 84> kSysCharRelays = {
    0x0C1F, 0x0C4F, 0x0CA7, 0x0CAE, 0x0D57, 0x0D65, 0x0D8C, 0x0D8F,
    0x0D91, 0x0D92, 0x0D94, 0x0D97, 0x0D98, 0x0D9A, 0x0D9B, 0x0D9D,
    0x0D9E, 0x0DA0, 0x0DA3, 0x0DA4, 0x0DC4, 0x0DC8, 0x0DD9, 0x0DDD,
    0x0DE1, 0x0DF6, 0x0E00, 0x0E03, 0x0E15, 0x0E19, 0x0E25, 0x0E28,
    0x0E2B, 0x0E2E, 0x0E2F, 0x0E32, 0x0E35, 0x0E38, 0x0E55, 0x0E69,
    0x0E6B, 0x0E6F, 0x0E8D, 0x0E8F, 0x0E90, 0x0E94, 0x0E99, 0x0E9C,
    0x0EB8, 0x0EB9, 0x0EBB, 0x0EBD, 0x0EC0, 0x0EC3, 0x0EC4, 0x0EC7,
    0x0EC9, 0x0EDD, 0x0EFE, 0x0F06, 0x0F08, 0x0F10, 0x0F16, 0x0F1A,
    0x0F23, 0x0F2D, 0x0F47, 0x0F4A, 0x0F4B, 0x0F50, 0x0F55, 0x0F57,
    0x0F58, 0x0F64, 0x0F65, 0x0F77, 0x0F79, 0x0F7D, 0x0F83, 0x0F86,
    0x0F88, 0x0F8D, 0x0F9B, 0x0F9E,
};

constexpr std::array<uint16_t, 14> kSysOnlyRelays = {
    0x0DC5, 0x0DC7, 0x0E57, 0x0E79, 0x0E93, 0x0EDC, 0x0EF5, 0x0EF7,
    0x0EF8, 0x0EFA, 0x0EFB, 0x0EFD, 0x0F01, 0x0F6C,
};

constexpr std::array<uint16_t, 112> kCharOnlyOps = {
    0x000D, 0x0CA5, 0x0CA6, 0x0CA8, 0x0CC4, 0x0CC5, 0x0CC7, 0x0CC8,
    0x0CF4, 0x0CFF, 0x0D05, 0x0D08, 0x0D0A, 0x0D17, 0x0D1A, 0x0D1C,
    0x0D26, 0x0D63, 0x0D67, 0x0D68, 0x0D6A, 0x0D7F, 0x0D88, 0x0D8D,
    0x0D8E, 0x0D90, 0x0D96, 0x0D99, 0x0D9C, 0x0DA2, 0x0DA5, 0x0DA6,
    0x0DB3, 0x0DBF, 0x0DCA, 0x0DDB, 0x0DDF, 0x0DE0, 0x0DE4, 0x0DE5,
    0x0DF1, 0x0DF8, 0x0DFF, 0x0E01, 0x0E02, 0x0E04, 0x0E05, 0x0E09,
    0x0E10, 0x0E18, 0x0E29, 0x0E2A, 0x0E2C, 0x0E2D, 0x0E30, 0x0E31,
    0x0E34, 0x0E37, 0x0E3C, 0x0E41, 0x0E62, 0x0E67, 0x0E68, 0x0E6D,
    0x0E76, 0x0E7B, 0x0E8E, 0x0EA7, 0x0EA8, 0x0EA9, 0x0EAD, 0x0EC2,
    0x0EC6, 0x0ECB, 0x0EDF, 0x0EE0, 0x0EE1, 0x0EE4, 0x0EE5, 0x0F04,
    0x0F0A, 0x0F0B, 0x0F0C, 0x0F0D, 0x0F17, 0x0F25, 0x0F2A, 0x0F2B,
    0x0F41, 0x0F45, 0x0F46, 0x0F49, 0x0F4D, 0x0F4F, 0x0F51, 0x0F53,
    0x0F54, 0x0F5A, 0x0F5B, 0x0F67, 0x0F69, 0x0F75, 0x0F81, 0x0F84,
    0x0F85, 0x0F87, 0x0F9C, 0x0F9D, 0x0FA0, 0x0FA1, 0x0FA3, 0x0FA4,
};

constexpr std::array<uint16_t, 48> kMiscDirectOps = {
    0x0C20, 0x0C21, 0x0D04, 0x0D0B, 0x0D0D, 0x0D0E, 0x0D16, 0x0D1D,
    0x0D1F, 0x0D22, 0x0D66, 0x0DC6, 0x0E33, 0x0E36, 0x0E3B, 0x0E3F,
    0x0E40, 0x0E56, 0x0E9A, 0x0E9B, 0x0E9D, 0x0E9E, 0x0EC1, 0x0EC5,
    0x0ECC, 0x0EF6, 0x0EF9, 0x0EFC, 0x0F00, 0x0F11, 0x0F12, 0x0F18,
    0x0F19, 0x0F1B, 0x0F1C, 0x0F29, 0x0F2F, 0x0F31, 0x0F33, 0x0F34,
    0x0F3A, 0x0F3B, 0x0F3D, 0x0F3E, 0x0F68, 0x0F6B, 0x0F6E, 0x0F6F,
};

void SendReply4(SessionContext& ctx, uint16_t op, uint16_t code) {
    if (!ctx.send_payload) return;
    wire::BulkReplyWire rep{op, code};
    ctx.send_payload(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof(rep)));
}

bool ForwardSystem(HandlerServices& svc, uint16_t op, std::span<const uint8_t> body) {
    PacketWriter w(2 + body.size());
    w.WriteU16(op);
    w.WriteBytes(body);
    return svc.peers.ForwardToType(server_type::kSystem, w.payload());
}

} // namespace

void RegisterDirectReplyHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // Tier 1: FIND_CHAR + FIND_SYSSRV (84 opcodes)
    for (uint16_t op : kSysCharRelays) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id) || char_id == 0) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            PlayerEntity p{};
            if (!svc.world.GetPlayerCopy(char_id, p)) return;
            if (!ForwardSystem(svc, code_op, body)) {
                SendReply4(ctx, kErrNoSysServer, 0);
            }
        });
    }

    // Tier 2: FIND_SYSSRV (14 opcodes)
    for (uint16_t op : kSysOnlyRelays) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (r.ReadU32(char_id) && char_id != 0 && !svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            if (!ForwardSystem(svc, code_op, body)) {
                SendReply4(ctx, kErrNoSysServer, 0);
            }
        });
    }

    // Tier 3: FIND_CHAR (112 opcodes)
    for (uint16_t op : kCharOnlyOps) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id) || char_id == 0) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            PlayerEntity p{};
            if (!svc.world.GetPlayerCopy(char_id, p)) return;
            SendReply4(ctx, code_op, 1);
        });
    }

    // Tier 4: SEND_ONE misc direct replies (48 opcodes)
    for (uint16_t op : kMiscDirectOps) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (r.ReadU32(char_id) && char_id != 0 && !svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            SendReply4(ctx, code_op, 1);
        });
    }
}

} // namespace nage64
