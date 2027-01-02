#include "nage64c/mesh_loader.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <unordered_map>

namespace nage64c {
namespace {

int32_t ReadI32(std::span<const uint8_t> d, size_t off) noexcept {
    int32_t v = 0;
    std::memcpy(&v, d.data() + off, 4);
    return v;
}

uint32_t ReadU32(std::span<const uint8_t> d, size_t off) noexcept {
    uint32_t v = 0;
    std::memcpy(&v, d.data() + off, 4);
    return v;
}

uint16_t ReadU16(std::span<const uint8_t> d, size_t off) noexcept {
    uint16_t v = 0;
    std::memcpy(&v, d.data() + off, 2);
    return v;
}

float ReadF32(std::span<const uint8_t> d, size_t off) noexcept {
    float v = 0.0f;
    std::memcpy(&v, d.data() + off, 4);
    return v;
}

std::string ReadCStr(std::span<const uint8_t> d, size_t off, size_t max_len) {
    const size_t end = std::min(off + max_len, d.size());
    size_t len = 0;
    while (off + len < end && d[off + len] != 0) ++len;
    return {reinterpret_cast<const char*>(d.data() + off), len};
}

bool LooksFinite(float f) noexcept {
    return std::isfinite(f) && std::fabs(f) < 1.0e5f;
}

void UpdateBounds(BinMesh3D& m, const Vertex3D& v, bool& first) noexcept {
    if (first) {
        m.min_x = m.max_x = v.px;
        m.min_y = m.max_y = v.py;
        m.min_z = m.max_z = v.pz;
        first = false;
    } else {
        m.min_x = std::min(m.min_x, v.px); m.max_x = std::max(m.max_x, v.px);
        m.min_y = std::min(m.min_y, v.py); m.max_y = std::max(m.max_y, v.py);
        m.min_z = std::min(m.min_z, v.pz); m.max_z = std::max(m.max_z, v.pz);
    }
}

bool TryExtractVertexBlock(std::span<const uint8_t> d, size_t off, uint32_t nv, uint32_t nf,
                           std::vector<Vertex3D>& out_v, std::vector<uint32_t>& out_i) {
    if (nv < 3 || nv > 50000 || nf < 1 || nf > 100000) return false;
    const size_t v_bytes = static_cast<size_t>(nv) * 32u;
    const size_t i_bytes = static_cast<size_t>(nf) * 12u;
    if (off + v_bytes + i_bytes > d.size()) return false;

    // Check if there is a duplicate v2/f2 pair (standard N-Age v101 layout: v1, v2(clean UVs), f1, f2).
    const bool has_pair = (off + v_bytes * 2u + i_bytes * 2u <= d.size());
    size_t v_off = off;
    size_t i_off = off + v_bytes;
    if (has_pair) {
        // Validate whether index buffer lives at off + 2*v_bytes (all indices < nv).
        bool idx_ok = true;
        const size_t test_i = off + v_bytes * 2u;
        for (uint32_t k = 0; k < std::min<uint32_t>(nf * 3u, 24u); ++k) {
            if (ReadU32(d, test_i + k * 4u) >= nv) { idx_ok = false; break; }
        }
        if (idx_ok) {
            v_off = off + v_bytes; // v2 holds clean [0..1] UVs in N-Age v101 meshes
            i_off = test_i;
        }
    }

    // Validate vertex sanity and index bounds.
    out_v.resize(nv);
    for (uint32_t i = 0; i < nv; ++i) {
        const size_t vo = v_off + static_cast<size_t>(i) * 32u;
        Vertex3D v{};
        // Convert N-Age Z-up (x, y, z) -> D3D Y-up (x, z, y)
        const float raw_x = ReadF32(d, vo + 0);
        const float raw_y = ReadF32(d, vo + 4);
        const float raw_z = ReadF32(d, vo + 8);
        const float rnx = ReadF32(d, vo + 12);
        const float rny = ReadF32(d, vo + 16);
        const float rnz = ReadF32(d, vo + 20);
        v.u = ReadF32(d, vo + 24);
        v.v = ReadF32(d, vo + 28);
        if (!LooksFinite(raw_x) || !LooksFinite(raw_y) || !LooksFinite(raw_z)) return false;
        if (!LooksFinite(v.u) || !LooksFinite(v.v)) { v.u = 0.0f; v.v = 0.0f; }
        v.px = raw_x; v.py = raw_z; v.pz = raw_y;
        v.nx = LooksFinite(rnx) ? rnx : 0.0f;
        v.ny = LooksFinite(rnz) ? rnz : 1.0f;
        v.nz = LooksFinite(rny) ? rny : 0.0f;
        out_v[i] = v;
    }

    out_i.resize(static_cast<size_t>(nf) * 3u);
    for (uint32_t i = 0; i < nf * 3u; ++i) {
        const uint32_t idx = ReadU32(d, i_off + static_cast<size_t>(i) * 4u);
        if (idx >= nv) return false;
        out_i[i] = idx;
    }
    return true;
}

bool HasImageExt(const std::string& s) {
    if (s.size() < 4) return false;
    std::string ext = s.substr(s.size() - 4);
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return ext == ".bmp" || ext == ".tga" || ext == ".ntb" || ext == ".ntt";
}

} // namespace

bool ParseBinMesh3D(std::span<const uint8_t> data, BinMesh3D& out, std::string& error) {
    out = {};
    if (data.size() < 0x50) {
        error = "bin file too small";
        return false;
    }
    const int32_t node_count = ReadI32(data, 0);
    const int32_t mat_count = ReadI32(data, 4);
    const int32_t version = ReadI32(data, 12);
    if (node_count <= 0 || node_count > 4096 || mat_count < 0 || mat_count > 512 || version <= 0) {
        error = "unsupported .bin header";
        return false;
    }
    out.version = version;

    // Parse material table (0x14C = 332B entries at 0x44, or 0x144/0x14C starting at 0x48 for multi-mat/legacy .bin).
    auto try_read_mats = [&](size_t start, size_t stride, int count) {
        size_t cur = start;
        for (int m = 0; m < count && cur + 0x104 <= data.size(); ++m) {
            const std::string tname = ReadCStr(data, cur, 256);
            if (!tname.empty() && HasImageExt(tname)) {
                out.materials.push_back(tname);
                cur += stride;
            } else {
                break;
            }
        }
    };
    size_t cursor = 0x44;
    for (int32_t m = 0; m < mat_count && cursor + 0x108 <= data.size(); ++m) {
        const int32_t has_tex = ReadI32(data, cursor);
        if (has_tex != 0 && has_tex != 1) break;
        const std::string tname = ReadCStr(data, cursor + 4, 256);
        if (!tname.empty() && HasImageExt(tname)) {
            out.materials.push_back(tname);
            cursor += 0x14C;
        } else {
            break;
        }
    }
    if (out.materials.empty() && data.size() > 0x150) {
        const int32_t sub_mc = ReadI32(data, 0x44);
        const int32_t try_n = (sub_mc > 0 && sub_mc <= 64) ? sub_mc : std::max(1, mat_count);
        try_read_mats(0x48, 0x144, try_n);
        if (out.materials.empty()) try_read_mats(0x48, 0x14C, try_n);
    }

    // Scan for verified mesh headers: [nv u32][nf u32][nv2 u32][nf2 u32][mat_id u32][nf_dup u32][8B]
    // followed immediately by D3DVERTEX[nv] (+ D3DVERTEX[nv2]) + u32 indices[3*nf].
    bool first_vert = true;
    for (size_t off = 0x44; off + 32u + 96u + 12u <= data.size(); off += 4u) {
        const uint32_t nv = ReadU32(data, off + 0);
        const uint32_t nf = ReadU32(data, off + 4);
        const uint32_t nv2 = ReadU32(data, off + 8);
        const uint32_t nf2 = ReadU32(data, off + 12);
        const int32_t mat_id = ReadI32(data, off + 16);
        if (nv < 3 || nv > 20000 || nf < 1 || nf > 40000) continue;
        if (nv2 != nv || nf2 != nf) continue;
        if (mat_id < 0 || mat_id >= 64) continue;
        const size_t data_off = off + 32u;
        std::vector<Vertex3D> verts;
        std::vector<uint32_t> inds;
        if (!TryExtractVertexBlock(data, data_off, nv, nf, verts, inds)) continue;

        MeshSubpart part{};
        part.name = "part_" + std::to_string(out.parts.size());
        part.material_index = mat_id;
        if (static_cast<size_t>(mat_id) < out.materials.size()) {
            part.texture_name = out.materials[static_cast<size_t>(mat_id)];
        } else if (!out.materials.empty()) {
            part.texture_name = out.materials.front();
        }
        for (const auto& v : verts) UpdateBounds(out, v, first_vert);
        part.vertices = std::move(verts);
        part.indices = std::move(inds);
        out.parts.push_back(std::move(part));

        // Skip past consumed vertex/index payload.
        const size_t step = static_cast<size_t>(nv) * 64u + static_cast<size_t>(nf) * 24u;
        if (data_off + step > off) off = data_off + step - 4u;
    }

    if (out.parts.empty()) {
        // Fallback scanner for unified multi-material / legacy (v13/v17/v18/v41/v101) .bin blocks:
        //   [u32 nv1][u32 nf][u32 nv2][u32 nf2 == nf][u32 gc (1..64)][u32 grps[gc] (sum == nf)][pad 0/4/8]
        //   [D3DVERTEX[nv1]][D3DVERTEX[nv2]][u32 idx[3*nf]]
        for (size_t off = 0x44; off + 20u + 4u + 64u <= data.size(); off += 4u) {
            const uint32_t nv1 = ReadU32(data, off + 0);
            const uint32_t nf = ReadU32(data, off + 4);
            const uint32_t nv2 = ReadU32(data, off + 8);
            const uint32_t nf2 = ReadU32(data, off + 12);
            const uint32_t gc = ReadU32(data, off + 16);
            if (nv1 < 3u || nv1 > 20000u || nf < 1u || nf > 40000u ||
                nv2 < 1u || nv2 > 20000u || nf2 != nf || gc < 1u || gc > 64u) continue;
            const size_t grps_end = off + 20u + static_cast<size_t>(gc) * 4u;
            if (grps_end + 8u + static_cast<size_t>(nv1 + nv2) * 32u + static_cast<size_t>(nf) * 12u > data.size()) continue;
            uint64_t gsum = 0;
            for (uint32_t g = 0; g < gc; ++g) gsum += ReadU32(data, off + 20u + g * 4u);
            if (gsum != nf) continue;

            for (size_t pad : {size_t{8}, size_t{4}, size_t{0}}) {
                const size_t v1_off = grps_end + pad;
                const size_t v2_off = v1_off + static_cast<size_t>(nv1) * 32u;
                const size_t i_off = v2_off + static_cast<size_t>(nv2) * 32u;
                if (i_off + static_cast<size_t>(nf) * 12u > data.size()) continue;
                bool ok = true;
                uint32_t max_idx = 0;
                for (uint32_t k = 0; k < nf * 3u; ++k) {
                    const uint32_t ix = ReadU32(data, i_off + static_cast<size_t>(k) * 4u);
                    if (ix >= nv1) { ok = false; break; }
                    if (ix > max_idx) max_idx = ix;
                }
                if (!ok || max_idx == 0u) continue;
                // Prefer v1 vertices (indexed by idx); take UVs from v1 (already clean on legacy props).
                MeshSubpart part{};
                part.name = "mpart_" + std::to_string(out.parts.size());
                if (!out.materials.empty()) part.texture_name = out.materials[out.parts.size() % out.materials.size()];
                part.vertices.resize(nv1);
                bool verts_ok = true;
                for (uint32_t i = 0; i < nv1; ++i) {
                    const size_t vo = v1_off + static_cast<size_t>(i) * 32u;
                    const float rx = ReadF32(data, vo + 0);
                    const float ry = ReadF32(data, vo + 4);
                    const float rz = ReadF32(data, vo + 8);
                    if (!LooksFinite(rx) || !LooksFinite(ry) || !LooksFinite(rz)) { verts_ok = false; break; }
                    const float rnx = ReadF32(data, vo + 12);
                    const float rny = ReadF32(data, vo + 16);
                    const float rnz = ReadF32(data, vo + 20);
                    const float tu = ReadF32(data, vo + 24);
                    const float tv = ReadF32(data, vo + 28);
                    Vertex3D v{};
                    v.px = rx; v.py = rz; v.pz = ry;
                    v.nx = LooksFinite(rnx) ? rnx : 0.0f;
                    v.ny = LooksFinite(rnz) ? rnz : 1.0f;
                    v.nz = LooksFinite(rny) ? rny : 0.0f;
                    v.u = LooksFinite(tu) ? tu : 0.0f;
                    v.v = LooksFinite(tv) ? tv : 0.0f;
                    part.vertices[i] = v;
                }
                if (!verts_ok) continue;
                part.indices.resize(static_cast<size_t>(nf) * 3u);
                for (uint32_t k = 0; k < nf * 3u; ++k) part.indices[k] = ReadU32(data, i_off + static_cast<size_t>(k) * 4u);
                for (const auto& v : part.vertices) UpdateBounds(out, v, first_vert);
                out.parts.push_back(std::move(part));
                off = i_off + static_cast<size_t>(nf) * 12u - 4u;
                break;
            }
        }
    }

    if (out.parts.empty()) {
        error = "no v101/multi-mat mesh geometry blocks found";
        return false;
    }
    const float dx = out.max_x - out.min_x;
    const float dy = out.max_y - out.min_y;
    const float dz = out.max_z - out.min_z;
    if (dx > 200.0f || dy > 200.0f || dz > 200.0f) {
        error = "mesh bounding box outlier (non-static vertex layout)";
        out.parts.clear();
        return false;
    }
    return true;
}

bool ParseEifMesh3D(std::span<const uint8_t> data, BinMesh3D& out, std::string& error) {
    out = {};
    if (data.size() < 0x100 || std::memcmp(data.data() + 4, "EDIT_INFORMATION", 16) != 0) {
        error = "not an EDIT_INFORMATION .eif file";
        return false;
    }
    const int32_t mat_count = ReadI32(data, 0x50);
    const int32_t node_count = ReadI32(data, 0x54);
    if (mat_count < 0 || mat_count > 128 || node_count <= 0 || node_count > 512) {
        error = ".eif bad material/node count";
        return false;
    }
    out.version = ReadI32(data, 0);
    size_t cursor = 0x5C;
    for (int32_t m = 0; m < mat_count && cursor + 0x14C <= data.size(); ++m) {
        const std::string tname = ReadCStr(data, cursor + 4, 256);
        out.materials.push_back(tname);
        cursor += 0x14C;
    }

    // Exact EDIT_INFORMATION (.eif) node layout (verified 84/84 borbon.bif, 2302/2303 non-empty nodes):
    //   Variable-length node header ending with 16x 0xCD (VC6 debug pad)
    //   +0x00 u32 nv, +0x04 u32 nf, +0x08 u32 nf_uv (== nf)
    //   +0x0C u32 mat_id, +0x10 u32 group_count (u1 >= 1)
    //   +0x14 u32 group_face_counts[u1], u32 face_group[nf]
    //   i_off   = blk + 0x14 + 4*u1 + 4*nf : u16 idx[3*nf]
    //   pos_off = i_off + 6*nf             : float pos[3*nv]
    //   nrm_off = pos_off + 12*nv          : float nrm[3*nv]
    //   uv_off  = nrm_off + 12*nv          : float uv[2*nv]
    //   tail    = uv_off + 8*nv            : 4*nv bytes (0x7A7A7A7A uninitialized diffuse)
    static constexpr uint8_t kCdMarker[16] = {
        0xCD, 0xCD, 0xCD, 0xCD, 0xCD, 0xCD, 0xCD, 0xCD,
        0xCD, 0xCD, 0xCD, 0xCD, 0xCD, 0xCD, 0xCD, 0xCD
    };
    auto find_cd16 = [&](size_t from) -> size_t {
        if (from + 16u > data.size()) return std::string::npos;
        const uint8_t* start = data.data() + from;
        const uint8_t* end = data.data() + data.size();
        const uint8_t* hit = std::search(start, end, kCdMarker, kCdMarker + 16);
        return (hit == end) ? std::string::npos : static_cast<size_t>(hit - data.data());
    };

    bool first_vert = true;
    size_t pos = cursor;
    for (int32_t n = 0; n < node_count; ++n) {
        const size_t cd = find_cd16(pos);
        if (cd == std::string::npos) break;
        const size_t off = cd + 16u;
        if (off + 0x18u > data.size()) break;
        const uint32_t nv = ReadU32(data, off + 0x00u);
        const uint32_t nf = ReadU32(data, off + 0x04u);
        const uint32_t nf_uv = ReadU32(data, off + 0x08u);
        const uint32_t mat_id = ReadU32(data, off + 0x0Cu);
        const uint32_t group_count = ReadU32(data, off + 0x10u);

        // Skip dummy/empty nodes (e.g. _030b00.eif node 0 has nv=0, nf=0).
        if (nv == 0u || nf == 0u) {
            pos = off + 0x18u;
            continue;
        }
        if (nf_uv != nf || group_count == 0u || group_count > 64u || nv > 20000u || nf > 40000u) {
            break;
        }
        const size_t i_off = off + 0x14u + static_cast<size_t>(group_count) * 4u + static_cast<size_t>(nf) * 4u;
        const size_t p_off = i_off + static_cast<size_t>(nf) * 6u;
        const size_t n_off = p_off + static_cast<size_t>(nv) * 12u;
        const size_t uv_off = n_off + static_cast<size_t>(nv) * 12u;
        const size_t end_uv = uv_off + static_cast<size_t>(nv) * 8u;
        if (end_uv > data.size()) break;

        bool ok = true;
        for (uint32_t k = 0; k < nf * 3u; ++k) {
            if (ReadU16(data, i_off + k * 2u) >= nv) { ok = false; break; }
        }
        if (!ok) break;

        MeshSubpart part{};
        part.name = "eif_" + std::to_string(out.parts.size());
        part.material_index = static_cast<int32_t>(mat_id);
        if (mat_id < out.materials.size()) part.texture_name = out.materials[mat_id];
        else if (!out.materials.empty()) part.texture_name = out.materials.front();

        part.vertices.resize(nv);
        for (uint32_t k = 0; k < nv; ++k) {
            Vertex3D v{};
            // N-Age Z-up (x, y, z) -> D3D Y-up (x, z, y)
            const float raw_x = ReadF32(data, p_off + k * 12u + 0);
            const float raw_y = ReadF32(data, p_off + k * 12u + 4);
            const float raw_z = ReadF32(data, p_off + k * 12u + 8);
            const float rnx = ReadF32(data, n_off + k * 12u + 0);
            const float rny = ReadF32(data, n_off + k * 12u + 4);
            const float rnz = ReadF32(data, n_off + k * 12u + 8);
            const float tu = ReadF32(data, uv_off + k * 8u + 0);
            const float tv = ReadF32(data, uv_off + k * 8u + 4);
            v.px = LooksFinite(raw_x) ? raw_x : 0.0f;
            v.py = LooksFinite(raw_z) ? raw_z : 0.0f;
            v.pz = LooksFinite(raw_y) ? raw_y : 0.0f;
            v.nx = std::isfinite(rnx) ? rnx : 0.0f;
            v.ny = std::isfinite(rnz) ? rnz : 1.0f;
            v.nz = std::isfinite(rny) ? rny : 0.0f;
            v.u = LooksFinite(tu) ? tu : 0.0f;
            v.v = LooksFinite(tv) ? tv : 0.0f;
            UpdateBounds(out, v, first_vert);
            part.vertices[k] = v;
        }
        part.indices.resize(static_cast<size_t>(nf) * 3u);
        for (uint32_t k = 0; k < nf * 3u; ++k) {
            part.indices[k] = ReadU16(data, i_off + k * 2u);
        }
        out.parts.push_back(std::move(part));
        pos = end_uv + static_cast<size_t>(nv) * 4u;
    }

    if (out.parts.empty()) {
        error = "no .eif geometry blocks found";
        return false;
    }
    const float dx = out.max_x - out.min_x;
    const float dy = out.max_y - out.min_y;
    const float dz = out.max_z - out.min_z;
    if (dx > 200.0f || dy > 200.0f || dz > 200.0f) {
        error = ".eif bounding box outlier";
        out.parts.clear();
        return false;
    }
    return true;
}

bool LoadMeshTextures(const std::filesystem::path& mesh_path, BinMesh3D& mesh) {
    bool any = false;
    const auto parent = mesh_path.parent_path();
    const auto map_root = parent.parent_path();
    const std::filesystem::path dirs[] = {
        parent / "source", parent,
        map_root / "obj" / "source", map_root / "eif" / "source", map_root / "source"
    };
    std::error_code ec;
    for (auto& part : mesh.parts) {
        if (part.texture_name.empty()) continue;
        const std::string stem = std::filesystem::path(part.texture_name).stem().string();
        if (stem.empty()) {
            // Blank placeholder material (e.g. ".bmp" / ".tga") -> tinted glass/concrete shade.
            for (auto& v : part.vertices) { v.r = 0.52f; v.g = 0.60f; v.b = 0.68f; }
            continue;
        }
        bool loaded = false;
        for (const auto& d : dirs) {
            for (const char* ext : {".ntb", ".ntt", ".bmp", ".tga"}) {
                const auto p = d / (stem + ext);
                if (!std::filesystem::exists(p, ec)) continue;
                std::string err;
                if (std::string(ext) == ".bmp") {
                    if (LoadBmpTexture(p, part.texture, err)) {
                        loaded = true;
                        any = true;
                        break;
                    }
                    continue;
                }
                if (std::string(ext) == ".tga") {
                    if (LoadTgaTexture(p, part.texture, err)) {
                        loaded = true;
                        any = true;
                        break;
                    }
                    continue;
                }
                std::vector<uint8_t> bytes;
                if (!ReadFileBytes(p, bytes, err)) continue;
                const bool is_ntt = (std::string(ext) == ".ntt");
                if (is_ntt ? ParseNttFile(bytes, part.texture, err, true)
                           : ParseNtbFile(bytes, part.texture, err, true)) {
                    loaded = true;
                    any = true;
                    break;
                }
            }
            if (loaded) break;
        }
    }
    return any;
}

bool BuildTerrainMeshFromMap(std::span<const uint8_t> d, MeshSubpart& out,
                             uint16_t& out_w, uint16_t& out_h, float& out_tile_size, std::string& error) {
    out = {};
    if (d.size() < MapTerrain::kHeaderSize) {
        error = ".MAP too small";
        return false;
    }
    const uint16_t w = ReadU16(d, 0x80);
    const uint16_t h = ReadU16(d, 0x82);
    const float ts = ReadF32(d, 0x84);
    if (w == 0 || h == 0 || w > 512 || h > 512 || !LooksFinite(ts) || ts <= 0.0f) {
        error = ".MAP bad dimensions";
        return false;
    }
    const size_t expected = MapTerrain::kHeaderSize + static_cast<size_t>(w) * h * MapTerrain::kTileStride;
    if (d.size() != expected) {
        error = ".MAP size mismatch";
        return false;
    }
    out_w = w;
    out_h = h;
    out_tile_size = ts;

    const size_t tiles = static_cast<size_t>(w) * h;
    const size_t attr_base = MapTerrain::kHeaderSize + tiles * MapTerrain::kVertexBlockBytes;
    out.name = "terrain";
    out.vertices.reserve(tiles * 4u);
    out.indices.reserve(tiles * 6u);

    const float half_w = static_cast<float>(w) * ts * 0.5f;
    const float half_h = static_cast<float>(h) * ts * 0.5f;
    for (uint16_t ty = 0; ty < h; ++ty) {
        for (uint16_t tx = 0; tx < w; ++tx) {
            const size_t t = static_cast<size_t>(ty) * w + tx;
            const size_t vbase = MapTerrain::kHeaderSize + t * MapTerrain::kVertexBlockBytes;
            const size_t abase = attr_base + t * MapTerrain::kAttrBlockBytes;

            // Baked RGB color from attr[0..3] (subtle terrain shading matching real roads/grass).
            const uint8_t c0 = d[abase + 0];
            const uint8_t c1 = d[abase + 1];
            const uint8_t c2 = d[abase + 2];
            const bool flat_zero = (c0 == 0x7A && c1 == 0x7A && c2 == 0x7A);
            const float cr = flat_zero ? 0.24f : (0.18f + 0.72f * (c2 / 255.0f));
            const float cg = flat_zero ? 0.34f : (0.22f + 0.72f * (c1 / 255.0f));
            const float cb = flat_zero ? 0.22f : (0.18f + 0.72f * (c0 / 255.0f));

            const float nx = ReadF32(d, vbase + 0);
            const float ny = ReadF32(d, vbase + 8); // Z-up -> Y-up
            const float nz = ReadF32(d, vbase + 4);
            const float u = ReadF32(d, vbase + 16);
            const float v = ReadF32(d, vbase + 20);
            const float x0 = static_cast<float>(tx) * ts - half_w;
            const float z0 = static_cast<float>(ty) * ts - half_h;
            const float x1 = x0 + ts;
            const float z1 = z0 + ts;

            const float mu0 = static_cast<float>(tx) / static_cast<float>(w);
            const float mu1 = static_cast<float>(tx + 1) / static_cast<float>(w);
            const float mv0 = 1.0f - static_cast<float>(ty) / static_cast<float>(h);
            const float mv1 = 1.0f - static_cast<float>(ty + 1) / static_cast<float>(h);
            (void)u; (void)v;

            const uint32_t base = static_cast<uint32_t>(out.vertices.size());
            out.vertices.push_back({x0, 0.0f, z0, nx, ny, nz, mu0, mv0, 1.0f, 1.0f, 1.0f, 1.0f});
            out.vertices.push_back({x1, 0.0f, z0, nx, ny, nz, mu1, mv0, 1.0f, 1.0f, 1.0f, 1.0f});
            out.vertices.push_back({x1, 0.0f, z1, nx, ny, nz, mu1, mv1, 1.0f, 1.0f, 1.0f, 1.0f});
            out.vertices.push_back({x0, 0.0f, z1, nx, ny, nz, mu0, mv1, 1.0f, 1.0f, 1.0f, 1.0f});
            (void)cr; (void)cg; (void)cb;
            out.indices.push_back(base + 0);
            out.indices.push_back(base + 1);
            out.indices.push_back(base + 2);
            out.indices.push_back(base + 0);
            out.indices.push_back(base + 2);
            out.indices.push_back(base + 3);
        }
    }
    return true;
}

bool LoadBmpTexture(const std::filesystem::path& bmp_path, TextureImage& out, std::string& error) {
    out = {};
    std::vector<uint8_t> d;
    if (!ReadFileBytes(bmp_path, d, error)) return false;
    if (d.size() < 54u || d[0] != 'B' || d[1] != 'M') {
        error = "invalid BMP header";
        return false;
    }
    const uint32_t data_off = ReadU32(d, 10);
    const int32_t width = ReadI32(d, 18);
    const int32_t height_raw = ReadI32(d, 22);
    const uint16_t bpp = ReadU16(d, 28);
    const uint32_t comp = ReadU32(d, 30);
    if (comp != 0u || (bpp != 24u && bpp != 32u) || width <= 0 || height_raw == 0 ||
        width > 4096 || std::abs(height_raw) > 4096) {
        error = "unsupported BMP format";
        return false;
    }
    const bool top_down = (height_raw < 0);
    const uint32_t h = static_cast<uint32_t>(std::abs(height_raw));
    const uint32_t w = static_cast<uint32_t>(width);
    const size_t src_bpp = bpp / 8u;
    const size_t src_stride = ((static_cast<size_t>(w) * src_bpp + 3u) & ~3u);
    if (data_off + src_stride * h > d.size()) {
        error = "BMP truncated";
        return false;
    }
    out.width = static_cast<uint16_t>(w);
    out.height = static_cast<uint16_t>(h);
    out.bpp = static_cast<uint8_t>(bpp);
    out.storage_bytes_per_pixel = static_cast<uint8_t>(src_bpp);
    out.bgra32.resize(static_cast<size_t>(w) * h * 4u);
    for (uint32_t y = 0; y < h; ++y) {
        const uint32_t sy = top_down ? y : (h - 1u - y);
        const uint8_t* src = d.data() + data_off + static_cast<size_t>(sy) * src_stride;
        uint8_t* dst = out.bgra32.data() + static_cast<size_t>(y) * w * 4u;
        for (uint32_t x = 0; x < w; ++x) {
            dst[x * 4u + 0u] = src[x * src_bpp + 0u];
            dst[x * 4u + 1u] = src[x * src_bpp + 1u];
            dst[x * 4u + 2u] = src[x * src_bpp + 2u];
            dst[x * 4u + 3u] = (src_bpp == 4u) ? src[x * src_bpp + 3u] : 255u;
        }
    }
    return true;
}

bool LoadTgaTexture(const std::filesystem::path& tga_path, TextureImage& out, std::string& error) {
    out = {};
    std::vector<uint8_t> d;
    if (!ReadFileBytes(tga_path, d, error)) return false;
    if (d.size() < 18u) {
        error = "invalid TGA header";
        return false;
    }
    const uint8_t id_len = d[0];
    const uint8_t img_type = d[2];
    const uint16_t w = ReadU16(d, 12);
    const uint16_t h = ReadU16(d, 14);
    const uint8_t bpp = d[16];
    const uint8_t desc = d[17];
    if (img_type != 2u || (bpp != 24u && bpp != 32u) || w == 0u || h == 0u || w > 4096u || h > 4096u) {
        error = "unsupported TGA format";
        return false;
    }
    const size_t src_bpp = bpp / 8u;
    const size_t data_off = 18u + static_cast<size_t>(id_len);
    const size_t row_bytes = static_cast<size_t>(w) * src_bpp;
    if (data_off + row_bytes * h > d.size()) {
        error = "TGA truncated";
        return false;
    }
    const bool top_down = (desc & 0x20u) != 0u;
    out.width = w;
    out.height = h;
    out.bpp = bpp;
    out.storage_bytes_per_pixel = static_cast<uint8_t>(src_bpp);
    out.bgra32.resize(static_cast<size_t>(w) * h * 4u);
    for (uint16_t y = 0; y < h; ++y) {
        const uint16_t sy = top_down ? y : static_cast<uint16_t>(h - 1u - y);
        const uint8_t* src = d.data() + data_off + static_cast<size_t>(sy) * row_bytes;
        uint8_t* dst = out.bgra32.data() + static_cast<size_t>(y) * w * 4u;
        for (uint16_t x = 0; x < w; ++x) {
            dst[x * 4u + 0u] = src[x * src_bpp + 0u];
            dst[x * 4u + 1u] = src[x * src_bpp + 1u];
            dst[x * 4u + 2u] = src[x * src_bpp + 2u];
            dst[x * 4u + 3u] = (src_bpp == 4u) ? src[x * src_bpp + 3u] : 255u;
        }
    }
    return true;
}

bool ParseHelSkeletonFull(std::span<const uint8_t> data, HelSkeletonData& out, std::string& error) {
    out = {};
    if (data.size() < 0x134) {
        error = ".hel too small";
        return false;
    }
    const uint32_t bone_count = ReadU32(data, 0x00);
    const uint32_t global_frames = ReadU32(data, 0x04);
    if (bone_count == 0u || bone_count > 128u || global_frames > 20000u) {
        error = ".hel bad bone/frame count";
        return false;
    }
    out.global_frames = global_frames;
    out.bones.reserve(bone_count);
    std::vector<std::string> parent_names;
    parent_names.reserve(bone_count);

    // Exact N-Age PC client .hel bone layout (verified 0-byte diff across 40/40 .hel files, 0x58CE18..0x58D14F):
    //   Header = 0x1C bytes (7 x u32: bone_count, frames, total_ticks, start, end, fps=30, tpf=160)
    //   Per bone:
    //     +0x00 i32 bone_id, +0x04 i32 parent_id, +0x08 i32 u8, +0x0C i32 uC
    //     +0x10 char[16] name, +0x20 char[16] parent_name, +0x30 char[16], +0x40 char[16]
    //     +0x50 u32 pos_frames (pf), +0x54 u32 rot_frames (rf)
    //     +0x58 float[16] rest_local (mat60), +0x98 matA0 (64B), +0xD8 matE0 (64B)
    //     +0x118 float3[pf] pos_keys
    //     +0x118 + pf*12: SoA float qx[rf], qy[rf], qz[rf], qw[rf] (rf*16 bytes)
    //     +...   + rf*16: prebaked float[16][rf] matrices (skipped by original client via fseek rf*64)
    size_t off = 0x1C;
    for (uint32_t i = 0; i < bone_count && off + 0x118u <= data.size(); ++i) {
        HelBoneTrack b{};
        const int32_t pid = ReadI32(data, off + 0x04);
        b.name = ReadCStr(data, off + 0x10, 16);
        std::string par = (i == 0u) ? std::string{} : ReadCStr(data, off + 0x20, 16);
        const uint32_t pf = ReadU32(data, off + 0x50);
        const uint32_t rf = ReadU32(data, off + 0x54);
        for (int k = 0; k < 16; ++k) {
            const float f = ReadF32(data, off + 0x58 + static_cast<size_t>(k) * 4u);
            b.rest_local[k] = std::isfinite(f) ? f : ((k % 5 == 0) ? 1.0f : 0.0f);
        }
        if (i > 0u && pid >= 0 && static_cast<uint32_t>(pid) < bone_count && static_cast<uint32_t>(pid) != i) {
            b.parent_idx = pid;
        }
        const size_t pos_bytes = static_cast<size_t>(pf) * 12u;
        const size_t quat_bytes = static_cast<size_t>(rf) * 16u;
        const size_t mat_bytes = static_cast<size_t>(rf) * 64u;
        const size_t bone_end = off + 0x118u + pos_bytes + quat_bytes + mat_bytes;
        if (bone_end <= off || bone_end > data.size()) break;

        size_t cur = off + 0x118u;
        if (pf > 0u) {
            b.pos_keys.resize(pf);
            for (uint32_t f = 0; f < pf; ++f) {
                b.pos_keys[f] = {ReadF32(data, cur), ReadF32(data, cur + 4u), ReadF32(data, cur + 8u)};
                cur += 12u;
            }
        }
        if (rf > 0u) {
            const size_t qx_off = cur;
            const size_t qy_off = qx_off + static_cast<size_t>(rf) * 4u;
            const size_t qz_off = qy_off + static_cast<size_t>(rf) * 4u;
            const size_t qw_off = qz_off + static_cast<size_t>(rf) * 4u;
            b.rot_quats.resize(rf);
            for (uint32_t f = 0; f < rf; ++f) {
                const float qx = ReadF32(data, qx_off + static_cast<size_t>(f) * 4u);
                const float qy = ReadF32(data, qy_off + static_cast<size_t>(f) * 4u);
                const float qz = ReadF32(data, qz_off + static_cast<size_t>(f) * 4u);
                const float qw = ReadF32(data, qw_off + static_cast<size_t>(f) * 4u);
                if (std::isfinite(qx) && std::isfinite(qy) && std::isfinite(qz) && std::isfinite(qw)) {
                    b.rot_quats[f] = {qx, qy, qz, qw};
                } else {
                    b.rot_quats[f] = {0.0f, 0.0f, 0.0f, 1.0f};
                }
            }
        }
        out.bones.push_back(std::move(b));
        parent_names.push_back(std::move(par));
        off = bone_end;
    }
    if (out.bones.empty()) {
        error = ".hel no bones parsed";
        return false;
    }
    // Name-lookup fallback if any bone lacked an explicit parent_id
    std::unordered_map<std::string, int32_t> idx_map;
    for (size_t i = 0; i < out.bones.size(); ++i) {
        if (!out.bones[i].name.empty()) idx_map[out.bones[i].name] = static_cast<int32_t>(i);
    }
    for (size_t i = 1u; i < out.bones.size(); ++i) {
        if (out.bones[i].parent_idx < 0 && !parent_names[i].empty()) {
            auto it = idx_map.find(parent_names[i]);
            if (it != idx_map.end() && it->second != static_cast<int32_t>(i)) {
                out.bones[i].parent_idx = it->second;
            }
        }
    }
    return true;
}

void EvaluateHelBlend(const HelSkeletonData& skel, float frame_a, float frame_b, float blend_w,
                      std::vector<std::array<float, 16>>& out_world_mats) {
    auto mul4 = [](const std::array<float, 16>& a, const std::array<float, 16>& b) {
        std::array<float, 16> r{};
        for (int row = 0; row < 4; ++row) {
            for (int col = 0; col < 4; ++col) {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k) sum += a[row * 4 + k] * b[k * 4 + col];
                r[row * 4 + col] = sum;
            }
        }
        return r;
    };
    // Exact N-Age PC client QuatToMat (0x00560D20)
    auto quat_to_mat = [](const std::array<float, 4>& q) {
        const float x = q[0], y = q[1], z = q[2], w = q[3];
        const float xx = x * x, yy = y * y, zz = z * z;
        const float xy = x * y, xz = x * z, yz = y * z;
        const float wx = w * x, wy = w * y, wz = w * z;
        return std::array<float, 16>{
            1.0f - 2.0f * (yy + zz), 2.0f * (xy - wz),        2.0f * (xz + wy),        0.0f,
            2.0f * (xy + wz),        1.0f - 2.0f * (xx + zz), 2.0f * (yz - wx),        0.0f,
            2.0f * (xz - wy),        2.0f * (yz + wx),        1.0f - 2.0f * (xx + yy), 0.0f,
            0.0f,                    0.0f,                    0.0f,                    1.0f
        };
    };
    // Exact N-Age PC client Quaternion SLERP (0x00560E60) with shortest-arc sign flip
    auto quat_slerp = [](const std::array<float, 4>& q0, const std::array<float, 4>& q1, float t) {
        float x0 = q0[0], y0 = q0[1], z0 = q0[2], w0 = q0[3];
        float x1 = q1[0], y1 = q1[1], z1 = q1[2], w1 = q1[3];
        float dot = x0 * x1 + y0 * y1 + z0 * z1 + w0 * w1;
        if (dot < 0.0f) { x1 = -x1; y1 = -y1; z1 = -z1; w1 = -w1; dot = -dot; }
        float rx, ry, rz, rw;
        if (dot > 0.9995f) {
            rx = x0 + t * (x1 - x0);
            ry = y0 + t * (y1 - y0);
            rz = z0 + t * (z1 - z0);
            rw = w0 + t * (w1 - w0);
        } else {
            const float th = std::acos(std::clamp(dot, -1.0f, 1.0f));
            const float s = std::sin(th);
            const float a = std::sin((1.0f - t) * th) / s;
            const float b = std::sin(t * th) / s;
            rx = a * x0 + b * x1;
            ry = a * y0 + b * y1;
            rz = a * z0 + b * z1;
            rw = a * w0 + b * w1;
        }
        const float len = std::sqrt(rx * rx + ry * ry + rz * rz + rw * rw);
        const float inv = (len > 1e-6f) ? (1.0f / len) : 1.0f;
        return std::array<float, 4>{rx * inv, ry * inv, rz * inv, rw * inv};
    };
    auto sample_quat = [&](const HelBoneTrack& b, float fr) -> std::array<float, 4> {
        const size_t nf = b.rot_quats.size();
        float clamped = std::fmod(fr, static_cast<float>(nf));
        if (clamped < 0.0f) clamped += static_cast<float>(nf);
        const size_t f0 = static_cast<size_t>(std::floor(clamped)) % nf;
        const size_t f1 = (f0 + 1u) % nf;
        const float t = clamped - std::floor(clamped);
        return (t < 1e-4f || f0 == f1) ? b.rot_quats[f0] : quat_slerp(b.rot_quats[f0], b.rot_quats[f1], t);
    };
    auto sample_pos = [&](const HelBoneTrack& b, float fr) -> std::array<float, 3> {
        const size_t pf = b.pos_keys.size();
        float clamped = std::fmod(fr, static_cast<float>(pf));
        if (clamped < 0.0f) clamped += static_cast<float>(pf);
        const size_t p0 = static_cast<size_t>(std::floor(clamped)) % pf;
        const size_t p1 = (p0 + 1u) % pf;
        const float t = clamped - std::floor(clamped);
        return {
            b.pos_keys[p0][0] * (1.0f - t) + b.pos_keys[p1][0] * t,
            b.pos_keys[p0][1] * (1.0f - t) + b.pos_keys[p1][1] * t,
            b.pos_keys[p0][2] * (1.0f - t) + b.pos_keys[p1][2] * t
        };
    };
    const float bw = std::clamp(blend_w, 0.0f, 1.0f);
    const bool do_blend = (frame_a >= 0.0f && frame_b >= 0.0f && bw > 1e-3f && bw < 0.999f);
    const float single_f = (bw >= 0.999f && frame_b >= 0.0f) ? frame_b : frame_a;

