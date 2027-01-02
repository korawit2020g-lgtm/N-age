#include "nage64c/renderer_d3d11.hpp"
#include "nage64c/world_scene.hpp"

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <unordered_map>

using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace nage64c {
namespace {

constexpr const char* kHlslSource = R"(
cbuffer FrameCB : register(b0) {
    float4x4 gWorldViewProj;
    float4x4 gWorld;
    float4 gSunDir;
    float4 gUseTex; // x = 1 when textured
    float4 gTint;   // RGBA multiplier for entity beacons
};
Texture2D gTex : register(t0);
SamplerState gSamp : register(s0);

struct VSIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};
struct PSIn {
    float4 pos : SV_POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};

PSIn VSMain(VSIn i) {
    PSIn o;
    o.pos = mul(float4(i.pos, 1.0f), gWorldViewProj);
    o.nrm = normalize(mul(float4(i.nrm, 0.0f), gWorld).xyz);
    o.uv = i.uv;
    o.col = i.col;
    return o;
}

float4 PSMain(PSIn i) : SV_TARGET {
    float3 n = normalize(i.nrm);
    float ndl = saturate(dot(n, normalize(gSunDir.xyz)));
    float light = 0.45f + 0.55f * ndl;
    float4 base = i.col * gTint;
    // Tighter alpha-cutout for N-Age .ntt ABGR foliage leaves (no dark fringe).
    if (gUseTex.x > 0.5f) {
        float4 t = gTex.Sample(gSamp, i.uv);
        if (t.a < 0.45f) discard;
        base *= t;
    }
    return float4(saturate(base.rgb * light), 1.0f);
}
)";

struct FrameCB {
    XMFLOAT4X4 wvp;
    XMFLOAT4X4 world;
    XMFLOAT4 sun_dir;
    XMFLOAT4 use_tex;
    XMFLOAT4 tint;
};

struct GpuMesh {
    ComPtr<ID3D11Buffer> vb;
    ComPtr<ID3D11Buffer> ib;
    ComPtr<ID3D11ShaderResourceView> srv;
    uint32_t index_count = 0;
    XMMATRIX world = XMMatrixIdentity();
    bool has_tex = false;
};

struct RendererCtx {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain> swap;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11Texture2D> color_tex;
    ComPtr<ID3D11Texture2D> depth_tex;
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> cb;
    ComPtr<ID3D11SamplerState> samp;
    ComPtr<ID3D11RasterizerState> rs;
    std::vector<GpuMesh> meshes;
    bool using_warp = false;
    uint32_t width = 1280;
    uint32_t height = 720;
    size_t textures_uploaded = 0;
    float map_half_w = 440.0f;
    float map_half_h = 360.0f;
    ComPtr<ID3D11Buffer> marker_vb;
    ComPtr<ID3D11Buffer> marker_ib;
    uint32_t marker_idx_count = 0;
};

