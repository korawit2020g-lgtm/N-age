#include "nage64/handlers.hpp"

#include "nage64/opcodes.hpp"
#include "nage64/packet_framing.hpp"

#include <array>
#include <cstring>

namespace nage64 {
namespace {

constexpr uint16_t kErrMoneyInvalid = 0x1772; // Verified VA 0x00495E8F / 0x00496370

struct TableAckSpec {
    uint16_t    opcode;
    const char* name;
};

// All 32 verified system_server -> map_server table download opcodes from docs/OPCODE-CATALOG.csv
constexpr std::array<TableAckSpec, 32> kTableDownloadOpcodes = {{
    {0x0D3C, "CRIME_TABLE"},
    {0x0D5A, "NPC_TABLE_DATA"},
    {0x0D5C, "SKILL_TABLE"},
    {0x0D5E, "NPC_TABLE_START"},
    {0x0D5F, "NPC_TABLE_END"},
    {0x0D62, "FAME_TABLE"},
    {0x0D85, "NPC_DROP_TABLE"},
    {0x0D87, "EXP_TABLE"},
    {0x0DB5, "LICENSE_TABLE"},
    {0x0DCC, "QUEST_EVENT_FAIL"},
    {0x0DCD, "QUEST_EVENT_START"},
    {0x0DCF, "QUEST_FAIL"},
    {0x0DD0, "QUEST_START"},
    {0x0DEA, "SANTA_EVENT_TABLE_TAIL"},
    {0x0DEF, "TRAIN_STATION_REJECT"},
    {0x0DF0, "TRAIN_STATION_SUCCESS"},
    {0x0DFD, "SHOUT_TABLE"},
    {0x0DFE, "OFFICETEL_TABLE"},
    {0x0E0F, "OFFICETEL_COST_TABLE"},
    {0x0E1B, "ITEM_TABLE_DONE"},
    {0x0E1D, "ITEM_TABLE_REJECT"},
    {0x0E23, "SPACT_TABLE"},
    {0x0E27, "UNION_AZIT_TABLE"},
    {0x0E5A, "UNION_BATTLE_TABLE_FAIL"},
    {0x0E86, "ITEM_PRODID_DONE"},
    {0x0E89, "ITEM_PRODID_REJECT"},
    {0x0ED5, "BOSS_QUEST_TABLE"},
    {0x0ED8, "SPECIAL_DROP_TABLE"},
    {0x0F5D, "REBUILD_ITEM_COST_TABLE"},
    {0x0F62, "MAP_PORTAL_TABLE"},
    {0x0F92, "ROUNDPLAY_TABLE"},
    {0x0F96, "ROUND_EXP_TABLE"},
}};

void SendMoneyReply(SessionContext& ctx, uint16_t op, uint16_t code) {
    if (!ctx.send_payload) return;
    wire::BulkReplyWire rep{op, code};
    ctx.send_payload(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof(rep)));
}

} // namespace

void RegisterEconomyAndTableHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 0x0C02 — NPC/Boss spawn packet from npc_server (verified npc_server/functions-0001.c:1031)
    // Layout: [entity_id:u32][flag:u8][x:i16][z:i16][prop_id:u16][unk:u16][dir:u8][hp:u32]
    dispatcher.RegisterHandler(0x0C02, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t entity_id = 0, hp = 0;
        uint8_t flag = 0, dir = 0;
        uint16_t x_raw = 0, z_raw = 0, prop_id = 0, unk = 0;
        if (!r.ReadU32(entity_id) || !r.ReadU8(flag) || !r.ReadU16(x_raw) || !r.ReadU16(z_raw) ||
            !r.ReadU16(prop_id) || !r.ReadU16(unk) || !r.ReadU8(dir) || !r.ReadU32(hp)) {
            return;
        }
        const auto x = static_cast<int16_t>(x_raw);
        const auto z = static_cast<int16_t>(z_raw);
        NpcTemplate tpl{};
        if (!svc.data.FindNpc(prop_id, tpl)) {
            tpl.prop_id = prop_id;
            tpl.hp = hp > 0 ? hp : 1;
            tpl.self_regen = false;
        } else if (hp > 0) {
            tpl.hp = hp;
        }
        const uint32_t spawned_id = svc.bosses.SpawnBoss(tpl, {static_cast<float>(x), 0.0f, static_cast<float>(z)});
        svc.logger.Info("npc", "0x0C02 NPC_ADD wire_id=" + std::to_string(entity_id) +
            " spawned_id=" + std::to_string(spawned_id) + " prop=" + std::to_string(prop_id) +
            " pos=(" + std::to_string(x) + "," + std::to_string(z) + ") hp=" + std::to_string(tpl.hp));
    });

    // 0x0C35 — Add/deposit money (verified VA 0x00495DD9: [char_id:u32][pad:u32][amount:i32 @ +10], err 0x1772)
    dispatcher.RegisterHandler(0x0C35, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0, pad = 0;
        int32_t amount = 0;
        if (!r.ReadU32(char_id) || !r.ReadU32(pad) || !r.ReadI32(amount)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        if (amount <= 0) {
            SendMoneyReply(ctx, kErrMoneyInvalid, 0);
            return;
        }
        uint64_t new_bal = 0;
        {
            std::lock_guard<std::mutex> lock(svc.inv_mutex);
            new_bal = svc.money_balances[char_id] + static_cast<uint64_t>(amount);
            svc.money_balances[char_id] = new_bal;
        }
        PacketWriter out(14);
        out.WriteU16(op);
        out.WriteU32(char_id);
        out.WriteU64(new_bal);
        if (ctx.send_payload) ctx.send_payload(out.payload());
    });

    // 0x0C36 — Withdraw/drop money (verified VA 0x0049629F: [char_id:u32][amount:i32 @ +6], err 0x1772)
    dispatcher.RegisterHandler(0x0C36, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        int32_t amount = 0;
        if (!r.ReadU32(char_id) || !r.ReadI32(amount)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        if (amount <= 0) {
            SendMoneyReply(ctx, kErrMoneyInvalid, 0);
            return;
        }
        uint64_t new_bal = 0;
        {
            std::lock_guard<std::mutex> lock(svc.inv_mutex);
            auto& bal = svc.money_balances[char_id];
            if (bal < static_cast<uint64_t>(amount)) {
                SendMoneyReply(ctx, kErrMoneyInvalid, 1);
                return;
            }
            bal -= static_cast<uint64_t>(amount);
            new_bal = bal;
        }
        PacketWriter out(14);
        out.WriteU16(op);
        out.WriteU32(char_id);
        out.WriteU64(new_bal);
        if (ctx.send_payload) ctx.send_payload(out.payload());
    });

    // Register all 24 verified system_server table-download notifications cleanly
    for (const auto& spec : kTableDownloadOpcodes) {
        dispatcher.RegisterHandler(spec.opcode, [&svc, name = spec.name](SessionContext&, uint16_t, std::span<const uint8_t> body) {
            svc.logger.Info("table_sync", std::string(name) + " (" + std::to_string(body.size()) + "B)");
        });
    }
}

} // namespace nage64