    const size_t n = skel.bones.size();
    out_world_mats.resize(n);
    std::vector<uint8_t> done(n, 0u);
    auto get_local = [&](size_t idx) -> std::array<float, 16> {
        const auto& b = skel.bones[idx];
        std::array<float, 16> m = b.rest_local;
        if (do_blend) {
            if (!b.rot_quats.empty()) {
                const auto qa = sample_quat(b, frame_a);
                const auto qb = sample_quat(b, frame_b);
                m = quat_to_mat(quat_slerp(qa, qb, bw));
            }
            if (!b.pos_keys.empty()) {
                const auto pa = sample_pos(b, frame_a);
                const auto pb = sample_pos(b, frame_b);
                m[12] = pa[0] * (1.0f - bw) + pb[0] * bw;
                m[13] = pa[1] * (1.0f - bw) + pb[1] * bw;
                m[14] = pa[2] * (1.0f - bw) + pb[2] * bw;
            } else {
                m[12] = b.rest_local[12];
                m[13] = b.rest_local[13];
                m[14] = b.rest_local[14];
            }
            m[3] = 0.0f; m[7] = 0.0f; m[11] = 0.0f; m[15] = 1.0f;
        } else if (single_f >= 0.0f) {
            if (!b.rot_quats.empty()) {
                m = quat_to_mat(sample_quat(b, single_f));
            }
            if (!b.pos_keys.empty()) {
                const auto p = sample_pos(b, single_f);
                m[12] = p[0]; m[13] = p[1]; m[14] = p[2];
            } else {
                m[12] = b.rest_local[12];
                m[13] = b.rest_local[13];
                m[14] = b.rest_local[14];
            }
            m[3] = 0.0f; m[7] = 0.0f; m[11] = 0.0f; m[15] = 1.0f;
        }
        return m;
    };
    auto resolve = [&](auto& self, size_t idx, int depth) -> const std::array<float, 16>& {
        if (done[idx] || depth > 64) return out_world_mats[idx];
        done[idx] = 1u;
        const std::array<float, 16> ml = get_local(idx);
        const int32_t p = skel.bones[idx].parent_idx;
        if (p >= 0 && static_cast<size_t>(p) < n) {
            out_world_mats[idx] = mul4(ml, self(self, static_cast<size_t>(p), depth + 1));
        } else {
            out_world_mats[idx] = ml;
        }
        return out_world_mats[idx];
    };
    for (size_t i = 0; i < n; ++i) (void)resolve(resolve, i, 0);
}

