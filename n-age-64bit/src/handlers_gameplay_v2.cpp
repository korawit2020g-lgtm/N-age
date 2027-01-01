#include "nage64/handlers.hpp"

#include "nage64/buff_manager.hpp"
#include "nage64/character_store.hpp"
#include "nage64/combat_boss.hpp"
#include "nage64/drop_engine.hpp"
#include "nage64/packet_framing.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>

namespace nage64 {
namespace {

// Native n-age 64bit gameplay protocol opcodes (0xFE01..0xFE08).
// Kept strictly outside the 676 legacy opcodes so zero collision occurs until
// legacy client payloads are confirmed byte-for-byte during isolated test-zone runs.
constexpr uint16_t kOpMove        = 0xFE01u;
constexpr uint16_t kOpAttackBoss  = 0xFE02u;
constexpr uint16_t kOpCastBuff    = 0xFE03u;
constexpr uint16_t kOpUpgradeItem = 0xFE04u;
constexpr uint16_t kOpPartyAction = 0xFE05u;
constexpr uint16_t kOpTradeAction = 0xFE06u;
constexpr uint16_t kOpGuildAction = 0xFE07u;
constexpr uint16_t kOpChatAoi     = 0xFE08u;

} // namespace

void RegisterGameplayV2Handlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 0xFE01 Move: [char_id:u32][x:f32][y:f32][z:f32] -> updates SpatialWorld + AOI broadcast
    dispatcher.RegisterHandler(kOpMove, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        Vec3Pos pos{};
        if (!r.ReadU32(char_id) || !r.ReadFloat(pos.x) || !r.ReadFloat(pos.y) || !r.ReadFloat(pos.z)) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
        if (!svc.world.UpdatePosition(char_id, pos)) return;

        PacketWriter out(18);
        out.WriteU16(op);
        out.WriteU32(char_id);
        out.WriteFloat(pos.x);
        out.WriteFloat(pos.y);
        out.WriteFloat(pos.z);
        svc.world.ForEachNearbySession(pos, 0, [&](uint32_t, uint64_t sid) {
            svc.net.SendToSession(sid, out.payload());
        });
    });

    // 0xFE02 AttackBoss: [char_id:u32][boss_entity_id:u32][attacker_ap:i32][skill_mult:f32][crit_pct:u32]
    // Computes damage via CombatEngine, distributes EXP to party on kill, spawns ground drops & broadcasts 0x0C0A!
    dispatcher.RegisterHandler(kOpAttackBoss, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0, boss_id = 0, crit_pct = 0;
        int32_t attacker_ap = 0;
        float skill_mult = 1.0f;
        if (!r.ReadU32(char_id) || !r.ReadU32(boss_id) || !r.ReadI32(attacker_ap) ||
            !r.ReadFloat(skill_mult) || !r.ReadU32(crit_pct)) {
            return;
        }
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
        PlayerEntity p{};
        if (!svc.world.GetPlayerCopy(char_id, p)) return;
        BossInstance boss{};
        if (!svc.bosses.GetBossCopy(boss_id, boss) || !boss.alive) return;

        const uint32_t seed = static_cast<uint32_t>(::GetTickCount64() ^ (static_cast<uint64_t>(char_id) << 16) ^ boss_id);
        LegacyDropRng rng(seed);
        const auto dmg_res = CombatEngine::ComputeAttack(attacker_ap, boss.dp, std::clamp(skill_mult, 0.1f, 20.0f), crit_pct, rng);
        bool killed = false;
        std::vector<uint32_t> drop_ids;
        if (!svc.bosses.ApplyDamage(boss_id, dmg_res.damage, rng, killed, drop_ids)) return;

        // On kill: share EXP across party & spawn real ground drops (AreaDropWire 0x0C0A)
        uint64_t exp_each = 0;
        if (killed) {
            const auto members = svc.social.GetExpShareMembers(char_id);
            exp_each = members.empty() ? boss.exp_reward : (boss.exp_reward / members.size());
            {
                std::lock_guard<std::mutex> lock(svc.inv_mutex);
                for (uint32_t mid : members) {
                    svc.exp_balances[mid] += exp_each;
                }
            }
            for (uint32_t item_id : drop_ids) {
                ItemInstance it{};
                it.item_id = item_id;
                it.count = 1;
                const uint16_t tx = static_cast<uint16_t>(std::clamp(boss.spawn_pos.x, 0.0f, 65535.0f));
                const uint16_t tz = static_cast<uint16_t>(std::clamp(boss.spawn_pos.z, 0.0f, 65535.0f));
                const uint64_t serial = svc.drops.Spawn(it, char_id, 0, tx, tz);
                GroundDropItem gd{};
                gd.serial = serial; gd.item = it; gd.owner_id = char_id; gd.tile_x = tx; gd.tile_z = tz;
                const auto drop_wire = GroundDropManager::BuildAreaDropPacket(gd);
                svc.world.ForEachNearbySession(boss.spawn_pos, 0, [&](uint32_t, uint64_t sid) {
                    svc.net.SendToSession(sid, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&drop_wire), sizeof(drop_wire)));
                });
            }
        }

        PacketWriter out(28);
        out.WriteU16(op);
        out.WriteU32(char_id);
        out.WriteU32(boss_id);
        out.WriteU8(dmg_res.hit ? 1 : 0);
        out.WriteU8(dmg_res.critical ? 1 : 0);
        out.WriteU8(killed ? 1 : 0);
        out.WriteU64(static_cast<uint64_t>(std::max<int64_t>(0, dmg_res.damage)));
        out.WriteU32(static_cast<uint32_t>(std::min<uint64_t>(exp_each, UINT32_MAX)));
        out.WriteU8(static_cast<uint8_t>(std::min<size_t>(drop_ids.size(), 255)));
        svc.world.ForEachNearbySession(p.pos, 0, [&](uint32_t, uint64_t sid) {
            svc.net.SendToSession(sid, out.payload());
        });
    });

    // 0xFE03 CastBuff: [caster_id:u32][target_id:u32][skill_no:u8][skill_type:u8][effect:u8][level:u8][value:f32][remain_ms:i32]
    // Applies NageBuff.cpp gun-upgrade duration scaling & broadcasts exact 26B 0x2898 wire packet!
    dispatcher.RegisterHandler(kOpCastBuff, [&svc](SessionContext& ctx, uint16_t /*op*/, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t caster_id = 0, target_id = 0;
        ActiveBuff incoming{};
        if (!r.ReadU32(caster_id) || !r.ReadU32(target_id) ||
            !r.ReadU8(incoming.skill_no) || !r.ReadU8(incoming.skill_type) ||
            !r.ReadU8(incoming.effect) || !r.ReadU8(incoming.level) ||
            !r.ReadFloat(incoming.value) || !r.ReadI32(incoming.remain_ms)) {
            return;
        }
        if (!svc.SessionAuthorizedForChar(ctx.session_id, caster_id)) return;
        PlayerEntity target{};
        if (!svc.world.GetPlayerCopy(target_id, target)) return;
        incoming.caster_id = caster_id;

        std::vector<ItemInstance> caster_eq;
        {
            std::lock_guard<std::mutex> lock(svc.inv_mutex);
            auto& eq = svc.GetOrCreateEquip(caster_id);
            for (size_t i = 0; i < eq.capacity(); ++i) {
                if (const auto* it = eq.Get(i)) caster_eq.push_back(*it);
            }
            if (!svc.buffs.ApplyBuff(svc.player_buffs[target_id], incoming, caster_eq)) return;
        }
        const uint16_t tx = static_cast<uint16_t>(std::clamp(target.pos.x, 0.0f, 65535.0f));
        const uint16_t tz = static_cast<uint16_t>(std::clamp(target.pos.z, 0.0f, 65535.0f));
        const auto pkt = BuffManager::BuildBuffPacket(incoming, target_id, tx, tz);
        // Apply computed duration from stored slot
        {
            std::lock_guard<std::mutex> lock(svc.inv_mutex);
            for (const auto& s : svc.player_buffs[target_id]) {
                if (s.effect == incoming.effect && s.caster_id == caster_id) {
                    auto synced = BuffManager::BuildBuffPacket(s, target_id, tx, tz);
                    svc.world.ForEachNearbySession(target.pos, 0, [&](uint32_t, uint64_t sid) {
                        svc.net.SendToSession(sid, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&synced), sizeof(synced)));
                    });
                    return;
                }
            }
        }
        svc.world.ForEachNearbySession(target.pos, 0, [&](uint32_t, uint64_t sid) {
            svc.net.SendToSession(sid, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt)));
        });
    });

    // 0xFE04 UpgradeItem: [char_id:u32][bag_slot:u8][seed:u32] -> runs UpgradeEngine (+0..+10+ configurable cap)
    dispatcher.RegisterHandler(kOpUpgradeItem, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0, seed = 0;
        uint8_t slot = 0;
        if (!r.ReadU32(char_id) || !r.ReadU8(slot)) return;
        if (r.remaining() >= 4) r.ReadU32(seed);
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        UpgradeAttemptResult res{};
        uint64_t money_left = 0;
        {
            std::lock_guard<std::mutex> lock(svc.inv_mutex);
            auto& bag = svc.GetOrCreateBag(char_id);
            ItemInstance item{};
            if (!bag.Remove(slot, item)) return;
            LegacyDropRng rng(seed != 0 ? seed : static_cast<uint32_t>(::GetTickCount64()));
            auto& money = svc.money_balances[char_id];
            res = svc.upgrades.Attempt(item, money, rng);
            money_left = money;
            if (res.outcome != UpgradeOutcome::kBroken) {
                bag.Place(slot, item);
            }
        }

        PacketWriter out(20);
        out.WriteU16(op);
        out.WriteU32(char_id);
        out.WriteU8(slot);
        out.WriteU8(static_cast<uint8_t>(res.outcome));
        out.WriteU16(res.old_level);
        out.WriteU16(res.new_level);
        out.WriteU64(money_left);
        if (ctx.send_payload) ctx.send_payload(out.payload());
    });

    // 0xFE05 PartyAction: [char_id:u32][action:u8 (0=create,1=join,2=leave)][party_id:u32]
    dispatcher.RegisterHandler(kOpPartyAction, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0, party_id = 0;
        uint8_t action = 0;
        if (!r.ReadU32(char_id) || !r.ReadU8(action)) return;
        if (r.remaining() >= 4) r.ReadU32(party_id);
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        bool ok = false;
        if (action == 0) {
            party_id = svc.social.CreateParty(char_id);
            ok = (party_id != 0);
        } else if (action == 1) {
            ok = svc.social.JoinParty(party_id, char_id);
        } else if (action == 2) {
            ok = svc.social.LeaveParty(char_id);
        }
        PacketWriter out(8);
        out.WriteU16(op);
        out.WriteU8(action);
        out.WriteU8(ok ? 1 : 0);
        out.WriteU32(party_id);
        if (ctx.send_payload) ctx.send_payload(out.payload());
    });

    // 0xFE06 TradeAction: [char_id:u32][action:u8 (0=open,1=money,2=slot,3=ready,4=cancel)][arg1:u32][arg2:u64]
    dispatcher.RegisterHandler(kOpTradeAction, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0, arg1 = 0;
        uint8_t action = 0;
        uint64_t arg2 = 0;
        if (!r.ReadU32(char_id) || !r.ReadU8(action) || !r.ReadU32(arg1)) return;
        if (r.remaining() >= 8) r.ReadU64(arg2);
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        bool ok = false;
        uint32_t tid = arg1;
        if (action == 0) {
            tid = svc.social.OpenTrade(char_id, arg1);
            ok = (tid != 0);
        } else if (action == 1) {
            ok = svc.social.SetTradeOfferMoney(arg1, char_id, arg2);
        } else if (action == 2) {
            ok = svc.social.AddTradeOfferSlot(arg1, char_id, static_cast<size_t>(arg2));
        } else if (action == 3) {
            bool both_ready = false;
            ok = svc.social.SetTradeReady(arg1, char_id, arg2 != 0, both_ready);
            if (ok && both_ready) {
                uint32_t ca = 0, cb = 0;
                if (svc.social.GetTradeParticipants(arg1, ca, cb)) {
                    std::string err;
                    std::lock_guard<std::mutex> lock(svc.inv_mutex);
                    ok = svc.social.CommitTradeAtomic(
                        arg1,
                        svc.GetOrCreateBag(ca), svc.money_balances[ca],
                        svc.GetOrCreateBag(cb), svc.money_balances[cb],
                        err);
                }
            }
        } else if (action == 4) {
            ok = svc.social.CancelTrade(arg1);
        }

        PacketWriter out(8);
        out.WriteU16(op);
        out.WriteU8(action);
        out.WriteU8(ok ? 1 : 0);
        out.WriteU32(tid);
        if (ctx.send_payload) ctx.send_payload(out.payload());
    });

    // 0xFE07 GuildAction: [char_id:u32][action:u8 (0=create,1=join,2=leave)][guild_id:u32][name:16B]
    dispatcher.RegisterHandler(kOpGuildAction, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0, guild_id = 0;
        uint8_t action = 0;
        if (!r.ReadU32(char_id) || !r.ReadU8(action)) return;
        if (r.remaining() >= 4) r.ReadU32(guild_id);
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;

        bool ok = false;
        if (action == 0) {
            uint8_t nbuf[17]{};
            const size_t nlen = std::min<size_t>(16, r.remaining());
            if (nlen > 0) r.ReadBytes(std::span<uint8_t>(nbuf, nlen));
            std::string gname(reinterpret_cast<const char*>(nbuf), nlen);
            while (!gname.empty() && gname.back() == '\0') gname.pop_back();
            guild_id = svc.social.CreateGuild(char_id, gname);
            ok = (guild_id != 0);
        } else if (action == 1) {
            ok = svc.social.JoinGuild(guild_id, char_id);
        } else if (action == 2) {
            ok = svc.social.LeaveGuild(char_id);
        }
        PacketWriter out(8);
        out.WriteU16(op);
        out.WriteU8(action);
        out.WriteU8(ok ? 1 : 0);
        out.WriteU32(guild_id);
        if (ctx.send_payload) ctx.send_payload(out.payload());
    });

    // 0xFE08 ChatAOI: [char_id:u32][msg_len:u8][utf8 msg...] -> broadcasts to 3x3 AOI neighbors
    dispatcher.RegisterHandler(kOpChatAoi, [&svc](SessionContext& ctx, uint16_t op, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t char_id = 0;
        uint8_t msg_len = 0;
        if (!r.ReadU32(char_id) || !r.ReadU8(msg_len) || msg_len == 0 || r.remaining() < msg_len) return;
        if (!svc.SessionAuthorizedForChar(ctx.session_id, char_id)) return;
        PlayerEntity p{};
        if (!svc.world.GetPlayerCopy(char_id, p)) return;

        std::vector<uint8_t> msg(msg_len);
        r.ReadBytes(msg);
        PacketWriter out(7 + msg.size());
        out.WriteU16(op);
        out.WriteU32(char_id);
        out.WriteU8(msg_len);
        out.WriteBytes(msg);
        svc.world.ForEachNearbySession(p.pos, 0, [&](uint32_t, uint64_t sid) {
            svc.net.SendToSession(sid, out.payload());
        });
    });
}

} // namespace nage64
