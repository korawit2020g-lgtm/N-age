#include "nage64/handlers.hpp"

#include "nage64/opcodes.hpp"
#include "nage64/packet_framing.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace nage64 {
namespace {

uint16_t ClampTileCoord(float v) noexcept {
    if (v <= 0.0f) return 0;
    if (v >= 65535.0f) return 65535;
    return static_cast<uint16_t>(v);
}

void SendReply4(SessionContext& ctx, uint16_t op, uint16_t code) {
    if (!ctx.send_payload) return;
    wire::BulkReplyWire rep{op, code};
    ctx.send_payload(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof(rep)));
}

// Verified legacy map_server.exe inventory error opcodes
constexpr uint16_t kErrEmptyHandEquip  = 0x0FA3; // VA 0x0049A886 (0x0C13)
constexpr uint16_t kErrUnequipBlocked  = 0x0FA4; // VA 0x0049AB53 (0x0C14)
constexpr uint16_t kErrQInvBlocked     = 0x0FA7; // VA 0x0049BBE8 (0x0C18)
constexpr uint16_t kErrItemNotFound    = 0x178E; // VA 0x0049AFAC / 0x0049B858 (0x0C15 / 0x0C17)

} // namespace

void RegisterInventoryHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 0x0C11 — Pickup ground item into hand (verified VA 0x00498BC8: [char_id:u32][item_id:u16][serial:u32])
    dispatcher.RegisterHandler(0x0C11, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0, serial = 0;
        uint16_t item_id = 0;
        if (!r.ReadU32(char_id) || !r.ReadU16(item_id) || !r.ReadU32(serial)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        PlayerEntity p{};
        if (!svc.world.GetPlayerCopy(char_id, p)) return;

        // Check hand space BEFORE removing item from ground, and preserve exact serial on rollback.
        {
            std::lock_guard<std::mutex> lock(svc.inv_mutex);
            if (svc.hand_items[char_id].has_value()) {
                SendReply4(ctx, kErrEmptyHandEquip, 1);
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

    // 0x0C12 — Hand Down QInvItem / Bulk Stack Extension (verified VA 0x004993C7)
    dispatcher.RegisterHandler(wire::opcode::kMoveDropReq, [&svc](SessionContext& ctx, uint16_t, std::span<const uint8_t> body) {
        if (!svc.cfg.bulk_stack_enabled) return;

        PacketReader r(body);
        uint8_t magic = 0, seq = 0, req_count = 0;
        if (!r.ReadU8(magic) || !r.ReadU8(seq) || !r.ReadU8(req_count)) return;
        if (magic != 0xB5) return;

        uint8_t mode = 0;
        uint32_t item_id = 0;
        if (r.remaining() >= 5) {
            r.ReadU8(mode);
            r.ReadU32(item_id);
        }

        uint8_t moved = 0;
        uint32_t char_id = 0;
        const bool has_player = svc.world.FindBySession(ctx.session_id, char_id);

        if (has_player && item_id != 0 && req_count > 0) {
            if (mode == 1) {
                std::lock_guard<std::mutex> lock(svc.inv_mutex);
                auto& bag = svc.GetOrCreateBag(char_id);
                auto& storage = svc.GetOrCreateStorage(char_id);
                moved = InventoryContainer::BulkMoveAtomic(bag, storage, item_id, req_count, seq).moved_count;
            } else if (mode == 2) {
                std::vector<ItemInstance> dropped;
                {
                    std::lock_guard<std::mutex> lock(svc.inv_mutex);
                    auto& bag = svc.GetOrCreateBag(char_id);
                    moved = bag.BulkDropAtomic(item_id, req_count, seq, dropped).moved_count;
                }
                PlayerEntity p{};
                const bool have_pos = svc.world.GetPlayerCopy(char_id, p);
                for (const auto& item : dropped) {
                    const uint16_t tx = have_pos ? ClampTileCoord(p.pos.x) : 0;
                    const uint16_t tz = have_pos ? ClampTileCoord(p.pos.z) : 0;
                    const uint64_t serial = svc.drops.Spawn(item, char_id, 0, tx, tz);
                    GroundDropItem gd{};
                    gd.serial = serial; gd.item = item; gd.owner_id = char_id; gd.tile_x = tx; gd.tile_z = tz;
                    const auto area_pkt = GroundDropManager::BuildAreaDropPacket(gd);
                    const auto area_span = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&area_pkt), sizeof(area_pkt));
                    if (have_pos) {
                        svc.world.ForEachNearbySession(p.pos, 0, [&](uint32_t, uint64_t sid) {
                            svc.net.SendToSession(sid, area_span);
                        });
                    }
                }
            }
        }

        SendReply4(ctx, wire::opcode::kBulkReply, static_cast<uint16_t>(0xE000u | (static_cast<uint16_t>(seq) << 8) | moved));
    });

    // 0x0C13 — Equip item from hand to equipment slot (verified VA 0x0049A7CB, error 0x0FA3)
    dispatcher.RegisterHandler(0x0C13, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        uint8_t slot = 0;
        if (!r.ReadU32(char_id) || !r.ReadU8(slot)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        auto& hand = svc.hand_items[char_id];
        if (!hand.has_value()) {
            SendReply4(ctx, kErrEmptyHandEquip, 0);
            return;
        }
        auto& equip = svc.GetOrCreateEquip(char_id);
        if (slot >= equip.capacity()) {
            SendReply4(ctx, kErrEmptyHandEquip, 1);
            return;
        }
        ItemInstance prev{};
        const bool had_prev = equip.Remove(slot, prev);
        equip.Place(slot, *hand);
        hand = had_prev ? std::optional<ItemInstance>(prev) : std::nullopt;
        SendReply4(ctx, op, slot);
    });

    // 0x0C14 — Unequip item from equipment slot into hand (verified VA 0x0049AAC2, error 0x0FA4)
    dispatcher.RegisterHandler(0x0C14, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        uint8_t slot = 0;
        if (!r.ReadU32(char_id) || !r.ReadU8(slot)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        auto& hand = svc.hand_items[char_id];
        if (hand.has_value()) {
            SendReply4(ctx, kErrUnequipBlocked, 0);
            return;
        }
        auto& equip = svc.GetOrCreateEquip(char_id);
        ItemInstance removed{};
        if (!equip.Remove(slot, removed)) {
            SendReply4(ctx, kErrItemNotFound, 0);
            return;
        }
        hand = removed;
        SendReply4(ctx, op, slot);
    });

    // 0x0C15 — Place item from hand into bag slot (verified VA 0x0049AF09, error 0x178E)
    dispatcher.RegisterHandler(0x0C15, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        uint8_t slot = 0;
        if (!r.ReadU32(char_id) || !r.ReadU8(slot)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        auto& hand = svc.hand_items[char_id];
        if (!hand.has_value()) {
            SendReply4(ctx, kErrItemNotFound, 0);
            return;
        }
        auto& bag = svc.GetOrCreateBag(char_id);
        if (!bag.Place(slot, *hand)) {
            SendReply4(ctx, kErrItemNotFound, 1);
            return;
        }
        hand.reset();
        SendReply4(ctx, op, slot);
    });

    // 0x0C17 — Take/swap item between bag slot and hand (verified VA 0x0049B7B0, error 0x178E)
    dispatcher.RegisterHandler(0x0C17, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        uint8_t slot = 0;
        if (!r.ReadU32(char_id) || !r.ReadU8(slot)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        auto& bag = svc.GetOrCreateBag(char_id);
        auto& hand = svc.hand_items[char_id];
        ItemInstance from_bag{};
        const bool has_bag = bag.Remove(slot, from_bag);
        if (!has_bag && !hand.has_value()) {
            SendReply4(ctx, kErrItemNotFound, 0);
            return;
        }
        if (hand.has_value()) {
            bag.Place(slot, *hand);
        }
        hand = has_bag ? std::optional<ItemInstance>(from_bag) : std::nullopt;
        SendReply4(ctx, op, slot);
    });

    // 0x0C18 — Assign/use quick-inventory (QInv) slot (verified VA 0x0049BB55, error 0x0FA7)
    dispatcher.RegisterHandler(0x0C18, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        uint8_t qslot = 0;
        if (!r.ReadU32(char_id) || !r.ReadU8(qslot)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        auto& q = svc.GetOrCreateQInv(char_id);
        if (qslot >= q.capacity()) {
            SendReply4(ctx, kErrQInvBlocked, 0);
            return;
        }
        auto& hand = svc.hand_items[char_id];
        ItemInstance old_q{};
        const bool had_q = q.Remove(qslot, old_q);
        if (!had_q && !hand.has_value()) {
            SendReply4(ctx, kErrQInvBlocked, 1);
            return;
        }
        if (hand.has_value()) {
            q.Place(qslot, *hand);
        }
        hand = had_q ? std::optional<ItemInstance>(old_q) : std::nullopt;
        SendReply4(ctx, op, qslot);
    });
}

} // namespace nage64