void EvaluateHelFrameInterp(const HelSkeletonData& skel, float frame_f,
                            std::vector<std::array<float, 16>>& out_world_mats) {
    EvaluateHelBlend(skel, frame_f, frame_f, 0.0f, out_world_mats);
}

void EvaluateHelFrame(const HelSkeletonData& skel, uint32_t frame,
                      std::vector<std::array<float, 16>>& out_world_mats) {
    EvaluateHelFrameInterp(skel, (frame == 0xFFFFFFFFu) ? -1.0f : static_cast<float>(frame), out_world_mats);
}

bool ParseHelSkeleton(std::span<const uint8_t> data, std::vector<std::array<float, 16>>& out_world_mats,
                      std::string& error) {
    HelSkeletonData skel;
    if (!ParseHelSkeletonFull(data, skel, error)) return false;
    EvaluateHelFrame(skel, 0xFFFFFFFFu, out_world_mats);
    return !out_world_mats.empty();
}

bool ParseMesMesh3D(std::span<const uint8_t> data, BinMesh3D& out, std::string& error,
                    const std::vector<std::array<float, 16>>* bone_world_mats) {
    out = {};
    if (data.size() < 0x60) {
        error = ".mes too small";
        return false;
    }
    const uint32_t nv = ReadU32(data, 0x00);
    const uint32_t nf = ReadU32(data, 0x04);
    const uint32_t n2 = ReadU32(data, 0x08);
    if (nv < 3u || nv > 20000u || nf < 1u || nf > 40000u || n2 < 1u || n2 > 40000u) {
        error = ".mes bad header counts";
        return false;
    }
    const size_t v1_off = 0x20u;
    const size_t v2_off = v1_off + static_cast<size_t>(nv) * 32u;
    const size_t i_off = v2_off + static_cast<size_t>(n2) * 32u;
    const size_t i_end = i_off + static_cast<size_t>(nf) * 12u;
    if (i_end > data.size()) {
        error = ".mes truncated";
        return false;
    }

    // Validate indices < nv.
    for (uint32_t k = 0; k < nf * 3u; ++k) {
        if (ReadU32(data, i_off + static_cast<size_t>(k) * 4u) >= nv) {
            error = ".mes index out of bounds";
            return false;
        }
    }

    // Case-insensitive material texture filename scan near EOF (e.g. "n001-c-c.BMP", "n001-f-c.tga").
    std::string tex_name;
    size_t tex_start = 0;
    auto ci_eq4 = [](const uint8_t* p, const char* ext) {
        for (int i = 0; i < 4; ++i) {
            if (std::tolower(static_cast<unsigned char>(p[i])) != ext[i]) return false;
        }
        return true;
    };
    for (size_t off = data.size() >= 4u ? data.size() - 4u : 0u; off >= i_end && off + 4u <= data.size(); --off) {
        const uint8_t* p = data.data() + off;
        if (ci_eq4(p, ".bmp") || ci_eq4(p, ".tga") || ci_eq4(p, ".ntb") || ci_eq4(p, ".ntt")) {
            size_t s = off;
            while (s > i_end && data[s - 1] >= 32 && data[s - 1] < 127) --s;
            if (off + 4u > s + 4u) {
                tex_start = s;
                tex_name.assign(reinterpret_cast<const char*>(data.data() + s), off + 4u - s);
                break;
            }
        }
        if (off == i_end) break;
    }

    MeshSubpart part{};
    part.name = "mes_0";
    part.texture_name = tex_name;
    if (!tex_name.empty()) out.materials.push_back(tex_name);

    // Try full-body bone skinning using v1 + exact u32 bone_ids[nv] ending at tex_start - 8!
    bool skinned = false;
    std::vector<uint32_t> bone_ids;
    if (bone_world_mats != nullptr && !bone_world_mats->empty() && tex_start >= i_end + 8u + static_cast<size_t>(nv) * 4u) {
        const size_t bid_off = tex_start - 8u - static_cast<size_t>(nv) * 4u;
        bool bids_ok = true;
        bone_ids.resize(nv);
        for (uint32_t i = 0; i < nv; ++i) {
            const uint32_t b = ReadU32(data, bid_off + static_cast<size_t>(i) * 4u);
            if (b >= bone_world_mats->size()) { bids_ok = false; break; }
            bone_ids[i] = b;
        }
        skinned = bids_ok;
    }

    // Check if separate per-face UV index table (nf * 3 u32s in [0..n2-1]) sits immediately at i_end!
    const size_t uv_i_off = i_end;
    const size_t uv_i_end = uv_i_off + static_cast<size_t>(nf) * 12u;
    bool has_uv_indices = false;
    if (uv_i_end <= data.size()) {
        has_uv_indices = true;
        for (uint32_t k = 0; k < nf * 3u; ++k) {
            if (ReadU32(data, uv_i_off + static_cast<size_t>(k) * 4u) >= n2) {
                has_uv_indices = false;
                break;
            }
        }
    }

    // Build per-vertex skinned positions/normals in v1 space (or v2 fallback when unskinned).
    std::vector<Vertex3D> base_verts(nv);
    std::vector<uint8_t> is_zero(nv, 0u);
    for (uint32_t i = 0; i < nv; ++i) {
        const size_t vo = (skinned || i >= n2) ? (v1_off + static_cast<size_t>(i) * 32u)
                                               : (v2_off + static_cast<size_t>(i) * 32u);
        float rx = ReadF32(data, vo + 0);
        float ry = ReadF32(data, vo + 4);
        float rz = ReadF32(data, vo + 8);
        float rnx = ReadF32(data, vo + 12);
        float rny = ReadF32(data, vo + 16);
        float rnz = ReadF32(data, vo + 20);
        const float tu = ReadF32(data, vo + 24);
        const float tv = ReadF32(data, vo + 28);
        if (!LooksFinite(rx) || !LooksFinite(ry) || !LooksFinite(rz)) {
            error = ".mes non-finite vertex";
            return false;
        }
        if (skinned) {
            const auto& m = (*bone_world_mats)[bone_ids[i]];
            const float wx = rx * m[0] + ry * m[4] + rz * m[8] + m[12];
            const float wy = rx * m[1] + ry * m[5] + rz * m[9] + m[13];
            const float wz = rx * m[2] + ry * m[6] + rz * m[10] + m[14];
            const float nx = rnx * m[0] + rny * m[4] + rnz * m[8];
            const float ny = rnx * m[1] + rny * m[5] + rnz * m[9];
            const float nz = rnx * m[2] + rny * m[6] + rnz * m[10];
            rx = wx; ry = wy; rz = wz;
            rnx = nx; rny = ny; rnz = nz;
        } else if (std::fabs(rx) < 1e-4f && std::fabs(ry) < 1e-4f && std::fabs(rz) < 1e-4f) {
            is_zero[i] = 1u;
        }
        Vertex3D v{};
        // N-Age Z-up (x, y, z) -> D3D Y-up (x, z, y)
        v.px = rx; v.py = rz; v.pz = ry;
        v.nx = std::isfinite(rnx) ? rnx : 0.0f;
        v.ny = std::isfinite(rnz) ? rnz : 1.0f;
        v.nz = std::isfinite(rny) ? rny : 0.0f;
        if (!has_uv_indices && i < n2) {
            const float uv_u = ReadF32(data, v2_off + static_cast<size_t>(i) * 32u + 24u);
            const float uv_v = ReadF32(data, v2_off + static_cast<size_t>(i) * 32u + 28u);
            const bool v2_uv_ok = std::isfinite(uv_u) && std::isfinite(uv_v) &&
                                  std::fabs(uv_u) <= 4.0f && std::fabs(uv_v) <= 4.0f;
            v.u = v2_uv_ok ? uv_u : (LooksFinite(tu) ? tu : 0.0f);
            v.v = v2_uv_ok ? uv_v : (LooksFinite(tv) ? tv : 0.0f);
        } else {
            v.u = LooksFinite(tu) ? tu : 0.0f;
            v.v = LooksFinite(tv) ? tv : 0.0f;
        }
        base_verts[i] = v;
    }

    bool first_vert = true;
    if (has_uv_indices) {
        // Emit exact (position_index, uv_index) corners so hair, face & clothing textures map pixel-perfectly!
        part.vertices.reserve(static_cast<size_t>(nf) * 3u);
        part.indices.reserve(static_cast<size_t>(nf) * 3u);
        for (uint32_t k = 0; k < nf; ++k) {
            const uint32_t pa[3] = {
                ReadU32(data, i_off + static_cast<size_t>(k * 3u + 0u) * 4u),
                ReadU32(data, i_off + static_cast<size_t>(k * 3u + 1u) * 4u),
                ReadU32(data, i_off + static_cast<size_t>(k * 3u + 2u) * 4u)
            };
            if (!skinned && (is_zero[pa[0]] || is_zero[pa[1]] || is_zero[pa[2]])) continue;
            for (int c = 0; c < 3; ++c) {
                const uint32_t ui = ReadU32(data, uv_i_off + static_cast<size_t>(k * 3u + static_cast<uint32_t>(c)) * 4u);
                Vertex3D v = base_verts[pa[c]];
                const float uv_u = ReadF32(data, v2_off + static_cast<size_t>(ui) * 32u + 24u);
                const float uv_v = ReadF32(data, v2_off + static_cast<size_t>(ui) * 32u + 28u);
                if (std::isfinite(uv_u) && std::isfinite(uv_v) && std::fabs(uv_u) <= 4.0f && std::fabs(uv_v) <= 4.0f) {
                    v.u = uv_u;
                    v.v = uv_v;
                }
                const uint32_t out_idx = static_cast<uint32_t>(part.vertices.size());
                part.vertices.push_back(v);
                part.indices.push_back(out_idx);
                UpdateBounds(out, v, first_vert);
            }
        }
    } else {
        part.vertices = std::move(base_verts);
        part.indices.reserve(static_cast<size_t>(nf) * 3u);
        for (uint32_t k = 0; k < nf; ++k) {
            const uint32_t a = ReadU32(data, i_off + static_cast<size_t>(k * 3u + 0u) * 4u);
            const uint32_t b = ReadU32(data, i_off + static_cast<size_t>(k * 3u + 1u) * 4u);
            const uint32_t c = ReadU32(data, i_off + static_cast<size_t>(k * 3u + 2u) * 4u);
            if (!skinned && (is_zero[a] || is_zero[b] || is_zero[c])) continue;
            part.indices.push_back(a);
            part.indices.push_back(b);
            part.indices.push_back(c);
            UpdateBounds(out, part.vertices[a], first_vert);
            UpdateBounds(out, part.vertices[b], first_vert);
            UpdateBounds(out, part.vertices[c], first_vert);
        }
    }
    if (part.indices.empty()) {
        error = ".mes no valid triangles";
        return false;
    }
    out.parts.push_back(std::move(part));
    return true;
}

