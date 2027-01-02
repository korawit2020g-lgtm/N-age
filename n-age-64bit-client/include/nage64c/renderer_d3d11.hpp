#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "nage64c/mesh_loader.hpp"
#include "nage64c/net_client.hpp"

namespace nage64c {

struct CameraState {
    float x = 0.0f;
    float y = 26.0f;
    float z = -42.0f;
    float yaw = 0.0f;    // radians
    float pitch = -0.5f; // radians
    float move_speed = 60.0f;
};

struct RenderTestResult {
    bool ok = false;
    bool using_warp = false;
    uint32_t width = 0;
    uint32_t height = 0;
    size_t draw_calls = 0;
    size_t triangles = 0;
    size_t textures_uploaded = 0;
    size_t non_bg_pixels = 0;
    std::string error;
};

// Opens an interactive DirectX 11 3D viewport showing the real N-Age .MAP terrain +
// loaded .bin 3D mesh(es) with real .ntb/.ntt textures.
// Controls: WASD move, Q/E up/down, Shift fast, right-drag look, ESC quit.
int RunD3D11Window(
    const std::filesystem::path& asset_dir,
    const std::filesystem::path& map_path,
    const std::vector<std::filesystem::path>& mesh_paths,
    LiveWorldClient* live = nullptr,
    bool lang_th = false
);

// Renders a single frame offscreen using D3D11 (hardware or WARP fallback),
// writes a 24-bit BMP screenshot to out_bmp, and reports verified pixel/geometry metrics.
RenderTestResult RunD3D11OffscreenTest(
    const std::filesystem::path& map_path,
    const std::vector<std::filesystem::path>& mesh_paths,
    const std::filesystem::path& out_bmp,
    uint32_t width = 1280,
    uint32_t height = 720,
    const LiveSnapshot* live_snap = nullptr,
    bool show_panels = false,
    bool lang_th = false,
    float time_of_day_override = -1.0f,
    int weather_override = 0
);

// Opens a built-in native Win32 Login & Character Select dialog, then launches the
// live D3D11 3D viewport directly (no CLI flags or plaintext passwords in argv).
int RunD3D11UiLauncher(const std::filesystem::path& asset_dir);

// Renders offscreen DX11 full-screen Login (is_charsel=false) or 3D Character Select (is_charsel=true).
bool RunD3D11ScreenPreview(const std::filesystem::path& asset_dir,
                           const std::filesystem::path& out_bmp,
                           bool is_charsel,
                           uint32_t width = 1280,
                           uint32_t height = 720);

} // namespace nage64c
