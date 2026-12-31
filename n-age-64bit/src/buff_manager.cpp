#include "nage64/buff_manager.hpp"

#include <algorithm>
#include <cstring>

namespace nage64 {

int32_t GunUpgradeLevelForItemId(uint32_t id) noexcept {
    if (id == 13439) return 100; // web gun SH-Aegis Cannon
    if ((id >= 22501 && id <= 22521) || id == 55593) return 0;
    if (id >= 12881 && id <= 12884) return static_cast<int32_t>(7 + (id - 12881));
    if (id == 13453 || id == 13454 || (id >= 13482 && id <= 13490)) return 7;
    if (id >= 12861 && id <= 12890) return static_cast<int32_t>(1 + (id - 12861) / 10);
    if (id >= 12951 && id <= 13400) return static_cast<int32_t>(1 + ((id - 12951) / 10) % 3);
    if (id >= 13411 && id <= 13420) return 2;
    if (id >= 13421 && id <= 13430) return 3;
    if (id >= 13448 && id <= 13450) return 2;
    if (id >= 13451 && id <= 13459) return 3;
    if (id >= 13491 && id <= 13550) return static_cast<int32_t>(1 + ((id - 13491) / 10) % 3);
    if (id >= 13821 && id <= 14210) return static_cast<int32_t>(4 + ((id - 13821) / 10) % 3);
    return -1;
}

int32_t GunBuffDurationSeconds(uint32_t item_id, const BuffDurationConfig& cfg) noexcept {
    const int32_t plus = GunUpgradeLevelForItemId(item_id);
    if (plus < 0) return 0;
    if (plus == 100) return cfg.web_gun_sec;
    return cfg.plus_sec[static_cast<size_t>(std::min<int32_t>(plus, 10))];
}

bool IsHelpfulGunEffect(uint16_t effect_no) noexcept {
    return effect_no == 26 || effect_no == 27 || (effect_no >= 30 && effect_no <= 35);
}

bool BuffManager::ApplyBuff(
    std::array<ActiveBuff, kMaxBuffSlots>& slots,
    const ActiveBuff& incoming,
    const std::vector<ItemInstance>& caster_equipment
) const noexcept {
    ActiveBuff b = incoming;
    if (b.remain_ms <= 0) return false;

    if (b.skill_type == 7 && IsHelpfulGunEffect(b.effect)) {
        int32_t best_sec = 0;
        for (const auto& eq : caster_equipment) {
            best_sec = std::max(best_sec, GunBuffDurationSeconds(eq.item_id, cfg_));
        }
        if (best_sec > 0) {
            b.remain_ms = best_sec * 1000;
            b.last_sync_ms = b.remain_ms;
        }
    }

    // Refresh existing slot with matching effect, otherwise fill first empty slot.
    size_t target_idx = kMaxBuffSlots;
    for (size_t i = 0; i < kMaxBuffSlots; ++i) {
        if (slots[i].remain_ms > 0 && slots[i].effect == b.effect) {
            target_idx = i;
            break;
        }
        if (slots[i].remain_ms <= 0 && target_idx == kMaxBuffSlots) {
            target_idx = i;
        }
    }
    if (target_idx == kMaxBuffSlots) {
        return false;
    }
    slots[target_idx] = b;
    return true;
}

std::vector<uint8_t> BuffManager::Tick(std::array<ActiveBuff, kMaxBuffSlots>& slots, int32_t delta_ms) const {
    std::vector<uint8_t> expired;
    if (delta_ms <= 0) return expired;
    for (auto& s : slots) {
        if (s.remain_ms <= 0) continue;
        s.remain_ms -= delta_ms;
        if (s.remain_ms <= 0) {
            expired.push_back(s.effect);
            s = ActiveBuff{};
        }
    }
    return expired;
}

wire::BuffPacketWire BuffManager::BuildBuffPacket(
    const ActiveBuff& buff,
    uint32_t target_id,
    uint16_t tile_x,
    uint16_t tile_z
) noexcept {
    wire::BuffPacketWire pkt{};
    pkt.op          = wire::opcode::kBuffSync;
    pkt.caster_id   = buff.caster_id;
    pkt.target_id   = target_id;
    pkt.effect      = buff.effect;
    pkt.skill_type  = buff.skill_type;
    pkt.skill_no    = buff.skill_no;
    pkt.value       = buff.value;
    pkt.duration_ms = buff.remain_ms;
    pkt.x           = tile_x;
    pkt.z           = tile_z;
    pkt.level       = buff.level;
    return pkt;
}

std::vector<uint8_t> BuffManager::SerializeSnapshot(const std::array<ActiveBuff, kMaxBuffSlots>& slots) {
    std::vector<uint8_t> blob(kMaxBuffSlots * sizeof(wire::BuffSlotWire), 0);
    for (size_t i = 0; i < kMaxBuffSlots; ++i) {
        wire::BuffSlotWire w{};
        w.caster_id    = slots[i].caster_id;
        w.skill_no     = slots[i].skill_no;
        w.effect       = slots[i].effect;
        w.level        = slots[i].level;
        w.skill_type   = slots[i].skill_type;
        w.pad          = 0;
        w.value        = slots[i].value;
        w.remain_ms    = slots[i].remain_ms;
        w.last_sync_ms = slots[i].last_sync_ms;
        std::memcpy(blob.data() + i * sizeof(wire::BuffSlotWire), &w, sizeof(w));
    }
    return blob;
}

bool BuffManager::DeserializeSnapshot(const std::vector<uint8_t>& blob, std::array<ActiveBuff, kMaxBuffSlots>& out_slots) {
    if (blob.size() != kMaxBuffSlots * sizeof(wire::BuffSlotWire)) {
        return false;
    }
    for (size_t i = 0; i < kMaxBuffSlots; ++i) {
        wire::BuffSlotWire w{};
        std::memcpy(&w, blob.data() + i * sizeof(wire::BuffSlotWire), sizeof(w));
        out_slots[i].caster_id    = w.caster_id;
        out_slots[i].skill_no     = w.skill_no;
        out_slots[i].effect       = w.effect;
        out_slots[i].level        = w.level;
        out_slots[i].skill_type   = w.skill_type;
        out_slots[i].value        = w.value;
        out_slots[i].remain_ms    = w.remain_ms;
        out_slots[i].last_sync_ms = w.last_sync_ms;
    }
    return true;
}

} // namespace nage64
