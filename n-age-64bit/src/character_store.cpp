#include "nage64/character_store.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>

namespace nage64 {
namespace {

constexpr size_t kMaxSnapshotItemsPerContainer = 1024;
constexpr size_t kMaxSnapshotTotalBytes = 4u * 1024u * 1024u;

void AppendU8(std::vector<uint8_t>& out, uint8_t v) { out.push_back(v); }

void AppendU16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void AppendU32(std::vector<uint8_t>& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}

void AppendI32(std::vector<uint8_t>& out, int32_t v) {
    uint32_t u = 0;
    std::memcpy(&u, &v, sizeof(u));
    AppendU32(out, u);
}

void AppendU64(std::vector<uint8_t>& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}

void AppendF32(std::vector<uint8_t>& out, float v) {
    uint32_t u = 0;
    std::memcpy(&u, &v, sizeof(u));
    AppendU32(out, u);
}

struct Reader {
    std::span<const uint8_t> buf;
    size_t off = 0;

    bool ReadU8(uint8_t& v) {
        if (off + 1 > buf.size()) return false;
        v = buf[off++];
        return true;
    }
    bool ReadU16(uint16_t& v) {
        if (off + 2 > buf.size()) return false;
        v = static_cast<uint16_t>(buf[off]) | (static_cast<uint16_t>(buf[off + 1]) << 8);
        off += 2;
        return true;
    }
    bool ReadU32(uint32_t& v) {
        if (off + 4 > buf.size()) return false;
        v = 0;
        for (int i = 0; i < 4; ++i) v |= (static_cast<uint32_t>(buf[off + i]) << (i * 8));
        off += 4;
        return true;
    }
    bool ReadI32(int32_t& v) {
        uint32_t u = 0;
        if (!ReadU32(u)) return false;
        std::memcpy(&v, &u, sizeof(v));
        return true;
    }
    bool ReadU64(uint64_t& v) {
        if (off + 8 > buf.size()) return false;
        v = 0;
        for (int i = 0; i < 8; ++i) v |= (static_cast<uint64_t>(buf[off + i]) << (i * 8));
        off += 8;
        return true;
    }
    bool ReadF32(float& v) {
        uint32_t u = 0;
        if (!ReadU32(u)) return false;
        std::memcpy(&v, &u, sizeof(v));
        return true;
    }
};

void WriteItems(std::vector<uint8_t>& out, const std::vector<ItemInstance>& items) {
    const uint32_t count = static_cast<uint32_t>(std::min<size_t>(items.size(), kMaxSnapshotItemsPerContainer));
    AppendU32(out, count);
    for (uint32_t i = 0; i < count; ++i) {
        const auto& it = items[i];
        AppendU64(out, it.serial);
        AppendU32(out, it.item_id);
        AppendU32(out, it.count);
        AppendU16(out, it.upgrade_level);
        AppendU16(out, 0); // reserved alignment/future flags
        AppendU32(out, it.durability);
        AppendU32(out, it.max_durability);
        AppendU32(out, it.options);
    }
}

bool ReadItems(Reader& r, std::vector<ItemInstance>& out, std::string& out_error) {
    uint32_t count = 0;
    if (!r.ReadU32(count)) {
        out_error = "Truncated item count";
        return false;
    }
    if (count > kMaxSnapshotItemsPerContainer) {
        out_error = "Item container exceeds maximum allowed snapshot entries";
        return false;
    }
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        ItemInstance it{};
        uint16_t reserved = 0;
        if (!r.ReadU64(it.serial) || !r.ReadU32(it.item_id) || !r.ReadU32(it.count) ||
            !r.ReadU16(it.upgrade_level) || !r.ReadU16(reserved) ||
            !r.ReadU32(it.durability) || !r.ReadU32(it.max_durability) || !r.ReadU32(it.options)) {
            out_error = "Truncated item record";
            return false;
        }
        out.push_back(it);
    }
    return true;
}

} // namespace

int32_t ClampLegacyMoney(uint64_t value) noexcept {
    constexpr uint64_t kMax = static_cast<uint64_t>(std::numeric_limits<int32_t>::max());
    return static_cast<int32_t>(std::min<uint64_t>(value, kMax));
}

int16_t ClampLegacyCoord(float value) noexcept {
    if (!std::isfinite(value)) return 0;
    const float clamped = std::clamp(value, -32768.0f, 32767.0f);
    return static_cast<int16_t>(clamped);
}

