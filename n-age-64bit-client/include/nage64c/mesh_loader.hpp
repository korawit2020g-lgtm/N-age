#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "nage64c/assets.hpp"

namespace nage64c {

struct Vertex3D {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float nx = 0.0f, ny = 1.0f, nz = 0.0f;
    float u = 0.0f, v = 0.0f;
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
};

struct MeshSubpart {
    std::string name;
    std::string texture_name;
    int32_t material_index = -1;
    std::vector<Vertex3D> vertices;
    std::vector<uint32_t> indices;
    TextureImage texture; // decoded BGRA32 when resolved
};

struct BinMesh3D {
    int32_t version = 0;
    std::vector<std::string> materials; // original filenames (e.g. ob060_01.bmp)
    std::vector<MeshSubpart> parts;
    float min_x = 0.0f, min_y = 0.0f, min_z = 0.0f;
    float max_x = 0.0f, max_y = 0.0f, max_z = 0.0f;
};

// Decodes a real N-Age v101 static .bin mesh (vertices, normals, UVs, indices, material names).
// Returns true if at least one valid textured/geometric mesh part was extracted.
bool ParseBinMesh3D(std::span<const uint8_t> data, BinMesh3D& out, std::string& error);

// Decodes a real N-Age EDIT_INFORMATION (.eif) building mesh (16-bit indices, SoA pos/norm/uv).
bool ParseEifMesh3D(std::span<const uint8_t> data, BinMesh3D& out, std::string& error);

// Decodes a real N-Age character/NPC/monster .mes mesh.
// When bone_world_mats is provided (from ParseHelSkeleton), transforms v1 bone-local vertices
// by each vertex's exact bone index for complete full-body head-to-toe reconstruction.
bool ParseMesMesh3D(std::span<const uint8_t> data, BinMesh3D& out, std::string& error,
                    const std::vector<std::array<float, 16>>* bone_world_mats = nullptr);

struct HelBoneTrack {
    std::string name;
    int32_t parent_idx = -1;
    std::array<float, 16> rest_local{};
    std::vector<std::array<float, 3>> pos_keys;       // per-frame local translation (bones with pf > 0)
    std::vector<std::array<float, 4>> rot_quats;      // per-frame local quaternion (qx, qy, qz, qw)
};

struct HelSkeletonData {
    uint32_t global_frames = 0;
    std::vector<HelBoneTrack> bones;
};

struct SqbRange {
    uint32_t start = 0;
    uint32_t end = 0;
};

// Parses a real N-Age .sqb animation table ([u32 count][count * 28B records]).
bool ParseSqbFile(std::span<const uint8_t> data, std::vector<SqbRange>& out, std::string& error);

// Parses a real N-Age .hel skeletal hierarchy and all per-bone keyframe matrices.
bool ParseHelSkeletonFull(std::span<const uint8_t> data, HelSkeletonData& out, std::string& error);

// Evaluates world-space 4x4 bone matrices for a specific animation frame index.
void EvaluateHelFrame(const HelSkeletonData& skel, uint32_t frame,
                      std::vector<std::array<float, 16>>& out_world_mats);

// Evaluates world-space 4x4 bone matrices with continuous sub-frame SLERP + pose cross-fade blending
// between frame_a (weight 1 - blend_w) and frame_b (weight blend_w).
void EvaluateHelBlend(const HelSkeletonData& skel, float frame_a, float frame_b, float blend_w,
                      std::vector<std::array<float, 16>>& out_world_mats);

// Pre-parsed bind-pose .mes part ready for ultra-fast (<30us) real-time 60/144 FPS CPU skinning!
struct SkinnedMesPart {
    std::string filename;
    std::string texture_name;
    TextureImage texture;
    std::vector<std::array<float, 3>> bind_pos;   // v1 Z-up bind positions (size = nv)
    std::vector<std::array<float, 3>> bind_nrm;   // v1 Z-up bind normals (size = nv)
    std::vector<uint32_t> bone_ids;               // per-v1 bone index (size = nv)
    struct Corner {
        uint32_t v_idx = 0;
        float u = 0.0f;
        float v = 0.0f;
    };
    std::vector<Corner> corners;                  // expanded (pos_idx, uv) vertices matching indices
    std::vector<uint32_t> indices;
};

struct LiveCharacterRig {
    bool loaded = false;
    std::filesystem::path char_dir;
    HelSkeletonData skel;
    int32_t rhand_idx = -1;
    std::vector<SqbRange> sqb;
    std::vector<std::string> hair_files;
    std::vector<std::string> face_files;
    std::vector<std::string> body_files;
    std::vector<std::string> leg_files;
    std::vector<std::string> foot_files;
    float standing_min_y = 0.0f;
};

// Loads .phy part catalog (all 4 hairs, 90 bodies, 84 legs, 85 feet), .hel skeleton, and .sqb clips ONCE.
bool LoadLiveCharacterRig(const std::filesystem::path& asset_dir,
                          const std::string& phy_name,
                          const std::string& hel_name,
                          LiveCharacterRig& out, std::string& error);

// Loads a single bind-pose .mes part (with texture) for real-time 60/144 FPS skinning & hot-swap equip visuals.
bool LoadSkinnedMesPart(const std::filesystem::path& mes_path,
                        size_t bone_count,
                        SkinnedMesPart& out, std::string& error);

// Skins a SkinnedMesPart into D3D Y-up Vertex3D array using live bone world matrices (<10us per part).
void SkinMesPart(const SkinnedMesPart& part,
                 const std::vector<std::array<float, 16>>& bone_world_mats,
                 std::vector<Vertex3D>& out_verts,
                 float* out_min_y = nullptr);

// Parses a real N-Age .hel skeletal hierarchy and computes world-space rest-pose 4x4 matrices.
bool ParseHelSkeleton(std::span<const uint8_t> data, std::vector<std::array<float, 16>>& out_world_mats,
                      std::string& error);

// Loads a full-body character/NPC/monster model via its plain-text .phy descriptor + .hel skeleton.
bool LoadCharacterPhyModel(const std::filesystem::path& asset_dir,
                           const std::string& phy_name,
                           const std::string& hel_name,
                           BinMesh3D& out, std::string& error,
                           uint32_t anim_frame = 0xFFFFFFFFu,
                           int body_variant = 0);

// Fast single-read batch loader: parses .phy/.hel/.mes/textures ONCE and outputs one
// sub-frame SLERP-interpolated BinMesh3D pose per requested float frame (<0 means rest pose).
// Optionally outputs each pose's right-hand bone (rhand) 4x4 matrix in D3D Y-up space for weapon attachment.
bool LoadCharacterPhyPoses(const std::filesystem::path& asset_dir,
                           const std::string& phy_name,
                           const std::string& hel_name,
                           std::span<const float> anim_frames,
                           std::vector<BinMesh3D>& out_poses,
                           std::string& error,
                           int body_variant = 0,
                           std::vector<std::array<float, 16>>* out_rhand_mats = nullptr);

// Loads real item names (and optional prices / usable flags / body equip slot 1..9) from items.tsv.
bool LoadItemNameTable(const std::filesystem::path& tsv_path,
                       std::unordered_map<uint16_t, std::string>& out_names,
                       std::unordered_map<uint16_t, uint32_t>* out_prices = nullptr,
                       std::unordered_map<uint16_t, bool>* out_usable = nullptr,
                       std::unordered_map<uint16_t, uint8_t>* out_body_slot = nullptr);

struct ItemIconRef {
    uint8_t sheet = 0; // item00.ntt .. Item18.ntt
    uint8_t cell = 0;  // 0..63 (row-1)*8 + (col-1)
};

// Loads exact (sheet, cell) icon mapping from ItemTable\ItemDevide*.tbl (376B stride).
bool LoadItemIconMap(const std::filesystem::path& asset_dir,
                     std::unordered_map<uint16_t, ItemIconRef>& out);

struct PortalBox {
    uint8_t map = 0;
    uint8_t no = 0;
    uint8_t target = 0;
    uint8_t arrival = 0;
    float x = 0.0f;
    float z = 0.0f;
    float min_x = 0.0f;
    float min_z = 0.0f;
    float max_x = 0.0f;
    float max_z = 0.0f;
};

struct StationDef {
    std::string npc;
    uint8_t map = 0;
    uint8_t target = 0;
    float x = 0.0f;
    float z = 0.0f;
    uint32_t cost = 0;
    uint8_t need_trade = 0;
    uint16_t need_level = 0;
};

struct SpecialDef {
    uint8_t skill = 0;
    uint8_t no = 0;
    uint16_t need_level = 0;
    uint8_t max_level = 0;
    uint16_t sp = 0;
    uint8_t kind = 0; // 0=atk/buff, 4=aura
};

bool LoadPortalsTable(const std::filesystem::path& tsv_path, std::vector<PortalBox>& out);
bool LoadStationsTable(const std::filesystem::path& tsv_path, std::vector<StationDef>& out);
bool LoadSpecialsTable(const std::filesystem::path& tsv_path, std::vector<SpecialDef>& out);

struct CharacterTableEntry {
    std::string phy_name;
    std::string hel_name;
    int32_t face_list = -1;
};

// Reads CharacterData.tbl (212 rows) mapping 0x0BE5 model byte -> {phy_name, hel_name}.
bool LoadCharacterTable(const std::filesystem::path& asset_dir, std::vector<CharacterTableEntry>& out);

// Loads a character/NPC/monster model's body+face .mes parts and sibling char/source textures.
bool LoadCharacterModel3D(const std::filesystem::path& asset_dir, const std::string& stem,
                          BinMesh3D& out, std::string& error);

// Resolves a material texture name (e.g. "ob060_01.bmp") against sibling source/*.ntb|.ntt|.bmp|.tga
// and decodes it to top-down BGRA32.
bool LoadMeshTextures(const std::filesystem::path& mesh_path, BinMesh3D& mesh);

// Builds a 3D terrain mesh from a real N-Age .MAP file using its tile normals, UVs, and
// baked vertex colors from the 48-byte tile attribute block.
bool BuildTerrainMeshFromMap(std::span<const uint8_t> map_bytes, MeshSubpart& out,
                             uint16_t& out_w, uint16_t& out_h, float& out_tile_size, std::string& error);

// Loads an uncompressed 24-bit or 32-bit Windows .bmp file into top-down BGRA32.
bool LoadBmpTexture(const std::filesystem::path& bmp_path, TextureImage& out, std::string& error);

// Loads an uncompressed 24-bit or 32-bit Truevision .tga file into top-down BGRA32.
bool LoadTgaTexture(const std::filesystem::path& tga_path, TextureImage& out, std::string& error);

} // namespace nage64c