void BuildMarkerMesh(RendererCtx& r) {
    // Crisp 3D entity beacon pillar (3.2m wide, 14m tall) tinted per entity kind.
    const float hw = 1.6f, hh = 14.0f;
    const Vertex3D v[] = {
        {-hw, 0, -hw, 0, 0, -1, 0, 0, 1, 1, 1, 1}, {hw, 0, -hw, 0, 0, -1, 1, 0, 1, 1, 1, 1},
        {hw, hh, -hw, 0, 0, -1, 1, 1, 1, 1, 1, 1}, {-hw, hh, -hw, 0, 0, -1, 0, 1, 1, 1, 1, 1},
        {-hw, 0, hw, 0, 0, 1, 0, 0, 1, 1, 1, 1}, {hw, 0, hw, 0, 0, 1, 1, 0, 1, 1, 1, 1},
        {hw, hh, hw, 0, 0, 1, 1, 1, 1, 1, 1, 1}, {-hw, hh, hw, 0, 0, 1, 0, 1, 1, 1, 1, 1},
    };
    const uint32_t idx[] = {
        0,1,2, 0,2,3, 4,6,5, 4,7,6,
        0,3,7, 0,7,4, 1,5,6, 1,6,2,
        3,2,6, 3,6,7
    };
    D3D11_BUFFER_DESC vbd{sizeof(v), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA vsd{v, 0, 0};
    (void)r.dev->CreateBuffer(&vbd, &vsd, &r.marker_vb);
    D3D11_BUFFER_DESC ibd{sizeof(idx), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA isd{idx, 0, 0};
    (void)r.dev->CreateBuffer(&ibd, &isd, &r.marker_ib);
    r.marker_idx_count = static_cast<uint32_t>(std::size(idx));
}

bool CompileShaders(RendererCtx& r, std::string& error) {
    ComPtr<ID3DBlob> vsb, psb, err;
    HRESULT hr = ::D3DCompile(kHlslSource, std::strlen(kHlslSource), "nage64_basic.hlsl", nullptr, nullptr,
                              "VSMain", "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsb, &err);
    if (FAILED(hr)) {
        error = err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize()) : "VS compile failed";
        return false;
    }
    hr = ::D3DCompile(kHlslSource, std::strlen(kHlslSource), "nage64_basic.hlsl", nullptr, nullptr,
                      "PSMain", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psb, &err);
    if (FAILED(hr)) {
        error = err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize()) : "PS compile failed";
        return false;
    }
    if (FAILED(r.dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &r.vs)) ||
        FAILED(r.dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &r.ps))) {
        error = "CreateShader failed";
        return false;
    }
    const D3D11_INPUT_ELEMENT_DESC desc[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    if (FAILED(r.dev->CreateInputLayout(desc, 4, vsb->GetBufferPointer(), vsb->GetBufferSize(), &r.layout))) {
        error = "CreateInputLayout failed";
        return false;
    }
    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(FrameCB);
    cbd.Usage = D3D11_USAGE_DEFAULT;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(r.dev->CreateBuffer(&cbd, nullptr, &r.cb))) {
        error = "CreateBuffer CB failed";
        return false;
    }
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(r.dev->CreateSamplerState(&sd, &r.samp))) {
        error = "CreateSamplerState failed";
        return false;
    }
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE; // legacy N-Age meshes mix CW/CCW winding
    rd.DepthClipEnable = TRUE;
    if (FAILED(r.dev->CreateRasterizerState(&rd, &r.rs))) {
        error = "CreateRasterizerState failed";
        return false;
    }
    return true;
}

bool CreateDepthAndTargets(RendererCtx& r, bool offscreen, std::string& error) {
    r.rtv.Reset();
    r.dsv.Reset();
    r.depth_tex.Reset();
    r.color_tex.Reset();

    if (offscreen) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = r.width;
        td.Height = r.height;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(r.dev->CreateTexture2D(&td, nullptr, &r.color_tex)) ||
            FAILED(r.dev->CreateRenderTargetView(r.color_tex.Get(), nullptr, &r.rtv))) {
            error = "Create offscreen RTV failed";
            return false;
        }
    } else {
        ComPtr<ID3D11Texture2D> back;
        if (FAILED(r.swap->GetBuffer(0, IID_PPV_ARGS(&back))) ||
            FAILED(r.dev->CreateRenderTargetView(back.Get(), nullptr, &r.rtv))) {
            error = "Create swapchain RTV failed";
            return false;
        }
    }
    D3D11_TEXTURE2D_DESC dd{};
    dd.Width = r.width;
    dd.Height = r.height;
    dd.MipLevels = 1;
    dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    dd.SampleDesc.Count = 1;
    dd.Usage = D3D11_USAGE_DEFAULT;
    dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(r.dev->CreateTexture2D(&dd, nullptr, &r.depth_tex)) ||
        FAILED(r.dev->CreateDepthStencilView(r.depth_tex.Get(), nullptr, &r.dsv))) {
        error = "Create DSV failed";
        return false;
    }
    return true;
}