uint32_t ComputeCrc32(std::span<const uint8_t> data) noexcept {
    uint32_t crc = 0xFFFFFFFFu;
    for (uint8_t b : data) {
        crc ^= b;
        for (int i = 0; i < 8; ++i) {
            const uint32_t mask = static_cast<uint32_t>(-static_cast<int32_t>(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

void ApplyRecordToPlayer(const CharacterRecord& rec, PlayerEntity& out_player) {
    out_player.char_id = rec.char_id;
    out_player.name = rec.char_name;
    out_player.char_class = rec.char_no;
    out_player.level = rec.level;
    out_player.exp = rec.exp;
    out_player.money = rec.money;
    out_player.hp = rec.hp;
    out_player.max_hp = std::max(out_player.max_hp, rec.hp);
    out_player.sp = rec.sp;
    out_player.max_sp = std::max(out_player.max_sp, rec.sp);
    out_player.map_id = rec.cmap;
    out_player.pos = {static_cast<float>(rec.x), static_cast<float>(rec.y), static_cast<float>(rec.z)};
}

void UpdateRecordFromPlayer(const PlayerEntity& player, CharacterRecord& out_rec) {
    out_rec.char_id = player.char_id;
    if (!player.name.empty()) out_rec.char_name = player.name;
    out_rec.char_no = player.char_class;
    out_rec.level = player.level;
    out_rec.exp = player.exp;
    out_rec.money = player.money;
    out_rec.hp = player.hp;
    out_rec.sp = player.sp;
    out_rec.cmap = static_cast<uint8_t>(std::min<uint32_t>(player.map_id, 255u));
    out_rec.x = ClampLegacyCoord(player.pos.x);
    out_rec.y = ClampLegacyCoord(player.pos.y);
    out_rec.z = ClampLegacyCoord(player.pos.z);
}

std::vector<uint8_t> SerializeCharSnapshot(const CharSnapshotV1& snap) {
    std::vector<uint8_t> payload;
    payload.reserve(256 + (snap.bag.size() + snap.equip.size() + snap.storage.size() + snap.qinv.size()) * 32);

    AppendU32(payload, snap.char_id);
    AppendU64(payload, snap.timestamp_ms);
    AppendU16(payload, snap.level);
    AppendU8(payload, snap.char_class);
    AppendU8(payload, static_cast<uint8_t>(kMaxBuffSlots));
    AppendU64(payload, snap.exp);
    AppendU64(payload, snap.money);
    AppendU64(payload, snap.bank_money);
    AppendI32(payload, snap.hp);
    AppendI32(payload, snap.max_hp);
    AppendI32(payload, snap.sp);
    AppendI32(payload, snap.max_sp);
    AppendU32(payload, snap.map_id);
    AppendF32(payload, snap.pos.x);
    AppendF32(payload, snap.pos.y);
    AppendF32(payload, snap.pos.z);

    for (size_t i = 0; i < kMaxBuffSlots; ++i) {
        const auto& b = snap.buffs[i];
        AppendU32(payload, b.caster_id);
        AppendU8(payload, b.skill_no);
        AppendU8(payload, b.skill_type);
        AppendU8(payload, b.effect);
        AppendU8(payload, b.level);
        AppendF32(payload, b.value);
        AppendI32(payload, b.remain_ms);
        AppendI32(payload, b.last_sync_ms);
    }

    WriteItems(payload, snap.bag);
    WriteItems(payload, snap.equip);
    WriteItems(payload, snap.storage);
    WriteItems(payload, snap.qinv);

    std::vector<uint8_t> framed;
    framed.reserve(12 + payload.size() + 4);
    AppendU32(framed, kCharSnapshotMagic);
    AppendU16(framed, kCharSnapshotVersion);
    AppendU16(framed, 0); // flags
    AppendU32(framed, static_cast<uint32_t>(payload.size()));
    framed.insert(framed.end(), payload.begin(), payload.end());
    const uint32_t crc = ComputeCrc32(framed);
    AppendU32(framed, crc);
    return framed;
}

bool DeserializeCharSnapshot(std::span<const uint8_t> bytes, CharSnapshotV1& out_snap, std::string& out_error) {
    if (bytes.size() < 16 || bytes.size() > kMaxSnapshotTotalBytes) {
        out_error = "Invalid snapshot size";
        return false;
    }
    Reader hr{bytes, 0};
    uint32_t magic = 0, payload_len = 0;
    uint16_t version = 0, flags = 0;
    if (!hr.ReadU32(magic) || !hr.ReadU16(version) || !hr.ReadU16(flags) || !hr.ReadU32(payload_len)) {
        out_error = "Truncated snapshot header";
        return false;
    }
    if (magic != kCharSnapshotMagic) {
        out_error = "Bad snapshot magic";
        return false;
    }
    if (version != kCharSnapshotVersion) {
        out_error = "Unsupported snapshot version: " + std::to_string(version);
        return false;
    }
    if (12u + static_cast<size_t>(payload_len) + 4u != bytes.size()) {
        out_error = "Snapshot payload length mismatch";
        return false;
    }
    const uint32_t expected_crc = ComputeCrc32(bytes.subspan(0, 12u + payload_len));
    Reader cr{bytes, 12u + payload_len};
    uint32_t stored_crc = 0;
    cr.ReadU32(stored_crc);
    if (stored_crc != expected_crc) {
        out_error = "Snapshot CRC32 mismatch";
        return false;
    }

    Reader r{bytes.subspan(12, payload_len), 0};
    CharSnapshotV1 snap{};
    uint8_t buff_slots = 0;
    if (!r.ReadU32(snap.char_id) || !r.ReadU64(snap.timestamp_ms) ||
        !r.ReadU16(snap.level) || !r.ReadU8(snap.char_class) || !r.ReadU8(buff_slots) ||
        !r.ReadU64(snap.exp) || !r.ReadU64(snap.money) || !r.ReadU64(snap.bank_money) ||
        !r.ReadI32(snap.hp) || !r.ReadI32(snap.max_hp) ||
        !r.ReadI32(snap.sp) || !r.ReadI32(snap.max_sp) ||
        !r.ReadU32(snap.map_id) || !r.ReadF32(snap.pos.x) || !r.ReadF32(snap.pos.y) || !r.ReadF32(snap.pos.z)) {
        out_error = "Truncated snapshot body";
        return false;
    }
    if (buff_slots > 64) {
        out_error = "Invalid buff slot count";
        return false;
    }
    for (uint8_t i = 0; i < buff_slots; ++i) {
        ActiveBuff b{};
        if (!r.ReadU32(b.caster_id) || !r.ReadU8(b.skill_no) || !r.ReadU8(b.skill_type) ||
            !r.ReadU8(b.effect) || !r.ReadU8(b.level) ||
            !r.ReadF32(b.value) || !r.ReadI32(b.remain_ms) || !r.ReadI32(b.last_sync_ms)) {
            out_error = "Truncated buff entry";
            return false;
        }
        if (i < kMaxBuffSlots) snap.buffs[i] = b;
    }

    if (!ReadItems(r, snap.bag, out_error) ||
        !ReadItems(r, snap.equip, out_error) ||
        !ReadItems(r, snap.storage, out_error) ||
        !ReadItems(r, snap.qinv, out_error)) {
        return false;
    }
    if (r.off != r.buf.size()) {
        out_error = "Unexpected trailing bytes in snapshot";
        return false;
    }
    out_snap = std::move(snap);
    return true;
}

bool SaveCharSnapshotFile(const std::string& path, const CharSnapshotV1& snap, std::string& out_error) {
    const auto bytes = SerializeCharSnapshot(snap);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        out_error = "Failed to open snapshot file for write: " + path;
        return false;
    }
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out.good()) {
        out_error = "Failed to write snapshot file: " + path;
        return false;
    }
    return true;
}

bool LoadCharSnapshotFile(const std::string& path, CharSnapshotV1& out_snap, std::string& out_error) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        out_error = "Failed to open snapshot file for read: " + path;
        return false;
    }
    const std::streamoff sz = in.tellg();
    if (sz <= 0 || static_cast<size_t>(sz) > kMaxSnapshotTotalBytes) {
        out_error = "Invalid snapshot file size";
        return false;
    }
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    if (!in.read(reinterpret_cast<char*>(buf.data()), sz)) {
        out_error = "Failed to read snapshot file: " + path;
        return false;
    }
    return DeserializeCharSnapshot(buf, out_snap, out_error);
}

} // namespace nage64
