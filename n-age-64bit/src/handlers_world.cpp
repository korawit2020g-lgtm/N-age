#include "nage64/handlers.hpp"

#include "nage64/packet_framing.hpp"

#include <algorithm>

namespace nage64 {

void RegisterWorldHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 0x0C22 — Player state sync broadcast (verified VA 0x004968B8: uint32 char_id at offset +2)
    dispatcher.RegisterHandler(0x0C22, [&svc](SessionContext&, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        if (!r.ReadU32(char_id) || char_id == 0) return;

        PlayerEntity p{};
        if (!svc.world.GetPlayerCopy(char_id, p)) return;

        if (r.remaining() >= 12) {
            Vec3Pos new_pos{};
            r.ReadFloat(new_pos.x);
            r.ReadFloat(new_pos.y);
            r.ReadFloat(new_pos.z);
            svc.world.UpdatePosition(char_id, new_pos);
            p.pos = new_pos;
        }

        PacketWriter out(2 + body.size());
        out.WriteU16(op);
        out.WriteBytes(body);
        const auto payload = out.payload();

        svc.world.ForEachNearbySession(p.pos, char_id, [&](uint32_t, uint64_t sid) {
            svc.net.SendToSession(sid, payload);
        });
    });

    // 0x0CF6 — Direct echo/reply packet (verified VA 0x004893A8: [char_id:u32][val:u16])
    dispatcher.RegisterHandler(0x0CF6, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        uint16_t val = 0;
        if (!r.ReadU32(char_id) || !r.ReadU16(val)) return;

        PacketWriter out(4);
        out.WriteU16(op);
        out.WriteU16(val);

        PlayerEntity p{};
        if (svc.world.GetPlayerCopy(char_id, p) && p.session_id != 0) {
            svc.net.SendToSession(p.session_id, out.payload());
        } else if (ctx.send_payload) {
            ctx.send_payload(out.payload());
        }
    });

    // 0x0CF9 — Verified empty after player lookup (VA 0x00488094 -> jmp 0x0049DA54)
    dispatcher.RegisterHandler(0x0CF9, [](SessionContext&, uint16_t, std::span<const uint8_t>) {});

    // 0x0D29 — Crime/PK increment (verified VA 0x004834B9: [char_id:u32][crime_delta:u8])
    dispatcher.RegisterHandler(0x0D29, [&svc](SessionContext&, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        uint8_t crime_id = 0;
        if (!r.ReadU32(char_id) || !r.ReadU8(crime_id)) return;

        PlayerEntity p{};
        if (!svc.world.GetPlayerCopy(char_id, p)) return;

        int32_t score = 0;
        {
            std::lock_guard<std::mutex> lock(svc.inv_mutex);
            score = svc.crime_scores[char_id] + static_cast<int32_t>(crime_id);
            svc.crime_scores[char_id] = score;
        }

        PacketWriter out(10);
        out.WriteU16(op);
        out.WriteU32(char_id);
        out.WriteI32(score);
        svc.world.ForEachNearbySession(p.pos, 0, [&](uint32_t, uint64_t sid) {
            svc.net.SendToSession(sid, out.payload());
        });
    });

    // 0x0D2A — Crime/PK decrement (verified VA 0x00483734: [char_id:u32][delta:u8], clamps at 0)
    dispatcher.RegisterHandler(0x0D2A, [&svc](SessionContext&, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        uint8_t delta = 0;
        if (!r.ReadU32(char_id) || !r.ReadU8(delta)) return;

        PlayerEntity p{};
        if (!svc.world.GetPlayerCopy(char_id, p)) return;

        int32_t score = 0;
        {
            std::lock_guard<std::mutex> lock(svc.inv_mutex);
            auto& cur = svc.crime_scores[char_id];
            cur = std::max(0, cur - static_cast<int32_t>(delta));
            score = cur;
        }

        PacketWriter out(10);
        out.WriteU16(op);
        out.WriteU32(char_id);
        out.WriteI32(score);
        if (score == 0) {
            svc.world.ForEachNearbySession(p.pos, 0, [&](uint32_t, uint64_t sid) {
                svc.net.SendToSession(sid, out.payload());
            });
        } else if (p.session_id != 0) {
            svc.net.SendToSession(p.session_id, out.payload());
        }
    });
}

} // namespace nage64
