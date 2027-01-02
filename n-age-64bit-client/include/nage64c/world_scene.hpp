#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace nage64c {

struct BifEntry {
    uint16_t id = 0;
    std::string eif_name; // e.g. "1ab14.eif"
};

struct ImpPlacement {
    int32_t index = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float rot_y = 0.0f; // radians
    uint16_t building_id = 0;
};

struct WorldSceneData {
    std::unordered_map<uint16_t, std::string> bif_names; // id -> eif_name
    std::vector<ImpPlacement> placements;
};

struct ObstacleDisc {
    float x = 0.0f;
    float z = 0.0f;
    float radius = 0.0f;
    float height = 6.0f;
};

// Clamps (wx, wz) inside map bounds and pushes smoothly outside solid discs (wall-slide).
void ResolveObstacleCollision(float& wx, float& wz, float map_w, float map_h,
                              const std::vector<ObstacleDisc>& obstacles,
                              float actor_pad = 0.8f) noexcept;

// Returns true if the 2D line segment (ax,az)->(bx,bz) intersects any occluder disc.
bool SegmentHitsOccluder(float ax, float az, float bx, float bz,
                         const std::vector<ObstacleDisc>& occluders,
                         float min_height = 2.0f) noexcept;

// Parses map\bif\<map>.bif ("BULIDING_INFORMATION": 0x22 i32 count, 0x26 + count * 82B).
bool ParseBifFile(std::span<const uint8_t> data, std::unordered_map<uint16_t, std::string>& out, std::string& error);

// Parses map\imp\<map>.imp ("IMPORT_INFORMATION": CSV lines idx,x,y,z,rot_y,building_id,...).
bool ParseImpFile(std::string_view text, std::vector<ImpPlacement>& out, std::string& error);

// Loads matching <map>.bif and <map>.imp beside map_path (e.g. map/borbon.MAP).
bool LoadWorldSceneData(const std::filesystem::path& map_path, WorldSceneData& out);

// Resolves a .bif entry name (e.g. "1ab14.eif") to map\obj\<stem>.bin (preferred) or map\eif\<stem>.bin.
std::filesystem::path ResolveBuildingMeshPath(const std::filesystem::path& map_dir, const std::string& eif_name);

} // namespace nage64c