bool InitDevice(RendererCtx& r, HWND hwnd, uint32_t width, uint32_t height, std::string& error) {
    r.width = std::max(width, 64u);
    r.height = std::max(height, 64u);
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got{};
    const bool offscreen = (hwnd == nullptr);

    for (D3D_DRIVER_TYPE dt : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        HRESULT hr = E_FAIL;
        if (offscreen) {
            hr = ::D3D11CreateDevice(nullptr, dt, nullptr, 0, levels, 3, D3D11_SDK_VERSION, &r.dev, &got, &r.ctx);
        } else {
            DXGI_SWAP_CHAIN_DESC scd{};
            scd.BufferCount = 2;
            scd.BufferDesc.Width = r.width;
            scd.BufferDesc.Height = r.height;
            scd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            scd.OutputWindow = hwnd;
            scd.SampleDesc.Count = 1;
            scd.Windowed = TRUE;
            scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
            hr = ::D3D11CreateDeviceAndSwapChain(nullptr, dt, nullptr, 0, levels, 3, D3D11_SDK_VERSION,
                                                 &scd, &r.swap, &r.dev, &got, &r.ctx);
        }
        if (SUCCEEDED(hr)) {
            r.using_warp = (dt == D3D_DRIVER_TYPE_WARP);
            break;
        }
    }
    if (!r.dev) {
        error = "D3D11CreateDevice failed (hardware and WARP)";
        return false;
    }
    const bool ok = CreateDepthAndTargets(r, offscreen, error) && CompileShaders(r, error);
    if (ok) BuildMarkerMesh(r);
    return ok;
}

bool UploadMesh(RendererCtx& r, const MeshSubpart& part, const XMMATRIX& world) {
    if (part.vertices.empty() || part.indices.empty()) return false;
    GpuMesh gm{};
    gm.index_count = static_cast<uint32_t>(part.indices.size());
    gm.world = world;

    D3D11_BUFFER_DESC vbd{};
    vbd.ByteWidth = static_cast<UINT>(part.vertices.size() * sizeof(Vertex3D));
    vbd.Usage = D3D11_USAGE_IMMUTABLE;
    vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vsd{part.vertices.data(), 0, 0};
    if (FAILED(r.dev->CreateBuffer(&vbd, &vsd, &gm.vb))) return false;

    D3D11_BUFFER_DESC ibd{};
    ibd.ByteWidth = static_cast<UINT>(part.indices.size() * sizeof(uint32_t));
    ibd.Usage = D3D11_USAGE_IMMUTABLE;
    ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA isd{part.indices.data(), 0, 0};
    if (FAILED(r.dev->CreateBuffer(&ibd, &isd, &gm.ib))) return false;

    if (!part.texture.bgra32.empty() && part.texture.width > 0 && part.texture.height > 0) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = part.texture.width;
        td.Height = part.texture.height;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA tsd{part.texture.bgra32.data(),
                                   static_cast<UINT>(part.texture.width * 4u), 0};
        ComPtr<ID3D11Texture2D> tex;
        if (SUCCEEDED(r.dev->CreateTexture2D(&td, &tsd, &tex)) &&
            SUCCEEDED(r.dev->CreateShaderResourceView(tex.Get(), nullptr, &gm.srv))) {
            gm.has_tex = true;
            ++r.textures_uploaded;
        }
    }
    r.meshes.push_back(std::move(gm));
    return true;
}

