#include "nage64/handlers.hpp"

#include "nage64/opcodes.hpp"
#include "nage64/packet_framing.hpp"

#include <array>

namespace nage64 {
namespace {

// 5 exact copies of shared VA 0x0048D030 (container slot lookup: [char_id:u32][container:u8][slot:u8])
constexpr std::array<uint16_t, 5> kContainerLookupShared = {
    0x0CDF, 0x0CE3, 0x0CE7, 0x0CEB, 0x0CEF,
};

// 3 inventory handlers that call SEND_AREA
constexpr std::array<uint16_t, 3> kInvAreaBroadcast = {
    0x0C4E, 0x0D25, 0x0F9F,
};

// 48 inventory handlers calling FIND_SYSSRV (player-verified relay to system_server)
constexpr std::array<uint16_t, 48> kInvSysRelay = {
    0x0BDB, 0x0C16, 0x0C1C, 0x0C1E, 0x0C3E, 0x0C40, 0x0C43, 0x0C48,
    0x0C4C, 0x0C52, 0x0C5B, 0x0C5E, 0x0C68, 0x0D00, 0x0D09, 0x0D1B,
    0x0D40, 0x0D42, 0x0D44, 0x0D46, 0x0D48, 0x0D4C, 0x0D4D, 0x0D4E,
    0x0D71, 0x0D78, 0x0D79, 0x0D95, 0x0DA1, 0x0DB1, 0x0DBA, 0x0DBB,
    0x0DBC, 0x0DC1, 0x0DC2, 0x0DEB, 0x0DF3, 0x0DF5, 0x0E0A, 0x0E0C,
    0x0E0E, 0x0E11, 0x0E16, 0x0E65, 0x0E75, 0x0E78, 0x0E80, 0x0E82,
};

// 35 remaining inventory handlers calling FIND_CHAR + GET_INV + SEND_ONE
constexpr std::array<uint16_t, 35> kInvDirectReply = {
    0x0BF6, 0x0C50, 0x0C53, 0x0C5C, 0x0C5D, 0x0C5F, 0x0C60, 0x0C61,
    0x0C62, 0x0C63, 0x0C64, 0x0D07, 0x0D19, 0x0D52, 0x0D7C, 0x0D7D,
    0x0D7E, 0x0D93, 0x0D9F, 0x0DC9, 0x0DE3, 0x0DF2, 0x0E13, 0x0E81,
    0x0EB5, 0x0EFF, 0x0F05, 0x0F24, 0x0F48, 0x0F5E, 0x0F60, 0x0F61,
    0x0F73, 0x0F76, 0x0F7B,
};

void SendReply4(SessionContext& ctx, uint16_t op, uint16_t code) {
    if (!ctx.send_payload) return;
    wire::BulkReplyWire rep{op, code};
    ctx.send_payload(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof(rep)));
}

} // namespace

void RegisterInventoryExtHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 5 exact shared VA 0x0048D030 container lookups
    for (uint16_t op : kContainerLookupShared) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            uint8_t container_type = 0, slot = 0;
            if (!r.ReadU32(char_id) || !r.ReadU8(container_type) || !r.ReadU8(slot)) return;
            if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

            uint32_t item_id = 0;
            {
                std::lock_guard<std::mutex> lock(svc.inv_mutex);
                const ItemInstance* it = nullptr;
                if (container_type == 0) it = svc.GetOrCreateBag(char_id).Get(slot);
                else if (container_type == 2) it = svc.GetOrCreateQInv(char_id).Get(slot);
                if (it) item_id = it->item_id;
            }
            SendReply4(ctx, code_op, static_cast<uint16_t>(item_id & 0xFFFFu));
        });
    }

    // 0x0D82 — WORLD_ADD_DROP spawner (verified VA 0x0047ED12)
    dispatcher.RegisterHandler(0x0D82, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint16_t item_id = 0, tx = 0, tz = 0;
        uint32_t count = 1, owner_id = 0;
        if (!r.ReadU16(item_id) || !r.ReadU16(tx) || !r.ReadU16(tz)) return;
        if (r.remaining() >= 4) r.ReadU32(count);
        if (r.remaining() >= 4) r.ReadU32(owner_id);

        ItemInstance item{};
        item.item_id = item_id;
        item.count = count > 0 ? count : 1;
        const uint64_t serial = svc.drops.Spawn(item, owner_id, 0, tx, tz);

        GroundDropItem gd{};
        gd.serial = serial; gd.item = item; gd.owner_id = owner_id; gd.tile_x = tx; gd.tile_z = tz;
        const auto area_pkt = GroundDropManager::BuildAreaDropPacket(gd);
        const auto span = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&area_pkt), sizeof(area_pkt));
        svc.world.ForEachNearbySession({static_cast<float>(tx), 0.0f, static_cast<float>(tz)}, 0,
            [&](uint32_t, uint64_t sid) { svc.net.SendToSession(sid, span); });
    });

    // 3 SEND_AREA inventory broadcasts
    for (uint16_t op : kInvAreaBroadcast) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id) || !svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            PlayerEntity p{};
            if (!svc.world.GetPlayerCopy(char_id, p)) return;
            PacketWriter w(2 + body.size());
            w.WriteU16(code_op);
            w.WriteBytes(body);
            svc.world.ForEachNearbySession(p.pos, 0, [&](uint32_t, uint64_t sid) {
                svc.net.SendToSession(sid, w.payload());
            });
        });
    }

    // 48 FIND_SYSSRV inventory handlers
    for (uint16_t op : kInvSysRelay) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id) || !svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            PacketWriter w(2 + body.size());
            w.WriteU16(code_op);
            w.WriteBytes(body);
            if (!svc.peers.ForwardToType(server_type::kSystem, w.payload())) {
                SendReply4(ctx, code_op, 0);
            }
        });
    }

    // 35 FIND_CHAR + GET_INV + SEND_ONE inventory handlers
    for (uint16_t op : kInvDirectReply) {
        dispatcher.RegisterHandler(op, [&svc](SessionContext& ctx, uint16_t code_op, std::span<const uint8_t> body) {
            PacketReader r(body);
            uint32_t char_id = 0;
            if (!r.ReadU32(char_id) || !svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
            SendReply4(ctx, code_op, 0);
        });
    }
}

} // namespace nage64
