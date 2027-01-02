#include "nage64c/assets.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>

namespace nage64c {
namespace {

inline uint16_t ReadU16Le(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8u);
}

inline uint32_t ReadU32Le(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8u) |
           (static_cast<uint32_t>(p[2]) << 16u) |
           (static_cast<uint32_t>(p[3]) << 24u);
}

inline int32_t ReadI32Le(const uint8_t* p) noexcept {
    const uint32_t u = ReadU32Le(p);
    int32_t s = 0;
    std::memcpy(&s, &u, sizeof(s));
    return s;
}

inline float ReadF32Le(const uint8_t* p) noexcept {
    float f = 0.0f;
    std::memcpy(&f, p, sizeof(f));
    return f;
}

std::string ToLowerAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

} // namespace

bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& out, std::string& error) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        error = "failed to open file";
        return false;
    }
    const std::ifstream::pos_type end_pos = f.tellg();
    if (end_pos < 0) {
        error = "failed to query file size";
        return false;
    }
    const size_t sz = static_cast<size_t>(end_pos);
    out.resize(sz);
    f.seekg(0, std::ios::beg);
    if (sz > 0 && !f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz))) {
        error = "failed to read file bytes";
        out.clear();
        return false;
    }
    return true;
}

bool ParseStringTbl(std::span<const uint8_t> data, TblDocument& out, std::string& error) {
    out = TblDocument{};
    if (data.size() < 8u) {
        error = "string .tbl too small (< 8 bytes)";
        return false;
    }
    const int32_t cols = ReadI32Le(data.data());
    const int32_t data_rows = ReadI32Le(data.data() + 4u);
    if (cols <= 0 || cols > 4096 || data_rows < 0 || data_rows > 1000000) {
        error = "string .tbl invalid dimensions";
        return false;
    }

    const uint64_t total_rows = static_cast<uint64_t>(data_rows) + 1ULL;
    const uint64_t total_cells = static_cast<uint64_t>(cols) * total_rows;
    if (total_cells > 10000000ULL) {
        error = "string .tbl cell count exceeds limit";
        return false;
    }

    out.cols = cols;
    out.data_rows = data_rows;
    out.rows.resize(static_cast<size_t>(total_rows));

    size_t pos = 8u;
    for (uint64_t r = 0; r < total_rows; ++r) {
        auto& row = out.rows[static_cast<size_t>(r)];
        row.reserve(static_cast<size_t>(cols));
        for (int32_t c = 0; c < cols; ++c) {
            if (pos >= data.size()) {
                error = "string .tbl truncated at cell length";
                return false;
            }
            const uint8_t len = data[pos++];
            if (pos + len > data.size()) {
                error = "string .tbl truncated inside cell data";
                return false;
            }
            std::string cell(len, '\0');
            for (size_t i = 0; i < len; ++i) {
                cell[i] = static_cast<char>(static_cast<uint8_t>(data[pos + i] - 0x64u));
            }
            pos += len;
            row.push_back(std::move(cell));
        }
    }

    if (pos != data.size()) {
        error = "string .tbl has trailing unparsed bytes";
        return false;
    }
    return true;
}

bool ParseItemCountTbl(std::span<const uint8_t> data, uint32_t& out_count, std::string& error) {
    if (data.size() != 4u) {
        error = "count .tbl must be exactly 4 bytes";
        return false;
    }
    out_count = ReadU32Le(data.data());
    return true;
}

bool ParseTblFileNameList(std::span<const uint8_t> data, std::vector<uint32_t>& out_ids, std::string& error) {
    out_ids.clear();
    if (data.empty() || (data.size() % 4u) != 0u) {
        error = "TblFileNameList.tbl size must be non-empty multiple of 4";
        return false;
    }
    const size_t n = data.size() / 4u;
    out_ids.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        out_ids.push_back(ReadU32Le(data.data() + i * 4u));
    }
    return true;
}

