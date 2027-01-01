#include "nage64/handlers.hpp"

#include "nage64/opcodes.hpp"
#include "nage64/packet_framing.hpp"

#include <array>

namespace nage64 {
namespace {

// All 16 opcodes proven to be empty/no-op stubs in map_server.exe (docs/OPCODE-SUBSYSTEMS.csv).
constexpr std::array<uint16_t, 16> kVerifiedNoopOpcodes = {
    0x000F, 0x0BDD, 0x0D6F, 0x0D75, 0x0D76, 0x0D7A, 0x0D7B, 0x0D81,
    0x0DA7, 0x0DCE, 0x0DD1, 0x0DE9, 0x0DF9, 0x0E21, 0x0EB6, 0x0EF1,
};

} // namespace

InventoryContainer& HandlerServices::GetOrCreateBag(uint32_t char_id) {
    auto it = bags.find(char_id);
    if (it == bags.end()) {
        it = bags.emplace(char_id, InventoryContainer(30)).first;
    }
    return it->second;
}

InventoryContainer& HandlerServices::GetOrCreateStorage(uint32_t char_id) {
    auto it = storages.find(char_id);
    if (it == storages.end()) {
        it = storages.emplace(char_id, InventoryContainer(60)).first;
    }
    return it->second;
}

InventoryContainer& HandlerServices::GetOrCreateEquip(uint32_t char_id) {
    auto it = equips.find(char_id);
    if (it == equips.end()) {
        it = equips.emplace(char_id, InventoryContainer(16)).first;
    }
    return it->second;
}

InventoryContainer& HandlerServices::GetOrCreateQInv(uint32_t char_id) {
    auto it = qinv.find(char_id);
    if (it == qinv.end()) {
        it = qinv.emplace(char_id, InventoryContainer(8)).first;
    }
    return it->second;
}

bool HandlerServices::SessionAuthorizedForChar(uint64_t session_id, uint32_t claimed_char_id) const {
    if (claimed_char_id == 0) return false;
    uint32_t bound_char = 0;
    if (world.FindBySession(session_id, bound_char)) {
        return bound_char == claimed_char_id;
    }
    // Check if caller is an authenticated peer server (cross-server relay)
    PeerServerInfo peer{};
    if (peers.FindFirstByType(server_type::kSystem, peer) && peer.session_id == session_id) return true;
    if (peers.FindFirstByType(server_type::kAgent, peer) && peer.session_id == session_id) return true;
    if (peers.FindFirstByType(server_type::kNpc, peer) && peer.session_id == session_id) return true;
    return false;
}

void HandlerServices::CleanupPlayerState(uint32_t char_id) {
    std::lock_guard<std::mutex> lock(inv_mutex);
    bags.erase(char_id);
    storages.erase(char_id);
    equips.erase(char_id);
    qinv.erase(char_id);
    hand_items.erase(char_id);
    crime_scores.erase(char_id);
    mounts.erase(char_id);
    buildings.erase(char_id);
    money_balances.erase(char_id);
    exp_balances.erase(char_id);
    player_buffs.erase(char_id);
    player_mode_flags.erase(char_id);
    social.OnPlayerDisconnect(char_id);
}

void RegisterSystemHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 0xFF01 — internal loopback/health echo
    dispatcher.RegisterHandler(wire::opcode::kPingEcho, [](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketWriter w(2 + body.size());
        w.WriteU16(op);
        w.WriteBytes(body);
        if (ctx.send_payload) ctx.send_payload(w.payload());
    });

