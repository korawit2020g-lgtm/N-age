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
    player_mode_flags.erase(char_id);
}

void RegisterSystemHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 0xFF01 — internal loopback/health echo
    dispatcher.RegisterHandler(wire::opcode::kPingEcho, [](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketWriter w(2 + body.size());
        w.WriteU16(op);
        w.WriteBytes(body);
        if (ctx.send_payload) ctx.send_payload(w.payload());
    });

    // 0x0004 — SERVER STARTUP (verified VA 0x00496F57: uint16 server_id at offset +2, optional uint8 type at +4)
    dispatcher.RegisterHandler(0x0004, [&svc](SessionContext& ctx, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint16_t server_id = 0;
        if (!r.ReadU16(server_id)) return;
        uint8_t type = server_type::kUnknown;
        if (r.remaining() >= 1) {
            r.ReadU8(type);
        }
        PeerServerInfo info{};
        info.server_id = server_id;
        info.type = type;
        info.session_id = ctx.session_id;
        info.send_payload = ctx.send_payload;
        svc.peers.Register(std::move(info));
        svc.logger.Info("peer", "SERVER_STARTUP registered id=" + std::to_string(server_id) +
            " type=" + std::to_string(type) + " session=" + std::to_string(ctx.session_id));
    });

    // 0x0005 — Agent/System link probe (verified VA 0x00497018)
    dispatcher.RegisterHandler(0x0005, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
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