void LoadScene(RendererCtx& r, const std::filesystem::path& map_path,
               const std::vector<std::filesystem::path>& mesh_paths) {
    std::string err;
    std::vector<uint8_t> bytes;
    uint16_t tw = 0, th = 0;
    float ts = 8.0f;
    if (!map_path.empty() && ReadFileBytes(map_path, bytes, err)) {
        MeshSubpart terrain;
        if (BuildTerrainMeshFromMap(bytes, terrain, tw, th, ts, err)) {
            r.map_half_w = static_cast<float>(tw) * ts * 0.5f;
            r.map_half_h = static_cast<float>(th) * ts * 0.5f;
            const auto bmp_path = std::filesystem::path(map_path).replace_extension(".bmp");
            std::string berr;
            std::error_code ec;
            if (std::filesystem::exists(bmp_path, ec)) {
                (void)LoadBmpTexture(bmp_path, terrain.texture, berr);
            }
            UploadMesh(r, terrain, XMMatrixIdentity());
        }
    }

    // Load full world scene objects from <map>.bif + <map>.imp when no explicit --mesh override is given.
    if (mesh_paths.empty() && tw > 0 && th > 0) {
        WorldSceneData scene;
        if (LoadWorldSceneData(map_path, scene)) {
            struct CachedPart {
                ComPtr<ID3D11Buffer> vb;
                ComPtr<ID3D11Buffer> ib;
                ComPtr<ID3D11ShaderResourceView> srv;
                uint32_t index_count = 0;
                bool has_tex = false;
                float min_y = 0.0f;
            };
            std::unordered_map<uint16_t, std::vector<CachedPart>> cache;
            const auto map_dir = map_path.parent_path();
            const float half_w = static_cast<float>(tw) * ts * 0.5f;
            const float half_h = static_cast<float>(th) * ts * 0.5f;
            size_t placed = 0;
            size_t unique_loaded = 0;
            for (const auto& [bid, name] : scene.bif_names) {
                const auto mp = ResolveBuildingMeshPath(map_dir, name);
                if (mp.empty()) continue;
                if (!ReadFileBytes(mp, bytes, err)) continue;
                BinMesh3D bm;
                const bool is_eif = (mp.extension() == ".eif" || mp.extension() == ".EIF");
                const bool parsed = is_eif ? ParseEifMesh3D(bytes, bm, err) : ParseBinMesh3D(bytes, bm, err);
                if (!parsed) continue;
                (void)LoadMeshTextures(mp, bm);
                std::vector<CachedPart> parts;
                for (const auto& part : bm.parts) {
                    if (part.vertices.empty() || part.indices.empty()) continue;
                    const size_t before = r.meshes.size();
                    if (!UploadMesh(r, part, XMMatrixIdentity()) || r.meshes.size() == before) continue;
                    GpuMesh gm = std::move(r.meshes.back());
                    r.meshes.pop_back();
                    parts.push_back(CachedPart{gm.vb, gm.ib, gm.srv, gm.index_count, gm.has_tex, bm.min_y});
                }
                if (!parts.empty()) {
                    cache.emplace(bid, std::move(parts));
                    ++unique_loaded;
                }
            }
            for (const auto& imp : scene.placements) {
                const auto cit = cache.find(imp.building_id);
                if (cit == cache.end()) continue;
                const float wx = imp.x - half_w;
                const float wz = imp.z - half_h;
                for (const auto& cp : cit->second) {
                    GpuMesh inst{};
                    inst.vb = cp.vb;
                    inst.ib = cp.ib;
                    inst.srv = cp.srv;
                    inst.index_count = cp.index_count;
                    inst.has_tex = cp.has_tex;
                    inst.world = XMMatrixTranslation(0.0f, -cp.min_y, 0.0f) *
                                 XMMatrixRotationY(imp.rot_y) *
                                 XMMatrixTranslation(wx, 0.0f, wz);
                    r.meshes.push_back(std::move(inst));
                }
                ++placed;
            }
            std::printf("[WORLD-SCENE] bif=%zu imp=%zu unique_meshes=%zu placed_instances=%zu total_draws=%zu\n",
                        scene.bif_names.size(), scene.placements.size(), unique_loaded, placed, r.meshes.size());
            std::fflush(stdout);
            return;
        }
    }

    float offset_x = 0.0f;
    for (const auto& mp : mesh_paths) {
        if (!ReadFileBytes(mp, bytes, err)) continue;
        BinMesh3D bm;
        if (!ParseBinMesh3D(bytes, bm, err)) continue;
        (void)LoadMeshTextures(mp, bm);
        // Place each loaded mesh cleanly on y=0 grounded by its bounding box min_y.
        const float cx = 0.5f * (bm.min_x + bm.max_x);
        const float cz = 0.5f * (bm.min_z + bm.max_z);
        const XMMATRIX world = XMMatrixTranslation(offset_x - cx, -bm.min_y, -cz);
        for (const auto& part : bm.parts) UploadMesh(r, part, world);
        offset_x += std::max(16.0f, (bm.max_x - bm.min_x) + 12.0f);
    }
}