bool ParseItemDevideTbl(std::span<const uint8_t> data, ItemDevideTable& out, std::string& error) {
    out = ItemDevideTable{};
    if (data.empty() || (data.size() % ItemDevideTable::kRecordStride) != 0u) {
        error = "ItemDevide*.tbl size must be non-empty multiple of 376 bytes";
        return false;
    }
    out.record_count = data.size() / ItemDevideTable::kRecordStride;
    const size_t sample_n = std::min<size_t>(out.record_count, 4u);
    out.sample_names.reserve(sample_n);
    for (size_t i = 0; i < sample_n; ++i) {
        const uint8_t* rec = data.data() + i * ItemDevideTable::kRecordStride;
        size_t len = 0;
        while (len < 64u && rec[len] != 0u) {
            ++len;
        }
        out.sample_names.emplace_back(reinterpret_cast<const char*>(rec), len);
    }
    return true;
}

bool ParseMapFile(std::span<const uint8_t> data, MapTerrain& out, std::string& error, bool decode_tiles) {
    out = MapTerrain{};
    if (data.size() < MapTerrain::kHeaderSize) {
        error = ".MAP smaller than 0x134 header";
        return false;
    }
    out.width = ReadU16Le(data.data() + 0x80u);
    out.height = ReadU16Le(data.data() + 0x82u);
    out.tile_size = ReadF32Le(data.data() + 0x84u);

    if (out.width == 0u || out.height == 0u) {
        error = ".MAP has zero width or height";
        return false;
    }
    const uint64_t tile_count = static_cast<uint64_t>(out.width) * static_cast<uint64_t>(out.height);
    const uint64_t expected_size = static_cast<uint64_t>(MapTerrain::kHeaderSize) +
                                   tile_count * static_cast<uint64_t>(MapTerrain::kTileStride);
    if (data.size() != expected_size) {
        error = ".MAP size mismatch against 0x134 + w*h*192";
        return false;
    }

    if (decode_tiles) {
        const size_t count = static_cast<size_t>(tile_count);
        out.tile_nx.resize(count);
        out.tile_ny.resize(count);
        out.tile_nz.resize(count);
        out.tile_attr0.resize(count);
        const uint8_t* vbase = data.data() + MapTerrain::kHeaderSize;
        const uint8_t* abase = vbase + count * MapTerrain::kVertexBlockBytes;
        for (size_t i = 0; i < count; ++i) {
            const uint8_t* tile_v = vbase + i * MapTerrain::kVertexBlockBytes;
            out.tile_nx[i] = ReadF32Le(tile_v + 0u);
            out.tile_ny[i] = ReadF32Le(tile_v + 4u);
            out.tile_nz[i] = ReadF32Le(tile_v + 8u);
            out.tile_attr0[i] = abase[i * MapTerrain::kAttrBlockBytes];
        }
    }
    return true;
}

bool ParseFifFile(std::span<const uint8_t> data, FifDocument& out, std::string& error) {
    out = FifDocument{};
    out.total_bytes = data.size();
    if (data.size() < 12u) {
        error = ".fif smaller than 12 bytes";
        return false;
    }
    if (data[0] == 'C' && data[1] == 'D' && data[2] == 'F' && data[3] == 'F') {
        out.variant = FifVariant::Cdff;
        out.cdff_field_a = ReadU32Le(data.data() + 4u);
        out.cdff_field_b = ReadU32Le(data.data() + 8u);
        return true;
    }

    // Legacy path-headed .fif:
    // Real C:\Nage9-Test64\map\*.fif store a 128B null-terminated source path followed by
    // [u32 count_a @ 128] and count_a * 32B placement records. Also tolerate 260B zero-padded paths.
    if (data.size() < 132u) {
        error = "legacy .fif smaller than 132 bytes";
        return false;
    }
    const void* nul = std::memchr(data.data(), 0, 128u);
    if (nul == nullptr) {
        // Fallback check for 260B MAX_PATH string header
        if (data.size() < 260u || std::memchr(data.data(), 0, 260u) == nullptr) {
            error = "legacy .fif missing null terminator in path header";
            return false;
        }
        out.variant = FifVariant::LegacyPath;
        const size_t len = static_cast<const uint8_t*>(std::memchr(data.data(), 0, 260u)) - data.data();
        out.source_path.assign(reinterpret_cast<const char*>(data.data()), len);
        return true;
    }

    out.variant = FifVariant::LegacyPath;
    const size_t len = static_cast<const uint8_t*>(nul) - data.data();
    out.source_path.assign(reinterpret_cast<const char*>(data.data()), len);
    out.count_a = ReadU32Le(data.data() + 128u);
    const uint64_t records_end = 132ULL + static_cast<uint64_t>(out.count_a) * 32ULL;
    if (records_end > data.size()) {
        error = "legacy .fif count_a * 32 exceeds file size";
        return false;
    }
    return true;
}

