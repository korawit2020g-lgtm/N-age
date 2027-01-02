#include "nage64c/world_scene.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>

#include "nage64c/assets.hpp"

namespace nage64c {
namespace {

uint16_t ReadU16(std::span<const uint8_t> d, size_t off) noexcept {
    uint16_t v = 0;
    std::memcpy(&v, d.data() + off, 2);
    return v;
}

int32_t ReadI32(std::span<const uint8_t> d, size_t off) noexcept {
    int32_t v = 0;
    std::memcpy(&v, d.data() + off, 4);
    return v;
}

std::string_view Trim(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

bool ParseF(std::string_view s, float& out) noexcept {
    s = Trim(s);
    if (s.empty()) return false;
    double v = 0.0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{}) return false;
    out = static_cast<float>(v);
    return true;
}

bool ParseI(std::string_view s, int32_t& out) noexcept {
    s = Trim(s);
    if (s.empty()) return false;
    int32_t v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{}) return false;
    out = v;
    return true;
}

} // namespace

bool ParseBifFile(std::span<const uint8_t> d, std::unordered_map<uint16_t, std::string>& out, std::string& error) {
    out.clear();
    if (d.size() < 0x26) {
        error = ".bif too small";
        return false;
    }
    const int32_t count = ReadI32(d, 0x22);
    if (count < 0 || count > 10000) {
        error = ".bif bad entry count";
        return false;
    }
    const size_t expected = 0x26u + static_cast<size_t>(count) * 82u;
    if (d.size() < expected) {
        error = ".bif truncated";
        return false;
    }
    for (int32_t i = 0; i < count; ++i) {
        const size_t off = 0x26u + static_cast<size_t>(i) * 82u;
        const uint16_t id = ReadU16(d, off);
        size_t len = 0;
        while (len < 80u && d[off + 2u + len] != 0) ++len;
        if (len > 0) {
            out[id] = std::string(reinterpret_cast<const char*>(d.data() + off + 2u), len);
        }
    }
    return true;
}

bool ParseImpFile(std::string_view text, std::vector<ImpPlacement>& out, std::string& error) {
    out.clear();
    size_t line_no = 0;
    while (!text.empty()) {
        const size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
        line = Trim(line);
        ++line_no;
        if (line.empty() || line_no <= 2) continue; // skip version & IMPORT_INFORMATION header

        std::vector<std::string_view> cols;
        for (size_t at = 0;;) {
            const size_t comma = line.find(',', at);
            cols.push_back(Trim(line.substr(at, comma == std::string_view::npos ? comma : comma - at)));
            if (comma == std::string_view::npos) break;
            at = comma + 1;
        }
        if (cols.size() < 6) continue;
        ImpPlacement p{};
        int32_t bid = 0;
        if (!ParseI(cols[0], p.index) || !ParseF(cols[1], p.x) || !ParseF(cols[2], p.y) ||
            !ParseF(cols[3], p.z) || !ParseF(cols[4], p.rot_y) || !ParseI(cols[5], bid)) {
            continue;
        }
        if (bid <= 0 || bid > 65535) continue;
        p.building_id = static_cast<uint16_t>(bid);
        out.push_back(p);
    }
    if (out.empty()) {
        error = ".imp had no valid placements";
        return false;
    }
    return true;
}

bool LoadWorldSceneData(const std::filesystem::path& map_path, WorldSceneData& out) {
    out = {};
    const auto map_dir = map_path.parent_path();
    const std::string stem = map_path.stem().string();
    const auto bif_path = map_dir / "bif" / (stem + ".bif");
    const auto imp_path = map_dir / "imp" / (stem + ".imp");
    std::error_code ec;
    if (!std::filesystem::exists(bif_path, ec) || !std::filesystem::exists(imp_path, ec)) {
        return false;
    }
    std::vector<uint8_t> bif_bytes;
    std::string err;
    if (!ReadFileBytes(bif_path, bif_bytes, err) || !ParseBifFile(bif_bytes, out.bif_names, err)) {
        return false;
    }
    std::ifstream f(imp_path, std::ios::binary);
    if (!f) return false;
    const std::string imp_text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return ParseImpFile(imp_text, out.placements, err);
}

std::filesystem::path ResolveBuildingMeshPath(const std::filesystem::path& map_dir, const std::string& eif_name) {
    const std::string stem = std::filesystem::path(eif_name).stem().string();
    std::error_code ec;
    const auto p_eif_raw = map_dir / "eif" / eif_name;
    if (std::filesystem::exists(p_eif_raw, ec)) return p_eif_raw;
    const auto p_obj = map_dir / "obj" / (stem + ".bin");
    if (std::filesystem::exists(p_obj, ec)) return p_obj;
    const auto p_eif = map_dir / "eif" / (stem + ".bin");
    if (std::filesystem::exists(p_eif, ec)) return p_eif;
    const auto p_obj_a = map_dir / "obj" / (stem + "a.bin");
    if (std::filesystem::exists(p_obj_a, ec)) return p_obj_a;
    return {};
}

void ResolveObstacleCollision(float& wx, float& wz, float map_w, float map_h,
                              const std::vector<ObstacleDisc>& obstacles,
                              float actor_pad) noexcept {
    if (map_w > 8.0f) wx = std::clamp(wx, 4.0f, map_w - 4.0f);
    if (map_h > 8.0f) wz = std::clamp(wz, 4.0f, map_h - 4.0f);
    for (int iter = 0; iter < 2; ++iter) {
        for (const auto& ob : obstacles) {
            const float dx = wx - ob.x;
            const float dz = wz - ob.z;
            const float d = std::sqrt(dx * dx + dz * dz);
            const float min_d = ob.radius + actor_pad;
            if (d < min_d) {
                const float nx = (d > 0.01f) ? (dx / d) : 1.0f;
                const float nz = (d > 0.01f) ? (dz / d) : 0.0f;
                wx = ob.x + nx * (min_d + 0.1f);
                wz = ob.z + nz * (min_d + 0.1f);
            }
        }
    }
    if (map_w > 8.0f) wx = std::clamp(wx, 4.0f, map_w - 4.0f);
    if (map_h > 8.0f) wz = std::clamp(wz, 4.0f, map_h - 4.0f);
}

bool SegmentHitsOccluder(float ax, float az, float bx, float bz,
                         const std::vector<ObstacleDisc>& occluders,
                         float min_height) noexcept {
    const float abx = bx - ax;
    const float abz = bz - az;
    const float ab_len2 = abx * abx + abz * abz;
    for (const auto& ob : occluders) {
        if (ob.height < min_height) continue;
        float t = 0.0f;
        if (ab_len2 > 1e-4f) {
            t = std::clamp(((ob.x - ax) * abx + (ob.z - az) * abz) / ab_len2, 0.0f, 1.0f);
        }
        const float px = ax + abx * t;
        const float pz = az + abz * t;
        const float dx = px - ob.x;
        const float dz = pz - ob.z;
        if (dx * dx + dz * dz < ob.radius * ob.radius) return true;
    }
    return false;
}

} // namespace nage64c