void RenderFrame(RendererCtx& r, const CameraState& cam, size_t& out_draws, size_t& out_tris,
                 const LiveSnapshot* live = nullptr) {
    out_draws = 0;
    out_tris = 0;
    const float bg[4] = {0.14f, 0.22f, 0.34f, 1.0f}; // daylight sky tint
    r.ctx->ClearRenderTargetView(r.rtv.Get(), bg);
    r.ctx->ClearDepthStencilView(r.dsv.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

    D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(r.width), static_cast<float>(r.height), 0.0f, 1.0f};
    r.ctx->RSSetViewports(1, &vp);
    r.ctx->RSSetState(r.rs.Get());
    r.ctx->OMSetRenderTargets(1, r.rtv.GetAddressOf(), r.dsv.Get());
    r.ctx->IASetInputLayout(r.layout.Get());
    r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    r.ctx->VSSetShader(r.vs.Get(), nullptr, 0);
    r.ctx->PSSetShader(r.ps.Get(), nullptr, 0);
    r.ctx->PSSetSamplers(0, 1, r.samp.GetAddressOf());

    const XMVECTOR eye = XMVectorSet(cam.x, cam.y, cam.z, 1.0f);
    const float cp = std::cos(cam.pitch);
    const XMVECTOR fwd = XMVectorSet(std::sin(cam.yaw) * cp, std::sin(cam.pitch), std::cos(cam.yaw) * cp, 0.0f);
    const XMMATRIX view = XMMatrixLookToLH(eye, fwd, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    const float aspect = static_cast<float>(r.width) / static_cast<float>(std::max(r.height, 1u));
    const XMMATRIX proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(58.0f), aspect, 0.5f, 4000.0f);
    const XMMATRIX vp_mat = view * proj;

    for (const auto& gm : r.meshes) {
        FrameCB cb{};
        XMStoreFloat4x4(&cb.wvp, XMMatrixTranspose(gm.world * vp_mat));
        XMStoreFloat4x4(&cb.world, XMMatrixTranspose(gm.world));
        cb.sun_dir = XMFLOAT4(0.45f, 0.80f, -0.35f, 0.0f);
        cb.use_tex = XMFLOAT4(gm.has_tex ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
        cb.tint = XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
        r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &cb, 0, 0);
        r.ctx->VSSetConstantBuffers(0, 1, r.cb.GetAddressOf());
        r.ctx->PSSetConstantBuffers(0, 1, r.cb.GetAddressOf());
        ID3D11ShaderResourceView* srvs[1] = {gm.srv.Get()};
        r.ctx->PSSetShaderResources(0, 1, srvs);

        const UINT stride = sizeof(Vertex3D), offset = 0;
        r.ctx->IASetVertexBuffers(0, 1, gm.vb.GetAddressOf(), &stride, &offset);
        r.ctx->IASetIndexBuffer(gm.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        r.ctx->DrawIndexed(gm.index_count, 0, 0);
        ++out_draws;
        out_tris += gm.index_count / 3u;
    }

    // Draw live server entities (gold=self, green=player, cyan=NPC, red=monster).
    if (live != nullptr && live->connected && r.marker_vb && r.marker_ib) {
        auto draw_marker = [&](float ex, float ez, float scale, float cr, float cg, float cb) {
            const XMMATRIX w = XMMatrixScaling(scale, scale, scale) *
                               XMMatrixTranslation(ex - r.map_half_w, 0.0f, ez - r.map_half_h);
            FrameCB mcb{};
            XMStoreFloat4x4(&mcb.wvp, XMMatrixTranspose(w * vp_mat));
            XMStoreFloat4x4(&mcb.world, XMMatrixTranspose(w));
            mcb.sun_dir = XMFLOAT4(0.45f, 0.80f, -0.35f, 0.0f);
            mcb.use_tex = XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
            mcb.tint = XMFLOAT4(cr, cg, cb, 1.0f);
            r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &mcb, 0, 0);
            const UINT stride = sizeof(Vertex3D), offset = 0;
            r.ctx->IASetVertexBuffers(0, 1, r.marker_vb.GetAddressOf(), &stride, &offset);
            r.ctx->IASetIndexBuffer(r.marker_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
            r.ctx->DrawIndexed(r.marker_idx_count, 0, 0);
            ++out_draws;
            out_tris += r.marker_idx_count / 3u;
        };
        draw_marker(live->self_x, live->self_z, 1.5f, 1.0f, 0.85f, 0.1f);
        for (const auto& e : live->entities) {
            if (e.kind == LiveEntityKind::Player) draw_marker(e.x, e.z, 1.3f, 0.2f, 1.0f, 0.3f);
            else if (e.kind == LiveEntityKind::Npc) draw_marker(e.x, e.z, 1.2f, 0.2f, 0.85f, 1.0f);
            else draw_marker(e.x, e.z, 0.9f, 1.0f, 0.2f, 0.2f);
        }
    }
}

bool WriteBmp24(const std::filesystem::path& path, uint32_t w, uint32_t h,
                const uint8_t* bgra, uint32_t row_pitch, size_t& non_bg_pixels) {
    non_bg_pixels = 0;
    const uint32_t out_stride = ((w * 3u + 3u) & ~3u);
    const uint32_t img_bytes = out_stride * h;
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    BITMAPFILEHEADER bfh{};
    bfh.bfType = 0x4D42;
    bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bfh.bfSize = bfh.bfOffBits + img_bytes;
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = static_cast<LONG>(w);
    bih.biHeight = static_cast<LONG>(h); // bottom-up
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = img_bytes;
    f.write(reinterpret_cast<const char*>(&bfh), sizeof(bfh));
    f.write(reinterpret_cast<const char*>(&bih), sizeof(bih));

    std::vector<uint8_t> row(out_stride, 0);
    for (int y = static_cast<int>(h) - 1; y >= 0; --y) {
        const uint8_t* src = bgra + static_cast<size_t>(y) * row_pitch;
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t b = src[x * 4u + 0u];
            const uint8_t g = src[x * 4u + 1u];
            const uint8_t r = src[x * 4u + 2u];
            row[x * 3u + 0u] = b;
            row[x * 3u + 1u] = g;
            row[x * 3u + 2u] = r;
            if (std::abs(static_cast<int>(r) - 36) > 6 ||
                std::abs(static_cast<int>(g) - 56) > 6 ||
                std::abs(static_cast<int>(b) - 87) > 6) {
                ++non_bg_pixels;
            }
        }
        f.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(out_stride));
    }
    return f.good();
}