bool ParseNtbFile(std::span<const uint8_t> data, TextureImage& out, std::string& error, bool decode_pixels) {
    out = TextureImage{};
    if (data.size() < 6u) {
        error = ".ntb smaller than 6-byte header";
        return false;
    }
    out.flag = data[0];
    out.width = ReadU16Le(data.data() + 1u);
    out.height = ReadU16Le(data.data() + 3u);
    out.bpp = data[5];
    if (out.width == 0u || out.height == 0u) {
        error = ".ntb has zero dimensions";
        return false;
    }

    const uint64_t pixels = static_cast<uint64_t>(out.width) * static_cast<uint64_t>(out.height);
    uint64_t expected = 0;
    if (out.bpp == 8u) {
        out.storage_bytes_per_pixel = 1u;
        expected = 6ULL + 1024ULL + pixels;
    } else if (out.bpp == 24u) {
        out.storage_bytes_per_pixel = 3u;
        expected = 6ULL + pixels * 3ULL;
    } else if (out.bpp == 32u) {
        out.storage_bytes_per_pixel = 4u;
        expected = 6ULL + pixels * 4ULL;
    } else {
        error = ".ntb unsupported bpp";
        return false;
    }

    if (data.size() != expected) {
        error = ".ntb payload size mismatch";
        return false;
    }

    if (decode_pixels) {
        const size_t px_count = static_cast<size_t>(pixels);
        out.bgra32.resize(px_count * 4u);
        if (out.bpp == 8u) {
            const uint8_t* palette = data.data() + 6u;
            const uint8_t* indices = palette + 1024u;
            for (size_t i = 0; i < px_count; ++i) {
                const uint8_t idx = indices[i];
                const uint8_t* c = palette + static_cast<size_t>(idx) * 4u;
                out.bgra32[i * 4u + 0u] = c[0];
                out.bgra32[i * 4u + 1u] = c[1];
                out.bgra32[i * 4u + 2u] = c[2];
                out.bgra32[i * 4u + 3u] = 255u;
            }
        } else if (out.bpp == 24u) {
            const uint8_t* src = data.data() + 6u;
            for (size_t i = 0; i < px_count; ++i) {
                out.bgra32[i * 4u + 0u] = src[i * 3u + 0u];
                out.bgra32[i * 4u + 1u] = src[i * 3u + 1u];
                out.bgra32[i * 4u + 2u] = src[i * 3u + 2u];
                out.bgra32[i * 4u + 3u] = 255u;
            }
        } else {
            std::memcpy(out.bgra32.data(), data.data() + 6u, px_count * 4u);
        }
    }
    return true;
}

