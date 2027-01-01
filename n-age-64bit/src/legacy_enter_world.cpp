#include "nage64/legacy_enter_world.hpp"

#include "nage64/legacy_char_codec.hpp"
#include "nage64/packet_framing.hpp"

#include <algorithm>
#include <cstring>

namespace nage64 {
namespace {

std::string ToLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

} // namespace

bool IsSafeNageTestConnStr(std::string_view conn_str) noexcept {
    if (conn_str.empty()) return false;
    const std::string lo = ToLowerAscii(conn_str);
    return lo.find("database=nage_test") != std::string::npos ||
           lo.find("initial catalog=nage_test") != std::string::npos;
}

CharSummary45 BuildCharSummary45(const CharacterRecord& rec, uint8_t slot_1based) noexcept {
    CharSummary45 entry{};
    entry.char_id = rec.char_id;
    entry.map_number = rec.cmap;
    entry.raw[0] = kLegacyMapBorbon; // base map; every character has 1
    entry.raw[1] = rec.char_no;
    entry.raw[6] = slot_1based; // 1-based slot (1..5), verified at N-Age-Play.exe VA 0x00552139
    const uint16_t lv = rec.level;
    std::memcpy(entry.raw.data() + 0x19, &lv, 2);
    entry.raw[0x1B] = 0; // eclv (economic level, shown as เลเวลการค้า in client)
    const size_t nlen = std::min<size_t>(rec.char_name.size(), 16u);
    entry.raw[0x1C] = static_cast<uint8_t>(nlen);
    if (nlen > 0u) std::memcpy(entry.raw.data() + 0x1D, rec.char_name.data(), nlen);
    return entry;
}

CharSummary45 BuildCharSummary45Synthetic(
    uint32_t char_id,
    std::string_view name,
    uint8_t map_id,
    uint16_t level,
    uint8_t slot_1based
) noexcept {
    CharSummary45 entry{};
    entry.char_id = char_id;
    entry.map_number = map_id;
    entry.raw[0] = 0;
    entry.raw[1] = 0;
    entry.raw[6] = slot_1based;
    std::memcpy(entry.raw.data() + 0x19, &level, 2);
    entry.raw[0x1B] = 0; // eclv = 0
    const size_t nlen = std::min<size_t>(name.size(), 16u);
    entry.raw[0x1C] = static_cast<uint8_t>(nlen);
    if (nlen > 0u) std::memcpy(entry.raw.data() + 0x1D, name.data(), nlen);
    return entry;
}

std::vector<uint8_t> EncodeSelCharMap271A(uint8_t map_number) {
    if (map_number == 0 || map_number > kLegacyMapCount) return {};
    PacketWriter w(3);
    w.WriteU16(kOpLegacySelCharMap);
    w.WriteU8(map_number);
    const auto p = w.payload();
    return std::vector<uint8_t>(p.begin(), p.end());
}

EnterWorldSnapshot BuildEnterWorldSnapshot(const CharacterRecord& rec, bool from_database) {
    EnterWorldSnapshot snap{};
    snap.from_database = from_database;
    snap.char_id = rec.char_id;
    snap.char_name = rec.char_name;
    snap.char_no = rec.char_no;
    snap.level = rec.level;
    snap.map_id = rec.cmap;
    snap.x = static_cast<float>(rec.x) / 20.0f;
    snap.y = static_cast<float>(rec.y);
    snap.z = static_cast<float>(rec.z) / 20.0f;
    snap.hp = rec.hp;
    snap.sp = rec.sp;
    snap.stm = rec.stm;
    snap.exp = rec.exp;
    snap.money = rec.money;
    snap.bank_money = rec.bank_money;
    snap.stat_str = rec.str;
    snap.stat_dex = rec.dex;
    snap.stat_esp = rec.esp;
    snap.stat_spt = rec.spt;
    snap.stat_int = rec.intel;

    if (rec.has_blobs) {
        snap.hand_count = static_cast<uint8_t>(std::min<size_t>(
            DecodeLegacyItemArray(rec.blobs.hitem, kLegacyHandSlots).size(), 255u));
        snap.equip_count = static_cast<uint8_t>(std::min<size_t>(
            DecodeLegacyItemArray(rec.blobs.eitem, kLegacyEquipSlots).size(), 255u));
        static_assert(sizeof(rec.blobs.eitem) >= sizeof(snap.equipment));
        std::memcpy(snap.equipment.data(), rec.blobs.eitem.data(), snap.equipment.size());
        snap.bag_count = static_cast<uint8_t>(std::min<size_t>(
            DecodeLegacyItemArray(rec.blobs.iitem, kLegacyInventorySlots).size(), 255u));
        snap.warehouse_count = static_cast<uint8_t>(std::min<size_t>(
            DecodeLegacyItemArray(rec.blobs.titem, kLegacyWarehouseSlots).size(), 255u));

        std::array<ActiveBuff, kMaxBuffSlots> buffs{};
        DecodeLegacyBuffs(rec.blobs, buffs);
        for (size_t i = 0; i < kMaxBuffSlots; ++i) {
            snap.buffs[i].skill_no   = buffs[i].skill_no;
            snap.buffs[i].skill_type = buffs[i].skill_type;
            snap.buffs[i].effect     = buffs[i].effect;
            snap.buffs[i].value      = buffs[i].value;
            snap.buffs[i].remain_ms  = buffs[i].remain_ms;
        }
    }
    return snap;
}

EnterWorldSnapshot BuildSyntheticEnterWorldSnapshot(uint32_t char_id) {
    EnterWorldSnapshot snap{};
    snap.from_database = false;
    snap.char_id = char_id;
    snap.char_name = char_id == 400017 ? "Test64Hero2" : "Test64Hero";
    snap.char_no = 0; // Valid male model in client
    snap.level = 300;
    snap.map_id = kLegacyMapBorbon; // must match the 0x271A the login server sends
    snap.x = 278.0f; // Borbon BASE_LOGIN_POS in the legacy mapinfo.txt
    snap.y = 0.0f;
    snap.z = 500.0f;
    snap.hp = 5000;
    snap.sp = 2000;
    snap.stm = 1000;
    snap.stat_str = 100;
    snap.stat_dex = 100;
    snap.stat_int = 100;
    snap.stat_esp = 100;
    snap.stat_spt = 100;

    ItemInstance stick{}; // wooden stick: needs STR 23 / DEX 21 and no skill
    stick.item_id = 21001;
    stick.serial = char_id;
    stick.durability = stick.max_durability = 7770;
    EncodeLegacyItemSlot(stick, std::span(snap.equipment).subspan(kLegacyWeaponSlot * kLegacyItemSlotBytes, kLegacyItemSlotBytes));
    snap.equip_count = 1;
    snap.money = 1'000'000;
    return snap;
}

uint16_t EquippedWeaponId(const EnterWorldSnapshot& snap) noexcept {
    const auto* p = snap.equipment.data() + kLegacyWeaponSlot * kLegacyItemSlotBytes;
    return static_cast<uint16_t>(p[0] | (static_cast<unsigned>(p[1]) << 8u));
}

uint16_t EquippedWeaponDurability(const EnterWorldSnapshot& snap) noexcept {
    const auto* p = snap.equipment.data() + kLegacyWeaponSlot * kLegacyItemSlotBytes;
    return static_cast<uint16_t>(p[8] | (static_cast<unsigned>(p[9]) << 8u));
}

std::vector<uint8_t> EncodeMapRegister0BD1(const EnterWorldSnapshot& snap) {
    PacketWriter w(20);
    w.WriteU16(kOpMapRegister0BD1);
    w.WriteU32(snap.char_id);
    w.WriteU16(snap.level);
    w.WriteFloat(snap.x);
    w.WriteFloat(snap.y);
    w.WriteFloat(snap.z);
    const auto p = w.payload();
    return std::vector<uint8_t>(p.begin(), p.end());
}

std::vector<uint8_t> EncodeEnterWorldSnapshotPacket(const EnterWorldSnapshot& snap) {
    PacketWriter w(200);
    w.WriteU16(kOpEnterWorldSnapV1);
    w.WriteU32(kEnterWorldMagic);
    w.WriteU8(snap.from_database ? 1u : 0u);
    w.WriteU32(snap.char_id);
    w.WriteFixedString(snap.char_name, 16);
    w.WriteU8(snap.char_no);
    w.WriteU16(snap.level);
    w.WriteU8(snap.map_id);
    w.WriteFloat(snap.x);
    w.WriteFloat(snap.y);
    w.WriteFloat(snap.z);
    w.WriteI32(snap.hp);
    w.WriteI32(snap.sp);
    w.WriteI32(snap.stm);
    w.WriteU64(snap.exp);
    w.WriteU64(snap.money);
    w.WriteU64(snap.bank_money);
    w.WriteI32(snap.stat_str);
    w.WriteI32(snap.stat_dex);
    w.WriteI32(snap.stat_esp);
    w.WriteI32(snap.stat_spt);
    w.WriteI32(snap.stat_int);
    w.WriteU8(snap.hand_count);
    w.WriteU8(snap.equip_count);
    w.WriteU8(snap.bag_count);
    w.WriteU8(snap.warehouse_count);
    for (const auto& b : snap.buffs) {
        w.WriteU8(b.skill_no);
        w.WriteU8(b.skill_type);
        w.WriteU8(b.effect);
        w.WriteFloat(b.value);
        w.WriteI32(b.remain_ms);
    }
    const auto p = w.payload();
    return std::vector<uint8_t>(p.begin(), p.end());
}

bool DecodeEnterWorldSnapshotPacket(std::span<const uint8_t> payload, EnterWorldSnapshot& out) {
    PacketReader r(payload);
    uint16_t op = 0;
    uint32_t magic = 0;
    uint8_t from_db = 0;
    if (!r.ReadU16(op) || op != kOpEnterWorldSnapV1 ||
        !r.ReadU32(magic) || magic != kEnterWorldMagic ||
        !r.ReadU8(from_db) ||
        !r.ReadU32(out.char_id)) {
        return false;
    }
    out.from_database = (from_db != 0);
    std::array<uint8_t, 16> name_buf{};
    if (!r.ReadBytes(name_buf)) return false;
    out.char_name.assign(reinterpret_cast<const char*>(name_buf.data()), name_buf.size());
    while (!out.char_name.empty() && out.char_name.back() == '\0') out.char_name.pop_back();

    if (!r.ReadU8(out.char_no) || !r.ReadU16(out.level) || !r.ReadU8(out.map_id) ||
        !r.ReadFloat(out.x) || !r.ReadFloat(out.y) || !r.ReadFloat(out.z) ||
        !r.ReadI32(out.hp) || !r.ReadI32(out.sp) || !r.ReadI32(out.stm) ||
        !r.ReadU64(out.exp) || !r.ReadU64(out.money) || !r.ReadU64(out.bank_money) ||
        !r.ReadI32(out.stat_str) || !r.ReadI32(out.stat_dex) || !r.ReadI32(out.stat_esp) ||
        !r.ReadI32(out.stat_spt) || !r.ReadI32(out.stat_int) ||
        !r.ReadU8(out.hand_count) || !r.ReadU8(out.equip_count) ||
        !r.ReadU8(out.bag_count) || !r.ReadU8(out.warehouse_count)) {
        return false;
    }
    for (auto& b : out.buffs) {
        if (!r.ReadU8(b.skill_no) || !r.ReadU8(b.skill_type) || !r.ReadU8(b.effect) ||
            !r.ReadFloat(b.value) || !r.ReadI32(b.remain_ms)) {
            return false;
        }
    }
    return true;
}

std::vector<uint8_t> EncodeLegacyEnterWorld0C32(const EnterWorldSnapshot& snap) {
    // N-Age 9.0 S2C 0x0C32 (0x0AC8 = 2760B) packet verified from:
    // - map_server.exe functions-0012.c:10471..10566
    // - N-Age-Play.exe VA 0x00574408..0x0057464C (sets g_GameState = 0x101D!)
    std::vector<uint8_t> buf(kLegacyEnterWorldSize, 0u);
    auto put_u8  = [&](size_t off, uint8_t v)  { buf[off] = v; };
    auto put_u16 = [&](size_t off, uint16_t v) { std::memcpy(buf.data() + off, &v, 2); };
    auto put_u32 = [&](size_t off, uint32_t v) { std::memcpy(buf.data() + off, &v, 4); };

    // Client multiplies x and z by 0.05 (VA 0x0057445B / 0x006C71B8), so scale x*20, z*20!
    const uint16_t sx = static_cast<uint16_t>(std::clamp<int>(static_cast<int>(snap.x * 20.0f), 0, 65535));
    const uint16_t sz = static_cast<uint16_t>(std::clamp<int>(static_cast<int>(snap.z * 20.0f), 0, 65535));
    const uint32_t money32 = static_cast<uint32_t>(std::min<uint64_t>(snap.money, 0xFFFFFFFFULL));

    put_u16(0x00, kOpLegacyEnterWorld);
    put_u32(0x02, snap.char_id);
    put_u8(0x06,  static_cast<uint8_t>(snap.direction & 0x1Fu)); // facing, not a map (VA 0x0057442D)
    put_u16(0x07, sx);
    put_u16(0x09, sz);
    put_u16(0x0B, static_cast<uint16_t>(static_cast<int16_t>(snap.y)));
    put_u8(0x0D,  snap.map_id);
    put_u8(0x0E,  snap.base_map);
    put_u8(0x0F,  snap.char_no);     // char_no
    std::memcpy(buf.data() + 0x10, snap.appearance.data(), snap.appearance.size());
    put_u32(0x16, money32);
    put_u16(0x1A, snap.level);
    std::memcpy(buf.data() + 0x1C, &snap.exp, 8);
    put_u8(0x84, std::max<uint8_t>(snap.ec_level, 1)); // 0 makes the client divide by zero when its trade EXP bar is hovered
    put_u16(0x24, static_cast<uint16_t>(std::clamp(snap.stat_str, 0, 65535)));
    put_u16(0x26, static_cast<uint16_t>(std::clamp(snap.stat_dex, 0, 65535)));
    put_u16(0x28, static_cast<uint16_t>(std::clamp(snap.stat_int, 0, 65535)));
    put_u16(0x2A, static_cast<uint16_t>(std::clamp(snap.stat_esp, 0, 65535)));
    put_u16(0x2C, static_cast<uint16_t>(std::clamp(snap.stat_spt, 0, 65535)));
    put_u32(0x2E, static_cast<uint32_t>(std::max(snap.hp, 1)));
    put_u16(0x32, static_cast<uint16_t>(std::clamp(snap.sp, 0, 65535)));
    put_u16(0x34, static_cast<uint16_t>(std::clamp(snap.stm, 0, 65535)));
    const size_t nlen = std::min<size_t>(snap.char_name.size(), 16u);
    put_u8(0x6F, static_cast<uint8_t>(nlen));
    if (nlen > 0u) std::memcpy(buf.data() + 0x70, snap.char_name.data(), nlen);
    std::memcpy(buf.data() + 0xBB, snap.equipment.data(), snap.equipment.size()); // 9 slots of 60B
    std::memcpy(buf.data() + 0x2E7, snap.bag.data(), snap.bag.size());             // 18 slots of 60B

    // The rest follows system_server.exe VA 0x0045EA50 and map_server.exe FUN_00457b00.
    const auto put = [&](size_t off, const auto& bytes) { std::memcpy(buf.data() + off, bytes.data(), bytes.size()); };
    put_u8(0x14, snap.pk);
    for (size_t i = 0; i < 8; ++i) put_u8(0x36 + i, static_cast<uint8_t>(std::clamp(snap.skill_exp[i] / 1'000'000, 0, 255)));
    put_u16(0x3E, snap.lv_points);
    put_u16(0x40, snap.struct_id);
    put_u8(0x42, snap.layer);
    put_u8(0x80, snap.free_level);
    put_u8(0x83, snap.license);
    put_u32(0x85, snap.ec_exp);
    put_u32(0x89, snap.trade_str);
    put_u8(0x8D, snap.omap);
    put_u8(0x8E, snap.otype);
    put_u8(0x8F, snap.base_skill);
    put_u16(0x90, snap.sk_points);
    put(0x92, snap.passive_skills);
    put(0xAF, snap.skill_keys);
    put_u8(0xBA, snap.hero);
    put(0x2D7, snap.quick_items);
    put(0x71F, snap.storage);
    put(0x9EF, snap.hand);
    for (size_t i = 0; i < 3; ++i) put_u8(0xA2B + i, snap.flags[i]);
    put(0xA2E, snap.restricted);
    put(0xA38, snap.item_effect);
    put_u8(0xA98, snap.flags[3]);
    put_u8(0xA99, snap.flags[4]);
    put_u8(0xAAF, snap.mission_gage);
    return buf;
}

} // namespace nage64
