#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace nage64c {

struct TblDocument {
    int32_t cols = 0;
    int32_t data_rows = 0; // Total rows stored = data_rows + 1 (row 0 is header)
    std::vector<std::vector<std::string>> rows;
};

struct ItemDevideRecordHeader {
    std::string raw_name; // Null-terminated CP949/ASCII prefix from first 64 bytes
    uint32_t item_id = 0; // Diagnostic view if present in record
};

struct ItemDevideTable {
    size_t record_count = 0;
    static constexpr size_t kRecordStride = 376;
    std::vector<std::string> sample_names;
};

struct MapTileAttr {
    uint8_t flags[48]{};
};

struct MapTerrain {
    static constexpr size_t kHeaderSize = 0x134;
    static constexpr size_t kVertexBlockBytes = 144; // 6 vertices * 24B
    static constexpr size_t kAttrBlockBytes = 48;
    static constexpr size_t kTileStride = kVertexBlockBytes + kAttrBlockBytes; // 192B

    uint16_t width = 0;
    uint16_t height = 0;
    float tile_size = 0.0f;
    // Optional decoded preview arrays (populated when decode_tiles == true)
    std::vector<float> tile_nx;
    std::vector<float> tile_ny;
    std::vector<float> tile_nz;
    std::vector<uint8_t> tile_attr0;
};

enum class FifVariant {
    LegacyPath = 0,
    Cdff = 1,
};

struct FifDocument {
    FifVariant variant = FifVariant::LegacyPath;
    std::string source_path;
    uint32_t count_a = 0;
    uint32_t cdff_field_a = 0;
    uint32_t cdff_field_b = 0;
    size_t total_bytes = 0;
};

struct TextureImage {
    uint8_t flag = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    uint8_t bpp = 0;
    uint8_t storage_bytes_per_pixel = 0; // 1 (8bpp indexed), 3, or 4
    // Decoded top-down BGRA32 pixels (populated when decode_pixels == true)
    std::vector<uint8_t> bgra32;
};

struct BinMeshHeader {
    int32_t submesh_count = 0;
    int32_t part_or_frame_count = 0;
    int32_t reserved = 0;
    int32_t version = 0;
    size_t file_size = 0;
};

struct AssetVerifySummary {
    size_t tbl_string_ok = 0;
    size_t tbl_item_ok = 0;
    size_t item_devide_records = 0;
    uint32_t item_total_count_declared = 0;

    size_t map_ok = 0;
    size_t fif_legacy_ok = 0;
    size_t fif_cdff_ok = 0;

    size_t ntb_ok = 0;
    size_t ntb_bpp8 = 0;
    size_t ntb_bpp24 = 0;
    size_t ntb_bpp32 = 0;

    size_t ntt_ok = 0;
    size_t ntt_32 = 0;
    size_t ntt_24_4byte = 0;
    size_t ntt_24_3byte = 0;

    size_t bin_mesh_ok = 0;
    size_t bin_skipped_non_mesh = 0;

    size_t error_count = 0;
    std::vector<std::string> skipped_files;
    std::vector<std::string> errors;

    [[nodiscard]] size_t total_verified() const noexcept {
        return tbl_string_ok + tbl_item_ok + map_ok + fif_legacy_ok + fif_cdff_ok +
               ntb_ok + ntt_ok + bin_mesh_ok;
    }
};

bool ParseStringTbl(std::span<const uint8_t> data, TblDocument& out, std::string& error);
bool ParseItemCountTbl(std::span<const uint8_t> data, uint32_t& out_count, std::string& error);
bool ParseTblFileNameList(std::span<const uint8_t> data, std::vector<uint32_t>& out_ids, std::string& error);
bool ParseItemDevideTbl(std::span<const uint8_t> data, ItemDevideTable& out, std::string& error);

bool ParseMapFile(std::span<const uint8_t> data, MapTerrain& out, std::string& error, bool decode_tiles = false);
bool ParseFifFile(std::span<const uint8_t> data, FifDocument& out, std::string& error);
bool ParseNtbFile(std::span<const uint8_t> data, TextureImage& out, std::string& error, bool decode_pixels = false);
bool ParseNttFile(std::span<const uint8_t> data, TextureImage& out, std::string& error, bool decode_pixels = false);

bool IsNonMeshBin(const std::filesystem::path& path) noexcept;
bool ParseBinMeshHeader(std::span<const uint8_t> data, BinMeshHeader& out, std::string& error);

bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& out, std::string& error);
AssetVerifySummary VerifyAssetDirectory(const std::filesystem::path& root);

} // namespace nage64c