bool ParseSqbFile(std::span<const uint8_t> data, std::vector<SqbRange>& out, std::string& error) {
    out.clear();
    if (data.size() < 4u) {
        error = ".sqb too small";
        return false;
    }
    const uint32_t count = ReadU32(data, 0u);
    if (count == 0u || count > 2048u || data.size() < 4u + static_cast<size_t>(count) * 28u) {
        error = ".sqb invalid header or truncated";
        return false;
    }
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const size_t off = 4u + static_cast<size_t>(i) * 28u;
        out.push_back(SqbRange{ReadU32(data, off), ReadU32(data, off + 4u)});
    }
    return true;
}

bool LoadCharacterPhyPoses(const std::filesystem::path& asset_dir,
                           const std::string& phy_name,
                           const std::string& hel_name,
                           std::span<const float> anim_frames,
                           std::vector<BinMesh3D>& out_poses,
                           std::string& error,
                           int body_variant,
                           std::vector<std::array<float, 16>>* out_rhand_mats) {
    out_poses.clear();
    if (out_rhand_mats) out_rhand_mats->clear();
    const auto cdir = asset_dir / "char";
    const auto phy_path = cdir / phy_name;
    std::vector<uint8_t> phy_bytes;
    if (!ReadFileBytes(phy_path, phy_bytes, error)) return false;

    std::string text(reinterpret_cast<const char*>(phy_bytes.data()), phy_bytes.size());
    std::istringstream iss(text);
    std::string line, section, parsed_hel;
    std::vector<std::string> hairs, faces, bodies, legs, feet;
    bool in_high = true;
    while (std::getline(iss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t s = 0;
        while (s < line.size() && (line[s] == ' ' || line[s] == '\t')) ++s;
        line = line.substr(s);
        if (line.empty()) continue;
        std::string lower = line;
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lower.find("<helpername>") != std::string::npos) { section = "hel"; continue; }
        if (lower.find("<highqualitymesh>") != std::string::npos) { in_high = true; section.clear(); continue; }
        if (lower.find("<mideumqualitymesh>") != std::string::npos ||
            lower.find("<mediumqualitymesh>") != std::string::npos ||
            lower.find("<lowqualitymesh>") != std::string::npos ||
            lower.find("<suitabletexture>") != std::string::npos ||
            lower.find("<textureanimationmaterial>") != std::string::npos) {
            in_high = false;
            section.clear();
            continue;
        }
        if (lower.find("<hair>") != std::string::npos) { section = in_high ? "hair" : "skip"; continue; }
        if (lower.find("<face>") != std::string::npos) { section = in_high ? "face" : "skip"; continue; }
        if (lower.find("<body") != std::string::npos) { section = in_high ? "body" : "skip"; continue; }
        if (lower.find("<leg>") != std::string::npos) { section = in_high ? "leg" : "skip"; continue; }
        if (lower.find("<foot>") != std::string::npos) { section = in_high ? "foot" : "skip"; continue; }
        if (section == "hel" && parsed_hel.empty()) {
            parsed_hel = line;
            section.clear();
        } else if (lower.size() > 4 && lower.substr(lower.size() - 4) == ".mes") {
            if (section == "hair") hairs.push_back(line);
            else if (section == "face") faces.push_back(line);
            else if (section == "body") bodies.push_back(line);
            else if (section == "leg") legs.push_back(line);
            else if (section == "foot") feet.push_back(line);
        }
    }
    std::vector<std::string> mes_files;
    const size_t bv = static_cast<size_t>(std::max(0, body_variant));
    if (!hairs.empty()) mes_files.push_back(hairs[bv % hairs.size()]);
    if (!faces.empty()) mes_files.push_back(faces.front());
    if (!bodies.empty()) mes_files.push_back(bodies[bv % bodies.size()]);
    if (!legs.empty()) mes_files.push_back(legs[bv % legs.size()]);
    if (!feet.empty()) mes_files.push_back(feet[bv % feet.size()]);
    if (mes_files.empty()) {
        error = ".phy listed no high-quality .mes files";
        return false;
    }

    // Read skeleton (.hel) and every .mes file ONCE into RAM!
    HelSkeletonData skel{};
    bool has_skel = false;
    std::string herr;
    for (const auto& cand : {hel_name, parsed_hel}) {
        if (cand.empty()) continue;
        std::vector<uint8_t> hbytes;
        if (ReadFileBytes(cdir / cand, hbytes, herr) && ParseHelSkeletonFull(hbytes, skel, herr)) {
            has_skel = true;
            break;
        }
    }
    struct RawMesPart {
        std::filesystem::path path;
        std::vector<uint8_t> bytes;
        TextureImage cached_tex;
        bool tex_loaded = false;
    };
    std::vector<RawMesPart> raw_parts;
    raw_parts.reserve(mes_files.size());
    for (const auto& mf : mes_files) {
        RawMesPart rp{};
        rp.path = cdir / mf;
        std::string merr;
        if (ReadFileBytes(rp.path, rp.bytes, merr)) raw_parts.push_back(std::move(rp));
    }
    if (raw_parts.empty()) {
        error = "failed reading any .mes from " + phy_name;
        return false;
    }

    int32_t rhand_idx = -1;
    if (has_skel) {
        for (size_t bi = 0; bi < skel.bones.size(); ++bi) {
            std::string bn = skel.bones[bi].name;
            for (char& c : bn) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (bn == "rhand") { rhand_idx = static_cast<int32_t>(bi); break; }
        }
    }

    std::vector<float> fallback_frames = {-1.0f};
    const std::span<const float> use_frames = anim_frames.empty() ? std::span<const float>(fallback_frames) : anim_frames;
    out_poses.reserve(use_frames.size());
    if (out_rhand_mats) out_rhand_mats->reserve(use_frames.size());
    std::vector<std::array<float, 16>> world_mats;
    for (float f : use_frames) {
        if (has_skel) EvaluateHelFrameInterp(skel, f, world_mats);
        BinMesh3D pose{};
        bool first = true;
        for (auto& rp : raw_parts) {
            BinMesh3D part_bm;
            std::string merr;
            if (!ParseMesMesh3D(rp.bytes, part_bm, merr, has_skel ? &world_mats : nullptr)) continue;
            if (!rp.tex_loaded) {
                (void)LoadMeshTextures(rp.path, part_bm);
                if (!part_bm.parts.empty() && !part_bm.parts.front().texture.bgra32.empty()) {
                    rp.cached_tex = part_bm.parts.front().texture;
                }
                rp.tex_loaded = true;
            } else if (!rp.cached_tex.bgra32.empty()) {
                for (auto& p : part_bm.parts) p.texture = rp.cached_tex;
            }
            for (auto& p : part_bm.parts) {
                for (const auto& v : p.vertices) UpdateBounds(pose, v, first);
                pose.parts.push_back(std::move(p));
            }
        }
        if (!pose.parts.empty()) {
            out_poses.push_back(std::move(pose));
            if (out_rhand_mats) {
                if (has_skel && rhand_idx >= 0 && static_cast<size_t>(rhand_idx) < world_mats.size()) {
                    // Convert Z-up bone matrix M to D3D Y-up: S * M * S (where S swaps row/col 1 and 2, exact 0x590DA5!)
                    const auto& m = world_mats[static_cast<size_t>(rhand_idx)];
                    std::array<float, 16> my{
                        m[0],  m[2],  m[1],  0.0f,
                        m[8],  m[10], m[9],  0.0f,
                        m[4],  m[6],  m[5],  0.0f,
                        m[12], m[14], m[13], 1.0f
                    };
                    out_rhand_mats->push_back(my);
                } else {
                    out_rhand_mats->push_back({1,0,0,0, 0,1,0,0, 0,0,1,0, -0.25f,0.85f,-0.05f,1});
                }
            }
        }
    }
    if (out_poses.empty()) {
        error = "failed building any pose from " + phy_name;
        return false;
    }
    return true;
}