struct WindowData {
    RendererCtx* r = nullptr;
    bool resized = false;
    uint32_t new_w = 1280;
    uint32_t new_h = 720;
    bool dragging = false;
    POINT last_pt{};
    CameraState cam{};
};

LRESULT CALLBACK D3DWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* wd = reinterpret_cast<WindowData*>(::GetWindowLongPtrA(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE:
        ::SetWindowLongPtrA(hwnd, GWLP_USERDATA,
                            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTA*>(lp)->lpCreateParams));
        return 0;
    case WM_SIZE:
        if (wd) {
            wd->new_w = LOWORD(lp);
            wd->new_h = HIWORD(lp);
            wd->resized = true;
        }
        return 0;
    case WM_RBUTTONDOWN:
        if (wd) { wd->dragging = true; ::GetCursorPos(&wd->last_pt); ::SetCapture(hwnd); }
        return 0;
    case WM_RBUTTONUP:
        if (wd) { wd->dragging = false; ::ReleaseCapture(); }
        return 0;
    case WM_MOUSEMOVE:
        if (wd && wd->dragging) {
            POINT pt{};
            ::GetCursorPos(&pt);
            wd->cam.yaw += static_cast<float>(pt.x - wd->last_pt.x) * 0.006f;
            wd->cam.pitch = std::clamp(wd->cam.pitch - static_cast<float>(pt.y - wd->last_pt.y) * 0.006f, -1.45f, 1.45f);
            wd->last_pt = pt;
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) ::PostQuitMessage(0);
        return 0;
    case WM_DESTROY:
        ::PostQuitMessage(0);
        return 0;
    default:
        return ::DefWindowProcA(hwnd, msg, wp, lp);
    }
}

} // namespace