bool ParseNttFile(std::span<const uint8_t> data, TextureImage& out, std::string& error, bool decode_pixels) {
    out = TextureImage{};
    if (data.size() < 6u) {
        error = ".ntt smaller than 6-byte header";
        return false;
    }
    out.flag = data[0];
    out.width = ReadU16Le(data.data() + 1u);
    out.height = ReadU16Le(data.data() + 3u);
    out.bpp = data[5];
    if (out.width == 0u || out.height == 0u) {
        error = ".ntt has zero dimensions";
        return false;
    }

    const uint64_t pixels = static_cast<uint64_t>(out.width) * static_cast<uint64_t>(out.height);
    const uint64_t size4 = 6ULL + pixels * 4ULL;
    const uint64_t size3 = 6ULL + pixels * 3ULL;

    if (out.bpp == 32u && data.size() == size4) {
        out.storage_bytes_per_pixel = 4u;
    } else if (out.bpp == 24u && data.size() == size4) {
        out.storage_bytes_per_pixel = 4u;
    } else if (out.bpp == 24u && data.size() == size3) {
        out.storage_bytes_per_pixel = 3u;
    } else {
        error = ".ntt unsupported bpp or size mismatch";
        return false;
    }

    if (decode_pixels) {
        const size_t px_count = static_cast<size_t>(pixels);
        out.bgra32.resize(px_count * 4u);
        const uint8_t* src = data.data() + 6u;
        if (out.storage_bytes_per_pixel == 4u) {
            // Verified against C:\Nage9-Test64\map\obj\source\spring01.tga vs spring01.ntt:
            // 32-bit .ntt stores pixels in ABGR byte order (alpha first: [A, B, G, R]).
            for (size_t i = 0; i < px_count; ++i) {
                out.bgra32[i * 4u + 0u] = src[i * 4u + 1u]; // B
                out.bgra32[i * 4u + 1u] = src[i * 4u + 2u]; // G
                out.bgra32[i * 4u + 2u] = src[i * 4u + 3u]; // R
                out.bgra32[i * 4u + 3u] = src[i * 4u + 0u]; // A
            }
        } else {
            for (size_t i = 0; i < px_count; ++i) {
                out.bgra32[i * 4u + 0u] = src[i * 3u + 0u];
                out.bgra32[i * 4u + 1u] = src[i * 3u + 1u];
                out.bgra32[i * 4u + 2u] = src[i * 3u + 2u];
                out.bgra32[i * 4u + 3u] = 255u;
            }
        }
    }
    return true;
}

bool IsNonMeshBin(const std::filesystem::path& path) noexcept {
    const std::string name = ToLowerAscii(path.filename().string());
    static constexpr std::array<const char*, 6> kNonMeshNames = {
        "data.bin", "nagesys.bin", "filter.bin", "nfilter.bin", "rj.bin", "skell.bin"
    };
    for (const char* non : kNonMeshNames) {
        if (name == non) return true;
    }
    return false;
}

bool ParseBinMeshHeader(std::span<const uint8_t> data, BinMeshHeader& out, std::string& error) {
    out = BinMeshHeader{};
    out.file_size = data.size();
    if (data.size() < 16u) {
        error = "mesh .bin smaller than 16-byte header";
        return false;
    }
    out.submesh_count = ReadI32Le(data.data() + 0u);
    out.part_or_frame_count = ReadI32Le(data.data() + 4u);
    out.reserved = ReadI32Le(data.data() + 8u);
    out.version = ReadI32Le(data.data() + 12u);

    if (out.submesh_count <= 0 || out.submesh_count >= 4096) {
        error = "mesh .bin submesh_count out of range";
        return false;
    }
    if (out.part_or_frame_count < 0 || out.part_or_frame_count >= 65536) {
        error = "mesh .bin part_or_frame_count out of range";
        return false;
    }
    if (out.version <= 0) {
        error = "mesh .bin version must be positive";
        return false;
    }
    return true;
}