bool LoadLiveCharacterRig(const std::filesystem::path& asset_dir,
                          const std::string& phy_name,
                          const std::string& hel_name,
                          LiveCharacterRig& out, std::string& error) {
    out = {};
    out.char_dir = asset_dir / "char";
    std::vector<uint8_t> phy_bytes;
    if (!ReadFileBytes(out.char_dir / phy_name, phy_bytes, error)) return false;

    std::string text(reinterpret_cast<const char*>(phy_bytes.data()), phy_bytes.size());
    std::istringstream iss(text);
    std::string line, section, parsed_hel;
    bool in_high = true;
    while (std::getline(iss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t s = 0;
        while (s < line.size() && (line[s] == ' ' || line[s] == '\t')) ++s;
        line = line.substr(s);
        if (line.empty()) continue;
        std::string lower = line;
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lower.find("<helpername>") != std::string::npos) { section = "hel"; continue; }
        if (lower.find("<highqualitymesh>") != std::string::npos) { in_high = true; section.clear(); continue; }
        if (lower.find("<mideumqualitymesh>") != std::string::npos ||
            lower.find("<mediumqualitymesh>") != std::string::npos ||
            lower.find("<lowqualitymesh>") != std::string::npos ||
            lower.find("<suitabletexture>") != std::string::npos ||
            lower.find("<textureanimationmaterial>") != std::string::npos) {
            in_high = false; section.clear(); continue;
        }
        if (lower.find("<hair>") != std::string::npos) { section = in_high ? "hair" : "skip"; continue; }
        if (lower.find("<face>") != std::string::npos) { section = in_high ? "face" : "skip"; continue; }
        if (lower.find("<body") != std::string::npos) { section = in_high ? "body" : "skip"; continue; }
        if (lower.find("<leg>") != std::string::npos) { section = in_high ? "leg" : "skip"; continue; }
        if (lower.find("<foot>") != std::string::npos) { section = in_high ? "foot" : "skip"; continue; }
        if (section == "hel" && parsed_hel.empty()) {
            parsed_hel = line;
            section.clear();
        } else if (lower.size() > 4 && lower.substr(lower.size() - 4) == ".mes") {
            if (section == "hair") out.hair_files.push_back(line);
            else if (section == "face") out.face_files.push_back(line);
            else if (section == "body") out.body_files.push_back(line);
            else if (section == "leg") out.leg_files.push_back(line);
            else if (section == "foot") out.foot_files.push_back(line);
        }
    }
    bool has_skel = false;
    std::string herr;
    for (const auto& cand : {hel_name, parsed_hel}) {
        if (cand.empty()) continue;
        std::vector<uint8_t> hbytes;
        if (ReadFileBytes(out.char_dir / cand, hbytes, herr) && ParseHelSkeletonFull(hbytes, out.skel, herr)) {
            has_skel = true;
            break;
        }
    }
    if (!has_skel) {
        error = "failed loading .hel for " + phy_name;
        return false;
    }
    for (size_t bi = 0; bi < out.skel.bones.size(); ++bi) {
        std::string bn = out.skel.bones[bi].name;
        for (char& c : bn) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (bn == "rhand") { out.rhand_idx = static_cast<int32_t>(bi); break; }
    }
    const std::string sqb_name = std::filesystem::path(phy_name).stem().string() + ".sqb";
    std::vector<uint8_t> sbytes;
    std::string serr;
    if (ReadFileBytes(out.char_dir / sqb_name, sbytes, serr)) (void)ParseSqbFile(sbytes, out.sqb, serr);
    // Compute exact constant standing ground floor from Idle clip[0].start on foot[0] (or body[0])
    out.standing_min_y = 0.0f;
    if (!out.foot_files.empty()) {
        SkinnedMesPart fp{};
        std::string ferr;
        if (LoadSkinnedMesPart(out.char_dir / out.foot_files.front(), out.skel.bones.size(), fp, ferr)) {
            std::vector<std::array<float, 16>> wm;
            const float idle_f = out.sqb.empty() ? 0.0f : static_cast<float>(out.sqb[0].start);
            EvaluateHelBlend(out.skel, idle_f, idle_f, 0.0f, wm);
            std::vector<Vertex3D> tmp;
            float my = 0.0f;
            SkinMesPart(fp, wm, tmp, &my);
            out.standing_min_y = my;
        }
    }
    out.loaded = true;
    return true;
}