int RunD3D11Window(
    const std::filesystem::path& asset_dir,
    const std::filesystem::path& map_path,
    const std::vector<std::filesystem::path>& mesh_paths,
    LiveWorldClient* live
) {
    WindowData wd{};
    WNDCLASSA wc{};
    wc.lpfnWndProc = D3DWndProc;
    wc.hInstance = ::GetModuleHandleA(nullptr);
    wc.hCursor = ::LoadCursorA(nullptr, IDC_ARROW);
    wc.lpszClassName = "Nage64D3D11Class";
    ::RegisterClassA(&wc);

    HWND hwnd = ::CreateWindowExA(0, wc.lpszClassName, "N-Age 64-bit Client (D3D11 Prototype)",
                                  WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
                                  1280, 720, nullptr, nullptr, wc.hInstance, &wd);
    if (!hwnd) return 1;

    RendererCtx r{};
    wd.r = &r;
    std::string err;
    if (!InitDevice(r, hwnd, 1280, 720, err)) {
        ::MessageBoxA(hwnd, err.c_str(), "D3D11 Init Failed", MB_OK | MB_ICONERROR);
        return 1;
    }
    LoadScene(r, map_path, mesh_paths);

    auto prev = std::chrono::steady_clock::now();
    auto fps_t = prev;
    int frames = 0;
    MSG msg{};
    bool running = true;
    while (running) {
        while (::PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { running = false; break; }
            ::TranslateMessage(&msg);
            ::DispatchMessageA(&msg);
        }
        if (!running) break;

        if (wd.resized && wd.new_w > 0 && wd.new_h > 0) {
            wd.resized = false;
            r.rtv.Reset();
            r.swap->ResizeBuffers(0, wd.new_w, wd.new_h, DXGI_FORMAT_UNKNOWN, 0);
            r.width = wd.new_w;
            r.height = wd.new_h;
            (void)CreateDepthAndTargets(r, false, err);
        }

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::min(0.1f, std::chrono::duration<float>(now - prev).count());
        prev = now;
        const float spd = wd.cam.move_speed * ((::GetAsyncKeyState(VK_SHIFT) & 0x8000) ? 4.0f : 1.0f) * dt;
        const float sx = std::sin(wd.cam.yaw), cz = std::cos(wd.cam.yaw);
        if (::GetAsyncKeyState('W') & 0x8000) { wd.cam.x += sx * spd; wd.cam.z += cz * spd; }
        if (::GetAsyncKeyState('S') & 0x8000) { wd.cam.x -= sx * spd; wd.cam.z -= cz * spd; }
        if (::GetAsyncKeyState('D') & 0x8000) { wd.cam.x += cz * spd; wd.cam.z -= sx * spd; }
        if (::GetAsyncKeyState('A') & 0x8000) { wd.cam.x -= cz * spd; wd.cam.z += sx * spd; }
        if (::GetAsyncKeyState('E') & 0x8000) wd.cam.y += spd;
        if (::GetAsyncKeyState('Q') & 0x8000) wd.cam.y = std::max(1.0f, wd.cam.y - spd);

        size_t draws = 0, tris = 0;
        const LiveSnapshot snap = live ? live->Snapshot() : LiveSnapshot{};
        RenderFrame(r, wd.cam, draws, tris, live ? &snap : nullptr);
        r.swap->Present(1, 0);
        ++frames;
        if (std::chrono::duration<float>(now - fps_t).count() >= 0.5f) {
            char title[320]{};
            if (live) {
                std::snprintf(title, sizeof(title),
                              "N-Age 64bit D3D11 | %s char=%s lv=%u hp=%u ents=%zu | tris=%zu FPS=%d | WASD+Q/E+RightDrag",
                              snap.status.c_str(), snap.self_name.c_str(), snap.self_lv, snap.self_hp,
                              snap.entities.size(), tris, frames * 2);
            } else {
                std::snprintf(title, sizeof(title),
                              "N-Age 64-bit Client D3D11 | %s | meshes=%zu tex=%zu tris=%zu | pos=(%.0f,%.0f,%.0f) | FPS=%d | WASD+Q/E+RightDrag",
                              asset_dir.filename().string().c_str(), r.meshes.size(), r.textures_uploaded, tris,
                              wd.cam.x, wd.cam.y, wd.cam.z, frames * 2);
            }
            ::SetWindowTextA(hwnd, title);
            frames = 0;
            fps_t = now;
        }
    }
    return 0;
}

