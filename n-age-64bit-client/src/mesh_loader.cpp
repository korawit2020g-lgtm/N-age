#include "nage64c/mesh_loader.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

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

    // Parse material table (0x14C = 332B entries starting at 0x44 when valid).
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
        error = "no v101 mesh geometry blocks found";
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

} // namespace nage64c