bool LoadSkinnedMesPart(const std::filesystem::path& mes_path,
                        size_t bone_count,
                        SkinnedMesPart& out, std::string& error) {
    out = {};
    std::vector<uint8_t> data;
    if (!ReadFileBytes(mes_path, data, error)) return false;
    if (data.size() < 0x60u) { error = ".mes too small"; return false; }
    const uint32_t nv = ReadU32(data, 0x00);
    const uint32_t nf = ReadU32(data, 0x04);
    const uint32_t n2 = ReadU32(data, 0x08);
    if (nv < 3u || nv > 20000u || nf < 1u || nf > 40000u || n2 < 1u || n2 > 40000u) {
        error = ".mes bad header";
        return false;
    }
    const size_t v1_off = 0x20u;
    const size_t v2_off = v1_off + static_cast<size_t>(nv) * 32u;
    const size_t i_off = v2_off + static_cast<size_t>(n2) * 32u;
    const size_t i_end = i_off + static_cast<size_t>(nf) * 12u;
    if (i_end > data.size()) { error = ".mes truncated"; return false; }
    for (uint32_t k = 0; k < nf * 3u; ++k) {
        if (ReadU32(data, i_off + static_cast<size_t>(k) * 4u) >= nv) {
            error = ".mes index OOB";
            return false;
        }
    }
    std::string tex_name;
    size_t tex_start = 0;
    auto ci_eq4 = [](const uint8_t* p, const char* ext) {
        for (int i = 0; i < 4; ++i) {
            if (std::tolower(static_cast<unsigned char>(p[i])) != ext[i]) return false;
        }
        return true;
    };
    for (size_t off = data.size() >= 4u ? data.size() - 4u : 0u; off >= i_end && off + 4u <= data.size(); --off) {
        const uint8_t* p = data.data() + off;
        if (ci_eq4(p, ".bmp") || ci_eq4(p, ".tga") || ci_eq4(p, ".ntb") || ci_eq4(p, ".ntt")) {
            size_t s = off;
            while (s > i_end && data[s - 1] >= 32 && data[s - 1] < 127) --s;
            if (off + 4u > s + 4u) {
                tex_start = s;
                tex_name.assign(reinterpret_cast<const char*>(data.data() + s), off + 4u - s);
                break;
            }
        }
        if (off == i_end) break;
    }
    if (bone_count == 0u || tex_start < i_end + 8u + static_cast<size_t>(nv) * 4u) {
        error = ".mes missing bone_ids";
        return false;
    }
    const size_t bid_off = tex_start - 8u - static_cast<size_t>(nv) * 4u;
    out.filename = mes_path.filename().string();
    out.texture_name = tex_name;
    out.bind_pos.resize(nv);
    out.bind_nrm.resize(nv);
    out.bone_ids.resize(nv);
    for (uint32_t i = 0; i < nv; ++i) {
        const uint32_t b = ReadU32(data, bid_off + static_cast<size_t>(i) * 4u);
        if (b >= bone_count) { error = ".mes bone_id OOB"; return false; }
        out.bone_ids[i] = b;
        const size_t vo = v1_off + static_cast<size_t>(i) * 32u;
        const float rx = ReadF32(data, vo + 0), ry = ReadF32(data, vo + 4), rz = ReadF32(data, vo + 8);
        const float nx = ReadF32(data, vo + 12), ny = ReadF32(data, vo + 16), nz = ReadF32(data, vo + 20);
        out.bind_pos[i] = {LooksFinite(rx) ? rx : 0.0f, LooksFinite(ry) ? ry : 0.0f, LooksFinite(rz) ? rz : 0.0f};
        out.bind_nrm[i] = {LooksFinite(nx) ? nx : 0.0f, LooksFinite(ny) ? ny : 0.0f, LooksFinite(nz) ? nz : 1.0f};
    }
    const size_t uv_i_off = i_end;
    const size_t uv_i_end = uv_i_off + static_cast<size_t>(nf) * 12u;
    bool has_uv_indices = (uv_i_end <= data.size());
    if (has_uv_indices) {
        for (uint32_t k = 0; k < nf * 3u; ++k) {
            if (ReadU32(data, uv_i_off + static_cast<size_t>(k) * 4u) >= n2) { has_uv_indices = false; break; }
        }
    }
    if (has_uv_indices) {
        out.corners.reserve(static_cast<size_t>(nf) * 3u);
        out.indices.reserve(static_cast<size_t>(nf) * 3u);
        for (uint32_t k = 0; k < nf * 3u; ++k) {
            const uint32_t pi = ReadU32(data, i_off + static_cast<size_t>(k) * 4u);
            const uint32_t ui = ReadU32(data, uv_i_off + static_cast<size_t>(k) * 4u);
            const float tu = ReadF32(data, v2_off + static_cast<size_t>(ui) * 32u + 24u);
            const float tv = ReadF32(data, v2_off + static_cast<size_t>(ui) * 32u + 28u);
            out.corners.push_back({pi, (std::isfinite(tu) && std::fabs(tu) <= 4.0f) ? tu : 0.0f,
                                       (std::isfinite(tv) && std::fabs(tv) <= 4.0f) ? tv : 0.0f});
            out.indices.push_back(k);
        }
    } else {
        out.corners.resize(nv);
        for (uint32_t i = 0; i < nv; ++i) {
            const size_t uo = (i < n2) ? (v2_off + static_cast<size_t>(i) * 32u) : (v1_off + static_cast<size_t>(i) * 32u);
            const float tu = ReadF32(data, uo + 24u), tv = ReadF32(data, uo + 28u);
            out.corners[i] = {i, (std::isfinite(tu) && std::fabs(tu) <= 4.0f) ? tu : 0.0f,
                                 (std::isfinite(tv) && std::fabs(tv) <= 4.0f) ? tv : 0.0f};
        }
        out.indices.resize(static_cast<size_t>(nf) * 3u);
        for (uint32_t k = 0; k < nf * 3u; ++k) out.indices[k] = ReadU32(data, i_off + static_cast<size_t>(k) * 4u);
    }
    // Load sibling texture via LoadMeshTextures helper
    if (!tex_name.empty()) {
        BinMesh3D dummy{};
        MeshSubpart sp{};
        sp.texture_name = tex_name;
        dummy.parts.push_back(std::move(sp));
        if (LoadMeshTextures(mes_path, dummy) && !dummy.parts.empty()) {
            out.texture = std::move(dummy.parts.front().texture);
        }
    }
    return !out.corners.empty() && !out.indices.empty();
}