AssetVerifySummary VerifyAssetDirectory(const std::filesystem::path& root) {
    AssetVerifySummary summary{};
    std::error_code ec;
    if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec)) {
        summary.error_count = 1;
        summary.errors.push_back("Asset root directory does not exist: " + root.string());
        return summary;
    }

    auto record_error = [&](const std::filesystem::path& p, const std::string& msg) {
        ++summary.error_count;
        if (summary.errors.size() < 50u) {
            summary.errors.push_back(p.string() + ": " + msg);
        }
    };

    std::vector<uint8_t> bytes;
    for (std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) {
            ++summary.error_count;
            if (summary.errors.size() < 50u) {
                summary.errors.push_back("directory iteration error: " + ec.message());
            }
            continue;
        }
        if (!it->is_regular_file(ec)) continue;

        const std::filesystem::path& p = it->path();
        const std::string ext = ToLowerAscii(p.extension().string());
        if (ext != ".tbl" && ext != ".map" && ext != ".fif" && ext != ".ntb" && ext != ".ntt" && ext != ".bin") {
            continue;
        }

        std::string err;
        if (!ReadFileBytes(p, bytes, err)) {
            record_error(p, err);
            continue;
        }

        if (ext == ".tbl") {
            const std::string parent = ToLowerAscii(p.parent_path().filename().string());
            const std::string fname = ToLowerAscii(p.filename().string());
            if (parent == "itemtable") {
                if (fname == "itcnt.tbl") {
                    uint32_t cnt = 0;
                    if (ParseItemCountTbl(bytes, cnt, err)) {
                        ++summary.tbl_item_ok;
                        summary.item_total_count_declared = cnt;
                    } else {
                        record_error(p, err);
                    }
                } else if (fname == "tblfilenamecount.tbl") {
                    uint32_t cnt = 0;
                    if (ParseItemCountTbl(bytes, cnt, err)) {
                        ++summary.tbl_item_ok;
                    } else {
                        record_error(p, err);
                    }
                } else if (fname == "tblfilenamelist.tbl") {
                    std::vector<uint32_t> ids;
                    if (ParseTblFileNameList(bytes, ids, err)) {
                        ++summary.tbl_item_ok;
                    } else {
                        record_error(p, err);
                    }
                } else {
                    ItemDevideTable tbl;
                    if (ParseItemDevideTbl(bytes, tbl, err)) {
                        ++summary.tbl_item_ok;
                        summary.item_devide_records += tbl.record_count;
                    } else {
                        record_error(p, err);
                    }
                }
            } else {
                TblDocument doc;
                if (ParseStringTbl(bytes, doc, err)) {
                    ++summary.tbl_string_ok;
                } else {
                    record_error(p, err);
                }
            }
        } else if (ext == ".map") {
            MapTerrain map;
            if (ParseMapFile(bytes, map, err, false)) {
                ++summary.map_ok;
            } else {
                record_error(p, err);
            }
        } else if (ext == ".fif") {
            FifDocument fif;
            if (ParseFifFile(bytes, fif, err)) {
                if (fif.variant == FifVariant::Cdff) ++summary.fif_cdff_ok;
                else ++summary.fif_legacy_ok;
            } else {
                record_error(p, err);
            }
        } else if (ext == ".ntb") {
            TextureImage tex;
            if (ParseNtbFile(bytes, tex, err, false)) {
                ++summary.ntb_ok;
                if (tex.bpp == 8u) ++summary.ntb_bpp8;
                else if (tex.bpp == 24u) ++summary.ntb_bpp24;
                else if (tex.bpp == 32u) ++summary.ntb_bpp32;
            } else {
                record_error(p, err);
            }
        } else if (ext == ".ntt") {
            TextureImage tex;
            if (ParseNttFile(bytes, tex, err, false)) {
                ++summary.ntt_ok;
                if (tex.bpp == 32u) ++summary.ntt_32;
                else if (tex.storage_bytes_per_pixel == 4u) ++summary.ntt_24_4byte;
                else ++summary.ntt_24_3byte;
            } else {
                record_error(p, err);
            }
        } else if (ext == ".bin") {
            if (IsNonMeshBin(p)) {
                ++summary.bin_skipped_non_mesh;
                std::error_code rel_ec;
                const auto rel = std::filesystem::relative(p, root, rel_ec);
                summary.skipped_files.push_back(rel_ec ? p.filename().string() : rel.string());
            } else {
                BinMeshHeader hdr;
                if (ParseBinMeshHeader(bytes, hdr, err)) {
                    ++summary.bin_mesh_ok;
                } else {
                    record_error(p, err);
                }
            }
        }
    }
    return summary;
}

} // namespace nage64c