RenderTestResult RunD3D11OffscreenTest(
    const std::filesystem::path& map_path,
    const std::vector<std::filesystem::path>& mesh_paths,
    const std::filesystem::path& out_bmp,
    uint32_t width,
    uint32_t height,
    const LiveSnapshot* live_snap
) {
    RenderTestResult res{};
    res.width = width;
    res.height = height;
    RendererCtx r{};
    if (!InitDevice(r, nullptr, width, height, res.error)) return res;
    res.using_warp = r.using_warp;
    LoadScene(r, map_path, mesh_paths);
    res.textures_uploaded = r.textures_uploaded;
    if (r.meshes.empty()) {
        res.error = "no terrain or mesh geometry loaded";
        return res;
    }

    CameraState cam{};
    if (live_snap != nullptr && live_snap->connected) {
        // Frame camera above the live player's real server coordinate in Central City.
        const float px = live_snap->self_x - r.map_half_w;
        const float pz = live_snap->self_z - r.map_half_h;
        cam.x = px - 70.0f;
        cam.y = 65.0f;
        cam.z = pz - 95.0f;
        cam.yaw = std::atan2(px - cam.x, pz - cam.z);
        cam.pitch = -0.46f;
    } else if (mesh_paths.empty()) {
        // Elevated wide view across Central City (borbon)
        cam.x = -120.0f;
        cam.y = 95.0f;
        cam.z = -180.0f;
        cam.yaw = 0.52f;
        cam.pitch = -0.34f;
    } else {
        cam.x = 18.0f;
        cam.y = 14.0f;
        cam.z = -26.0f;
        cam.yaw = -0.58f;
        cam.pitch = -0.32f;
    }
    RenderFrame(r, cam, res.draw_calls, res.triangles, live_snap);

    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = r.width;
    sd.Height = r.height;
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(r.dev->CreateTexture2D(&sd, nullptr, &staging))) {
        res.error = "Create staging texture failed";
        return res;
    }
    r.ctx->CopyResource(staging.Get(), r.color_tex.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(r.ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        res.error = "Map staging texture failed";
        return res;
    }
    const bool wrote = WriteBmp24(out_bmp, r.width, r.height,
                                  static_cast<const uint8_t*>(mapped.pData), mapped.RowPitch, res.non_bg_pixels);
    r.ctx->Unmap(staging.Get(), 0);
    if (!wrote) {
        res.error = "failed writing BMP: " + out_bmp.string();
        return res;
    }
    res.ok = res.triangles > 0 && res.non_bg_pixels > 1000u;
    if (!res.ok) res.error = "rendered image lacked expected geometry pixels";
    return res;
}

} // namespace nage64c