void SkinMesPart(const SkinnedMesPart& part,
                 const std::vector<std::array<float, 16>>& bone_world_mats,
                 std::vector<Vertex3D>& out_verts,
                 float* out_min_y) {
    const size_t nv = part.bind_pos.size();
    std::vector<std::array<float, 6>> sv(nv);
    float min_y = std::numeric_limits<float>::max();
    for (size_t i = 0; i < nv; ++i) {
        const auto& m = bone_world_mats[part.bone_ids[i]];
        const float rx = part.bind_pos[i][0], ry = part.bind_pos[i][1], rz = part.bind_pos[i][2];
        const float rnx = part.bind_nrm[i][0], rny = part.bind_nrm[i][1], rnz = part.bind_nrm[i][2];
        const float wx = rx * m[0] + ry * m[4] + rz * m[8] + m[12];
        const float wy = rx * m[1] + ry * m[5] + rz * m[9] + m[13];
        const float wz = rx * m[2] + ry * m[6] + rz * m[10] + m[14];
        const float nx = rnx * m[0] + rny * m[4] + rnz * m[8];
        const float ny = rnx * m[1] + rny * m[5] + rnz * m[9];
        const float nz = rnx * m[2] + rny * m[6] + rnz * m[10];
        // Z-up (wx, wy, wz) -> D3D Y-up (wx, wz, wy)
        sv[i] = {wx, wz, wy, nx, nz, ny};
        if (wz < min_y) min_y = wz;
    }
    out_verts.resize(part.corners.size());
    for (size_t k = 0; k < part.corners.size(); ++k) {
        const auto& c = part.corners[k];
        const auto& s = sv[c.v_idx];
        out_verts[k] = Vertex3D{s[0], s[1], s[2], s[3], s[4], s[5], c.u, c.v, 1.0f, 1.0f, 1.0f, 1.0f};
    }
    if (out_min_y) *out_min_y = (min_y < 1e8f) ? min_y : 0.0f;
}

bool LoadCharacterPhyModel(const std::filesystem::path& asset_dir,
                           const std::string& phy_name,
                           const std::string& hel_name,
                           BinMesh3D& out, std::string& error,
                           uint32_t anim_frame,
                           int body_variant) {
    const float f = (anim_frame == 0xFFFFFFFFu) ? -1.0f : static_cast<float>(anim_frame);
    std::vector<BinMesh3D> poses;
    if (!LoadCharacterPhyPoses(asset_dir, phy_name, hel_name, std::span<const float>(&f, 1u), poses, error, body_variant)) {
        return false;
    }
    out = std::move(poses.front());
    return true;
}