    // 0x0004 — SERVER STARTUP (verified VA 0x00496F57 + live map30/map31 captures:
    //   Live wire: 4B [0x0004 u16][listen_port u16] (e.g. 04 00 5e 1f = 8030, 04 00 5f 1f = 8031)
    //   Extended:  5B [0x0004 u16][server_id u16][type u8])
    dispatcher.RegisterHandler(0x0004, [&svc](SessionContext& ctx, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint16_t server_id = 0;
        if (!r.ReadU16(server_id)) return;
        uint8_t type = server_type::kUnknown;
        if (r.remaining() >= 1) {
            r.ReadU8(type);
        } else {
            // Live N-Age 9.0 4B handshake infers peer type from standard topology port
            if (server_id == 5001) type = server_type::kSystem;
            else if (server_id == 7001) type = server_type::kAgent;
            else if (server_id >= 9000 && server_id <= 9099) type = server_type::kNpc;
        }
        PeerServerInfo info{};
        info.server_id = server_id;
        info.type = type;
        info.session_id = ctx.session_id;
        info.send_payload = ctx.send_payload;
        svc.peers.Register(std::move(info));
        if (type == server_type::kSystem || type == server_type::kAgent || type == server_type::kNpc) {
            svc.net.SetSessionRateExempt(ctx.session_id, true);
        }
        svc.logger.Info("peer", "SERVER_STARTUP registered id=" + std::to_string(server_id) +
            " type=" + std::to_string(type) + " session=" + std::to_string(ctx.session_id));
    });

