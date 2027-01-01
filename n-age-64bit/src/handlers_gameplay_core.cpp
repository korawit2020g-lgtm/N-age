#include "nage64/handlers.hpp"

#include "nage64/opcodes.hpp"
#include "nage64/packet_framing.hpp"

#include <array>

namespace nage64 {
namespace {

constexpr uint16_t kErrNoSysServer      = 0x03E8u;
constexpr uint16_t kErrTargetMapInvalid = 0x17A0u;
constexpr uint16_t kErrBonusInvalid     = 0x17A4u;

void SendCode4(SessionContext& ctx, uint16_t op, uint16_t code) {
    if (!ctx.send_payload) return;
    wire::BulkReplyWire rep{op, code};
    ctx.send_payload(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof(rep)));
}

void SendError4(SessionContext& ctx, uint16_t err_op, uint16_t reason = 0) {
    SendCode4(ctx, err_op, reason);
}

bool ForwardFullToSystem(HandlerServices& svc, uint16_t op, std::span<const uint8_t> body) {
    PacketWriter w(2 + body.size());
    w.WriteU16(op);
    w.WriteBytes(body);
    return svc.peers.ForwardToType(server_type::kSystem, w.payload());
}

} // namespace

// Promotes 23 high-value opcodes from baseline stubs using exact disassembly facts
// from map_server.exe (build/map_dispatcher.asm).
void RegisterGameplayCoreHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 1. 0x0D2E (VA 0x0048591E): User Map Server Login
    // Exact contract: checks system_server (0x1389), forwards exact 6B [0x0D2E u16][char_id u32];
    // if system_server is missing, replies exact 4B error opcode 0x03E8.
    dispatcher.RegisterHandler(0x0D2E, [&svc](SessionContext& ctx, uint16_t /*op*/, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        if (!r.ReadU32(char_id) || char_id == 0) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        PacketWriter fwd(6);
        fwd.WriteU16(0x0D2E);
        fwd.WriteU32(char_id);
        if (!svc.peers.ForwardToType(server_type::kSystem, fwd.payload())) {
            SendError4(ctx, kErrNoSysServer, 0);
            return;
        }
        // Register lightweight session entry if not already present (peer handoff safe)
        PlayerEntity existing{};
        if (!svc.world.GetPlayerCopy(char_id, existing)) {
            PlayerEntity p{};
            p.char_id = char_id;
            p.session_id = ctx.session_id;
            p.map_id = svc.cfg.map_id;
            svc.world.AddOrMovePlayer(std::move(p));
        }
    });

    // 2. 0x0C51 (VA 0x0048C638): Buy FItem reject from server
    // Reads char_id (u32 @ +2) and reason (u16 @ +6); replies 4B [0x0C51 u16][reason u16].
    dispatcher.RegisterHandler(0x0C51, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        uint16_t reason = 0;
        if (!r.ReadU32(char_id) || char_id == 0) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
        (void)r.ReadU16(reason);
        SendCode4(ctx, op, reason);
    });

    // 3. 0x0D24 (VA 0x00484344): PTCL_AMERCEMENT_REQUEST
    // Exact contract: forwards full incoming frame to system_server (0x1389);
    // replies exact 4B error 0x03E8 if system_server is offline.
    dispatcher.RegisterHandler(0x0D24, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        if (!r.ReadU32(char_id) || char_id == 0) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
        if (!ForwardFullToSystem(svc, op, body)) {
            SendError4(ctx, kErrNoSysServer, 0);
        }
    });

    // 4. 0x0D28, 0x0D2B, 0x0D2D (VAs 0x0048466C / 0x00484FBA / 0x00485560): Indoor / TargetMap warp requests
    // Exact contract: requires online player -> system_server (0x03E8) -> target map/portal check (0x17A0).
    constexpr std::array<uint16_t, 3> kTargetMapWarps = {0x0D28, 0x0D2B, 0x0D2D};
    for (uint16_t op : kTargetMapWarps) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id) || char_id == 0) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            PlayerEntity player{};
            if (!svc.world.GetPlayerCopy(char_id, player)) return;

            PeerServerInfo sys{};
            if (!svc.peers.FindFirstByType(server_type::kSystem, sys)) {
                SendError4(ctx, kErrNoSysServer, 0);
                return;
            }
            // Optional target map id byte at +6 when provided; reject if map has no portal config (0x17A0)
            uint8_t target_map = 0;
            if (r.ReadU8(target_map) && target_map != 0) {
                if (svc.data.GetPortalsForMap(target_map).empty()) {
                    SendError4(ctx, kErrTargetMapInvalid, target_map);
                    return;
                }
            }
            if (!ForwardFullToSystem(svc, code_op, body)) {
                SendError4(ctx, kErrNoSysServer, 0);
            }
        });
    }

    // 5. 0x0C73, 0x0C75, 0x0C77, 0x0C79, 0x0C7B, 0x0C7D (VAs 0x004937DA..0x00493DCA / 0x00493092..0x0049356C)
    // Skill/bonus requests ("err not harve skbnous"): require online player -> system_server (0x03E8)
    // -> validates request payload present (error 0x17A4) -> relays to system_server.
    constexpr std::array<uint16_t, 6> kSkillBonusOps = {0x0C73, 0x0C75, 0x0C77, 0x0C79, 0x0C7B, 0x0C7D};
    for (uint16_t op : kSkillBonusOps) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id) || char_id == 0) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            PlayerEntity player{};
            if (!svc.world.GetPlayerCopy(char_id, player)) return;

            PeerServerInfo sys{};
            if (!svc.peers.FindFirstByType(server_type::kSystem, sys)) {
                SendError4(ctx, kErrNoSysServer, 0);
                return;
            }
            if (body.size() < 5) {
                SendError4(ctx, kErrBonusInvalid, 0);
                return;
            }
            if (!ForwardFullToSystem(svc, code_op, body)) {
                SendError4(ctx, kErrNoSysServer, 0);
            }
        });
    }

    // 6. Shared-VA quest/chmap system relays (11 opcodes sharing VA 0x00488EA7 & 0x00492932)
    // Exact contract: requires online player -> forwards to system_server or replies 0x03E8.
    constexpr std::array<uint16_t, 11> kSharedSysRelays = {
        0x0CE1, 0x0CE2, 0x0CE5, 0x0CE6, 0x0CE9, 0x0CEA, 0x0CED, 0x0CEE, 0x0CF1, 0x0CF2, 0x0CF5
    };
    for (uint16_t op : kSharedSysRelays) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id) || char_id == 0) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            PlayerEntity player{};
            if (!svc.world.GetPlayerCopy(char_id, player)) return;

            if (!ForwardFullToSystem(svc, code_op, body)) {
                SendError4(ctx, kErrNoSysServer, 0);
            }
        });
    }

    // 7. 0x0EE9, 0x0EEB, 0x0EED, 0x0EEF (VAs 0x0046E093..0x0046E8F0)
    // Exact constants: 0x03E8 (no system_server), 0x17A4 (invalid/short bonus request).
    constexpr std::array<uint16_t, 4> kBonusExtOps = {0x0EE9, 0x0EEB, 0x0EED, 0x0EEF};
    for (uint16_t op : kBonusExtOps) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id) || char_id == 0) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            PlayerEntity player{};
            if (!svc.world.GetPlayerCopy(char_id, player)) return;

            PeerServerInfo sys{};
            if (!svc.peers.FindFirstByType(server_type::kSystem, sys)) {
                SendError4(ctx, kErrNoSysServer, 0);
                return;
            }
            if (body.size() < 5) {
                SendError4(ctx, kErrBonusInvalid, 0);
                return;
            }
            if (!ForwardFullToSystem(svc, code_op, body)) {
                SendError4(ctx, kErrNoSysServer, 0);
            }
        });
    }

    // 8. 0x0D03, 0x0D06, 0x0D0C, 0x0D15, 0x0D18, 0x0D1E, 0x0D30, 0x0E73 (player-checked sys relays -> err 0x03E8)
    constexpr std::array<uint16_t, 8> kPlayerSys3E8Ops = {
        0x0D03, 0x0D06, 0x0D0C, 0x0D15, 0x0D18, 0x0D1E, 0x0D30, 0x0E73
    };
    for (uint16_t op : kPlayerSys3E8Ops) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id) || char_id == 0) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            PlayerEntity player{};
            if (!svc.world.GetPlayerCopy(char_id, player)) return;

            if (!ForwardFullToSystem(svc, code_op, body)) {
                SendError4(ctx, kErrNoSysServer, 0);
            }
        });
    }

    // 9. 0x0D20, 0x0D21, 0x0D23 (system relays -> err 0x03E8)
    constexpr std::array<uint16_t, 3> kSys3E8Ops = {0x0D20, 0x0D21, 0x0D23};
    for (uint16_t op : kSys3E8Ops) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (r.ReadU32(char_id) && char_id != 0 && !svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            if (!ForwardFullToSystem(svc, code_op, body)) {
                SendError4(ctx, kErrNoSysServer, 0);
            }
        });
    }

    // 10. 0x0DD6, 0x0EA1 (player-checked sys relay or 0x03E8)
    constexpr std::array<uint16_t, 2> kCheck3E8Ops = {0x0DD6, 0x0EA1};
    for (uint16_t op : kCheck3E8Ops) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id) || char_id == 0) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            PlayerEntity player{};
            if (!svc.world.GetPlayerCopy(char_id, player)) return;

            if (!ForwardFullToSystem(svc, code_op, body)) {
                SendError4(ctx, kErrNoSysServer, 0);
            }
        });
    }

    // 11. 0x0CC3, 0x0CC6 (VAs 0x0048DAF9 / 0x0048E091): player-checked ops with exact error 0x17CB
    constexpr uint16_t kErrInvalidParamCB = 0x17CBu;
    constexpr std::array<uint16_t, 2> kParamCBOps = {0x0CC3, 0x0CC6};
    for (uint16_t op : kParamCBOps) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id) || char_id == 0) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            PlayerEntity player{};
            if (!svc.world.GetPlayerCopy(char_id, player)) return;

            if (body.size() < 5) {
                SendError4(ctx, kErrInvalidParamCB, 0);
                return;
            }
            SendCode4(ctx, code_op, 1);
        });
    }
}

} // namespace nage64