bool LoadItemIconMap(const std::filesystem::path& asset_dir,
                     std::unordered_map<uint16_t, ItemIconRef>& out) {
    out.clear();
    const auto itdir = asset_dir / "ItemTable";
    std::error_code ec;
    if (!std::filesystem::is_directory(itdir, ec)) return false;
    std::vector<uint8_t> bytes;
    std::string err;
    for (const auto& entry : std::filesystem::directory_iterator(itdir, ec)) {
        if (!entry.is_regular_file()) continue;
        const std::string fn = entry.path().filename().string();
        std::string fl = fn;
        for (char& c : fl) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (fl.rfind("itemdevide", 0) != 0 || fl.size() < 5 || fl.substr(fl.size() - 4) != ".tbl") continue;
        if (!ReadFileBytes(entry.path(), bytes, err) || bytes.size() < 376u) continue;
        const size_t nrec = bytes.size() / 376u;
        for (size_t i = 0; i < nrec; ++i) {
            const size_t off = i * 376u;
            const uint16_t iid = ReadU16(bytes, off);
            if (iid == 0u) continue;
            // Sheet filename ("item00".."item18") @ +76, 1-based row @ +96 (u32), col @ +100 (u32).
            char sbuf[17]{};
            std::memcpy(sbuf, bytes.data() + off + 76u, 16u);
            for (int k = 0; k < 16; ++k) sbuf[k] = static_cast<char>(std::tolower(static_cast<unsigned char>(sbuf[k])));
            if (std::strncmp(sbuf, "item", 4) != 0 || sbuf[4] < '0' || sbuf[4] > '9' || sbuf[5] < '0' || sbuf[5] > '9') continue;
            const int sheet = (sbuf[4] - '0') * 10 + (sbuf[5] - '0');
            if (sheet < 0 || sheet >= 19) continue;
            const uint32_t row = ReadU32(bytes, off + 96u);
            const uint32_t col = ReadU32(bytes, off + 100u);
            if (row < 1u || row > 8u || col < 1u || col > 8u) continue;
            out[iid] = ItemIconRef{static_cast<uint8_t>(sheet), static_cast<uint8_t>((row - 1u) * 8u + (col - 1u))};
        }
    }
    return !out.empty();
}

bool LoadItemNameTable(const std::filesystem::path& tsv_path,
                       std::unordered_map<uint16_t, std::string>& out_names,
                       std::unordered_map<uint16_t, uint32_t>* out_prices,
                       std::unordered_map<uint16_t, bool>* out_usable,
                       std::unordered_map<uint16_t, uint8_t>* out_body_slot) {
    out_names.clear();
    if (out_prices) out_prices->clear();
    if (out_usable) out_usable->clear();
    if (out_body_slot) out_body_slot->clear();
    std::ifstream f(tsv_path);
    if (!f) return false;
    std::string line;
    if (!std::getline(f, line)) return false; // skip header
    while (std::getline(f, line)) {
        std::vector<std::string_view> cols;
        size_t pos = 0;
        while (pos <= line.size()) {
            const size_t tab = line.find('\t', pos);
            if (tab == std::string::npos) {
                cols.emplace_back(line.data() + pos, line.size() - pos);
                break;
            }
            cols.emplace_back(line.data() + pos, tab - pos);
            pos = tab + 1u;
        }
        if (cols.size() < 2u) continue;
        const int id = std::atoi(std::string(cols[0]).c_str());
        if (id > 0 && id <= 65535 && !cols[1].empty()) {
            const uint16_t uid = static_cast<uint16_t>(id);
            out_names[uid] = std::string(cols[1]);
            if (out_prices && cols.size() >= 3u) {
                (*out_prices)[uid] = static_cast<uint32_t>(std::strtoul(std::string(cols[2]).c_str(), nullptr, 10));
            }
            if (out_body_slot && cols.size() >= 5u) {
                const int bs = std::atoi(std::string(cols[4]).c_str());
                if (bs >= 1 && bs <= 9) (*out_body_slot)[uid] = static_cast<uint8_t>(bs);
            }
            if (out_usable && cols.size() >= 7u) {
                (*out_usable)[uid] = (!cols[6].empty() && cols[6][0] == '1');
            }
        }
    }
    return !out_names.empty();
}

static std::vector<std::string> SplitTsvLine(const std::string& line) {
    std::vector<std::string> cols;
    size_t pos = 0;
    while (pos <= line.size()) {
        const size_t tab = line.find('\t', pos);
        if (tab == std::string::npos) { cols.push_back(line.substr(pos)); break; }
        cols.push_back(line.substr(pos, tab - pos));
        pos = tab + 1u;
    }
    return cols;
}

bool LoadPortalsTable(const std::filesystem::path& tsv_path, std::vector<PortalBox>& out) {
    out.clear();
    std::ifstream f(tsv_path);
    if (!f) return false;
    std::string line;
    if (!std::getline(f, line)) return false;
    while (std::getline(f, line)) {
        const auto c = SplitTsvLine(line);
        if (c.size() < 10u) continue;
        PortalBox p{};
        p.map = static_cast<uint8_t>(std::atoi(c[0].c_str()));
        p.no = static_cast<uint8_t>(std::atoi(c[1].c_str()));
        p.target = static_cast<uint8_t>(std::atoi(c[2].c_str()));
        p.arrival = static_cast<uint8_t>(std::atoi(c[3].c_str()));
        p.x = static_cast<float>(std::atof(c[4].c_str()));
        p.z = static_cast<float>(std::atof(c[5].c_str()));
        p.min_x = static_cast<float>(std::atof(c[6].c_str()));
        p.min_z = static_cast<float>(std::atof(c[7].c_str()));
        p.max_x = static_cast<float>(std::atof(c[8].c_str()));
        p.max_z = static_cast<float>(std::atof(c[9].c_str()));
        if (p.map != 0u && p.no != 0u && p.target != 0u) out.push_back(p);
    }
    return !out.empty();
}

bool LoadStationsTable(const std::filesystem::path& tsv_path, std::vector<StationDef>& out) {
    out.clear();
    std::ifstream f(tsv_path);
    if (!f) return false;
    std::string line;
    if (!std::getline(f, line)) return false;
    while (std::getline(f, line)) {
        const auto c = SplitTsvLine(line);
        if (c.size() < 8u) continue;
        StationDef s{};
        s.npc = c[0];
        s.map = static_cast<uint8_t>(std::atoi(c[1].c_str()));
        s.target = static_cast<uint8_t>(std::atoi(c[2].c_str()));
        s.x = static_cast<float>(std::atof(c[3].c_str()));
        s.z = static_cast<float>(std::atof(c[4].c_str()));
        s.cost = static_cast<uint32_t>(std::strtoul(c[5].c_str(), nullptr, 10));
        s.need_trade = static_cast<uint8_t>(std::atoi(c[6].c_str()));
        s.need_level = static_cast<uint16_t>(std::atoi(c[7].c_str()));
        if (!s.npc.empty() && s.map != 0u) out.push_back(std::move(s));
    }
    return !out.empty();
}

bool LoadSpecialsTable(const std::filesystem::path& tsv_path, std::vector<SpecialDef>& out) {
    out.clear();
    std::ifstream f(tsv_path);
    if (!f) return false;
    std::string line;
    if (!std::getline(f, line)) return false;
    while (std::getline(f, line)) {
        const auto c = SplitTsvLine(line);
        if (c.size() < 17u) continue;
        SpecialDef s{};
        s.skill = static_cast<uint8_t>(std::atoi(c[0].c_str()));
        s.no = static_cast<uint8_t>(std::atoi(c[1].c_str()));
        s.kind = static_cast<uint8_t>(std::atoi(c[2].c_str()));
        s.need_level = static_cast<uint16_t>(std::atoi(c[6].c_str()));
        s.max_level = static_cast<uint8_t>(std::atoi(c[9].c_str()));
        s.sp = static_cast<uint16_t>(std::atoi(c[16].c_str()));
        if (s.no != 0u) out.push_back(s);
    }
    return !out.empty();
}

bool LoadCharacterTable(const std::filesystem::path& asset_dir, std::vector<CharacterTableEntry>& out) {
    out.clear();
    std::vector<uint8_t> bytes;
    std::string err;
    if (!ReadFileBytes(asset_dir / "CharacterData.tbl", bytes, err)) return false;
    TblDocument tbl;
    if (!ParseStringTbl(bytes, tbl, err) || tbl.cols < 3) return false;
    out.reserve(tbl.rows.size());
    for (size_t r = 1u; r < tbl.rows.size(); ++r) {
        const auto& row = tbl.rows[r];
        if (row.size() < 3u) continue;
        CharacterTableEntry e{};
        e.phy_name = row[1];
        e.hel_name = row[2];
        if (row.size() >= 4u && !row[3].empty()) e.face_list = std::atoi(row[3].c_str());
        out.push_back(std::move(e));
    }
    return !out.empty();
}

bool LoadCharacterModel3D(const std::filesystem::path& asset_dir, const std::string& stem,
                          BinMesh3D& out, std::string& error) {
    out = {};
    const auto cdir = asset_dir / "char";
    std::error_code ec;
    if (!std::filesystem::is_directory(cdir, ec)) {
        error = "char dir not found";
        return false;
    }
    std::vector<std::filesystem::path> chosen;
    for (const auto& entry : std::filesystem::directory_iterator(cdir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const auto ext = entry.path().extension().string();
        if (ext != ".mes" && ext != ".MES") continue;
        const auto fn = entry.path().filename().string();
        if (fn.rfind(stem + "-", 0) != 0) continue;
        // Pick default body (c01/c02/c08) and face (f01) parts for a clean character silhouette.
        if (fn.find("-c01.mes") != std::string::npos || fn.find("-f01.mes") != std::string::npos ||
            fn.find("-c08.mes") != std::string::npos) {
            chosen.push_back(entry.path());
        }
    }
    if (chosen.empty()) {
        // Fallback: take first matching .mes part for this stem.
        for (const auto& entry : std::filesystem::directory_iterator(cdir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const auto fn = entry.path().filename().string();
            if (fn.rfind(stem + "-", 0) == 0 && entry.path().extension() == ".mes") {
                chosen.push_back(entry.path());
                break;
            }
        }
    }
    if (chosen.empty()) {
        error = "no .mes parts for " + stem;
        return false;
    }
    bool first = true;
    for (const auto& mp : chosen) {
        std::vector<uint8_t> bytes;
        std::string err;
        if (!ReadFileBytes(mp, bytes, err)) continue;
        BinMesh3D part_bm;
        if (!ParseMesMesh3D(bytes, part_bm, err)) continue;
        (void)LoadMeshTextures(mp, part_bm);
        for (auto& p : part_bm.parts) {
            for (const auto& v : p.vertices) UpdateBounds(out, v, first);
            out.parts.push_back(std::move(p));
        }
    }
    if (out.parts.empty()) {
        error = "failed parsing .mes parts for " + stem;
        return false;
    }
    return true;
}

} // namespace nage64c