    // 0x0005 — Verified VA 0x00497018 + live map31 capture:
    //   Live wire: 7B [0x0005 u16][status u8][char_id u32] (e.g. 05 00 01 94 1a 06 00 = status 1, char 400020)
    //   Internal:  4B [0x0005 u16][server_id u16] link probe
    dispatcher.RegisterHandler(0x0005, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        if (body.size() >= 5) {
            PacketReader r(body);
            uint8_t status = 0;
            uint32_t char_id = 0;
            if (!r.ReadU8(status) || !r.ReadU32(char_id) || char_id == 0) return;
            svc.logger.Info("peer", "0x0005 char_select status=" + std::to_string(status) +
                " char_id=" + std::to_string(char_id) + " session=" + std::to_string(ctx.session_id));
            // Only forward/ack if caller is a registered agent/system peer or already owns the char
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            PacketWriter w(7);
            w.WriteU16(op);
            w.WriteU8(status);
            w.WriteU32(char_id);
            if (!svc.peers.ForwardToType(server_type::kSystem, w.payload()) && ctx.send_payload) {
                ctx.send_payload(w.payload());
            }
            return;
        }
        PacketReader r(body);
        uint16_t server_id = 0;
        if (!r.ReadU16(server_id)) return;
        PeerServerInfo found{};
        const bool ok = svc.peers.FindById(server_id, found);
        if (!ok) {
            svc.logger.Warn("peer", "0x0005 Not Found Peer Server id=" + std::to_string(server_id));
        }
        PacketWriter w(5);
        w.WriteU16(op);
        w.WriteU16(server_id);
        w.WriteU8(ok ? 1 : 0);
        if (ctx.send_payload) ctx.send_payload(w.payload());
    });

    // 0x0006 — Live map31 capture: 6B [0x0006 u16][char_id u32] (e.g. 06 00 94 1a 06 00)
    // Sent by agent_server ~20s after unacknowledged 0x0005 to clear pending login/ghost state.
    dispatcher.RegisterHandler(0x0006, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        if (r.ReadU32(char_id) && char_id != 0) {
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            svc.world.RemovePlayer(char_id);
            svc.CleanupPlayerState(char_id);
            svc.logger.Info("peer", "0x0006 cleared pending login char_id=" + std::to_string(char_id));
        }
        PacketWriter w(2 + body.size());
        w.WriteU16(op);
        w.WriteBytes(body);
        svc.peers.ForwardToType(server_type::kSystem, w.payload());
    });

    // 0x0CB2 — Live map31 capture (system_server -> map_server): 6B [0x0CB2 u16][char_id u32]
    // Immediately relays 6B 0x0BE0 [0x0BE0 u16][char_id u32] to agent_server (e0 0b 94 1a 06 00).
    dispatcher.RegisterHandler(0x0CB2, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        if (!r.ReadU32(char_id) || char_id == 0) return;
        PacketWriter fwd(6);
        fwd.WriteU16(0x0BE0);
        fwd.WriteU32(char_id);
        svc.peers.ForwardToType(server_type::kAgent, fwd.payload());
    });

    // 0x0BFB — Live map30/map31 capture (VA 0x00498351): 4B [0x0BFB u16][flag u16] (fb 0b 03 00)
    // Broadcast relay from system_server -> map_server -> agent_server.
    dispatcher.RegisterHandler(0x0BFB, [&svc](SessionContext&, uint16_t op, std::span<const uint8_t> body) {
        PacketWriter w(2 + body.size());
        w.WriteU16(op);
        w.WriteBytes(body);
        svc.peers.ForwardToType(server_type::kAgent, w.payload());
    });

    // 0x0401 — Server disconnect/remove (verified VA 0x004764A6)
    dispatcher.RegisterHandler(0x0401, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint16_t server_id = 0;
        if (!r.ReadU16(server_id)) return;
        if (svc.peers.RemoveByServerId(server_id)) {
            svc.logger.Info("peer", "0x0401 removed peer server id=" + std::to_string(server_id));
        }
    });

    // 0x0BD1 — UserInfo register/enter map (verified VA 0x0049776A: uint32 char_id at offset +2)
    dispatcher.RegisterHandler(0x0BD1, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        if (!r.ReadU32(char_id) || char_id == 0) return;

        // Prevent duplicate login / session hijack of an already-online character.
        PlayerEntity existing{};
        if (svc.world.GetPlayerCopy(char_id, existing) && existing.session_id != 0 && existing.session_id != ctx.session_id) {
            svc.logger.Warn("world", "USER_INFO rejected duplicate login char_id=" + std::to_string(char_id));
            if (ctx.send_payload) {
                PacketWriter w(7);
                w.WriteU16(op);
                w.WriteU32(char_id);
                w.WriteU8(0); // rejected: already online on another session
                ctx.send_payload(w.payload());
            }
            return;
        }

        PlayerEntity p{};
        p.char_id = char_id;
        p.session_id = ctx.session_id;
        p.map_id = svc.cfg.map_id;
        if (r.remaining() >= 2) r.ReadU16(p.level);
        if (r.remaining() >= 12) {
            r.ReadFloat(p.pos.x);
            r.ReadFloat(p.pos.y);
            r.ReadFloat(p.pos.z);
        }

        svc.world.AddOrMovePlayer(p);
        svc.logger.Info("world", "USER_INFO added char_id=" + std::to_string(char_id) +
            " lv=" + std::to_string(p.level) + " session=" + std::to_string(ctx.session_id));

        if (ctx.send_payload) {
            PacketWriter w(7);
            w.WriteU16(op);
            w.WriteU32(char_id);
            w.WriteU8(1); // accepted
            ctx.send_payload(w.payload());
        }
    });

    // 0x0BD2 — UserInfo Reject Player (verified VA 0x00497C46: uint32 char_id at offset +2)
    dispatcher.RegisterHandler(0x0BD2, [&svc](SessionContext&, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        if (!r.ReadU32(char_id) || char_id == 0) return;

        PlayerEntity p{};
        if (svc.world.GetPlayerCopy(char_id, p)) {
            if (p.session_id != 0) {
                PacketWriter w(2 + body.size());
                w.WriteU16(op);
                w.WriteBytes(body);
                svc.net.SendToSession(p.session_id, w.payload());
            }
            svc.world.RemovePlayer(char_id);
            svc.logger.Info("world", "USER_INFO_REJECT removed char_id=" + std::to_string(char_id));
        }
    });

    // 0x0BE4 — Relay packet to agent_server (server_type == 8, verified VA 0x00496BD5)
    dispatcher.RegisterHandler(0x0BE4, [&svc](SessionContext&, uint16_t op, std::span<const uint8_t> body) {
        PacketWriter w(2 + body.size());
        w.WriteU16(op);
        w.WriteBytes(body);
        if (!svc.peers.ForwardToType(server_type::kAgent, w.payload())) {
            svc.logger.Warn("peer", "0x0BE4 Not Found Agent Server (type=8)");
        }
    });

    // Register all 16 verified no-op stubs from map_server.exe
    for (uint16_t noop_op : kVerifiedNoopOpcodes) {
        dispatcher.RegisterHandler(noop_op, [](SessionContext&, uint16_t, std::span<const uint8_t>) {});
    }
}

} // namespace nage64
