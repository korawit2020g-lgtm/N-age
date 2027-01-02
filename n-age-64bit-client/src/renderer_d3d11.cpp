#include "nage64c/renderer_d3d11.hpp"
#include "nage64c/world_scene.hpp"

#include <windows.h>
#include <mmsystem.h>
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
    float4x4 gLightVP;
    float4 gSunDir;
    float4 gUseTex;       // x = 1 when textured, y = 1 when additive VFX
    float4 gTint;         // RGBA multiplier (a = alpha for contact shadows/VFX)
    float4 gCamPos;       // xyz = eye world position
    float4 gFogColor;     // rgb = dynamic sky/day-night fog, w = 1 when fog enabled
    float4 gSunColor;     // rgb = directional sun/moon color, w = sun strength
    float4 gAmbientColor; // rgb = hemisphere ambient, w = sky bounce boost
    float4 gLampPos[4];   // xyz = nearest 4 glowing city streetlamps, w = intensity
    float4 gShadowParams; // x = shadow on, y = shadow strength, z = spec power, w = spec strength
};
Texture2D gTex : register(t0);
Texture2D<float> gShadowMap : register(t1);
SamplerState gSamp : register(s0);
SamplerComparisonState gShadowSamp : register(s1);

struct VSIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};
struct PSIn {
    float4 pos  : SV_POSITION;
    float3 nrm  : NORMAL;
    float2 uv   : TEXCOORD0;
    float4 col  : COLOR0;
    float3 wpos : TEXCOORD1;
    float4 lpos : TEXCOORD2;
};

float4 ShadowVS(VSIn i) : SV_POSITION {
    return mul(float4(i.pos, 1.0f), gWorldViewProj);
}

PSIn VSMain(VSIn i) {
    PSIn o;
    o.pos = mul(float4(i.pos, 1.0f), gWorldViewProj);
    o.wpos = mul(float4(i.pos, 1.0f), gWorld).xyz;
    o.nrm = normalize(mul(float4(i.nrm, 0.0f), gWorld).xyz);
    o.uv = i.uv;
    o.col = i.col;
    o.lpos = mul(float4(o.wpos, 1.0f), gLightVP);
    return o;
}

float SampleShadowPCF(float4 lpos) {
    float3 proj = lpos.xyz / max(lpos.w, 1e-5f);
    float2 uv = float2(proj.x * 0.5f + 0.5f, -proj.y * 0.5f + 0.5f);
    if (uv.x <= 0.01f || uv.x >= 0.99f || uv.y <= 0.01f || uv.y >= 0.99f || proj.z <= 0.0f || proj.z >= 1.0f)
        return 1.0f;
    float cmp_z = proj.z - 0.00055f;
    const float texel = 1.0f / 2048.0f;
    float sum = 0.0f;
    [unroll]
    for (int oy = -1; oy <= 1; ++oy) {
        [unroll]
        for (int ox = -1; ox <= 1; ++ox) {
            sum += gShadowMap.SampleCmpLevelZero(gShadowSamp, uv + float2(ox, oy) * texel, cmp_z);
        }
    }
    float pcf = sum * (1.0f / 9.0f);
    // Smooth fade near shadow frustum edges so border is invisible
    float edge = min(min(uv.x, 1.0f - uv.x), min(uv.y, 1.0f - uv.y));
    return lerp(1.0f, pcf, smoothstep(0.01f, 0.08f, edge));
}

float4 PSMain(PSIn i) : SV_TARGET {
    float4 base = i.col * gTint;
    if (gUseTex.y > 0.5f) {
        // Additive/alpha textured 3D particle VFX sprite (true HDR >1.0 for Bloom glow!)
        float4 t = gTex.Sample(gSamp, i.uv);
        float lum = max(t.r, max(t.g, t.b));
        float a = saturate(lum * gTint.a);
        if (a < 0.05f) discard;
        return float4(t.rgb * gTint.rgb * 1.95f, a);
    }
    float3 n = normalize(i.nrm);
    float3 sunL = normalize(gSunDir.xyz);
    float ndl = saturate(dot(n, sunL));
    if (gUseTex.x > 0.5f) {
        float4 t = gTex.Sample(gSamp, i.uv);
        if (t.a < 0.45f) discard;
        base.rgb *= t.rgb;
    }
    float sh = (gShadowParams.x > 0.5f) ? SampleShadowPCF(i.lpos) : 1.0f;
    // Shadows block direct sunlight & shift ambient subtly toward cool sky-bounce tone!
    float sun_vis = lerp(0.10f, 1.0f, sh);
    float3 amb_sh = lerp(float3(0.76f, 0.81f, 0.90f), float3(1.0f, 1.0f, 1.0f), lerp(1.0f - gShadowParams.y, 1.0f, sh));
    float3 light = gAmbientColor.rgb * amb_sh + gSunColor.rgb * (ndl * gSunColor.w * sun_vis) + gAmbientColor.rgb * (saturate(n.y) * gAmbientColor.w * amb_sh);
    // Dynamic warm city streetlamp point-light pools at dusk & night!
    [unroll]
    for (int li = 0; li < 4; ++li) {
        float inten = gLampPos[li].w;
        if (inten > 0.01f) {
            float3 toL = gLampPos[li].xyz - i.wpos;
            float d2 = dot(toL, toL);
            float att = inten / (1.0f + d2 * 0.0085f);
            float ldot = 0.45f + 0.55f * saturate(dot(n, normalize(toL)));
            light += float3(1.0f, 0.78f, 0.42f) * (att * ldot);
        }
    }
    float3 rgb = max(0.0f, base.rgb * light);
    // Crisp Blinn-Phong specular highlight on skyscraper glass, armor & weapons (HDR glint!)
    if (gShadowParams.w > 0.01f && ndl > 0.04f) {
        float3 viewDir = normalize(gCamPos.xyz - i.wpos);
        float3 halfVec = normalize(sunL + viewDir);
        float sp = pow(saturate(dot(n, halfVec)), max(4.0f, gShadowParams.z)) * gShadowParams.w * sh * smoothstep(0.04f, 0.24f, ndl);
        rgb += gSunColor.rgb * sp * 1.25f;
    }
    // Warm golden HDR emissive city skyscraper windows at dusk & night (blooms softly!)
    if (gSunDir.w > 0.15f && gUseTex.x > 0.5f && abs(n.y) < 0.35f && i.wpos.y > 4.2f) {
        float lum = dot(base.rgb, float3(0.299f, 0.587f, 0.114f));
        float win_mask = smoothstep(0.36f, 0.74f, lum) * smoothstep(0.15f, 0.65f, gSunDir.w);
        // Subtle floor-band grid modulation so skyscraper windows sparkle like a living city!
        float band = step(0.25f, frac(i.wpos.y * 0.32f));
        rgb += float3(1.55f, 1.12f, 0.48f) * (win_mask * band * 0.85f);
    }
    if (gFogColor.w > 0.5f) {
        float dist = distance(i.wpos, gCamPos.xyz);
        float fog = saturate((dist - 75.0f) / 290.0f);
        rgb = lerp(rgb, gFogColor.rgb, fog * 0.74f);
    }
    return float4(rgb, base.a);
}
)";

struct FrameCB {
    XMFLOAT4X4 wvp{};
    XMFLOAT4X4 world{};
    XMFLOAT4X4 light_vp{};
    XMFLOAT4 sun_dir{0.45f, 0.80f, -0.35f, 0.0f};
    XMFLOAT4 use_tex{0.0f, 0.0f, 0.0f, 0.0f};
    XMFLOAT4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    XMFLOAT4 cam_pos{0.0f, 10.0f, 0.0f, 1.0f};
    XMFLOAT4 fog_color{0.70f, 0.81f, 0.92f, 0.0f};
    XMFLOAT4 sun_color{1.0f, 0.97f, 0.90f, 0.48f};
    XMFLOAT4 ambient_color{0.52f, 0.55f, 0.62f, 0.22f};
    XMFLOAT4 lamp_pos[4]{};
    XMFLOAT4 shadow_params{0.0f, 0.42f, 24.0f, 0.16f};
};

struct SkyCB {
    XMFLOAT4 sky_params{};  // x = cam_yaw, y = cam_pitch, z = anim_time, w = night_factor
    XMFLOAT4 zenith_col{};  // rgb = top sky tint, w = has_sky_tex
    XMFLOAT4 horizon_col{}; // rgb = horizon/sunset tint, w = sunset_factor
};

struct PostCB {
    XMFLOAT4 params{};   // x = blur_dx, y = blur_dy, z = bloom_strength, w = exposure
    XMFLOAT4 vignette{}; // x = low_hp_pulse (0..1), y = lightning_flash (0..1), z = rain_mood (0..1), w = 0
};

struct GpuMesh {
    ComPtr<ID3D11Buffer> vb;
    ComPtr<ID3D11Buffer> ib;
    ComPtr<ID3D11ShaderResourceView> srv;
    uint32_t index_count = 0;
    XMMATRIX world = XMMatrixIdentity();
    bool has_tex = false;
    bool is_prop = false;
    bool casts_shadow = false;
    float prop_cx = 0.0f;
    float prop_cz = 0.0f;
    float prop_r = 0.0f;
    float sh_x = 0.0f;
    float sh_z = 0.0f;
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
    // Dynamic 2048x2048 PCF real-time shadow map resources!
    ComPtr<ID3D11VertexShader> shadow_vs;
    ComPtr<ID3D11Texture2D> shadow_map_tex;
    ComPtr<ID3D11DepthStencilView> shadow_map_dsv;
    ComPtr<ID3D11ShaderResourceView> shadow_map_srv;
    ComPtr<ID3D11SamplerState> shadow_samp;
    ComPtr<ID3D11RasterizerState> shadow_rs;
    ComPtr<ID3D11VertexShader> hud_vs;
    ComPtr<ID3D11PixelShader> hud_ps;
    ComPtr<ID3D11PixelShader> sky_ps;
    ComPtr<ID3D11Buffer> sky_cb;
    // HDR Offscreen Render Target + Quarter-Res Separable Bloom + ACES Filmic Tone-Mapping!
    ComPtr<ID3D11Texture2D> hdr_tex;
    ComPtr<ID3D11RenderTargetView> hdr_rtv;
    ComPtr<ID3D11ShaderResourceView> hdr_srv;
    ComPtr<ID3D11Texture2D> bloom_tex[2];
    ComPtr<ID3D11RenderTargetView> bloom_rtv[2];
    ComPtr<ID3D11ShaderResourceView> bloom_srv[2];
    uint32_t bloom_w = 320;
    uint32_t bloom_h = 180;
    ComPtr<ID3D11PixelShader> bloom_bright_ps;
    ComPtr<ID3D11PixelShader> bloom_blur_ps;
    ComPtr<ID3D11PixelShader> tonemap_ps;
    ComPtr<ID3D11Buffer> post_cb;
    ComPtr<ID3D11SamplerState> clamp_samp;
    bool shadows_enabled = true;
    bool bloom_enabled = true;
    int bgm_volume = 350;
    int weather_mode = 0;       // 0=Clear, 1=Rain, 2=Thunder Storm
    float lightning_flash = 0.0f;
    ComPtr<ID3D11Buffer> rain_vb;
    ComPtr<ID3D11Buffer> rain_ib;
    uint32_t rain_idx_count = 0;
    ComPtr<ID3D11ShaderResourceView> sky_srv;      // Real N-Age char\source\skybox-bor.ntb clouds!
    ComPtr<ID3D11ShaderResourceView> sky_air_srv;  // Real N-Age char\source\skybox-air.ntb clouds!
    struct LampLight { float wx = 0.0f, wy = 6.5f, wz = 0.0f; };
    std::vector<LampLight> streetlamps;            // Detected city streetlamp bulb positions
    // Real-time 60/144 FPS continuous SLERP skeletal rigs + dynamic VBs for hot-swap equip visuals!
    LiveCharacterRig male_rig;
    LiveCharacterRig female_rig;
    struct DynamicSkinnedSlot {
        std::string loaded_key;
        SkinnedMesPart part;
        ComPtr<ID3D11Buffer> dyn_vb;
        ComPtr<ID3D11Buffer> ib;
        ComPtr<ID3D11ShaderResourceView> srv;
        uint32_t index_count = 0;
        bool has_tex = false;
    };
    DynamicSkinnedSlot hero_dyn[5]; // 0=Hair, 1=Face, 2=Body, 3=Leg, 4=Foot
    DynamicSkinnedSlot remote_dyn[4][5]; // Real-time 60/144 FPS SLERP+Cross-Fade pool for up to 4 remote online players!
    std::array<float, 16> remote_live_rhand[4]{};
    std::vector<Vertex3D> skin_scratch;
    std::vector<std::array<float, 16>> hero_bone_mats;
    std::array<float, 16> hero_live_rhand{1,0,0,0, 0,1,0,0, 0,0,1,0, -0.25f,0.85f,-0.05f,1};
    float hero_live_min_y = 0.0f;
    float time_of_day = 0.36f; // 0..1 (0.0=midnight, 0.25=dawn, 0.50=noon, 0.75=sunset)
    int time_mode = 0;         // 0=Auto cycle, 1=Day, 2=Sunset, 3=Night
    ComPtr<ID3D11BlendState> hud_blend;
    ComPtr<ID3D11BlendState> vfx_blend;
    ComPtr<ID3D11DepthStencilState> hud_dss;
    ComPtr<ID3D11DepthStencilState> vfx_dss;
    ComPtr<ID3D11Texture2D> hud_tex;
    ComPtr<ID3D11ShaderResourceView> hud_srv;
    std::vector<uint8_t> hud_bgra;
    std::vector<GpuMesh> meshes;
    uint8_t loaded_map_id = 1;
    std::unordered_map<uint16_t, std::string> item_names;
    std::unordered_map<uint16_t, uint32_t> item_prices;
    std::unordered_map<uint16_t, bool> item_usable;
    std::unordered_map<uint16_t, uint8_t> item_body_slot;
    std::unordered_map<uint16_t, ItemIconRef> item_icons;
    std::vector<PortalBox> portals;
    std::vector<StationDef> stations;
    std::vector<SpecialDef> specials;
    std::vector<ObstacleDisc> obstacles;
    std::vector<ObstacleDisc> cam_occluders;
    ComPtr<ID3D11Buffer> ring_vb;
    ComPtr<ID3D11Buffer> ring_ib;
    uint32_t ring_idx_count = 0;
    ComPtr<ID3D11Buffer> shadow_vb;
    ComPtr<ID3D11Buffer> shadow_ib;
    uint32_t shadow_idx_count = 0;
    ComPtr<ID3D11Buffer> drop_vb;
    ComPtr<ID3D11Buffer> drop_ib;
    uint32_t drop_idx_count = 0;
    ComPtr<ID3D11Buffer> vfx_vb;
    ComPtr<ID3D11Buffer> vfx_ib;
    ComPtr<ID3D11ShaderResourceView> vfx_srvs[3]; // 0=slash/spark(035-00), 1=aura(036-1), 2=burst(031-01)
    HCURSOR cur_default = nullptr;
    HCURSOR cur_battle = nullptr;
    HCURSOR cur_talk = nullptr;
    HCURSOR cur_active = nullptr;
    TextureImage skill_icon_atlas;
    std::vector<int> valid_skill_cells;
    std::array<TextureImage, 19> item_icon_sheets;
    TextureImage panel_inven_tex;
    TextureImage panel_skill_tex;
    TextureImage panel_bank_tex;
    TextureImage panel_main_tex;
    mutable std::vector<RECT> shop_row_rects;
    mutable std::vector<RECT> station_row_rects;
    mutable std::vector<RECT> skill_row_rects;
    mutable std::vector<uint8_t> skill_row_nos;
    mutable std::array<RECT, 18> bag_row_rects{};
    mutable std::array<RECT, 9> equip_row_rects{};
    mutable std::array<RECT, 5> hotbar_rects{};
    mutable std::array<RECT, 5> quickbar_rects{};
    mutable RECT btn_run_toggle{};
    mutable RECT btn_time_toggle{};
    mutable RECT btn_bot_toggle{};
    mutable RECT btn_weather_toggle{};
    mutable RECT btn_vehicle_toggle{};
    mutable RECT btn_gm_toggle{};
    // GM Control Studio [F10] buttons
    mutable RECT btn_gm_heal{};
    mutable RECT btn_gm_money{};
    mutable RECT btn_gm_lv100{};
    mutable RECT btn_gm_lv200{};
    mutable RECT btn_gm_lv300{};
    mutable RECT btn_gm_item{};
    mutable RECT btn_gm_notice{};
    mutable RECT btn_gm_who{};
    mutable RECT btn_gm_reload{};
    mutable RECT btn_gm_close{};
    mutable std::vector<std::pair<RECT, uint8_t>> gm_warp_rects;
    mutable RECT minimap_rect{};
    mutable RECT btn_worldmap_toggle{};
    mutable RECT worldmap_canvas_rect{};
    mutable RECT btn_worldmap_close{};
    mutable std::array<RECT, 4> btn_stat_plus{};
    mutable RECT btn_heal_hosp{};
    mutable RECT btn_shop_close{};
    mutable RECT btn_station_close{};
    mutable std::vector<std::pair<RECT, uint32_t>> drop_label_rects;
    mutable std::array<RECT, 12> storage_row_rects{};
    mutable std::array<RECT, 8> menu_rects{};
    mutable std::array<RECT, 4> menu2_rects{};
    mutable std::array<RECT, 4> chat_tab_rects{};
    mutable std::vector<RECT> pshop_row_rects;
    mutable RECT btn_trade_start{};
    mutable RECT btn_trade_add{};
    mutable RECT btn_trade_money{};
    mutable RECT btn_trade_ready{};
    mutable RECT btn_trade_cancel{};
    mutable RECT btn_pshop_open{};
    mutable RECT btn_pshop_close{};
    mutable RECT btn_pshop_view{};
    mutable RECT btn_upgrade_go{};
    mutable RECT btn_union_create{};
    mutable RECT btn_union_leave{};
    mutable RECT btn_union_notice{};
    mutable RECT btn_union_refresh{};
    mutable RECT btn_revive{};
    mutable RECT btn_party_invite{};
    mutable RECT btn_party_accept{};
    mutable RECT btn_party_reject{};
    mutable RECT btn_party_leave{};
    mutable RECT btn_bank_dep{};
    mutable RECT btn_bank_wdr{};
    mutable RECT btn_wh_put{};
    mutable RECT btn_esc_resume{};
    mutable RECT btn_esc_fullscreen{};
    mutable RECT btn_esc_bgm{};
    mutable RECT btn_esc_sfx{};
    mutable RECT btn_esc_vol_dn{};
    mutable RECT btn_esc_vol_up{};
    mutable RECT btn_esc_shadows{};
    mutable RECT btn_esc_bloom{};
    mutable RECT btn_esc_lang{};
    mutable RECT btn_esc_exit{};
    struct WorldPoi { std::string label; float x = 0.0f; float z = 0.0f; };
    mutable std::vector<std::pair<RECT, WorldPoi>> worldmap_poi_rects;
    bool using_warp = false;
    uint32_t width = 1280;
    uint32_t height = 720;
    size_t textures_uploaded = 0;
    float map_half_w = 440.0f;
    float map_half_h = 360.0f;
    ComPtr<ID3D11Buffer> marker_vb;
    ComPtr<ID3D11Buffer> marker_ib;
    uint32_t marker_idx_count = 0;
    struct ActorGpuModel {
        std::vector<std::vector<GpuMesh>> poses; // real .hel skeletal keyframe poses!
        std::vector<float> pose_min_y;           // per-pose min_y (debug/reference)
        std::vector<std::array<float, 16>> pose_rhand_mats; // exact bone[29] rhand world matrix (D3D Y-up)
        std::vector<GpuMesh> parts;              // pose 0 alias / static fallback
        float min_y = 0.0f;                      // constant standing ground floor (from pose 0 Idle!)
        float height = 1.8f;
        bool tried = false;
    };
    std::filesystem::path asset_dir;
    std::vector<CharacterTableEntry> char_table;
    std::unordered_map<uint8_t, ActorGpuModel> model_cache;
    ActorGpuModel player_model;
    ActorGpuModel player_female_model;
    ActorGpuModel player_outfits[4]; // real equip[1] 3D suit variants!
    ActorGpuModel npc_model;
    ActorGpuModel npc_pool[4];
    ActorGpuModel mob_model;
    ActorGpuModel mob_pool[4];
    std::vector<GpuMesh> weapon_models[6]; // real item\w_001..w_006.bin meshes
    std::vector<GpuMesh> vehicle_models[3]; // real char\car00..car02.bin 3D cyber vehicles!
    float vehicle_min_y[3]{};
    float vehicle_scale[3]{1.0f, 1.0f, 1.0f};
    float weapon_scale = 1.85f;
    float char_model_scale = 2.0f;
    float anim_time = 0.0f;
    std::vector<uint8_t> minimap_bgra;
    int minimap_w = 0;
    int minimap_h = 0;
    XMMATRIX last_vp = XMMatrixIdentity();
};

bool UploadMesh(RendererCtx& r, const MeshSubpart& part, const XMMATRIX& world);

void UploadPhyModel(RendererCtx& r, const std::filesystem::path& asset_dir,
                    const std::string& phy_name, const std::string& hel_name,
                    RendererCtx::ActorGpuModel& dst, bool animate_poses = false,
                    int body_variant = 0) {
    dst.tried = true;
    dst.parts.clear();
    dst.poses.clear();
    dst.pose_min_y.clear();
    dst.pose_rhand_mats.clear();
    std::vector<float> frames;
    if (animate_poses) {
        // Player (76 SLERP poses): [0..3] Idle, [4..19] Walk(clip7), [20..35] ArmedWalk(clip9),
        //   [36..51] Run(clip8), [52..67] ArmedRun(clip10), [68..72] Attack(clip15), [73..75] Hit/Die(clip3).
        // NPC/Mob (28 SLERP poses): [0..3] Idle(clip0), [4..19] Walk(clip7), [20..24] Attack(clip1), [25..27] Die(clip3).
        const std::string stem = std::filesystem::path(phy_name).stem().string();
        const bool is_player = (!stem.empty() && (stem[0] == 'p' || stem[0] == 'P'));
        const std::string sqb_name = stem + ".sqb";
        std::vector<uint8_t> sbytes;
        std::vector<SqbRange> ranges;
        std::string serr;
        auto sample_loop = [&](float s, float e, int count) {
            const float span = (e > s) ? (e - s) : 0.0f;
            for (int k = 0; k < count; ++k) {
                frames.push_back(s + span * (static_cast<float>(k) / static_cast<float>(count)));
            }
        };
        auto sample_span = [&](float s, float e, int count) {
            const float span = (e > s) ? (e - s) : 0.0f;
            for (int k = 0; k < count; ++k) {
                const float t = (count > 1) ? (static_cast<float>(k) / static_cast<float>(count - 1)) : 0.0f;
                frames.push_back(s + span * t);
            }
        };
        if (ReadFileBytes(asset_dir / "char" / sqb_name, sbytes, serr) && ParseSqbFile(sbytes, ranges, serr) && ranges.size() >= 9u) {
            if (is_player && ranges.size() >= 16u) {
                // Verified original client p00100h/p00200h .sqb layout:
                // [0]=Idle, [7]=Walk, [9]=ArmedWalk, [8]=Run, [10]=ArmedRun, [15]=Attack, [3]=Die.
                const float i0 = static_cast<float>(ranges[0].start),   i1 = static_cast<float>(ranges[0].end);
                const float w0 = static_cast<float>(ranges[7].start),   w1 = static_cast<float>(ranges[7].end);
                const float aw0 = static_cast<float>(ranges[9].start),  aw1 = static_cast<float>(ranges[9].end);
                const float r0 = static_cast<float>(ranges[8].start),   r1 = static_cast<float>(ranges[8].end);
                const float ar0 = static_cast<float>(ranges[10].start), ar1 = static_cast<float>(ranges[10].end);
                const float a0 = static_cast<float>(ranges[15].start),  a1 = static_cast<float>(ranges[15].end);
                const float d0 = static_cast<float>(ranges[3].start),   d1 = static_cast<float>(ranges[3].end);
                sample_loop(i0, i1, 4);
                sample_loop(w0, w1, 16);
                sample_loop(aw0, aw1, 16);
                sample_loop(r0, r1, 16);
                sample_loop(ar0, ar1, 16);
                sample_span(a0, a1, 5);
                sample_span(d0, d1, 3);
                std::printf("[CHAR-SQB] PLAYER %s idle=%.0f..%.0f walk=%.0f..%.0f awalk=%.0f..%.0f run=%.0f..%.0f arun=%.0f..%.0f atk=%.0f..%.0f\n",
                            sqb_name.c_str(), i0, i1, w0, w1, aw0, aw1, r0, r1, ar0, ar1, a0, a1);
            } else {
                // Verified NPC/Monster .sqb layout: [0]=Idle breathing, [7]=Walk, [1]=Attack, [3]=Hit/Die.
                const float i0 = static_cast<float>(ranges[0].start), i1 = static_cast<float>(ranges[0].end);
                const float w0 = static_cast<float>(ranges[7].start), w1 = static_cast<float>(ranges[7].end);
                const float a0 = static_cast<float>(ranges[1].start), a1 = static_cast<float>(ranges[1].end);
                const float d0 = static_cast<float>(ranges[3].start), d1 = static_cast<float>(ranges[3].end);
                sample_loop(i0, i1, 4);
                sample_loop(w0, w1, 16);
                sample_span(a0, a1, 5);
                sample_span(d0, d1, 3);
                std::printf("[CHAR-SQB] MOB/NPC %s idle=%.0f..%.0f walk16=%.0f..%.0f atk=%.0f..%.0f\n",
                            sqb_name.c_str(), i0, i1, w0, w1, a0, a1);
            }
            std::fflush(stdout);
        } else {
            frames = {-1.0f};
        }
    } else {
        frames = {-1.0f};
    }

    std::vector<BinMesh3D> bin_poses;
    std::vector<std::array<float, 16>> rhand_mats;
    std::string err;
    if (!LoadCharacterPhyPoses(asset_dir, phy_name, hel_name, frames, bin_poses, err, body_variant, &rhand_mats)) return;
    for (size_t pi = 0; pi < bin_poses.size(); ++pi) {
        const auto& bm = bin_poses[pi];
        if (pi == 0u) {
            dst.min_y = bm.min_y;
            dst.height = std::max(0.5f, bm.max_y - bm.min_y);
        }
        std::vector<GpuMesh> gpose;
        for (const auto& part : bm.parts) {
            if (part.vertices.empty() || part.indices.empty()) continue;
            const size_t before = r.meshes.size();
            if (UploadMesh(r, part, XMMatrixIdentity()) && r.meshes.size() > before) {
                gpose.push_back(std::move(r.meshes.back()));
                r.meshes.pop_back();
            }
        }
        if (!gpose.empty()) {
            dst.poses.push_back(std::move(gpose));
            dst.pose_min_y.push_back(bm.min_y);
            if (pi < rhand_mats.size()) dst.pose_rhand_mats.push_back(rhand_mats[pi]);
        }
    }
    if (!dst.poses.empty()) {
        dst.parts = dst.poses.front();
        std::printf("[CHAR-PHY] loaded %s (hel=%s) parts=%zu poses=%zu height=%.2fm\n",
                    phy_name.c_str(), hel_name.c_str(), dst.parts.size(), dst.poses.size(), dst.height);
        std::fflush(stdout);
    }
}

void InitActorModels(RendererCtx& r, const std::filesystem::path& asset_dir) {
    r.asset_dir = asset_dir;
    if (asset_dir.empty()) return;
    if (LoadCharacterTable(asset_dir, r.char_table)) {
        std::printf("[CHAR-TABLE] loaded %zu entries from CharacterData.tbl\n", r.char_table.size());
        std::fflush(stdout);
    }
    // Load real item names/prices/usable/equip-slots & world TSV tables from sibling n-age-64bit\dist\data\!
    for (const auto& cand : {
             std::filesystem::path("C:\\Users\\admin\\Documents\\ChatGPT\\N-age\\n-age-64bit\\dist\\data\\items.tsv"),
             asset_dir / "items.tsv",
             asset_dir.parent_path() / "data" / "items.tsv"}) {
        std::error_code ec;
        if (std::filesystem::exists(cand, ec) &&
            LoadItemNameTable(cand, r.item_names, &r.item_prices, &r.item_usable, &r.item_body_slot)) {
            std::printf("[ITEM-TABLE] loaded %zu names, %zu prices, %zu equip slots from %s\n",
                        r.item_names.size(), r.item_prices.size(), r.item_body_slot.size(), cand.string().c_str());
            const auto ddir = cand.parent_path();
            LoadPortalsTable(ddir / "portals.tsv", r.portals);
            LoadStationsTable(ddir / "stations.tsv", r.stations);
            LoadSpecialsTable(ddir / "specials.tsv", r.specials);
            std::printf("[WORLD-TSV] portals=%zu stations=%zu specials=%zu\n",
                        r.portals.size(), r.stations.size(), r.specials.size());
            std::fflush(stdout);
            break;
        }
    }
    if (LoadItemIconMap(asset_dir, r.item_icons)) {
        std::printf("[ITEM-ICONS] mapped %zu exact icons from ItemDevide*.tbl\n", r.item_icons.size());
        std::fflush(stdout);
    }
    // Load real N-Age 9.0 .ntt icon sprite sheets (256x256 BGRA32 = 8x8 grid of 32x32 icons)!
    auto load_atlas = [&](const std::filesystem::path& rel, TextureImage& dst, const char* tag) {
        std::vector<uint8_t> bytes;
        std::string err;
        std::error_code ec;
        const auto p = asset_dir / rel;
        if (!std::filesystem::exists(p, ec)) return;
        std::ifstream f(p, std::ios::binary);
        if (!f) return;
        bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        if (ParseNttFile(bytes, dst, err, true) && !dst.bgra32.empty()) {
            std::printf("[ICONS] loaded %s (%ux%u)\n", tag, dst.width, dst.height);
            std::fflush(stdout);
        }
    };
    load_atlas("interface\\UI\\Info\\Skill\\skill_icon.ntt", r.skill_icon_atlas, "skill_icon.ntt");
    r.valid_skill_cells.clear();
    if (!r.skill_icon_atlas.bgra32.empty() && r.skill_icon_atlas.width >= 32u && r.skill_icon_atlas.height >= 32u) {
        const int cols = static_cast<int>(r.skill_icon_atlas.width / 32u);
        const int rows = static_cast<int>(r.skill_icon_atlas.height / 32u);
        for (int cy = 0; cy < rows; ++cy) {
            for (int cx = 0; cx < cols; ++cx) {
                int colored = 0, dark = 0;
                for (int y = 4; y < 28; y += 3) {
                    for (int x = 4; x < 28; x += 3) {
                        const int py_flip = static_cast<int>(r.skill_icon_atlas.height) - (cy * 32 + 32) + y;
                        const size_t i = (static_cast<size_t>(std::clamp(py_flip, 0, static_cast<int>(r.skill_icon_atlas.height) - 1)) *
                                          r.skill_icon_atlas.width + static_cast<size_t>(cx * 32 + x)) * 4u;
                        const uint8_t b = r.skill_icon_atlas.bgra32[i + 0u];
                        const uint8_t g = r.skill_icon_atlas.bgra32[i + 1u];
                        const uint8_t rr = r.skill_icon_atlas.bgra32[i + 2u];
                        const uint8_t a = r.skill_icon_atlas.bgra32[i + 3u];
                        if (a > 24 && (rr < 232 || g < 232 || b < 232)) {
                            ++colored;
                            if (rr < 180 || g < 180 || b < 180) ++dark;
                        }
                    }
                }
                if (colored >= 8 && dark >= 4) r.valid_skill_cells.push_back(cy * cols + cx);
            }
        }
        std::printf("[ICONS] skill_icon valid non-blank cells=%zu\n", r.valid_skill_cells.size());
        std::fflush(stdout);
    }
    load_atlas("interface\\UI\\Invt\\inven_panel.ntt", r.panel_inven_tex, "inven_panel.ntt");
    load_atlas("interface\\UI\\Info\\Skill\\SkillPanel.ntt", r.panel_skill_tex, "SkillPanel.ntt");
    load_atlas("interface\\UI\\bank_main.ntt", r.panel_bank_tex, "bank_main.ntt");
    load_atlas("interface\\UI\\Main\\MainPanel.ntt", r.panel_main_tex, "MainPanel.ntt");
    size_t loaded_item_sheets = 0;
    for (int idx = 0; idx < 19; ++idx) {
        char buf1[32]{}, buf2[32]{};
        std::snprintf(buf1, sizeof(buf1), "item\\item%02d.ntt", idx);
        std::snprintf(buf2, sizeof(buf2), "item\\Item%02d.ntt", idx);
        load_atlas(buf1, r.item_icon_sheets[static_cast<size_t>(idx)], buf1);
        if (r.item_icon_sheets[static_cast<size_t>(idx)].bgra32.empty()) {
            load_atlas(buf2, r.item_icon_sheets[static_cast<size_t>(idx)], buf2);
        }
        if (!r.item_icon_sheets[static_cast<size_t>(idx)].bgra32.empty()) ++loaded_item_sheets;
    }
    std::printf("[ICONS] loaded %zu/19 item icon sheets\n", loaded_item_sheets);
    std::fflush(stdout);
    // Load real 3D weapon meshes from item\w_001.bin .. w_006.bin for right-hand attachment!
    const char* kWeaponFiles[6] = {
        "item\\w_001.bin", "item\\w_002.bin", "item\\w_003.bin",
        "item\\w_004.bin", "item\\w_005.bin", "item\\w_006.bin"
    };
    for (int wi = 0; wi < 6; ++wi) {
        const auto wp = asset_dir / kWeaponFiles[wi];
        std::vector<uint8_t> wbytes;
        std::string werr;
        BinMesh3D bm;
        if (ReadFileBytes(wp, wbytes, werr) && ParseBinMesh3D(wbytes, bm, werr)) {
            (void)LoadMeshTextures(wp, bm);
            for (const auto& part : bm.parts) {
                if (part.vertices.empty() || part.indices.empty()) continue;
                const size_t before = r.meshes.size();
                if (UploadMesh(r, part, XMMatrixIdentity()) && r.meshes.size() > before) {
                    r.weapon_models[wi].push_back(std::move(r.meshes.back()));
                    r.meshes.pop_back();
                }
            }
            std::printf("[WEAPON-3D] loaded %s parts=%zu\n", kWeaponFiles[wi], r.weapon_models[wi].size());
            std::fflush(stdout);
        }
    }
    // Load real N-Age effect\source\*.ntb particle VFX textures!
    const char* kVfxFiles[3] = {"effect\\source\\035-00.ntb", "effect\\source\\036-1.ntb", "effect\\source\\031-01.ntb"};
    for (int vi = 0; vi < 3; ++vi) {
        const auto vp_f = asset_dir / kVfxFiles[vi];
        std::vector<uint8_t> vb;
        std::string verr;
        TextureImage tex{};
        if (ReadFileBytes(vp_f, vb, verr) && ParseNtbFile(vb, tex, verr, true) && !tex.bgra32.empty()) {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = tex.width; td.Height = tex.height; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA sd{tex.bgra32.data(), static_cast<UINT>(tex.width * 4u), 0};
            ComPtr<ID3D11Texture2D> gtex;
            if (SUCCEEDED(r.dev->CreateTexture2D(&td, &sd, &gtex)) &&
                SUCCEEDED(r.dev->CreateShaderResourceView(gtex.Get(), nullptr, &r.vfx_srvs[vi]))) {
                std::printf("[VFX-TEX] loaded %s (%ux%u)\n", kVfxFiles[vi], tex.width, tex.height);
                std::fflush(stdout);
            }
        }
    }
    // Load real N-Age Win32 mouse cursors from interface\UI\Mouse\*.ntt (32x32 BGRA32)!
    auto make_ntt_cursor = [&](const char* rel) -> HCURSOR {
        std::vector<uint8_t> cb;
        std::string cerr;
        TextureImage img{};
        if (!ReadFileBytes(asset_dir / rel, cb, cerr) || !ParseNttFile(cb, img, cerr, true) ||
            img.width != 32u || img.height != 32u || img.bgra32.size() < 32u * 32u * 4u) return nullptr;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = 32; bmi.bmiHeader.biHeight = -32;
        bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HDC dc = ::GetDC(nullptr);
        HBITMAP hColor = ::CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        ::ReleaseDC(nullptr, dc);
        if (!hColor || !bits) return nullptr;
        std::memcpy(bits, img.bgra32.data(), 32u * 32u * 4u);
        HBITMAP hMask = ::CreateBitmap(32, 32, 1, 1, nullptr);
        ICONINFO ii{};
        ii.fIcon = FALSE; ii.xHotspot = 4; ii.yHotspot = 4;
        ii.hbmMask = hMask; ii.hbmColor = hColor;
        HCURSOR cur = ::CreateIconIndirect(&ii);
        ::DeleteObject(hMask); ::DeleteObject(hColor);
        return cur;
    };
    r.cur_default = make_ntt_cursor("interface\\UI\\Mouse\\mouse.ntt");
    r.cur_battle = make_ntt_cursor("interface\\UI\\Mouse\\battle.ntt");
    r.cur_talk = make_ntt_cursor("interface\\UI\\Mouse\\talk00.ntt");
    r.cur_active = r.cur_default;
    // Load real N-Age skybox cloud textures (skybox-bor.ntb & skybox-air.ntb) for live sky dome!
    auto load_ntb_srv = [&](const char* rel, ComPtr<ID3D11ShaderResourceView>& out_srv) {
        std::vector<uint8_t> sb;
        std::string serr;
        TextureImage tex{};
        if (ReadFileBytes(asset_dir / rel, sb, serr) && ParseNtbFile(sb, tex, serr, true) && !tex.bgra32.empty()) {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = tex.width; td.Height = tex.height; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA sd{tex.bgra32.data(), static_cast<UINT>(tex.width * 4u), 0};
            ComPtr<ID3D11Texture2D> gtex;
            if (SUCCEEDED(r.dev->CreateTexture2D(&td, &sd, &gtex)) &&
                SUCCEEDED(r.dev->CreateShaderResourceView(gtex.Get(), nullptr, &out_srv))) {
                std::printf("[SKYBOX] loaded %s (%ux%u)\n", rel, tex.width, tex.height);
                std::fflush(stdout);
            }
        }
    };
    load_ntb_srv("char\\source\\skybox-bor.ntb", r.sky_srv);
    load_ntb_srv("char\\source\\skybox-air.ntb", r.sky_air_srv);
    // Load live 60/144 FPS continuous SLERP rigs (all 4 hairs, 90 bodies, 84 legs, 85 feet!)
    {
        std::string rerr;
        if (LoadLiveCharacterRig(asset_dir, "p00100h.phy", "p00100h.hel", r.male_rig, rerr)) {
            std::printf("[LIVE-RIG] male p00100h bones=%zu clips=%zu parts=(%zu/%zu/%zu/%zu/%zu) floor=%.3f\n",
                        r.male_rig.skel.bones.size(), r.male_rig.sqb.size(),
                        r.male_rig.hair_files.size(), r.male_rig.face_files.size(),
                        r.male_rig.body_files.size(), r.male_rig.leg_files.size(), r.male_rig.foot_files.size(),
                        r.male_rig.standing_min_y);
        }
        if (LoadLiveCharacterRig(asset_dir, "p00200h.phy", "p00200h.hel", r.female_rig, rerr)) {
            std::printf("[LIVE-RIG] female p00200h bones=%zu clips=%zu parts=(%zu/%zu/%zu/%zu/%zu) floor=%.3f\n",
                        r.female_rig.skel.bones.size(), r.female_rig.sqb.size(),
                        r.female_rig.hair_files.size(), r.female_rig.face_files.size(),
                        r.female_rig.body_files.size(), r.female_rig.leg_files.size(), r.female_rig.foot_files.size(),
                        r.female_rig.standing_min_y);
        }
        std::fflush(stdout);
    }
    // Load real playable human N-Age characters (p00100h Male & p00200h Female: Hair+Face+Body+Leg+Foot!)
    // ALL 4 outfit variants are fully 28-pose animated so wearing any suit never freezes walking!
    UploadPhyModel(r, asset_dir, "p00100h.phy", "p00100h.hel", r.player_model, true, 0);
    if (r.player_model.parts.empty()) UploadPhyModel(r, asset_dir, "n00100h.phy", "n00100h.hel", r.player_model, true, 0);
    UploadPhyModel(r, asset_dir, "p00200h.phy", "p00200h.hel", r.player_female_model, true, 0);
    if (r.player_female_model.parts.empty()) UploadPhyModel(r, asset_dir, "n00200h.phy", "n00200h.hel", r.player_female_model, true, 0);
    r.player_outfits[0] = r.player_model;
    UploadPhyModel(r, asset_dir, "p00100h.phy", "p00100h.hel", r.player_outfits[1], true, 1);
    UploadPhyModel(r, asset_dir, "p00100h.phy", "p00100h.hel", r.player_outfits[2], true, 2);
    UploadPhyModel(r, asset_dir, "p00100h.phy", "p00100h.hel", r.player_outfits[3], true, 3);
    UploadPhyModel(r, asset_dir, "n00300h.phy", "n00300h.hel", r.npc_model, true, 0);
    r.npc_pool[0] = r.npc_model;
    UploadPhyModel(r, asset_dir, "n00800h.phy", "n00800h.hel", r.npc_pool[1], true, 0);
    UploadPhyModel(r, asset_dir, "n00900h.phy", "n00900h.hel", r.npc_pool[2], true, 0);
    UploadPhyModel(r, asset_dir, "n01100h.phy", "n01100h.hel", r.npc_pool[3], true, 0);
    UploadPhyModel(r, asset_dir, "n00500h.phy", "n00500h.hel", r.mob_model, true, 0);
    r.mob_pool[0] = r.mob_model;
    UploadPhyModel(r, asset_dir, "n02300h.phy", "n02300h.hel", r.mob_pool[1], true, 0);
    UploadPhyModel(r, asset_dir, "n03300h.phy", "n03300h.hel", r.mob_pool[2], true, 0);
    UploadPhyModel(r, asset_dir, "n05500h.phy", "n05500h.hel", r.mob_pool[3], true, 0);

    // Load real N-Age 3D mountable Cyber-Motorcycle & Vehicles (mc6-h.bin 8-part bike + car01 + car02)!
    const char* kVehicles[3] = {"char\\mc6-h.bin", "char\\car01.bin", "char\\car02.bin"};
    for (int vi = 0; vi < 3; ++vi) {
        const auto vp = asset_dir / kVehicles[vi];
        std::vector<uint8_t> vb;
        std::string verr;
        BinMesh3D vbm;
        if (!ReadFileBytes(vp, vb, verr) || !ParseBinMesh3D(vb, vbm, verr)) continue;
        (void)LoadMeshTextures(vp, vbm);
        r.vehicle_min_y[vi] = vbm.min_y;
        const float span = std::max({0.5f, vbm.max_x - vbm.min_x, vbm.max_z - vbm.min_z});
        // Auto-normalize vehicle length to ~4.6m in world space so Hero fits sleekly inside/on it!
        r.vehicle_scale[vi] = std::clamp(4.6f / span, 0.25f, 4.5f);
        for (const auto& part : vbm.parts) {
            if (part.vertices.empty() || part.indices.empty()) continue;
            const size_t before = r.meshes.size();
            if (UploadMesh(r, part, XMMatrixIdentity()) && r.meshes.size() > before) {
                r.vehicle_models[vi].push_back(std::move(r.meshes.back()));
                r.meshes.pop_back();
            }
        }
        if (!r.vehicle_models[vi].empty()) {
            std::printf("[VEHICLE-3D] loaded %s parts=%zu span=%.2f scale=%.2f\n",
                        kVehicles[vi], r.vehicle_models[vi].size(), span, r.vehicle_scale[vi]);
            std::fflush(stdout);
        }
    }
}

const char* MapIdToFilename(uint8_t map_id) noexcept {
    switch (map_id) {
        case 1: return "borbon.MAP";
        case 2: return "airbon.MAP";
        case 3: return "libertyland.MAP";
        case 4: return "fforest.MAP";
        case 5: return "lostcity1.MAP";
        case 6: return "lostcity2.MAP";
        case 7: return "field1.MAP";
        case 8: return "crime.map";
        case 9: return "prison.MAP";
        case 10: return "dungeon1-1.MAP";
        case 11: return "dungeon1-2.MAP";
        case 12: return "dungeon2-1.MAP";
        case 13: return "dungeon3-1.MAP";
        case 14: return "dungeon3-2.MAP";
        case 29: return "airbonne.MAP";
        case 30: return "field1.MAP";
        case 31: return "twall1.MAP";
        default: return "borbon.MAP";
    }
}

const char* MapIdToDisplayName(uint8_t map_id, bool th) noexcept {
    switch (map_id) {
        case 1:  return th ? "เซ็นทรัลซิตี้" : "Central City";
        case 2:  return th ? "แอร์บอน" : "Airbon";
        case 3:  return th ? "ลิเบอร์ตี้แลนด์" : "Liberty Land";
        case 4:  return th ? "ป่าต้องห้าม" : "Forbidden Forest";
        case 5:  return th ? "เมืองสาบสูญ 1" : "Lost City 1";
        case 6:  return th ? "เมืองสาบสูญ 2" : "Lost City 2";
        case 7:  return th ? "สนามรบกลาง" : "Central Field";
        case 8:  return th ? "ไครม์ซิตี้" : "Crime City";
        case 9:  return th ? "เรือนจำ" : "Prison";
        case 10: return th ? "ดันเจี้ยน 1-1" : "Dungeon 1-1";
        case 11: return th ? "ดันเจี้ยน 1-2" : "Dungeon 1-2";
        case 12: return th ? "ดันเจี้ยน 2-1" : "Dungeon 2-1";
        case 13: return th ? "ดันเจี้ยน 3-1" : "Dungeon 3-1";
        case 14: return th ? "ดันเจี้ยน 3-2" : "Dungeon 3-2";
        case 15: return th ? "เกาะลึกลับ 1" : "Island K1";
        case 16: return th ? "เกาะลึกลับ 2" : "Island K2";
        case 17: return th ? "เกาะลึกลับ 3" : "Island K3";
        case 19: return th ? "หอคอยทวอล 1" : "Twall 1";
        case 20: return th ? "หอคอยทวอล 2" : "Twall 2";
        case 21: return th ? "หอคอยทวอล 3" : "Twall 3";
        case 22: return th ? "หอคอยทวอล 4" : "Twall 4";
        case 29: return th ? "แอร์บอน (ใหม่)" : "Airbonne";
        case 30: return th ? "ทุ่งเซ็นทรัล 1" : "Central Field 1";
        case 31: return th ? "หอคอยทวอล (บอส)" : "Twall Boss";
        default: return th ? "เซ็นทรัลซิตี้" : "Central City";
    }
}

bool IsBossEntity(const LiveEntity& e) noexcept {
    if (e.kind != LiveEntityKind::Monster) return false;
    if (e.max_hp >= 2000u) return true;
    static const char* kBossWords[] = {"Boss", "BOSS", "Blood", "Dragon", "King", "Lord", "Titan", "Captain", "General", "Emperor"};
    for (const char* kw : kBossWords) {
        if (e.name.find(kw) != std::string::npos) return true;
    }
    return false;
}

const RendererCtx::ActorGpuModel& ResolveEntityModel(RendererCtx& r, const LiveEntity& e) {
    if (e.kind == LiveEntityKind::Player) {
        if ((e.model % 2u) == 1u && !r.player_female_model.parts.empty()) return r.player_female_model;
        const auto& po = r.player_outfits[e.id % 4u];
        return !po.parts.empty() ? po : r.player_model;
    }
    if (e.model < r.char_table.size()) {
        auto& cached = r.model_cache[e.model];
        if (!cached.tried) {
            const auto& row = r.char_table[e.model];
            // Animate ALL CharacterData.tbl models (both NPCs & Monsters!) for a living world!
            UploadPhyModel(r, r.asset_dir, row.phy_name, row.hel_name, cached, true);
        }
        if (!cached.parts.empty()) return cached;
    }
    if (e.kind == LiveEntityKind::Npc) {
        const auto& np = r.npc_pool[(e.model + e.id) % 4u];
        return !np.parts.empty() ? np : r.npc_model;
    }
    const auto& mp = r.mob_pool[(e.model + (e.id % 4u)) % 4u];
    return !mp.parts.empty() ? mp : r.mob_model;
}

// Shared 60/144 FPS continuous SLERP + cross-fade dynamic VB skinner for both Hero & Remote Online Players!
bool UpdateDynamicRigSlots(RendererCtx& r, RendererCtx::DynamicSkinnedSlot slots[5],
                           std::array<float, 16>& out_rhand, float& out_min_y, bool female,
                           uint16_t eq_hair, uint16_t eq_body, uint16_t eq_leg, uint16_t eq_foot,
                           float frame_a, float frame_b, float blend_w) {
    const LiveCharacterRig& rig = (female && r.female_rig.loaded) ? r.female_rig : r.male_rig;
    if (!rig.loaded || rig.skel.bones.empty()) return false;
    auto pick = [](const std::vector<std::string>& list, uint16_t item_id) -> std::string {
        if (list.empty()) return {};
        if (item_id == 0u) return list.front();
        // Deterministic spread across all 90 bodies / 84 legs / 85 feet / 4 hairs!
        return list[(static_cast<size_t>(item_id) * 7u + 1u) % list.size()];
    };
    const std::string want[5] = {
        pick(rig.hair_files, eq_hair),
        pick(rig.face_files, 0u),
        pick(rig.body_files, eq_body),
        pick(rig.leg_files, eq_leg),
        pick(rig.foot_files, eq_foot)
    };
    EvaluateHelBlend(rig.skel, frame_a, frame_b, blend_w, r.hero_bone_mats);
    if (rig.rhand_idx >= 0 && static_cast<size_t>(rig.rhand_idx) < r.hero_bone_mats.size()) {
        const auto& m = r.hero_bone_mats[static_cast<size_t>(rig.rhand_idx)];
        out_rhand = {
            m[0],  m[2],  m[1],  0.0f,
            m[8],  m[10], m[9],  0.0f,
            m[4],  m[6],  m[5],  0.0f,
            m[12], m[14], m[13], 1.0f
        };
    }
    float overall_min_y = 999.0f;
    bool any_ok = false;
    for (int s = 0; s < 5; ++s) {
        auto& slot = slots[s];
        const std::string key = (female ? "F:" : "M:") + want[s];
        if (want[s].empty()) { slot.index_count = 0; continue; }
        if (slot.loaded_key != key) {
            slot.loaded_key = key;
            slot.dyn_vb.Reset();
            slot.ib.Reset();
            slot.srv.Reset();
            slot.index_count = 0;
            slot.has_tex = false;
            std::string err;
            if (LoadSkinnedMesPart(rig.char_dir / want[s], rig.skel.bones.size(), slot.part, err)) {
                const UINT vb_bytes = static_cast<UINT>(slot.part.corners.size() * sizeof(Vertex3D));
                D3D11_BUFFER_DESC vbd{vb_bytes, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
                (void)r.dev->CreateBuffer(&vbd, nullptr, &slot.dyn_vb);
                D3D11_BUFFER_DESC ibd{static_cast<UINT>(slot.part.indices.size() * sizeof(uint32_t)),
                                      D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
                D3D11_SUBRESOURCE_DATA isd{slot.part.indices.data(), 0, 0};
                if (SUCCEEDED(r.dev->CreateBuffer(&ibd, &isd, &slot.ib))) {
                    slot.index_count = static_cast<uint32_t>(slot.part.indices.size());
                }
                if (!slot.part.texture.bgra32.empty() && slot.part.texture.width > 0 && slot.part.texture.height > 0) {
                    D3D11_TEXTURE2D_DESC td{};
                    td.Width = slot.part.texture.width; td.Height = slot.part.texture.height;
                    td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    D3D11_SUBRESOURCE_DATA tsd{slot.part.texture.bgra32.data(), static_cast<UINT>(slot.part.texture.width * 4u), 0};
                    ComPtr<ID3D11Texture2D> gtex;
                    if (SUCCEEDED(r.dev->CreateTexture2D(&td, &tsd, &gtex)) &&
                        SUCCEEDED(r.dev->CreateShaderResourceView(gtex.Get(), nullptr, &slot.srv))) {
                        slot.has_tex = true;
                    }
                }
            }
        }
        if (!slot.dyn_vb || !slot.ib || slot.index_count == 0u) continue;
        float part_min_y = 999.0f;
        SkinMesPart(slot.part, r.hero_bone_mats, r.skin_scratch, &part_min_y);
        if (part_min_y < overall_min_y) overall_min_y = part_min_y;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(r.ctx->Map(slot.dyn_vb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, r.skin_scratch.data(), r.skin_scratch.size() * sizeof(Vertex3D));
            r.ctx->Unmap(slot.dyn_vb.Get(), 0);
            any_ok = true;
        }
    }
    out_min_y = (overall_min_y < 100.0f) ? overall_min_y : rig.standing_min_y;
    return any_ok;
}

bool UpdateHeroDynamicRig(RendererCtx& r, bool female,
                          uint16_t eq_hair, uint16_t eq_body, uint16_t eq_leg, uint16_t eq_foot,
                          float frame_a, float frame_b, float blend_w) {
    return UpdateDynamicRigSlots(r, r.hero_dyn, r.hero_live_rhand, r.hero_live_min_y, female,
                                 eq_hair, eq_body, eq_leg, eq_foot, frame_a, frame_b, blend_w);
}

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

    // Depth-tested 3D flat ground ring annulus (radius 0.78..1.00, 32 segments).
    constexpr int kSeg = 32;
    std::vector<Vertex3D> rv;
    std::vector<uint32_t> ri;
    rv.reserve(kSeg * 2);
    ri.reserve(kSeg * 6);
    for (int i = 0; i < kSeg; ++i) {
        const float a = static_cast<float>(i) * (6.2831853f / static_cast<float>(kSeg));
        const float ca = std::cos(a), sa = std::sin(a);
        rv.push_back({ca * 0.78f, 0.14f, sa * 0.78f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1, 1, 1, 1});
        rv.push_back({ca * 1.00f, 0.14f, sa * 1.00f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1, 1, 1, 1});
    }
    for (int i = 0; i < kSeg; ++i) {
        const uint32_t a = static_cast<uint32_t>(i * 2);
        const uint32_t b = static_cast<uint32_t>(((i + 1) % kSeg) * 2);
        ri.push_back(a); ri.push_back(a + 1); ri.push_back(b + 1);
        ri.push_back(a); ri.push_back(b + 1); ri.push_back(b);
    }
    D3D11_BUFFER_DESC rvbd{static_cast<UINT>(rv.size() * sizeof(Vertex3D)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA rvsd{rv.data(), 0, 0};
    (void)r.dev->CreateBuffer(&rvbd, &rvsd, &r.ring_vb);
    D3D11_BUFFER_DESC ribd{static_cast<UINT>(ri.size() * sizeof(uint32_t)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA risd{ri.data(), 0, 0};
    (void)r.dev->CreateBuffer(&ribd, &risd, &r.ring_ib);
    r.ring_idx_count = static_cast<uint32_t>(ri.size());

    // Soft contact shadow disc (20-segment triangle fan at y = 0.06m) grounding every actor!
    constexpr int kShSeg = 20;
    std::vector<Vertex3D> sv;
    std::vector<uint32_t> si;
    sv.push_back({0.0f, 0.06f, 0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 0.5f, 0, 0, 0, 1});
    for (int i = 0; i < kShSeg; ++i) {
        const float a = static_cast<float>(i) * (6.2831853f / static_cast<float>(kShSeg));
        sv.push_back({std::cos(a), 0.06f, std::sin(a), 0.0f, 1.0f, 0.0f, 0, 0, 0, 0, 0, 1});
    }
    for (int i = 0; i < kShSeg; ++i) {
        si.push_back(0u);
        si.push_back(static_cast<uint32_t>(i + 1));
        si.push_back(static_cast<uint32_t>(((i + 1) % kShSeg) + 1));
    }
    D3D11_BUFFER_DESC svbd{static_cast<UINT>(sv.size() * sizeof(Vertex3D)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA svsd{sv.data(), 0, 0};
    (void)r.dev->CreateBuffer(&svbd, &svsd, &r.shadow_vb);
    D3D11_BUFFER_DESC sibd{static_cast<UINT>(si.size() * sizeof(uint32_t)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA sisd{si.data(), 0, 0};
    (void)r.dev->CreateBuffer(&sibd, &sisd, &r.shadow_ib);
    r.shadow_idx_count = static_cast<uint32_t>(si.size());

    // 3D spinning Loot Crystal / Chest octahedron for ground drops!
    const Vertex3D dv[] = {
        { 0.0f,  0.55f,  0.0f,  0,  1,  0, 0.5f, 0.0f, 1, 1, 1, 1},
        { 0.36f, 0.00f,  0.0f,  1,  0,  0, 1.0f, 0.5f, 1, 1, 1, 1},
        { 0.0f,  0.00f,  0.36f, 0,  0,  1, 0.5f, 0.5f, 1, 1, 1, 1},
        {-0.36f, 0.00f,  0.0f, -1,  0,  0, 0.0f, 0.5f, 1, 1, 1, 1},
        { 0.0f,  0.00f, -0.36f, 0,  0, -1, 0.5f, 0.5f, 1, 1, 1, 1},
        { 0.0f, -0.40f,  0.0f,  0, -1,  0, 0.5f, 1.0f, 1, 1, 1, 1},
    };
    const uint32_t di[] = {
        0,1,2, 0,2,3, 0,3,4, 0,4,1,
        5,2,1, 5,3,2, 5,4,3, 5,1,4
    };
    D3D11_BUFFER_DESC dvbd{sizeof(dv), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA dvsd{dv, 0, 0};
    (void)r.dev->CreateBuffer(&dvbd, &dvsd, &r.drop_vb);
    D3D11_BUFFER_DESC dibd{sizeof(di), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA disd{di, 0, 0};
    (void)r.dev->CreateBuffer(&dibd, &disd, &r.drop_ib);
    r.drop_idx_count = static_cast<uint32_t>(std::size(di));

    // Centered unit quad for camera-facing 3D billboard VFX particle bursts!
    const Vertex3D qv[4] = {
        {-0.5f, -0.5f, 0.0f, 0, 0, -1, 0.0f, 1.0f, 1, 1, 1, 1},
        { 0.5f, -0.5f, 0.0f, 0, 0, -1, 1.0f, 1.0f, 1, 1, 1, 1},
        { 0.5f,  0.5f, 0.0f, 0, 0, -1, 1.0f, 0.0f, 1, 1, 1, 1},
        {-0.5f,  0.5f, 0.0f, 0, 0, -1, 0.0f, 0.0f, 1, 1, 1, 1},
    };
    const uint32_t qi[6] = {0, 1, 2, 0, 2, 3};
    D3D11_BUFFER_DESC qvbd{sizeof(qv), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA qvsd{qv, 0, 0};
    (void)r.dev->CreateBuffer(&qvbd, &qvsd, &r.vfx_vb);
    D3D11_BUFFER_DESC qibd{sizeof(qi), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA qisd{qi, 0, 0};
    (void)r.dev->CreateBuffer(&qibd, &qisd, &r.vfx_ib);

    // 420-streak 3D Falling Rain volume mesh (64m x 36m x 64m) for Rain & Storm weather!
    {
        constexpr uint32_t kDrops = 420u;
        std::vector<Vertex3D> rain_v;
        std::vector<uint32_t> rain_i;
        rain_v.reserve(kDrops * 4u);
        rain_i.reserve(kDrops * 6u);
        uint32_t seed = 0x5A17C0DEu;
        auto next_f = [&]() {
            seed = seed * 1664525u + 1013904223u;
            return static_cast<float>((seed >> 8u) & 0xFFFFu) / 65535.0f;
        };
        for (uint32_t d = 0; d < kDrops; ++d) {
            const float rx = (next_f() - 0.5f) * 64.0f;
            const float ry = next_f() * 36.0f;
            const float rz = (next_f() - 0.5f) * 64.0f;
            const float len = 1.65f + next_f() * 1.15f;
            const float ang = next_f() * 3.14159265f;
            const float rain_hw = 0.032f;
            const float dx = std::cos(ang) * rain_hw, dz = std::sin(ang) * rain_hw;
            const float slant = 0.14f;
            const uint32_t b = static_cast<uint32_t>(rain_v.size());
            rain_v.push_back({rx - dx, ry, rz - dz, 0, 1, 0, 0, 1, 0.72f, 0.85f, 1.0f, 0.42f});
            rain_v.push_back({rx + dx, ry, rz + dz, 0, 1, 0, 1, 1, 0.72f, 0.85f, 1.0f, 0.42f});
            rain_v.push_back({rx + dx + slant, ry + len, rz + dz, 0, 1, 0, 1, 0, 0.85f, 0.93f, 1.0f, 0.12f});
            rain_v.push_back({rx - dx + slant, ry + len, rz - dz, 0, 1, 0, 0, 0, 0.85f, 0.93f, 1.0f, 0.12f});
            rain_i.push_back(b); rain_i.push_back(b + 1); rain_i.push_back(b + 2);
            rain_i.push_back(b); rain_i.push_back(b + 2); rain_i.push_back(b + 3);
        }
        D3D11_BUFFER_DESC rv2{static_cast<UINT>(rain_v.size() * sizeof(Vertex3D)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
        D3D11_SUBRESOURCE_DATA rvs2{rain_v.data(), 0, 0};
        (void)r.dev->CreateBuffer(&rv2, &rvs2, &r.rain_vb);
        D3D11_BUFFER_DESC ri2{static_cast<UINT>(rain_i.size() * sizeof(uint32_t)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
        D3D11_SUBRESOURCE_DATA ris2{rain_i.data(), 0, 0};
        (void)r.dev->CreateBuffer(&ri2, &ris2, &r.rain_ib);
        r.rain_idx_count = static_cast<uint32_t>(rain_i.size());
    }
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

    // Dynamic 2048x2048 PCF Real-Time Shadow Map shader + depth target + comparison sampler!
    {
        ComPtr<ID3DBlob> svsb;
        if (SUCCEEDED(::D3DCompile(kHlslSource, std::strlen(kHlslSource), "nage64_shadow.hlsl", nullptr, nullptr,
                                   "ShadowVS", "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &svsb, &err))) {
            (void)r.dev->CreateVertexShader(svsb->GetBufferPointer(), svsb->GetBufferSize(), nullptr, &r.shadow_vs);
        }
        D3D11_TEXTURE2D_DESC stdsc{};
        stdsc.Width = 2048u; stdsc.Height = 2048u; stdsc.MipLevels = 1u; stdsc.ArraySize = 1u;
        stdsc.Format = DXGI_FORMAT_R32_TYPELESS;
        stdsc.SampleDesc.Count = 1u;
        stdsc.Usage = D3D11_USAGE_DEFAULT;
        stdsc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(r.dev->CreateTexture2D(&stdsc, nullptr, &r.shadow_map_tex))) {
            D3D11_DEPTH_STENCIL_VIEW_DESC dsvd{};
            dsvd.Format = DXGI_FORMAT_D32_FLOAT;
            dsvd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
            (void)r.dev->CreateDepthStencilView(r.shadow_map_tex.Get(), &dsvd, &r.shadow_map_dsv);
            D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
            srvd.Format = DXGI_FORMAT_R32_FLOAT;
            srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvd.Texture2D.MipLevels = 1u;
            (void)r.dev->CreateShaderResourceView(r.shadow_map_tex.Get(), &srvd, &r.shadow_map_srv);
        }
        D3D11_SAMPLER_DESC ssd{};
        ssd.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        ssd.AddressU = ssd.AddressV = ssd.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
        ssd.BorderColor[0] = ssd.BorderColor[1] = ssd.BorderColor[2] = ssd.BorderColor[3] = 1.0f;
        ssd.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
        ssd.MaxLOD = D3D11_FLOAT32_MAX;
        (void)r.dev->CreateSamplerState(&ssd, &r.shadow_samp);
        D3D11_RASTERIZER_DESC srd{};
        srd.FillMode = D3D11_FILL_SOLID;
        srd.CullMode = D3D11_CULL_NONE;
        srd.DepthBias = 1600;
        srd.SlopeScaledDepthBias = 2.0f;
        srd.DepthClipEnable = TRUE;
        (void)r.dev->CreateRasterizerState(&srd, &r.shadow_rs);
    }

    // Flicker-free D3D11 alpha-blended fullscreen HUD quad shader (SV_VertexID triangle).
    static constexpr const char* kHudHlsl = R"(
Texture2D gHudTex : register(t0);
SamplerState gSamp : register(s0);
struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VSOut HudVS(uint id : SV_VertexID) {
    VSOut o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return o;
}
float4 HudPS(VSOut i) : SV_TARGET {
    return gHudTex.Sample(gSamp, i.uv);
}
)";
    ComPtr<ID3DBlob> hvs, hps;
    if (SUCCEEDED(::D3DCompile(kHudHlsl, std::strlen(kHudHlsl), "nage64_hud.hlsl", nullptr, nullptr,
                               "HudVS", "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &hvs, &err)) &&
        SUCCEEDED(::D3DCompile(kHudHlsl, std::strlen(kHudHlsl), "nage64_hud.hlsl", nullptr, nullptr,
                               "HudPS", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &hps, &err))) {
        (void)r.dev->CreateVertexShader(hvs->GetBufferPointer(), hvs->GetBufferSize(), nullptr, &r.hud_vs);
        (void)r.dev->CreatePixelShader(hps->GetBufferPointer(), hps->GetBufferSize(), nullptr, &r.hud_ps);
    }
    static constexpr const char* kSkyHlsl = R"(
cbuffer SkyCB : register(b0) {
    float4 gSkyParams;  // x = cam_yaw, y = cam_pitch, z = anim_time, w = night_factor
    float4 gZenithCol;  // rgb = top sky tint, w = has_sky_tex
    float4 gHorizonCol; // rgb = horizon/sunset tint, w = sunset_factor
};
Texture2D gSkyTex : register(t0);
SamplerState gSamp : register(s0);
struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
float Hash21(float2 p) {
    p = frac(p * float2(234.34f, 435.345f));
    p += dot(p, p + 34.23f);
    return frac(p.x * p.y);
}
float4 SkyPS(VSOut i) : SV_TARGET {
    float t = saturate(i.uv.y * 1.18f);
    float3 grad = lerp(gZenithCol.rgb, gHorizonCol.rgb, pow(t, 0.85f));
    float3 sky = grad;
    if (gZenithCol.w > 0.5f) {
        // Real N-Age skybox-bor.ntb / skybox-air.ntb cloud panorama with yaw parallax & wind drift!
        float u = i.uv.x * 0.55f + gSkyParams.x * 0.159155f + gSkyParams.z * 0.0045f;
        float v = saturate(i.uv.y * 0.88f + 0.06f - gSkyParams.y * 0.18f);
        float3 tex = gSkyTex.Sample(gSamp, float2(u, v)).rgb;
        float cloud_w = (1.0f - gSkyParams.w * 0.72f) * (1.0f - smoothstep(0.75f, 1.0f, t) * 0.55f);
        // Tint real clouds warm gold during sunset/sunrise or cool silver at night
        float3 tint = lerp(float3(1.0f, 1.0f, 1.0f), float3(1.18f, 0.72f, 0.45f), gHorizonCol.w);
        tint = lerp(tint, float3(0.28f, 0.36f, 0.55f), gSkyParams.w);
        sky = lerp(grad, tex * tint, cloud_w * 0.78f);
    }
    // Delicate pinpoint twinkling stars in upper dome during deep twilight & night!
    if (gSkyParams.w > 0.42f && i.uv.y < 0.62f) {
        float2 st_uv = float2(i.uv.x * 240.0f + gSkyParams.x * 38.0f, i.uv.y * 135.0f);
        float2 cell = floor(st_uv);
        float2 f = frac(st_uv) - 0.5f;
        float rnd = Hash21(cell);
        if (rnd > 0.986f) {
            float dot_star = exp(-dot(f, f) * 34.0f);
            float tw = 0.55f + 0.45f * sin(gSkyParams.z * 3.5f + rnd * 90.0f);
            float mask = (1.0f - smoothstep(0.38f, 0.62f, i.uv.y)) * smoothstep(0.42f, 0.80f, gSkyParams.w);
            sky += float3(1.35f, 1.42f, 1.65f) * (dot_star * tw * mask * 1.45f);
        }
    }
    return float4(max(0.0f, sky), 1.0f);
}
)";
    ComPtr<ID3DBlob> sps;
    if (SUCCEEDED(::D3DCompile(kSkyHlsl, std::strlen(kSkyHlsl), "nage64_sky.hlsl", nullptr, nullptr,
                               "SkyPS", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &sps, &err))) {
        (void)r.dev->CreatePixelShader(sps->GetBufferPointer(), sps->GetBufferSize(), nullptr, &r.sky_ps);
    }
    D3D11_BUFFER_DESC scbd{};
    scbd.ByteWidth = sizeof(SkyCB);
    scbd.Usage = D3D11_USAGE_DEFAULT;
    scbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    (void)r.dev->CreateBuffer(&scbd, nullptr, &r.sky_cb);

    // HDR Bloom (Bright Pass + 9-Tap Separable Gaussian Blur) + ACES Filmic Tone-Mapping Post-Processing!
    static constexpr const char* kPostHlsl = R"(
cbuffer PostCB : register(b0) {
    float4 gPost;     // x = dx, y = dy, z = bloom_strength, w = exposure
    float4 gVignette; // x = low_hp_pulse, y = lightning_flash, z = rain_mood, w = 0
};
Texture2D gSrc : register(t0);
Texture2D gBloom : register(t1);
SamplerState gClamp : register(s0);
struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };

float4 BloomBrightPS(VSOut i) : SV_TARGET {
    float3 c = gSrc.Sample(gClamp, i.uv).rgb;
    float lum = max(c.r, max(c.g, c.b));
    // Soft knee extraction above 0.90 so only glowing lights, windows, stars & VFX bloom!
    float knee = smoothstep(0.88f, 1.45f, lum);
    return float4(c * knee, 1.0f);
}

float4 BloomBlurPS(VSOut i) : SV_TARGET {
    static const float w[5] = { 0.227027f, 0.194595f, 0.121622f, 0.054054f, 0.016216f };
    float2 step_uv = gPost.xy;
    float3 acc = gSrc.Sample(gClamp, i.uv).rgb * w[0];
    [unroll]
    for (int k = 1; k < 5; ++k) {
        float2 off = step_uv * (float)k;
        acc += gSrc.Sample(gClamp, i.uv + off).rgb * w[k];
        acc += gSrc.Sample(gClamp, i.uv - off).rgb * w[k];
    }
    return float4(acc, 1.0f);
}

float3 AcesFilm(float3 x) {
    // Crisp filmic curve preserving vivid daytime colors while rolling off HDR emissives smoothly!
    const float a = 2.51f;
    const float b = 0.03f;
    const float c = 2.43f;
    const float d = 0.59f;
    const float e = 0.14f;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float4 ToneMapPS(VSOut i) : SV_TARGET {
    float3 hdr = gSrc.Sample(gClamp, i.uv).rgb;
    float3 blm = (gPost.z > 0.001f) ? gBloom.Sample(gClamp, i.uv).rgb : float3(0.0f, 0.0f, 0.0f);
    float3 col = (hdr + blm * gPost.z) * gPost.w;
    // Thunder storm sky lightning flash illumination!
    if (gVignette.y > 0.005f) {
        col += float3(0.68f, 0.78f, 1.0f) * (gVignette.y * 0.42f);
    }
    // Subtle cool cinematic mood tint during rainy weather
    if (gVignette.z > 0.01f) {
        col *= lerp(float3(1.0f, 1.0f, 1.0f), float3(0.88f, 0.93f, 1.04f), gVignette.z * 0.45f);
    }
    float3 mapped = AcesFilm(col);
    // Blend 65% ACES filmic + 35% soft-clamped linear so midtones stay crisp & true to N-Age art!
    float3 out_c = lerp(saturate(col), mapped, 0.65f);
    // Low-HP Heartbeat Crimson Vignette around screen edges (<30% HP)!
    if (gVignette.x > 0.005f) {
        float2 d = i.uv * 2.0f - 1.0f;
        float rad = saturate((length(d) - 0.58f) / 0.75f);
        float vig = rad * rad * gVignette.x * 0.68f;
        out_c = lerp(out_c, float3(0.86f, 0.06f, 0.08f), vig);
    }
    return float4(saturate(out_c), 1.0f);
}
)";
    ComPtr<ID3DBlob> bbp, blp, tmp;
    if (SUCCEEDED(::D3DCompile(kPostHlsl, std::strlen(kPostHlsl), "nage64_post.hlsl", nullptr, nullptr,
                               "BloomBrightPS", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &bbp, &err))) {
        (void)r.dev->CreatePixelShader(bbp->GetBufferPointer(), bbp->GetBufferSize(), nullptr, &r.bloom_bright_ps);
    }
    if (SUCCEEDED(::D3DCompile(kPostHlsl, std::strlen(kPostHlsl), "nage64_post.hlsl", nullptr, nullptr,
                               "BloomBlurPS", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blp, &err))) {
        (void)r.dev->CreatePixelShader(blp->GetBufferPointer(), blp->GetBufferSize(), nullptr, &r.bloom_blur_ps);
    }
    if (SUCCEEDED(::D3DCompile(kPostHlsl, std::strlen(kPostHlsl), "nage64_post.hlsl", nullptr, nullptr,
                               "ToneMapPS", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &tmp, &err))) {
        (void)r.dev->CreatePixelShader(tmp->GetBufferPointer(), tmp->GetBufferSize(), nullptr, &r.tonemap_ps);
    }
    D3D11_BUFFER_DESC pcbd{};
    pcbd.ByteWidth = sizeof(PostCB);
    pcbd.Usage = D3D11_USAGE_DEFAULT;
    pcbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    (void)r.dev->CreateBuffer(&pcbd, nullptr, &r.post_cb);
    D3D11_SAMPLER_DESC csd{};
    csd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    csd.AddressU = csd.AddressV = csd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    csd.MaxLOD = D3D11_FLOAT32_MAX;
    (void)r.dev->CreateSamplerState(&csd, &r.clamp_samp);
    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    (void)r.dev->CreateBlendState(&bd, &r.hud_blend);
    D3D11_BLEND_DESC abd = bd;
    abd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE; // additive glowing VFX!
    (void)r.dev->CreateBlendState(&abd, &r.vfx_blend);
    D3D11_DEPTH_STENCIL_DESC dsd{};
    dsd.DepthEnable = FALSE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    (void)r.dev->CreateDepthStencilState(&dsd, &r.hud_dss);
    D3D11_DEPTH_STENCIL_DESC vds{};
    vds.DepthEnable = TRUE;
    vds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    vds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    (void)r.dev->CreateDepthStencilState(&vds, &r.vfx_dss);
    return true;
}

bool CreateDepthAndTargets(RendererCtx& r, bool offscreen, std::string& error) {
    r.rtv.Reset();
    r.dsv.Reset();
    r.depth_tex.Reset();
    r.color_tex.Reset();
    r.hdr_tex.Reset(); r.hdr_rtv.Reset(); r.hdr_srv.Reset();
    for (int i = 0; i < 2; ++i) {
        r.bloom_tex[i].Reset(); r.bloom_rtv[i].Reset(); r.bloom_srv[i].Reset();
    }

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
    // Create HDR R16G16B16A16_FLOAT scene target + Quarter-Res Ping-Pong Bloom targets!
    {
        D3D11_TEXTURE2D_DESC htd{};
        htd.Width = r.width; htd.Height = r.height; htd.MipLevels = 1; htd.ArraySize = 1;
        htd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        htd.SampleDesc.Count = 1;
        htd.Usage = D3D11_USAGE_DEFAULT;
        htd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(r.dev->CreateTexture2D(&htd, nullptr, &r.hdr_tex))) {
            (void)r.dev->CreateRenderTargetView(r.hdr_tex.Get(), nullptr, &r.hdr_rtv);
            (void)r.dev->CreateShaderResourceView(r.hdr_tex.Get(), nullptr, &r.hdr_srv);
        }
        r.bloom_w = std::max(64u, r.width / 4u);
        r.bloom_h = std::max(64u, r.height / 4u);
        htd.Width = r.bloom_w; htd.Height = r.bloom_h;
        for (int i = 0; i < 2; ++i) {
            if (SUCCEEDED(r.dev->CreateTexture2D(&htd, nullptr, &r.bloom_tex[i]))) {
                (void)r.dev->CreateRenderTargetView(r.bloom_tex[i].Get(), nullptr, &r.bloom_rtv[i]);
                (void)r.dev->CreateShaderResourceView(r.bloom_tex[i].Get(), nullptr, &r.bloom_srv[i]);
            }
        }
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
                if (!terrain.texture.bgra32.empty() && terrain.texture.width > 0 && terrain.texture.height > 0) {
                    // Clean harsh baked-in red-X placeholder tiles directly on 3D terrain texture (AND minimap)!
                    const size_t tpix = static_cast<size_t>(terrain.texture.width) * terrain.texture.height;
                    for (size_t pi = 0; pi < tpix; ++pi) {
                        uint8_t* p = terrain.texture.bgra32.data() + pi * 4u;
                        const int b_c = p[0], g_c = p[1], r_c = p[2];
                        if (r_c > 130 && r_c > g_c + 45 && r_c > b_c + 45 &&
                            static_cast<float>(r_c) > static_cast<float>(std::max(g_c, b_c) + 1) * 1.55f) {
                            const int n = static_cast<int>((pi * 2654435761u) >> 28) & 15;
                            p[0] = static_cast<uint8_t>(68 + n);
                            p[1] = static_cast<uint8_t>(72 + n);
                            p[2] = static_cast<uint8_t>(74 + n);
                            p[3] = 255u;
                        }
                    }
                    r.minimap_w = 180;
                    r.minimap_h = 146;
                    r.minimap_bgra.resize(static_cast<size_t>(r.minimap_w) * r.minimap_h * 4u);
                    for (int my = 0; my < r.minimap_h; ++my) {
                        const int sy = (r.minimap_h - 1 - my) * terrain.texture.height / r.minimap_h;
                        for (int mx = 0; mx < r.minimap_w; ++mx) {
                            const int sx = mx * terrain.texture.width / r.minimap_w;
                            const size_t sidx = (static_cast<size_t>(sy) * terrain.texture.width + sx) * 4u;
                            const size_t didx = (static_cast<size_t>(my) * r.minimap_w + mx) * 4u;
                            std::memcpy(r.minimap_bgra.data() + didx, terrain.texture.bgra32.data() + sidx, 4u);
                        }
                    }
                }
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
            struct CachedObs { float cx = 0.0f, cz = 0.0f, rad = 0.0f, occ_r = 0.0f, h = 0.0f; bool solid = false; bool occludes = false; bool is_lamp = false; };
            std::unordered_map<uint16_t, std::vector<CachedPart>> cache;
            std::unordered_map<uint16_t, CachedObs> obs_cache;
            r.obstacles.clear();
            r.cam_occluders.clear();
            r.streetlamps.clear();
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
                    const float sx = bm.max_x - bm.min_x;
                    const float sz = bm.max_z - bm.min_z;
                    const float sy = bm.max_y - bm.min_y;
                    const bool is_solid = (sy > 3.2f && sx > 2.2f && sz > 2.2f && sx < 32.0f && sz < 32.0f &&
                                           name.find("tree") == std::string::npos && name.find("TREE") == std::string::npos &&
                                           name.find("ob013") == std::string::npos);
                    const bool is_occ = (sy > 2.4f && sx < 44.0f && sz < 44.0f);
                    const bool is_lamp = (sy >= 3.8f && sy <= 13.5f && sx <= 4.2f && sz <= 4.2f &&
                                          name.find("tree") == std::string::npos && name.find("TREE") == std::string::npos);
                    if (is_solid || is_occ || is_lamp) {
                        obs_cache[bid] = {0.5f * (bm.min_x + bm.max_x), 0.5f * (bm.min_z + bm.max_z),
                                          std::clamp(0.32f * std::min(sx, sz), 1.0f, 7.5f),
                                          std::clamp(0.45f * std::max(sx, sz), 2.2f, 11.0f), sy, is_solid, is_occ, is_lamp};
                    }
                    ++unique_loaded;
                }
            }
            for (const auto& imp : scene.placements) {
                const auto cit = cache.find(imp.building_id);
                if (cit == cache.end()) continue;
                const float wx = imp.x - half_w;
                const float wz = imp.z - half_h;
                const auto oit = obs_cache.find(imp.building_id);
                float ox = 0.0f, oz = 0.0f;
                if (oit != obs_cache.end()) {
                    const float cy = std::cos(imp.rot_y), sy_r = std::sin(imp.rot_y);
                    ox = oit->second.cx * cy + oit->second.cz * sy_r;
                    oz = -oit->second.cx * sy_r + oit->second.cz * cy;
                }
                for (const auto& cp : cit->second) {
                    GpuMesh inst{};
                    inst.vb = cp.vb;
                    inst.ib = cp.ib;
                    inst.srv = cp.srv;
                    inst.index_count = cp.index_count;
                    inst.has_tex = cp.has_tex;
                    inst.casts_shadow = true;
                    inst.sh_x = wx + ox;
                    inst.sh_z = wz + oz;
                    if (oit != obs_cache.end() && oit->second.occludes) {
                        inst.is_prop = true;
                        inst.prop_cx = wx + ox;
                        inst.prop_cz = wz + oz;
                        inst.prop_r = oit->second.occ_r;
                    }
                    inst.world = XMMatrixTranslation(0.0f, -cp.min_y, 0.0f) *
                                 XMMatrixRotationY(imp.rot_y) *
                                 XMMatrixTranslation(wx, 0.0f, wz);
                    r.meshes.push_back(std::move(inst));
                }
                ++placed;
                if (oit != obs_cache.end() && oit->second.solid) {
                    r.obstacles.push_back({imp.x + ox, imp.z + oz, oit->second.rad, oit->second.h});
                }
                if (oit != obs_cache.end() && oit->second.occludes) {
                    r.cam_occluders.push_back({imp.x + ox, imp.z + oz, oit->second.occ_r, oit->second.h});
                }
                if (oit != obs_cache.end() && oit->second.is_lamp && r.streetlamps.size() < 260u) {
                    r.streetlamps.push_back({wx + ox, std::max(4.5f, oit->second.h - 0.5f), wz + oz});
                }
            }
            // Add warm plaza accent lamps if map has few slender streetlamp props
            if (r.streetlamps.size() < 12u) {
                for (int gx = -120; gx <= 120; gx += 48) {
                    for (int gz = -120; gz <= 120; gz += 48) {
                        r.streetlamps.push_back({static_cast<float>(gx), 6.8f, static_cast<float>(gz)});
                    }
                }
            }
            std::printf("[WORLD-SCENE] bif=%zu imp=%zu unique_meshes=%zu placed_instances=%zu total_draws=%zu obstacles=%zu occluders=%zu lamps=%zu\n",
                        scene.bif_names.size(), scene.placements.size(), unique_loaded, placed, r.meshes.size(),
                        r.obstacles.size(), r.cam_occluders.size(), r.streetlamps.size());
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

struct EntityAnimState {
    float yaw = 3.14159265f;
    float stride = 0.0f;
    float last_x = 0.0f;
    float last_z = 0.0f;
    float atk_t = 0.0f;     // monster/player melee swing animation timer!
    float flinch_t = 0.0f;  // crimson-white hit impact flash timer!
    uint32_t last_hp = 0;
    int anim_state = -1;    // continuous SLERP+Cross-Fade state for remote online players!
    float prev_frame = 650.0f;
    float cur_frame = 650.0f;
    float blend_w = 1.0f;
    bool init = false;
};

struct HeroBlendAnim {
    bool active = false;
    float frame_a = 0.0f;
    float frame_b = 0.0f;
    float blend_w = 1.0f;
};

void RenderFrame(RendererCtx& r, const CameraState& cam, size_t& out_draws, size_t& out_tris,
                 const LiveSnapshot* live = nullptr, float hero_atk_swing = 0.0f,
                 float walk_ring_t = 0.0f, float walk_ring_x = 0.0f, float walk_ring_z = 0.0f,
                 float levelup_vfx_t = 0.0f, float hit_flash_t = 0.0f,
                 bool use_smooth_yaw = false, float hero_smooth_yaw = 0.0f,
                 float hero_stride_phase = 0.0f,
                 const std::unordered_map<uint32_t, EntityAnimState>* ent_anims = nullptr,
                 const HeroBlendAnim* hero_blend = nullptr,
                 float skill_vfx_t = 0.0f, int skill_vfx_kind = 0,
                 float upgrade_vfx_t = 0.0f,
                 bool nav_active = false, float nav_x = 0.0f, float nav_z = 0.0f,
                 float low_hp_pulse = 0.0f,
                 int vehicle_idx = 0, bool is_sitting = false) {
    out_draws = 0;
    out_tris = 0;

    // Dynamic Day/Night Atmospheric Lighting & Real N-Age Sky Dome parameters!
    const float tod = r.time_of_day - std::floor(r.time_of_day); // 0=midnight, 0.25=dawn, 0.50=noon, 0.75=sunset
    const float sun_angle = (tod - 0.25f) * 6.2831853f;
    const float sun_elev = std::sin(sun_angle); // -1 midnight .. +1 noon
    const float day_f = std::clamp((sun_elev + 0.15f) / 0.55f, 0.0f, 1.0f);
    const float night_f = 1.0f - day_f;
    const float sunset_f = std::clamp(1.0f - std::fabs(sun_elev - 0.05f) / 0.34f, 0.0f, 1.0f);
    const XMFLOAT4 sun_dir_now(
        std::cos(sun_angle) * 0.75f,
        std::max(0.22f, std::fabs(sun_elev) * 0.88f + 0.18f),
        -0.42f, night_f); // w = night_factor for emissive skyscraper windows!
    auto mix3 = [](float a, float b, float t) { return a + (b - a) * t; };
    const XMFLOAT4 sun_col_now(
        mix3(mix3(0.45f, 1.00f, day_f), 1.05f, sunset_f),
        mix3(mix3(0.55f, 0.97f, day_f), 0.62f, sunset_f),
        mix3(mix3(0.85f, 0.90f, day_f), 0.32f, sunset_f),
        mix3(0.28f, 0.52f, day_f) + sunset_f * 0.12f);
    const XMFLOAT4 amb_col_now(
        mix3(mix3(0.20f, 0.52f, day_f), 0.48f, sunset_f * 0.7f),
        mix3(mix3(0.24f, 0.55f, day_f), 0.36f, sunset_f * 0.7f),
        mix3(mix3(0.38f, 0.62f, day_f), 0.34f, sunset_f * 0.7f),
        mix3(0.14f, 0.24f, day_f));
    const XMFLOAT4 fog_on(
        mix3(mix3(0.08f, 0.68f, day_f), 0.72f, sunset_f * 0.85f),
        mix3(mix3(0.11f, 0.79f, day_f), 0.44f, sunset_f * 0.85f),
        mix3(mix3(0.20f, 0.92f, day_f), 0.36f, sunset_f * 0.85f),
        1.0f);
    const XMFLOAT4 fog_off(fog_on.x, fog_on.y, fog_on.z, 0.0f);

    // Find nearest 4 glowing city streetlamps to the player/camera for warm dusk/night point-light pools!
    XMFLOAT4 near_lamps[4]{};
    const float lamp_glow = std::clamp((night_f * 1.15f + sunset_f * 0.65f), 0.0f, 1.0f);
    if (lamp_glow > 0.05f && !r.streetlamps.empty()) {
        const float fx = live ? (live->self_x - r.map_half_w) : cam.x;
        const float fz = live ? (live->self_z - r.map_half_h) : cam.z;
        float best_d2[4] = {1e12f, 1e12f, 1e12f, 1e12f};
        for (const auto& lp : r.streetlamps) {
            const float dx = lp.wx - fx, dz = lp.wz - fz;
            const float d2 = dx * dx + dz * dz;
            if (d2 > 68.0f * 68.0f) continue;
            for (int k = 0; k < 4; ++k) {
                if (d2 < best_d2[k]) {
                    for (int m = 3; m > k; --m) { best_d2[m] = best_d2[m - 1]; near_lamps[m] = near_lamps[m - 1]; }
                    best_d2[k] = d2;
                    near_lamps[k] = XMFLOAT4(lp.wx, lp.wy, lp.wz, lamp_glow * 1.45f);
                    break;
                }
            }
        }
    }
    // Real-Time 2048x2048 PCF Sun Shadow Map Pass (texel-snapped orthographic light frustum -> zero shimmer!)
    XMMATRIX light_vp = XMMatrixIdentity();
    bool has_shadow_map = false;
    const float sh_strength = mix3(0.24f, 0.48f, day_f);
    if (r.shadows_enabled && r.shadow_vs && r.shadow_map_dsv && r.shadow_map_srv && r.shadow_samp && r.shadow_rs) {
        const float ortho_size = 176.0f;
        const float texel_world = ortho_size / 2048.0f;
        const float raw_fx = (live && live->connected) ? (live->self_x - r.map_half_w) : (cam.x + std::sin(cam.yaw) * 44.0f);
        const float raw_fz = (live && live->connected) ? (live->self_z - r.map_half_h) : (cam.z + std::cos(cam.yaw) * 44.0f);
        const float sfx = std::floor(raw_fx / texel_world) * texel_world;
        const float sfz = std::floor(raw_fz / texel_world) * texel_world;
        const XMVECTOR sdir = XMVector3Normalize(XMVectorSet(sun_dir_now.x, sun_dir_now.y, sun_dir_now.z, 0.0f));
        const XMVECTOR focus = XMVectorSet(sfx, 0.0f, sfz, 1.0f);
        const XMVECTOR lpos = XMVectorAdd(focus, XMVectorScale(sdir, 145.0f));
        const XMMATRIX lview = XMMatrixLookAtLH(lpos, focus, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
        const XMMATRIX lproj = XMMatrixOrthographicLH(ortho_size, ortho_size, 1.0f, 360.0f);
        light_vp = lview * lproj;

        ID3D11ShaderResourceView* null_srvs[2] = {nullptr, nullptr};
        r.ctx->PSSetShaderResources(0, 2, null_srvs);
        r.ctx->OMSetRenderTargets(0, nullptr, r.shadow_map_dsv.Get());
        r.ctx->ClearDepthStencilView(r.shadow_map_dsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        D3D11_VIEWPORT svp{0.0f, 0.0f, 2048.0f, 2048.0f, 0.0f, 1.0f};
        r.ctx->RSSetViewports(1, &svp);
        r.ctx->RSSetState(r.shadow_rs.Get());
        r.ctx->IASetInputLayout(r.layout.Get());
        r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        r.ctx->VSSetShader(r.shadow_vs.Get(), nullptr, 0);
        r.ctx->PSSetShader(nullptr, nullptr, 0);
        r.ctx->VSSetConstantBuffers(0, 1, r.cb.GetAddressOf());
        for (const auto& gm : r.meshes) {
            if (!gm.casts_shadow) continue;
            const float dx = gm.sh_x - sfx, dz = gm.sh_z - sfz;
            if (dx * dx + dz * dz > 138.0f * 138.0f) continue;
            FrameCB scb{};
            XMStoreFloat4x4(&scb.wvp, XMMatrixTranspose(gm.world * light_vp));
            r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &scb, 0, 0);
            const UINT stride = sizeof(Vertex3D), offset = 0;
            r.ctx->IASetVertexBuffers(0, 1, gm.vb.GetAddressOf(), &stride, &offset);
            r.ctx->IASetIndexBuffer(gm.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
            r.ctx->DrawIndexed(gm.index_count, 0, 0);
        }
        // Also cast live Hero shadow using the dynamic rig if ready!
        if (live && live->connected) {
            const bool hero_female = ((live->self_char_no % 2u) == 1u) && (r.female_rig.loaded || !r.player_female_model.parts.empty());
            const LiveCharacterRig& rig = (hero_female && r.female_rig.loaded) ? r.female_rig : r.male_rig;
            const float travel_yaw = use_smooth_yaw
                                         ? (hero_smooth_yaw - 3.14159265f)
                                         : (static_cast<float>(live->self_dir & 31u) * (6.2831853f / 32.0f));
            const float yaw = use_smooth_yaw ? hero_smooth_yaw : (travel_yaw + 3.14159265f);
            const float s = r.char_model_scale * 1.18f;
            const XMMATRIX hw = XMMatrixTranslation(0.0f, -(rig.loaded ? rig.standing_min_y : r.player_model.min_y), 0.0f) *
                                XMMatrixRotationY(yaw) *
                                XMMatrixScaling(s, s, s) *
                                XMMatrixTranslation(live->self_x - r.map_half_w, 0.0f, live->self_z - r.map_half_h);
            FrameCB hcb{};
            XMStoreFloat4x4(&hcb.wvp, XMMatrixTranspose(hw * light_vp));
            r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &hcb, 0, 0);
            const UINT stride = sizeof(Vertex3D), offset = 0;
            for (int ds = 0; ds < 5; ++ds) {
                const auto& sl = r.hero_dyn[ds];
                if (!sl.dyn_vb || !sl.ib || sl.index_count == 0u) continue;
                r.ctx->IASetVertexBuffers(0, 1, sl.dyn_vb.GetAddressOf(), &stride, &offset);
                r.ctx->IASetIndexBuffer(sl.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                r.ctx->DrawIndexed(sl.index_count, 0, 0);
            }
        }
        has_shadow_map = true;
    }

    auto apply_lighting = [&](FrameCB& cb, bool use_fog, float spec_pow = 24.0f, float spec_int = 0.18f) {
        XMStoreFloat4x4(&cb.light_vp, XMMatrixTranspose(light_vp));
        cb.sun_dir = sun_dir_now;
        cb.sun_color = sun_col_now;
        cb.ambient_color = amb_col_now;
        cb.fog_color = use_fog ? fog_on : fog_off;
        cb.shadow_params = XMFLOAT4(has_shadow_map ? 1.0f : 0.0f, sh_strength, spec_pow, spec_int);
        for (int k = 0; k < 4; ++k) cb.lamp_pos[k] = near_lamps[k];
    };

    const bool use_hdr = (r.hdr_rtv && r.hdr_srv && r.hud_vs && r.tonemap_ps && r.post_cb && r.clamp_samp);
    ID3D11RenderTargetView* scene_rtv = use_hdr ? r.hdr_rtv.Get() : r.rtv.Get();
    const float bg[4] = {fog_on.x, fog_on.y, fog_on.z, 1.0f};
    r.ctx->ClearRenderTargetView(scene_rtv, bg);
    r.ctx->ClearDepthStencilView(r.dsv.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

    D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(r.width), static_cast<float>(r.height), 0.0f, 1.0f};
    r.ctx->RSSetViewports(1, &vp);
    r.ctx->RSSetState(r.rs.Get());
    r.ctx->OMSetRenderTargets(1, &scene_rtv, r.dsv.Get());
    // Paint live N-Age Skybox Cloud Dome with dynamic Day/Sunset/Night & twinkling stars!
    if (r.hud_vs && r.sky_ps && r.hud_dss && r.sky_cb) {
        ID3D11ShaderResourceView* active_sky = (r.loaded_map_id == 2u && r.sky_air_srv) ? r.sky_air_srv.Get() : r.sky_srv.Get();
        SkyCB scb{};
        scb.sky_params = XMFLOAT4(cam.yaw, cam.pitch, r.anim_time, night_f);
        scb.zenith_col = XMFLOAT4(
            mix3(mix3(0.03f, 0.22f, day_f), 0.24f, sunset_f * 0.6f),
            mix3(mix3(0.05f, 0.48f, day_f), 0.26f, sunset_f * 0.6f),
            mix3(mix3(0.14f, 0.84f, day_f), 0.48f, sunset_f * 0.6f),
            active_sky ? 1.0f : 0.0f);
        scb.horizon_col = XMFLOAT4(
            mix3(mix3(0.08f, 0.74f, day_f), 0.96f, sunset_f),
            mix3(mix3(0.12f, 0.84f, day_f), 0.50f, sunset_f),
            mix3(mix3(0.24f, 0.94f, day_f), 0.30f, sunset_f),
            sunset_f);
        r.ctx->UpdateSubresource(r.sky_cb.Get(), 0, nullptr, &scb, 0, 0);
        r.ctx->OMSetDepthStencilState(r.hud_dss.Get(), 0);
        r.ctx->IASetInputLayout(nullptr);
        r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        r.ctx->VSSetShader(r.hud_vs.Get(), nullptr, 0);
        r.ctx->PSSetShader(r.sky_ps.Get(), nullptr, 0);
        r.ctx->PSSetConstantBuffers(0, 1, r.sky_cb.GetAddressOf());
        r.ctx->PSSetSamplers(0, 1, r.samp.GetAddressOf());
        if (active_sky) r.ctx->PSSetShaderResources(0, 1, &active_sky);
        r.ctx->Draw(3, 0);
        r.ctx->OMSetDepthStencilState(nullptr, 0);
    }

    r.ctx->IASetInputLayout(r.layout.Get());
    r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    r.ctx->VSSetShader(r.vs.Get(), nullptr, 0);
    r.ctx->PSSetShader(r.ps.Get(), nullptr, 0);
    ID3D11SamplerState* samps[2] = {r.samp.Get(), r.shadow_samp.Get()};
    r.ctx->PSSetSamplers(0, 2, samps);
    if (has_shadow_map) {
        ID3D11ShaderResourceView* sh_srv = r.shadow_map_srv.Get();
        r.ctx->PSSetShaderResources(1, 1, &sh_srv);
    }

    const XMVECTOR eye = XMVectorSet(cam.x, cam.y, cam.z, 1.0f);
    const float cp = std::cos(cam.pitch);
    const XMVECTOR fwd = XMVectorSet(std::sin(cam.yaw) * cp, std::sin(cam.pitch), std::cos(cam.yaw) * cp, 0.0f);
    const XMMATRIX view = XMMatrixLookToLH(eye, fwd, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    const float aspect = static_cast<float>(r.width) / static_cast<float>(std::max(r.height, 1u));
    const XMMATRIX proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(58.0f), aspect, 0.5f, 4000.0f);
    const XMMATRIX vp_mat = view * proj;
    r.last_vp = vp_mat;
    const XMFLOAT4 cam_pos4(cam.x, cam.y, cam.z, 1.0f);

    for (const auto& gm : r.meshes) {
        // Hide tall props/trees whose canopy engulfs the camera eye so vision never blacks out.
        if (gm.is_prop) {
            const float dx = cam.x - gm.prop_cx, dz = cam.z - gm.prop_cz;
            if (dx * dx + dz * dz < (gm.prop_r + 1.5f) * (gm.prop_r + 1.5f)) continue;
        }
        FrameCB cb{};
        XMStoreFloat4x4(&cb.wvp, XMMatrixTranspose(gm.world * vp_mat));
        XMStoreFloat4x4(&cb.world, XMMatrixTranspose(gm.world));
        cb.use_tex = XMFLOAT4(gm.has_tex ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
        cb.tint = XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
        cb.cam_pos = cam_pos4;
        // Wet reflective roads & slick architecture during Rain / Thunder Storm!
        const float wet_f = (r.weather_mode == 2) ? 1.0f : ((r.weather_mode == 1) ? 0.72f : 0.0f);
        const float road_sp_pow = (wet_f > 0.01f) ? 38.0f : 24.0f;
        const float road_sp_int = 0.06f + wet_f * 0.34f;
        const float bld_sp_int = 0.16f + wet_f * 0.12f;
        apply_lighting(cb, true, gm.casts_shadow ? 56.0f : road_sp_pow, gm.casts_shadow ? bld_sp_int : road_sp_int);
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

    // Draw live server entities with exact original N-Age PC client animation:
    // constant standing ground floor (-model.min_y, ZERO crouch-slam!), exact SLERP+root_pos poses,
    // distance-driven stride lock, Run/Walk/Armed clips, and bone[29] rhand weapon attachment!
    if (live != nullptr && live->connected) {
        auto draw_actor = [&](float ex, float ez, uint8_t dir, bool moving, uint32_t seed,
                              const RendererCtx::ActorGpuModel& model,
                              float scale, float cr, float cg, float cb,
                              float swing_t = 0.0f, bool is_dead = false,
                              bool override_yaw = false, float custom_yaw = 0.0f,
                              bool use_stride_phase = false, float stride_phase = 0.0f,
                              bool run_mode = true, bool armed = false,
                              size_t* out_pose_idx = nullptr, XMMATRIX* out_actor_world = nullptr,
                              float flinch_t = 0.0f) {
            // N-Age character meshes face -Z at yaw=0; add +PI so facing matches travel vector (sin, cos)!
            const float travel_yaw = override_yaw
                                         ? (custom_yaw - 3.14159265f)
                                         : (static_cast<float>(dir & 31u) * (6.2831853f / 32.0f));
            const float yaw = override_yaw ? custom_yaw : (travel_yaw + 3.14159265f);
            const float lunge = (swing_t > 0.0f) ? std::sin(swing_t * 14.0f) * 0.35f : 0.0f;
            const float wx = ex - r.map_half_w + std::sin(travel_yaw) * lunge;
            const float wz = ez - r.map_half_h + std::cos(travel_yaw) * lunge;
            const bool has_real_anim = (model.poses.size() >= 16u);
            const float phase = r.anim_time * (moving ? 9.5f : 2.2f) + static_cast<float>(seed % 17u) * 0.7f;
            const float bob = is_dead ? -0.9f : (has_real_anim ? 0.0f : (moving ? std::fabs(std::sin(phase)) * 0.14f : 0.0f));
            const float tilt = is_dead ? 1.38f : (has_real_anim ? 0.0f : (swing_t > 0.0f ? 0.25f : 0.0f));
            if (!model.parts.empty()) {
                size_t pose_idx = 0u;
                if (model.poses.size() >= 76u) {
                    // 76-pose Player table: [0..3] Idle, [4..19] Walk(clip7), [20..35] ArmedWalk(clip9),
                    //   [36..51] Run(clip8), [52..67] ArmedRun(clip10), [68..72] Attack(clip15), [73..75] Die(clip3)
                    if (is_dead) pose_idx = 75u;
                    else if (swing_t > 0.0f) {
                        const float prog = std::clamp(1.0f - (swing_t / 0.35f), 0.0f, 0.999f);
                        pose_idx = 68u + static_cast<size_t>(prog * 5.0f);
                    } else if (moving) {
                        const double cyc = use_stride_phase
                                               ? std::fmod(static_cast<double>(stride_phase) * 16.0, 16.0)
                                               : std::fmod(static_cast<double>(r.anim_time) * 21.0 + static_cast<double>(seed % 16u), 16.0);
                        const size_t step = static_cast<size_t>(cyc < 0.0 ? (cyc + 16.0) : cyc) % 16u;
                        const size_t base = run_mode ? (armed ? 52u : 36u) : (armed ? 20u : 4u);
                        pose_idx = base + step;
                    } else {
                        pose_idx = static_cast<size_t>(r.anim_time * 3.0f + static_cast<float>(seed % 4u)) % 4u;
                    }
                } else if (model.poses.size() >= 28u) {
                    if (is_dead) pose_idx = 27u;
                    else if (swing_t > 0.0f) {
                        const float prog = std::clamp(1.0f - (swing_t / 0.35f), 0.0f, 0.999f);
                        pose_idx = 20u + static_cast<size_t>(prog * 5.0f);
                    } else if (moving) {
                        const double cyc = use_stride_phase
                                               ? std::fmod(static_cast<double>(stride_phase) * 16.0, 16.0)
                                               : std::fmod(static_cast<double>(r.anim_time) * 18.0 + static_cast<double>(seed % 16u), 16.0);
                        const size_t step = static_cast<size_t>(cyc < 0.0 ? (cyc + 16.0) : cyc) % 16u;
                        pose_idx = 4u + step;
                    } else {
                        pose_idx = static_cast<size_t>(r.anim_time * 2.6f + static_cast<float>(seed % 4u)) % 4u;
                    }
                } else if (model.poses.size() >= 12u) {
                    if (is_dead) pose_idx = 11u;
                    else if (swing_t > 0.0f) pose_idx = (swing_t > 0.23f) ? 7u : ((swing_t > 0.11f) ? 8u : 9u);
                    else if (moving) pose_idx = 1u + (static_cast<uint32_t>(r.anim_time * 12.0f + seed) % 6u);
                    else pose_idx = 0u;
                } else if (model.poses.size() > 1u && moving) {
                    pose_idx = static_cast<uint32_t>(r.anim_time * 8.0f + seed) % model.poses.size();
                }
                const auto& pose_parts = model.poses.empty() ? model.parts : model.poses[pose_idx];
                // CRITICAL FIX: ALWAYS use constant standing floor (-model.min_y), NEVER per-pose min_y,
                // so airborne running strides rise naturally above the ground instead of slamming downward!
                const float floor_y = model.min_y;
                const float s = r.char_model_scale * scale;
                const XMMATRIX w = XMMatrixTranslation(0.0f, -floor_y, 0.0f) *
                                   XMMatrixRotationX(tilt) *
                                   XMMatrixRotationY(yaw) *
                                   XMMatrixScaling(s, s, s) *
                                   XMMatrixTranslation(wx, bob, wz);
                if (out_pose_idx) *out_pose_idx = pose_idx;
                if (out_actor_world) *out_actor_world = w;
                for (const auto& part : pose_parts) {
                    FrameCB mcb{};
                    XMStoreFloat4x4(&mcb.wvp, XMMatrixTranspose(w * vp_mat));
                    XMStoreFloat4x4(&mcb.world, XMMatrixTranspose(w));
                    mcb.use_tex = XMFLOAT4(part.has_tex ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
                    const float fl = std::clamp(flinch_t / 0.28f, 0.0f, 1.0f);
                    const float tr = part.has_tex ? (1.0f + fl * 0.9f) : cr;
                    const float tg = part.has_tex ? (1.0f - fl * 0.45f) : cg;
                    const float tb = part.has_tex ? (1.0f - fl * 0.45f) : cb;
                    mcb.tint = XMFLOAT4(tr, tg, tb, 1.0f);
                    mcb.cam_pos = cam_pos4;
                    apply_lighting(mcb, false);
                    r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &mcb, 0, 0);
                    ID3D11ShaderResourceView* srvs[1] = {part.srv.Get()};
                    r.ctx->PSSetShaderResources(0, 1, srvs);
                    const UINT stride = sizeof(Vertex3D), offset = 0;
                    r.ctx->IASetVertexBuffers(0, 1, part.vb.GetAddressOf(), &stride, &offset);
                    r.ctx->IASetIndexBuffer(part.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                    r.ctx->DrawIndexed(part.index_count, 0, 0);
                    ++out_draws;
                    out_tris += part.index_count / 3u;
                }
                return;
            }
            if (!r.marker_vb || !r.marker_ib) return;
            const XMMATRIX w = XMMatrixScaling(scale, scale, scale) * XMMatrixTranslation(wx, bob, wz);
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
        const bool hero_female = ((live->self_char_no % 2u) == 1u) && (r.female_rig.loaded || !r.player_female_model.parts.empty());
        const auto& hero_mdl = hero_female
                                   ? r.player_female_model
                                   : ((live->equip[1].id != 0u && !r.player_outfits[live->equip[1].id % 4u].parts.empty())
                                          ? r.player_outfits[live->equip[1].id % 4u]
                                          : r.player_model);
        const bool hero_armed = (live->equip[2].id != 0u);
        size_t hero_pose_idx = 0u;
        XMMATRIX hero_world = XMMatrixIdentity();
        bool hero_used_dyn = false;
        float hero_shadow_lift = 0.0f;
        // Real-time 60/144 FPS Continuous SLERP + Cross-Fade Dynamic Skinning + Real Equip Visuals (Hair/Body/Leg/Foot)!
        if (hero_blend && hero_blend->active &&
            UpdateHeroDynamicRig(r, hero_female, live->equip[0].id, live->equip[1].id, live->equip[3].id, live->equip[4].id,
                                 hero_blend->frame_a, hero_blend->frame_b, hero_blend->blend_w)) {
            hero_used_dyn = true;
            const LiveCharacterRig& rig = (hero_female && r.female_rig.loaded) ? r.female_rig : r.male_rig;
            const float travel_yaw = use_smooth_yaw
                                         ? (hero_smooth_yaw - 3.14159265f)
                                         : (static_cast<float>(live->self_dir & 31u) * (6.2831853f / 32.0f));
            const float yaw = use_smooth_yaw ? hero_smooth_yaw : (travel_yaw + 3.14159265f);
            const float lunge = (hero_atk_swing > 0.0f) ? std::sin(hero_atk_swing * 14.0f) * 0.35f : 0.0f;
            const float wx = live->self_x - r.map_half_w + std::sin(travel_yaw) * lunge;
            const float wz = live->self_z - r.map_half_h + std::cos(travel_yaw) * lunge;
            const float s = r.char_model_scale * 1.18f;
            const float mount_y = (vehicle_idx > 0 && !live->is_dead) ? 0.92f : (is_sitting && !live->is_dead ? -0.58f : 0.0f);
            hero_world = XMMatrixTranslation(0.0f, -rig.standing_min_y, 0.0f) *
                         XMMatrixRotationX(live->is_dead ? 1.38f : (is_sitting ? -0.18f : 0.0f)) *
                         XMMatrixRotationY(yaw) *
                         XMMatrixScaling(s, s, s) *
                         XMMatrixTranslation(wx, live->is_dead ? -0.9f : mount_y, wz);
            hero_shadow_lift = std::clamp(r.hero_live_min_y - rig.standing_min_y, 0.0f, 0.45f);
            for (int ds = 0; ds < 5; ++ds) {
                const auto& sl = r.hero_dyn[ds];
                if (!sl.dyn_vb || !sl.ib || sl.index_count == 0u) continue;
                FrameCB mcb{};
                XMStoreFloat4x4(&mcb.wvp, XMMatrixTranspose(hero_world * vp_mat));
                XMStoreFloat4x4(&mcb.world, XMMatrixTranspose(hero_world));
                mcb.use_tex = XMFLOAT4(sl.has_tex ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
                mcb.tint = XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
                mcb.cam_pos = cam_pos4;
                apply_lighting(mcb, false);
                r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &mcb, 0, 0);
                ID3D11ShaderResourceView* srvs[1] = {sl.srv.Get()};
                r.ctx->PSSetShaderResources(0, 1, srvs);
                const UINT stride = sizeof(Vertex3D), offset = 0;
                r.ctx->IASetVertexBuffers(0, 1, sl.dyn_vb.GetAddressOf(), &stride, &offset);
                r.ctx->IASetIndexBuffer(sl.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                r.ctx->DrawIndexed(sl.index_count, 0, 0);
                ++out_draws;
                out_tris += sl.index_count / 3u;
            }
        } else {
            draw_actor(live->self_x, live->self_z, live->self_dir, live->self_moving, live->self_id,
                       hero_mdl, 1.18f, 1.0f, 0.85f, 0.1f, hero_atk_swing, live->is_dead,
                       use_smooth_yaw, hero_smooth_yaw, true, hero_stride_phase, live->self_run_mode, hero_armed,
                       &hero_pose_idx, &hero_world);
            hero_shadow_lift = (hero_pose_idx < hero_mdl.pose_min_y.size())
                                   ? std::clamp(hero_mdl.pose_min_y[hero_pose_idx] - hero_mdl.min_y, 0.0f, 0.45f)
                                   : 0.0f;
        }
        bool hero_wp_glow_ok = false;
        XMFLOAT3 hero_wp_base{}, hero_wp_tip{};
        int hero_wp_tier = 1; // 1=+4..6 Cyan, 2=+7..8 Gold, 3=+9..10 Mythic Crimson-Violet!
        // Attach real 3D weapon mesh (item\w_001..w_006.bin) directly to live 60 FPS bone[29] (rhand)!
        if (hero_armed && !live->is_dead) {
            const uint16_t wid = live->equip[2].id;
            const int wi = static_cast<int>(wid % 6u);
            const auto& wparts = !r.weapon_models[wi].empty() ? r.weapon_models[wi] : r.weapon_models[0];
            if (!wparts.empty() && (hero_used_dyn || hero_pose_idx < hero_mdl.pose_rhand_mats.size())) {
                const auto& hm = hero_used_dyn ? r.hero_live_rhand : hero_mdl.pose_rhand_mats[hero_pose_idx];
                const XMMATRIX hand_m(
                    hm[0],  hm[1],  hm[2],  hm[3],
                    hm[4],  hm[5],  hm[6],  hm[7],
                    hm[8],  hm[9],  hm[10], hm[11],
                    hm[12], hm[13], hm[14], hm[15]);
                const float ws = r.weapon_scale / (r.char_model_scale * 1.18f);
                const XMMATRIX ww = XMMatrixScaling(ws, ws, ws) *
                                    XMMatrixRotationX(-0.35f) *
                                    hand_m *
                                    hero_world;
                XMStoreFloat3(&hero_wp_base, XMVector3TransformCoord(XMVectorSet(0.0f, 0.35f, 0.0f, 1.0f), ww));
                XMStoreFloat3(&hero_wp_tip, XMVector3TransformCoord(XMVectorSet(0.0f, 1.15f, 0.0f, 1.0f), ww));
                hero_wp_glow_ok = true;
                hero_wp_tier = (upgrade_vfx_t > 0.0f || wid >= 16000u) ? 3 : ((wid >= 12000u || (wid % 3u) == 2u) ? 2 : 1);
                for (const auto& wp : wparts) {
                    FrameCB wcb{};
                    XMStoreFloat4x4(&wcb.wvp, XMMatrixTranspose(ww * vp_mat));
                    XMStoreFloat4x4(&wcb.world, XMMatrixTranspose(ww));
                    wcb.use_tex = XMFLOAT4(wp.has_tex ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
                    wcb.tint = XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
                    wcb.cam_pos = cam_pos4;
                    apply_lighting(wcb, false, 48.0f, 0.42f); // metallic weapon specular sheen!
                    r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &wcb, 0, 0);
                    ID3D11ShaderResourceView* srvs[1] = {wp.srv.Get()};
                    r.ctx->PSSetShaderResources(0, 1, srvs);
                    const UINT stride = sizeof(Vertex3D), offset = 0;
                    r.ctx->IASetVertexBuffers(0, 1, wp.vb.GetAddressOf(), &stride, &offset);
                    r.ctx->IASetIndexBuffer(wp.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                    r.ctx->DrawIndexed(wp.index_count, 0, 0);
                    ++out_draws;
                    out_tris += wp.index_count / 3u;
                }
            }
        }
        // Render Real 3D Mountable N-Age Cyber-Vehicle (char\car00..car02.bin) beneath Hero when mounted [U]!
        if (vehicle_idx >= 1 && vehicle_idx <= 3 && !live->is_dead) {
            int vi = vehicle_idx - 1;
            if (r.vehicle_models[vi].empty()) vi = 0;
            const auto& vparts = r.vehicle_models[vi];
            if (!vparts.empty()) {
                const float travel_yaw = use_smooth_yaw
                                             ? (hero_smooth_yaw - 3.14159265f)
                                             : (static_cast<float>(live->self_dir & 31u) * (6.2831853f / 32.0f));
                const float vyaw = use_smooth_yaw ? hero_smooth_yaw : (travel_yaw + 3.14159265f);
                const float vs = r.vehicle_scale[vi];
                const float hover_bob = live->self_moving ? std::sin(r.anim_time * 18.0f) * 0.05f : std::sin(r.anim_time * 3.5f) * 0.04f;
                const XMMATRIX vw = XMMatrixTranslation(0.0f, -r.vehicle_min_y[vi], 0.0f) *
                                    XMMatrixRotationY(vyaw) *
                                    XMMatrixScaling(vs, vs, vs) *
                                    XMMatrixTranslation(live->self_x - r.map_half_w, 0.08f + hover_bob, live->self_z - r.map_half_h);
                for (const auto& vp_m : vparts) {
                    FrameCB vcb{};
                    XMStoreFloat4x4(&vcb.wvp, XMMatrixTranspose(vw * vp_mat));
                    XMStoreFloat4x4(&vcb.world, XMMatrixTranspose(vw));
                    vcb.use_tex = XMFLOAT4(vp_m.has_tex ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
                    vcb.tint = XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
                    vcb.cam_pos = cam_pos4;
                    apply_lighting(vcb, false, 64.0f, 0.45f); // glossy cyber-chassis specular!
                    r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &vcb, 0, 0);
                    ID3D11ShaderResourceView* srvs[1] = {vp_m.srv.Get()};
                    r.ctx->PSSetShaderResources(0, 1, srvs);
                    const UINT stride = sizeof(Vertex3D), offset = 0;
                    r.ctx->IASetVertexBuffers(0, 1, vp_m.vb.GetAddressOf(), &stride, &offset);
                    r.ctx->IASetIndexBuffer(vp_m.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                    r.ctx->DrawIndexed(vp_m.index_count, 0, 0);
                    ++out_draws; out_tris += vp_m.index_count / 3u;
                }
            }
        }
        int remote_rig_used = 0;
        for (const auto& e : live->entities) {
            const auto& mdl = ResolveEntityModel(r, e);
            const bool mob_dead = (e.kind == LiveEntityKind::Monster && e.max_hp > 0u && e.hp == 0u);
            const bool boss = IsBossEntity(e);
            bool has_ea = false;
            float ea_yaw = 0.0f, ea_stride = 0.0f, ea_atk = 0.0f, ea_flinch = 0.0f;
            const EntityAnimState* ea_ptr = nullptr;
            if (ent_anims) {
                if (auto it = ent_anims->find(e.id); it != ent_anims->end() && it->second.init) {
                    ea_ptr = &it->second;
                    has_ea = true;
                    ea_yaw = it->second.yaw;
                    ea_stride = it->second.stride;
                    ea_atk = it->second.atk_t;
                    ea_flinch = it->second.flinch_t;
                }
            }
            if (e.kind == LiveEntityKind::Player) {
                // Up to 4 remote online players get full 60/144 FPS continuous SLERP + Cross-Fade + live rhand weapon!
                bool drew_dyn = false;
                if (remote_rig_used < 4 && ea_ptr && ea_ptr->anim_state >= 0) {
                    const bool r_female = ((e.model % 2u) == 1u) && r.female_rig.loaded;
                    float r_min_y = 0.0f;
                    const uint16_t rh = static_cast<uint16_t>(e.id % 4u);
                    const uint16_t rb = static_cast<uint16_t>((e.id * 3u + 1u) % 24u);
                    const uint16_t rl = static_cast<uint16_t>((e.id * 5u + 2u) % 24u);
                    const uint16_t rf = static_cast<uint16_t>((e.id * 7u + 3u) % 24u);
                    if (UpdateDynamicRigSlots(r, r.remote_dyn[remote_rig_used], r.remote_live_rhand[remote_rig_used],
                                              r_min_y, r_female, rh, rb, rl, rf,
                                              ea_ptr->prev_frame, ea_ptr->cur_frame, ea_ptr->blend_w)) {
                        const LiveCharacterRig& rig = (r_female && r.female_rig.loaded) ? r.female_rig : r.male_rig;
                        const float yaw = has_ea ? ea_yaw : (static_cast<float>(e.dir & 31u) * (6.2831853f / 32.0f) + 3.14159265f);
                        const float s = r.char_model_scale * 1.12f;
                        const XMMATRIX rw = XMMatrixTranslation(0.0f, -rig.standing_min_y, 0.0f) *
                                            XMMatrixRotationY(yaw) *
                                            XMMatrixScaling(s, s, s) *
                                            XMMatrixTranslation(e.x - r.map_half_w, 0.0f, e.z - r.map_half_h);
                        const float fl = std::clamp(ea_flinch / 0.28f, 0.0f, 1.0f);
                        for (int ds = 0; ds < 5; ++ds) {
                            const auto& sl = r.remote_dyn[remote_rig_used][ds];
                            if (!sl.dyn_vb || !sl.ib || sl.index_count == 0u) continue;
                            FrameCB mcb{};
                            XMStoreFloat4x4(&mcb.wvp, XMMatrixTranspose(rw * vp_mat));
                            XMStoreFloat4x4(&mcb.world, XMMatrixTranspose(rw));
                            mcb.use_tex = XMFLOAT4(sl.has_tex ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
                            mcb.tint = XMFLOAT4(1.0f + fl * 0.9f, 1.0f - fl * 0.45f, 1.0f - fl * 0.45f, 1.0f);
                            mcb.cam_pos = cam_pos4;
                            apply_lighting(mcb, false, 28.0f, 0.24f);
                            r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &mcb, 0, 0);
                            ID3D11ShaderResourceView* srvs[1] = {sl.srv.Get()};
                            r.ctx->PSSetShaderResources(0, 1, srvs);
                            const UINT stride = sizeof(Vertex3D), offset = 0;
                            r.ctx->IASetVertexBuffers(0, 1, sl.dyn_vb.GetAddressOf(), &stride, &offset);
                            r.ctx->IASetIndexBuffer(sl.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                            r.ctx->DrawIndexed(sl.index_count, 0, 0);
                            ++out_draws; out_tris += sl.index_count / 3u;
                        }
                        // Attach live 3D weapon to remote player's right hand bone[29]!
                        const auto& wparts = !r.weapon_models[e.id % 6u].empty() ? r.weapon_models[e.id % 6u] : r.weapon_models[0];
                        if (!wparts.empty()) {
                            const auto& hm = r.remote_live_rhand[remote_rig_used];
                            const XMMATRIX hand_m(
                                hm[0], hm[1], hm[2], hm[3], hm[4], hm[5], hm[6], hm[7],
                                hm[8], hm[9], hm[10], hm[11], hm[12], hm[13], hm[14], hm[15]);
                            const float ws = r.weapon_scale / (r.char_model_scale * 1.12f);
                            const XMMATRIX ww = XMMatrixScaling(ws, ws, ws) * XMMatrixRotationX(-0.35f) * hand_m * rw;
                            for (const auto& wp : wparts) {
                                FrameCB wcb{};
                                XMStoreFloat4x4(&wcb.wvp, XMMatrixTranspose(ww * vp_mat));
                                XMStoreFloat4x4(&wcb.world, XMMatrixTranspose(ww));
                                wcb.use_tex = XMFLOAT4(wp.has_tex ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
                                wcb.tint = XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
                                wcb.cam_pos = cam_pos4;
                                apply_lighting(wcb, false, 48.0f, 0.42f);
                                r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &wcb, 0, 0);
                                ID3D11ShaderResourceView* srvs[1] = {wp.srv.Get()};
                                r.ctx->PSSetShaderResources(0, 1, srvs);
                                const UINT stride = sizeof(Vertex3D), offset = 0;
                                r.ctx->IASetVertexBuffers(0, 1, wp.vb.GetAddressOf(), &stride, &offset);
                                r.ctx->IASetIndexBuffer(wp.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                                r.ctx->DrawIndexed(wp.index_count, 0, 0);
                                ++out_draws; out_tris += wp.index_count / 3u;
                            }
                        }
                        ++remote_rig_used;
                        drew_dyn = true;
                    }
                }
                if (!drew_dyn) {
                    draw_actor(e.x, e.z, e.dir, e.moving, e.id, mdl, 1.12f, 0.2f, 1.0f, 0.3f,
                               ea_atk, false, has_ea, ea_yaw, has_ea, ea_stride, e.speed >= 5.5f, false, nullptr, nullptr, ea_flinch);
                }
            } else if (e.kind == LiveEntityKind::Npc)
                draw_actor(e.x, e.z, e.dir, e.moving, e.id, mdl, 1.0f, 0.2f, 0.85f, 1.0f,
                           0.0f, false, has_ea, ea_yaw, has_ea, ea_stride);
            else
                draw_actor(e.x, e.z, e.dir, e.moving, e.id, mdl, boss ? 1.55f : 1.05f,
                           boss ? 1.0f : 1.0f, boss ? 0.35f : 0.2f, boss ? 0.12f : 0.2f,
                           ea_atk, mob_dead, has_ea, ea_yaw, has_ea, ea_stride, false, false, nullptr, nullptr, ea_flinch);
        }

        // Spinning 3D Ground Drops (Gold Coins & Rarity Loot Crystals!)
        if (r.drop_vb && r.drop_ib && r.drop_idx_count > 0u && !live->ground_drops.empty()) {
            for (const auto& d : live->ground_drops) {
                const float bob = 0.65f + std::sin(r.anim_time * 4.2f + static_cast<float>(d.handle % 19u)) * 0.18f;
                const float spin = r.anim_time * 2.8f + static_cast<float>(d.handle % 31u);
                const bool is_gold = (d.item_id == 0u);
                const bool is_rare = (!is_gold && (r.item_body_slot.count(d.item_id) > 0u ||
                                                   (d.item_id >= 41000u && d.item_id <= 42000u)));
                const XMMATRIX dw = XMMatrixRotationY(spin) *
                                    XMMatrixScaling(is_rare ? 1.25f : 1.0f, is_rare ? 1.25f : 1.0f, is_rare ? 1.25f : 1.0f) *
                                    XMMatrixTranslation(d.x - r.map_half_w, bob, d.z - r.map_half_h);
                FrameCB dcb{};
                XMStoreFloat4x4(&dcb.wvp, XMMatrixTranspose(dw * vp_mat));
                XMStoreFloat4x4(&dcb.world, XMMatrixTranspose(dw));
                dcb.sun_dir = XMFLOAT4(0.45f, 0.85f, -0.35f, 0.0f);
                dcb.use_tex = XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
                dcb.tint = is_gold ? XMFLOAT4(1.0f, 0.85f, 0.18f, 1.0f)
                                   : (is_rare ? XMFLOAT4(0.85f, 0.35f, 1.0f, 1.0f) : XMFLOAT4(0.28f, 0.90f, 1.0f, 1.0f));
                dcb.cam_pos = cam_pos4;
                dcb.fog_color = fog_off;
                r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &dcb, 0, 0);
                const UINT stride = sizeof(Vertex3D), offset = 0;
                r.ctx->IASetVertexBuffers(0, 1, r.drop_vb.GetAddressOf(), &stride, &offset);
                r.ctx->IASetIndexBuffer(r.drop_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                r.ctx->DrawIndexed(r.drop_idx_count, 0, 0);
                ++out_draws; out_tris += r.drop_idx_count / 3u;
            }
        }

        // Soft contact blob shadows beneath every hero, player, NPC, and monster (grounds actors!).
        if (r.shadow_vb && r.shadow_ib && r.shadow_idx_count > 0u && r.hud_blend && r.vfx_dss) {
            const float bf[4] = {0, 0, 0, 0};
            r.ctx->OMSetBlendState(r.hud_blend.Get(), bf, 0xFFFFFFFFu);
            r.ctx->OMSetDepthStencilState(r.vfx_dss.Get(), 0);
            auto draw_shadow = [&](float sx_, float sz_, float rad) {
                const XMMATRIX sw = XMMatrixScaling(rad, 1.0f, rad) *
                                    XMMatrixTranslation(sx_ - r.map_half_w, 0.0f, sz_ - r.map_half_h);
                FrameCB scb{};
                XMStoreFloat4x4(&scb.wvp, XMMatrixTranspose(sw * vp_mat));
                XMStoreFloat4x4(&scb.world, XMMatrixTranspose(sw));
                scb.sun_dir = XMFLOAT4(0.0f, 1.0f, 0.0f, 0.0f);
                scb.use_tex = XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
                scb.tint = XMFLOAT4(0.0f, 0.0f, 0.0f, 0.44f);
                scb.cam_pos = cam_pos4;
                scb.fog_color = fog_off;
                r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &scb, 0, 0);
                const UINT stride = sizeof(Vertex3D), offset = 0;
                r.ctx->IASetVertexBuffers(0, 1, r.shadow_vb.GetAddressOf(), &stride, &offset);
                r.ctx->IASetIndexBuffer(r.shadow_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                r.ctx->DrawIndexed(r.shadow_idx_count, 0, 0);
                ++out_draws; out_tris += r.shadow_idx_count / 3u;
            };
            // Shrink hero contact shadow subtly during mid-air run flight phase for real 3D height cue!
            draw_shadow(live->self_x, live->self_z, std::max(0.78f, 1.08f - hero_shadow_lift * 0.55f));
            for (const auto& e : live->entities) {
                draw_shadow(e.x, e.z, (e.kind == LiveEntityKind::Monster) ? 0.92f : 0.98f);
            }
            r.ctx->OMSetBlendState(nullptr, bf, 0xFFFFFFFFu);
            r.ctx->OMSetDepthStencilState(nullptr, 0);
        }

        // Additive real N-Age effect\*.ntb 3D billboard VFX sprites (slash flare, buff aura, hit sparks)!
        if (r.vfx_vb && r.vfx_ib && r.vfx_blend && r.vfx_dss) {
            const float bf[4] = {0, 0, 0, 0};
            r.ctx->OMSetBlendState(r.vfx_blend.Get(), bf, 0xFFFFFFFFu);
            r.ctx->OMSetDepthStencilState(r.vfx_dss.Get(), 0);
            const XMMATRIX bill_rot = XMMatrixRotationY(cam.yaw);
            auto draw_vfx = [&](int slot, float vx, float vy, float vz, float size, float cr, float cg, float cb, float alpha) {
                if (slot < 0 || slot >= 3 || !r.vfx_srvs[slot]) return;
                const XMMATRIX vw = XMMatrixScaling(size, size, size) * bill_rot *
                                    XMMatrixTranslation(vx - r.map_half_w, vy, vz - r.map_half_h);
                FrameCB vcb{};
                XMStoreFloat4x4(&vcb.wvp, XMMatrixTranspose(vw * vp_mat));
                XMStoreFloat4x4(&vcb.world, XMMatrixTranspose(vw));
                vcb.sun_dir = XMFLOAT4(0, 1, 0, 0);
                vcb.use_tex = XMFLOAT4(1.0f, 1.0f, 0.0f, 0.0f);
                vcb.tint = XMFLOAT4(cr, cg, cb, alpha);
                vcb.cam_pos = cam_pos4;
                vcb.fog_color = fog_off;
                r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &vcb, 0, 0);
                ID3D11ShaderResourceView* srvs[1] = {r.vfx_srvs[slot].Get()};
                r.ctx->PSSetShaderResources(0, 1, srvs);
                const UINT stride = sizeof(Vertex3D), offset = 0;
                r.ctx->IASetVertexBuffers(0, 1, r.vfx_vb.GetAddressOf(), &stride, &offset);
                r.ctx->IASetIndexBuffer(r.vfx_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                r.ctx->DrawIndexed(6u, 0, 0);
                ++out_draws; out_tris += 2u;
            };
            if (hero_atk_swing > 0.0f) {
                const float yaw = static_cast<float>(live->self_dir & 31u) * (6.2831853f / 32.0f);
                const float fx = live->self_x + std::sin(yaw) * 1.4f;
                const float fz = live->self_z + std::cos(yaw) * 1.4f;
                draw_vfx(0, fx, 2.2f, fz, 2.8f + (0.35f - hero_atk_swing) * 3.5f, 1.0f, 0.86f, 0.35f, 0.92f);
                draw_vfx(2, live->self_x, 1.8f, live->self_z, 2.2f, 1.0f, 0.72f, 0.25f, 0.65f);
            }
            // Class-Matched 3D Skill Burst VFX (Martial Gold / Sword Crimson / Chakra Electric Cyan / Prana Ice-Violet)!
            if (skill_vfx_t > 0.0f) {
                const float p = std::clamp(1.0f - (skill_vfx_t / 0.72f), 0.0f, 1.0f);
                const float a = std::clamp(skill_vfx_t / 0.35f, 0.0f, 1.0f);
                float sr = 1.0f, sg = 0.84f, sb = 0.25f; // 0=Martial Gold
                if (skill_vfx_kind == 1) { sr = 1.0f; sg = 0.28f; sb = 0.22f; }      // Sword Crimson
                else if (skill_vfx_kind == 2) { sr = 0.25f; sg = 0.92f; sb = 1.0f; } // Chakra Cyan
                else if (skill_vfx_kind == 3) { sr = 0.76f; sg = 0.42f; sb = 1.0f; } // Prana Violet
                // Rising energy pillar + expanding shockwave around hero
                draw_vfx(1, live->self_x, 1.6f + p * 3.8f, live->self_z, 3.2f + p * 3.4f, sr, sg, sb, a * 0.92f);
                draw_vfx(2, live->self_x, 2.4f, live->self_z, 2.6f + p * 4.5f, sr, sg, sb, a * 0.85f);
                // Impact burst on targeted monster!
                if (live->target_id != 0u) {
                    for (const auto& e : live->entities) {
                        if (e.id == live->target_id) {
                            draw_vfx(0, e.x, 2.3f + p * 1.4f, e.z, 3.6f + p * 2.8f, sr, sg, sb, a * 0.96f);
                            draw_vfx(2, e.x, 2.0f, e.z, 2.8f + p * 3.0f, 1.0f, 1.0f, 1.0f, a * 0.72f);
                            break;
                        }
                    }
                }
            }
            // Weapon Upgrade Aura (+4..+6 Cyan / +7..+8 Solar Gold / +9..+10 Mythic Crimson-Violet) attached to live blade!
            if (hero_wp_glow_ok) {
                float ar = 0.28f, ag = 0.90f, ab = 1.0f;
                if (hero_wp_tier == 2) { ar = 1.0f; ag = 0.84f; ab = 0.22f; }
                else if (hero_wp_tier >= 3) { ar = 1.0f; ag = 0.30f; ab = 0.88f; }
                const float pulse = 0.85f + std::sin(r.anim_time * 7.5f) * 0.20f;
                draw_vfx(0, hero_wp_tip.x + r.map_half_w, hero_wp_tip.y, hero_wp_tip.z + r.map_half_h,
                         1.15f * pulse, ar, ag, ab, 0.85f);
                draw_vfx(1, hero_wp_base.x + r.map_half_w, hero_wp_base.y, hero_wp_base.z + r.map_half_h,
                         0.95f * pulse, ar, ag, ab, 0.62f);
            }
            // Upgrade Success / Forging Celebration Burst!
            if (upgrade_vfx_t > 0.0f) {
                const float up = std::clamp(1.0f - (upgrade_vfx_t / 2.2f), 0.0f, 1.0f);
                const float ua = std::clamp(upgrade_vfx_t / 0.8f, 0.0f, 1.0f);
                draw_vfx(1, live->self_x, 1.8f + up * 4.2f, live->self_z, 3.8f + up * 3.0f, 1.0f, 0.45f, 0.95f, ua * 0.95f);
                draw_vfx(2, live->self_x, 2.5f, live->self_z, 3.2f + std::sin(r.anim_time * 16.0f) * 0.6f, 1.0f, 0.88f, 0.28f, ua * 0.90f);
            }
            // Smart Auto-Navigator 3D Destination Beacon Pillar!
            if (nav_active) {
                const float np = 2.0f + std::sin(r.anim_time * 5.0f) * 0.45f;
                draw_vfx(1, nav_x, 2.2f, nav_z, np, 0.25f, 0.95f, 1.0f, 0.82f);
                draw_vfx(0, nav_x, 4.4f + std::sin(r.anim_time * 4.0f) * 0.5f, nav_z, 1.8f, 0.65f, 1.0f, 1.0f, 0.88f);
            }
            // Vehicle Cyber Headlight & Neon Exhaust Thruster VFX!
            if (vehicle_idx > 0 && !live->is_dead) {
                const float tyaw = use_smooth_yaw
                                       ? (hero_smooth_yaw - 3.14159265f)
                                       : (static_cast<float>(live->self_dir & 31u) * (6.2831853f / 32.0f));
                const float fx = std::sin(tyaw), fz = std::cos(tyaw);
                draw_vfx(0, live->self_x + fx * 2.3f, 1.05f, live->self_z + fz * 2.3f, 2.2f, 0.78f, 0.94f, 1.0f, 0.85f);
                const float boost = live->self_moving ? (1.9f + std::sin(r.anim_time * 28.0f) * 0.4f) : 1.15f;
                draw_vfx(2, live->self_x - fx * 2.2f, 0.85f, live->self_z - fz * 2.2f, boost, 0.22f, 0.85f, 1.0f, 0.88f);
            }
            // Sit / Rest [Insert] emerald recovery aura!
            if (is_sitting && !live->is_dead) {
                draw_vfx(1, live->self_x, 1.1f + std::sin(r.anim_time * 3.2f) * 0.25f, live->self_z,
                         2.4f, 0.30f, 1.0f, 0.55f, 0.68f);
            }
            // Crisp 3D click-to-move light pin at destination while walking!
            if (walk_ring_t > 0.0f) {
                const float wa = std::clamp(walk_ring_t / 0.8f, 0.0f, 1.0f);
                draw_vfx(0, walk_ring_x, 1.25f + (1.0f - wa) * 0.8f, walk_ring_z, 1.45f, 0.35f, 0.95f, 1.0f, wa * 0.85f);
            }
            // Warm glowing city streetlamp bulb halos at dusk & night!
            if (lamp_glow > 0.12f && !r.streetlamps.empty()) {
                const float hx = live->self_x - r.map_half_w, hz = live->self_z - r.map_half_h;
                int drawn_lamps = 0;
                for (const auto& lp : r.streetlamps) {
                    const float dx = lp.wx - hx, dz = lp.wz - hz;
                    if (dx * dx + dz * dz > 110.0f * 110.0f) continue;
                    const float pulse = 3.2f + std::sin(r.anim_time * 3.2f + lp.wx * 0.17f) * 0.25f;
                    draw_vfx(0, lp.wx + r.map_half_w, lp.wy, lp.wz + r.map_half_h, pulse,
                             1.0f, 0.82f, 0.44f, lamp_glow * 0.82f);
                    if (++drawn_lamps >= 36) break;
                }
            }
            if (!live->active_buffs.empty()) {
                draw_vfx(1, live->self_x, 2.0f + std::sin(r.anim_time * 4.0f) * 0.3f, live->self_z,
                         2.6f, 0.35f, 0.92f, 1.0f, 0.75f);
            }
            // Level-Up golden celebration starburst pillar!
            if (levelup_vfx_t > 0.0f) {
                const float prog = 1.0f - (levelup_vfx_t / 3.2f);
                draw_vfx(1, live->self_x, 1.8f + prog * 3.8f, live->self_z, 4.6f + prog * 2.2f, 1.0f, 0.88f, 0.22f, 0.95f);
                draw_vfx(2, live->self_x, 2.4f, live->self_z, 3.8f + std::sin(r.anim_time * 12.0f) * 0.5f, 1.0f, 0.95f, 0.55f, 0.85f);
            }
            // Hit impact sparks directly on target monster!
            if (hit_flash_t > 0.0f && live->target_id != 0u) {
                for (const auto& e : live->entities) {
                    if (e.id != live->target_id) continue;
                    draw_vfx(0, e.x, 2.3f, e.z, 2.6f + (0.25f - hit_flash_t) * 5.0f, 1.0f, 0.78f, 0.25f, 0.95f);
                    break;
                }
            }
            // Pulsing Boss aura flame VFX on live Bosses!
            for (const auto& e : live->entities) {
                if (IsBossEntity(e) && !(e.max_hp > 0u && e.hp == 0u)) {
                    draw_vfx(2, e.x, 2.8f + std::sin(r.anim_time * 3.5f) * 0.4f, e.z, 3.6f, 1.0f, 0.26f, 0.12f, 0.65f);
                }
            }
            r.ctx->OMSetBlendState(nullptr, bf, 0xFFFFFFFFu);
            r.ctx->OMSetDepthStencilState(nullptr, 0);
        }

        // Depth-tested 3D ground rings (walk marker + target selection) inside the real world!
        if (r.ring_vb && r.ring_ib && r.ring_idx_count > 0u) {
            auto draw_ring_3d = [&](float rx, float rz, float radius, float cr, float cg, float cb) {
                const XMMATRIX w = XMMatrixScaling(radius, 1.0f, radius) *
                                   XMMatrixTranslation(rx - r.map_half_w, 0.0f, rz - r.map_half_h);
                FrameCB rcb{};
                XMStoreFloat4x4(&rcb.wvp, XMMatrixTranspose(w * vp_mat));
                XMStoreFloat4x4(&rcb.world, XMMatrixTranspose(w));
                rcb.sun_dir = XMFLOAT4(0.0f, 1.0f, 0.0f, 0.0f);
                rcb.use_tex = XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
                rcb.tint = XMFLOAT4(cr, cg, cb, 1.0f);
                r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &rcb, 0, 0);
                const UINT stride = sizeof(Vertex3D), offset = 0;
                r.ctx->IASetVertexBuffers(0, 1, r.ring_vb.GetAddressOf(), &stride, &offset);
                r.ctx->IASetIndexBuffer(r.ring_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                r.ctx->DrawIndexed(r.ring_idx_count, 0, 0);
                ++out_draws;
                out_tris += r.ring_idx_count / 3u;
            };
            if (walk_ring_t > 0.0f) {
                const float rad = 0.8f + (1.0f - walk_ring_t / 0.8f) * 1.4f;
                draw_ring_3d(walk_ring_x, walk_ring_z, rad, 0.35f, 0.95f, 1.0f);
            }
            if (nav_active) {
                const float nrad = 1.6f + std::sin(r.anim_time * 6.0f) * 0.35f;
                draw_ring_3d(nav_x, nav_z, nrad, 0.22f, 0.95f, 1.0f);
            }
            // Hero gold footing ring (always visible so the player pops in crowded fights!)
            draw_ring_3d(live->self_x, live->self_z, 1.15f, 1.0f, 0.84f, 0.25f);
            // Active buff cyan aura ring around hero
            if (!live->active_buffs.empty()) {
                const float aura = 1.65f + std::sin(r.anim_time * 5.0f) * 0.25f;
                draw_ring_3d(live->self_x, live->self_z, aura, 0.30f, 0.95f, 1.0f);
            }
            // Combat slash burst VFX ring expanding outward on swing!
            if (hero_atk_swing > 0.0f) {
                const float sp = 1.2f + (1.0f - hero_atk_swing / 0.35f) * 2.6f;
                draw_ring_3d(live->self_x, live->self_z, sp, 1.0f, 0.92f, 0.30f);
            }
            if (skill_vfx_t > 0.0f) {
                const float p = std::clamp(1.0f - (skill_vfx_t / 0.72f), 0.0f, 1.0f);
                float sr = 1.0f, sg = 0.84f, sb = 0.25f;
                if (skill_vfx_kind == 1) { sr = 1.0f; sg = 0.28f; sb = 0.22f; }
                else if (skill_vfx_kind == 2) { sr = 0.25f; sg = 0.92f; sb = 1.0f; }
                else if (skill_vfx_kind == 3) { sr = 0.76f; sg = 0.42f; sb = 1.0f; }
                draw_ring_3d(live->self_x, live->self_z, 1.1f + p * 5.2f, sr, sg, sb);
            }
            // Level-Up expanding twin golden rings!
            if (levelup_vfx_t > 0.0f) {
                const float lp = std::fmod(r.anim_time * 2.4f, 1.0f);
                draw_ring_3d(live->self_x, live->self_z, 1.2f + lp * 4.8f, 1.0f, 0.90f, 0.25f);
                draw_ring_3d(live->self_x, live->self_z, 1.8f + std::sin(r.anim_time * 8.0f) * 0.3f, 1.0f, 0.75f, 0.15f);
            }
            // Glowing loot rings beneath ground drops!
            for (const auto& d : live->ground_drops) {
                const bool is_gold = (d.item_id == 0u);
                const bool is_rare = (!is_gold && (r.item_body_slot.count(d.item_id) > 0u ||
                                                   (d.item_id >= 41000u && d.item_id <= 42000u)));
                draw_ring_3d(d.x, d.z, 0.65f + std::sin(r.anim_time * 5.0f) * 0.12f,
                             is_gold ? 1.0f : (is_rare ? 0.88f : 0.30f),
                             is_gold ? 0.84f : (is_rare ? 0.35f : 0.92f),
                             is_gold ? 0.18f : 1.0f);
            }
            // Pulsing Boss 3D ground aura rings!
            for (const auto& e : live->entities) {
                if (IsBossEntity(e) && !(e.max_hp > 0u && e.hp == 0u)) {
                    const float bp = 2.6f + std::sin(r.anim_time * 4.5f) * 0.35f;
                    draw_ring_3d(e.x, e.z, bp, 1.0f, 0.22f, 0.12f);
                    draw_ring_3d(e.x, e.z, bp * 0.72f, 1.0f, 0.78f, 0.18f);
                }
            }
            if (live->target_id != 0u) {
                for (const auto& e : live->entities) {
                    if (e.id != live->target_id) continue;
                    const float pulse = 1.65f + std::sin(r.anim_time * 7.0f) * 0.22f;
                    if (e.kind == LiveEntityKind::Monster)
                        draw_ring_3d(e.x, e.z, pulse, 1.0f, 0.25f, 0.25f);
                    else
                        draw_ring_3d(e.x, e.z, pulse, 0.3f, 0.9f, 1.0f);
                    break;
                }
            }
        }
    }
    // 3D Falling Rain Streaks Volume around camera during Rain / Thunder Storm!
    if (r.weather_mode > 0 && r.rain_vb && r.rain_ib && r.rain_idx_count > 0u && r.hud_blend && r.vfx_dss) {
        const float bf[4] = {0, 0, 0, 0};
        r.ctx->OMSetBlendState(r.hud_blend.Get(), bf, 0xFFFFFFFFu);
        r.ctx->OMSetDepthStencilState(r.vfx_dss.Get(), 0);
        const float fall_spd = (r.weather_mode == 2) ? 34.0f : 24.0f;
        const float drop_y = std::fmod(r.anim_time * fall_spd, 36.0f);
        const float rain_a = (r.weather_mode == 2) ? 0.85f : 0.62f;
        const float cx = cam.x + std::sin(cam.yaw) * 18.0f;
        const float cz = cam.z + std::cos(cam.yaw) * 18.0f;
        const UINT stride = sizeof(Vertex3D), offset = 0;
        r.ctx->IASetVertexBuffers(0, 1, r.rain_vb.GetAddressOf(), &stride, &offset);
        r.ctx->IASetIndexBuffer(r.rain_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        for (int layer = 0; layer < 2; ++layer) {
            const float y_off = -drop_y + static_cast<float>(layer) * 36.0f + std::max(0.0f, cam.y - 18.0f);
            const XMMATRIX rw = XMMatrixTranslation(cx, y_off, cz);
            FrameCB rcb{};
            XMStoreFloat4x4(&rcb.wvp, XMMatrixTranspose(rw * vp_mat));
            XMStoreFloat4x4(&rcb.world, XMMatrixTranspose(rw));
            rcb.use_tex = XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
            rcb.tint = XMFLOAT4(0.82f + r.lightning_flash * 0.4f, 0.90f + r.lightning_flash * 0.3f, 1.15f, rain_a);
            rcb.cam_pos = cam_pos4;
            apply_lighting(rcb, false, 8.0f, 0.0f);
            rcb.ambient_color = XMFLOAT4(1.0f, 1.0f, 1.0f, 0.0f);
            r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &rcb, 0, 0);
            r.ctx->DrawIndexed(r.rain_idx_count, 0, 0);
            ++out_draws; out_tris += r.rain_idx_count / 3u;
        }
        r.ctx->OMSetBlendState(nullptr, bf, 0xFFFFFFFFu);
        r.ctx->OMSetDepthStencilState(nullptr, 0);
    }

    // Unbind shadow SRV cleanly after 3D scene pass
    if (has_shadow_map) {
        ID3D11ShaderResourceView* null_srvs[2] = {nullptr, nullptr};
        r.ctx->PSSetShaderResources(0, 2, null_srvs);
    }
    // HDR Separable Bloom + ACES Filmic Tone-Mapping Post-Processing Pass -> Backbuffer (r.rtv)!
    if (use_hdr) {
        ID3D11ShaderResourceView* null2[2] = {nullptr, nullptr};
        r.ctx->PSSetShaderResources(0, 2, null2);
        r.ctx->OMSetDepthStencilState(r.hud_dss.Get(), 0);
        r.ctx->IASetInputLayout(nullptr);
        r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        r.ctx->VSSetShader(r.hud_vs.Get(), nullptr, 0);
        r.ctx->PSSetSamplers(0, 1, r.clamp_samp.GetAddressOf());
        r.ctx->PSSetConstantBuffers(0, 1, r.post_cb.GetAddressOf());

        bool ran_bloom = false;
        if (r.bloom_enabled && r.bloom_bright_ps && r.bloom_blur_ps &&
            r.bloom_rtv[0] && r.bloom_srv[0] && r.bloom_rtv[1] && r.bloom_srv[1]) {
            D3D11_VIEWPORT bvp{0.0f, 0.0f, static_cast<float>(r.bloom_w), static_cast<float>(r.bloom_h), 0.0f, 1.0f};
            r.ctx->RSSetViewports(1, &bvp);
            // Pass 1: Bright extraction (full HDR -> quarter-res bloom[0])
            r.ctx->OMSetRenderTargets(1, r.bloom_rtv[0].GetAddressOf(), nullptr);
            r.ctx->PSSetShader(r.bloom_bright_ps.Get(), nullptr, 0);
            ID3D11ShaderResourceView* s0[1] = {r.hdr_srv.Get()};
            r.ctx->PSSetShaderResources(0, 1, s0);
            r.ctx->Draw(3, 0);
            r.ctx->PSSetShaderResources(0, 2, null2);
            // Pass 2: Horizontal 9-tap Gaussian blur (bloom[0] -> bloom[1])
            PostCB pcb{};
            pcb.params = XMFLOAT4(1.45f / static_cast<float>(r.bloom_w), 0.0f, 0.0f, 1.0f);
            r.ctx->UpdateSubresource(r.post_cb.Get(), 0, nullptr, &pcb, 0, 0);
            r.ctx->OMSetRenderTargets(1, r.bloom_rtv[1].GetAddressOf(), nullptr);
            r.ctx->PSSetShader(r.bloom_blur_ps.Get(), nullptr, 0);
            ID3D11ShaderResourceView* s1[1] = {r.bloom_srv[0].Get()};
            r.ctx->PSSetShaderResources(0, 1, s1);
            r.ctx->Draw(3, 0);
            r.ctx->PSSetShaderResources(0, 2, null2);
            // Pass 3: Vertical 9-tap Gaussian blur (bloom[1] -> bloom[0])
            pcb.params = XMFLOAT4(0.0f, 1.45f / static_cast<float>(r.bloom_h), 0.0f, 1.0f);
            r.ctx->UpdateSubresource(r.post_cb.Get(), 0, nullptr, &pcb, 0, 0);
            r.ctx->OMSetRenderTargets(1, r.bloom_rtv[0].GetAddressOf(), nullptr);
            ID3D11ShaderResourceView* s2[1] = {r.bloom_srv[1].Get()};
            r.ctx->PSSetShaderResources(0, 1, s2);
            r.ctx->Draw(3, 0);
            r.ctx->PSSetShaderResources(0, 2, null2);
            ran_bloom = true;
        }
        // Final Pass: Combine HDR + Bloom + ACES Filmic Tone-Mapping + Low-HP Vignette + Lightning -> Backbuffer!
        r.ctx->RSSetViewports(1, &vp);
        r.ctx->OMSetRenderTargets(1, r.rtv.GetAddressOf(), nullptr);
        PostCB fcb{};
        const float bloom_str = ran_bloom ? mix3(0.58f, 0.28f, day_f) : 0.0f;
        fcb.params = XMFLOAT4(0.0f, 0.0f, bloom_str, 1.08f);
        fcb.vignette = XMFLOAT4(low_hp_pulse, r.lightning_flash,
                                (r.weather_mode == 2) ? 1.0f : ((r.weather_mode == 1) ? 0.65f : 0.0f), 0.0f);
        r.ctx->UpdateSubresource(r.post_cb.Get(), 0, nullptr, &fcb, 0, 0);
        r.ctx->PSSetShader(r.tonemap_ps.Get(), nullptr, 0);
        ID3D11ShaderResourceView* fsrc[2] = {r.hdr_srv.Get(), ran_bloom ? r.bloom_srv[0].Get() : nullptr};
        r.ctx->PSSetShaderResources(0, 2, fsrc);
        r.ctx->Draw(3, 0);
        r.ctx->PSSetShaderResources(0, 2, null2);
        r.ctx->OMSetDepthStencilState(nullptr, 0);
        r.ctx->OMSetRenderTargets(1, r.rtv.GetAddressOf(), r.dsv.Get());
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

bool ProjectWorldToScreen(const RendererCtx& r, float wx, float wy, float wz, int& sx, int& sy) {
    const XMVECTOR p = XMVectorSet(wx, wy, wz, 1.0f);
    const XMVECTOR clip = XMVector4Transform(p, r.last_vp);
    const float w = XMVectorGetW(clip);
    if (w <= 0.1f) return false;
    const float ndc_x = XMVectorGetX(clip) / w;
    const float ndc_y = XMVectorGetY(clip) / w;
    if (ndc_x < -1.0f || ndc_x > 1.0f || ndc_y < -1.0f || ndc_y > 1.0f) return false;
    sx = static_cast<int>((ndc_x * 0.5f + 0.5f) * static_cast<float>(r.width));
    sy = static_cast<int>((0.5f - ndc_y * 0.5f) * static_cast<float>(r.height));
    return true;
}

void SetBgmVolume(int volume) {
    const int v = std::clamp(volume, 0, 1000);
    const std::string cmd = "setaudio nage_bgm volume to " + std::to_string(v);
    ::mciSendStringA(cmd.c_str(), nullptr, 0, nullptr);
}

void StartMapBgm(const std::filesystem::path& asset_dir, uint8_t map_id, bool enabled, int volume = 350) {
    ::mciSendStringA("close nage_bgm", nullptr, 0, nullptr);
    if (!enabled || asset_dir.empty()) return;
    const char* mp3 = (map_id == 5 || map_id == 6) ? "LostCity_loop_master.mp3"
                    : (map_id >= 2 && map_id <= 4) ? "island_kingdom.mp3"
                                                   : "Burbon_loop_master.mp3";
    const auto p = asset_dir / "music" / mp3;
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) return;
    const std::string open_cmd = "open \"" + p.string() + "\" type mpegvideo alias nage_bgm";
    if (::mciSendStringA(open_cmd.c_str(), nullptr, 0, nullptr) == 0) {
        SetBgmVolume(volume);
        ::mciSendStringA("play nage_bgm repeat", nullptr, 0, nullptr);
    }
}

void PlayGameSfx(const std::filesystem::path& asset_dir, const char* wav_name, bool enabled) {
    if (!enabled || asset_dir.empty() || !wav_name) return;
    const auto wav = asset_dir / "sound" / wav_name;
    std::error_code ec;
    if (std::filesystem::exists(wav, ec)) {
        ::PlaySoundA(wav.string().c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
    }
}

void PlayHitSfx(const std::filesystem::path& asset_dir, bool enabled) {
    PlayGameSfx(asset_dir, "1.wav", enabled);
}

// Synthesizes tiny soothing Rain Loop WAV & Deep Thunder Rumble WAV once in cache\ for genuine weather ambience!
void EnsureWeatherWavCache(const std::filesystem::path& cache_dir) {
    std::error_code ec;
    std::filesystem::create_directories(cache_dir, ec);
    auto write_wav16 = [](const std::filesystem::path& p, const std::vector<int16_t>& pcm, uint32_t rate) {
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        if (!f) return;
        const uint32_t data_bytes = static_cast<uint32_t>(pcm.size() * 2u);
        const uint32_t riff_size = 36u + data_bytes;
        const uint16_t fmt = 1u, ch = 1u, align = 2u, bits = 16u;
        const uint32_t fmt_sz = 16u, byte_rate = rate * 2u;
        f.write("RIFF", 4); f.write(reinterpret_cast<const char*>(&riff_size), 4);
        f.write("WAVEfmt ", 8); f.write(reinterpret_cast<const char*>(&fmt_sz), 4);
        f.write(reinterpret_cast<const char*>(&fmt), 2); f.write(reinterpret_cast<const char*>(&ch), 2);
        f.write(reinterpret_cast<const char*>(&rate), 4); f.write(reinterpret_cast<const char*>(&byte_rate), 4);
        f.write(reinterpret_cast<const char*>(&align), 2); f.write(reinterpret_cast<const char*>(&bits), 2);
        f.write("data", 4); f.write(reinterpret_cast<const char*>(&data_bytes), 4);
        f.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(data_bytes));
    };
    const auto rain_p = cache_dir / "rain_loop.wav";
    if (!std::filesystem::exists(rain_p, ec)) {
        constexpr uint32_t rate = 22050u;
        constexpr uint32_t n = rate * 2u; // 2.0s seamless soft rain
        std::vector<int16_t> pcm(n);
        uint32_t rng = 0x13579BDFu;
        float lp1 = 0.0f, lp2 = 0.0f;
        for (uint32_t i = 0; i < n; ++i) {
            rng = rng * 1664525u + 1013904223u;
            const float white = (static_cast<float>((rng >> 8u) & 0xFFFFu) / 32767.5f) - 1.0f;
            lp1 = lp1 * 0.86f + white * 0.14f;
            lp2 = lp2 * 0.96f + lp1 * 0.04f;
            float env = 1.0f;
            if (i < 1024u) env = static_cast<float>(i) / 1024.0f;
            else if (i > n - 1024u) env = static_cast<float>(n - i) / 1024.0f;
            const float s = (lp1 * 0.55f + lp2 * 0.45f) * env * 14500.0f;
            pcm[i] = static_cast<int16_t>(std::clamp(s, -32000.0f, 32000.0f));
        }
        write_wav16(rain_p, pcm, rate);
    }
    const auto thun_p = cache_dir / "thunder.wav";
    if (!std::filesystem::exists(thun_p, ec)) {
        constexpr uint32_t rate = 22050u;
        constexpr uint32_t n = static_cast<uint32_t>(rate * 1.4f);
        std::vector<int16_t> pcm(n);
        uint32_t rng = 0xCAFEBABEu;
        float lp = 0.0f;
        for (uint32_t i = 0; i < n; ++i) {
            rng = rng * 1664525u + 1013904223u;
            const float white = (static_cast<float>((rng >> 8u) & 0xFFFFu) / 32767.5f) - 1.0f;
            lp = lp * 0.965f + white * 0.035f;
            const float t = static_cast<float>(i) / static_cast<float>(n);
            const float env = std::pow(1.0f - t, 1.8f) * std::min(1.0f, t * 22.0f);
            const float sub = std::sin(static_cast<float>(i) * 0.018f) * 0.35f;
            const float s = (lp * 2.6f + sub) * env * 22000.0f;
            pcm[i] = static_cast<int16_t>(std::clamp(s, -32000.0f, 32000.0f));
        }
        write_wav16(thun_p, pcm, rate);
    }
}

void UpdateRainAmbience(const std::filesystem::path& cache_dir, int weather_mode, bool sfx_on) {
    static int s_last_mode = -1;
    static bool s_last_sfx = false;
    const bool want = (weather_mode > 0 && sfx_on);
    const int want_mode = want ? weather_mode : 0;
    if (want_mode == s_last_mode && sfx_on == s_last_sfx) return;
    s_last_mode = want_mode;
    s_last_sfx = sfx_on;
    ::mciSendStringA("close nage_rain", nullptr, 0, nullptr);
    if (!want) return;
    EnsureWeatherWavCache(cache_dir);
    const auto p = cache_dir / "rain_loop.wav";
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) return;
    const std::string cmd = "open \"" + p.string() + "\" type waveaudio alias nage_rain";
    if (::mciSendStringA(cmd.c_str(), nullptr, 0, nullptr) == 0) {
        ::mciSendStringA("play nage_rain repeat", nullptr, 0, nullptr);
    }
}

void PlayThunderSfx(const std::filesystem::path& cache_dir, bool sfx_on) {
    if (!sfx_on) return;
    EnsureWeatherWavCache(cache_dir);
    const auto p = cache_dir / "thunder.wav";
    std::error_code ec;
    if (std::filesystem::exists(p, ec)) {
        ::PlaySoundA(p.string().c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
    }
}

void DrawTextUtf8(HDC hdc, int x, int y, const std::string& s) {
    if (s.empty()) return;
    int wlen = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    UINT cp = CP_UTF8;
    if (wlen <= 0) {
        cp = 874u; // Fallback to Thai Windows-874 for legacy game strings
        wlen = ::MultiByteToWideChar(cp, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    }
    if (wlen <= 0) return;
    std::wstring ws(static_cast<size_t>(wlen), L'\0');
    ::MultiByteToWideChar(cp, 0, s.data(), static_cast<int>(s.size()), ws.data(), wlen);
    ::TextOutW(hdc, x, y, ws.c_str(), wlen);
}

inline void DrawTextUtf8Len(HDC hdc, int x, int y, const char* s, int len) {
    if (!s || len <= 0) return;
    DrawTextUtf8(hdc, x, y, std::string(s, static_cast<size_t>(len)));
}

void BlitIconCell(HDC hdc, const TextureImage& atlas, int cell_idx, int dx, int dy, int dst_size) {
    if (atlas.bgra32.empty() || atlas.width < 32u || atlas.height < 32u) return;
    const int cols = static_cast<int>(atlas.width / 32u);
    const int rows = static_cast<int>(atlas.height / 32u);
    const int total = std::max(1, cols * rows);
    const int idx = ((cell_idx % total) + total) % total;
    const int sx = (idx % cols) * 32;
    const int sy = (idx / cols) * 32;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(atlas.width);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(atlas.height);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    ::StretchDIBits(hdc, dx, dy, dst_size, dst_size, sx, static_cast<int>(atlas.height) - sy - 32, 32, 32,
                    atlas.bgra32.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
}

const char* SkillDisplayName(uint8_t skill_type, uint8_t no) noexcept {
    static const char* kMartial[] = {
        "", "Power Up", "Iron Guard", "Haste", "Palm Wave", "Rapid Punch",
        "Critical Strike", "Binding Fist", "Spin Kick", "Tiger Roar", "Dragon Fury"
    };
    static const char* kBrandish[] = {
        "", "Focus Edge", "Shield Stance", "Quick Step", "Straight Slash", "Double Slash",
        "Heavy Cleave", "Shock Cut", "Whirlwind", "Sword Dance", "Sky Breaker"
    };
    static const char* kChakra[] = {
        "", "Chakra Boost", "Mind Guard", "Spirit Walk", "Shock Orb", "Thunder Bolt",
        "Storm Pulse", "Paralyze", "Heal Touch", "Purify", "Righteous Aura"
    };
    static const char* kPrana[] = {
        "", "Prana Surge", "Soul Ward", "Wind Step", "Ice Needle", "Flame Lance",
        "Frost Nova", "Drain Soul", "Sanctuary", "Revival", "Sky Guard Aura"
    };
    if (no >= 1u && no <= 10u) {
        if (skill_type == 0u) return kMartial[no];
        if (skill_type == 2u) return kBrandish[no];
        if (skill_type == 5u) return kChakra[no];
        if (skill_type == 6u) return kPrana[no];
    }
    return nullptr;
}

struct HudFlags {
    bool typing = false;
    bool show_bag = false;
    bool show_stats = false;
    bool show_skills = false;
    bool show_party = false;
    bool show_bank = false;
    bool show_trade = false;
    bool show_pshop = false;
    bool show_upgrade = false;
    bool show_union = false;
    bool show_esc = false;
    bool show_debug = false;
    bool audio_on = true;
    int modal_kind = 0; // 0=none,1=BankDep,2=BankWdr,3=TradeGold,4=PShopTitle,5=PShopPrice,6=UnionCreate
    std::string modal_buf;
    float walk_ring_t = 0.0f;
    float walk_ring_x = 0.0f;
    float walk_ring_z = 0.0f;
    float hit_flash_t = 0.0f;
    int hover_mx = -1;
    int hover_my = -1;
    int drag_kind = 0;   // 0=none, 1=bag, 2=equip, 3=skill
    int drag_index = -1; // bag idx / equip idx / skill_no
    std::array<float, 5> skill_cd{};
    bool lang_th = false;
    bool fullscreen = false;
    std::array<uint16_t, 5> quick_items{};
    float levelup_vfx_t = 0.0f;
    bool alt_held = false;
    bool show_worldmap = false;
    int chat_tab = 0; // 0=All, 1=Party, 2=Guild, 3=System
    std::vector<std::pair<std::string, std::string>> chat_bubbles; // (speaker_name, text)
    bool auto_hunt = false;
    bool nav_active = false;
    float nav_x = 0.0f;
    float nav_z = 0.0f;
    std::string nav_label;
    bool sfx_on = true;
    int combo_hits = 0;
    int kill_streak = 0;
    std::string toast_msg;
    int vehicle_idx = 0;
    bool is_sitting = false;
    bool show_gm = false;
};

void ClassifyNpcRole(const RendererCtx& r, uint8_t map_id, const std::string& name, bool lang_th,
                     std::string& out_badge, COLORREF& out_col) {
    for (const auto& st : r.stations) {
        if (st.map == map_id && !name.empty() && st.npc == name) {
            out_badge = lang_th ? "[สถานีรถไฟ]" : "[TRAIN]";
            out_col = RGB(85, 245, 255);
            return;
        }
    }
    std::string lo = name;
    for (char& c : lo) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lo.find("station") != std::string::npos || lo.find("rail") != std::string::npos ||
        lo.find("train") != std::string::npos || lo.find("subway") != std::string::npos) {
        out_badge = lang_th ? "[สถานีรถไฟ]" : "[TRAIN]";
        out_col = RGB(85, 245, 255);
    } else if (lo.find("bank") != std::string::npos || lo.find("ware") != std::string::npos ||
               lo.find("safe") != std::string::npos || lo.find("locker") != std::string::npos) {
        out_badge = lang_th ? "[คลัง/ธนาคาร]" : "[BANK]";
        out_col = RGB(255, 220, 88);
    } else if (lo.find("smith") != std::string::npos || lo.find("upgr") != std::string::npos ||
               lo.find("forge") != std::string::npos || lo.find("repair") != std::string::npos) {
        out_badge = lang_th ? "[ตีบวก]" : "[UPG]";
        out_col = RGB(215, 140, 255);
    } else if (lo.find("hosp") != std::string::npos || lo.find("nurse") != std::string::npos ||
               lo.find("doc") != std::string::npos || lo.find("clinic") != std::string::npos ||
               lo.find("heal") != std::string::npos) {
        out_badge = lang_th ? "[โรงพยาบาล]" : "[HEAL]";
        out_col = RGB(115, 255, 160);
    } else {
        out_badge = lang_th ? "[ร้านค้า]" : "[SHOP]";
        out_col = RGB(140, 228, 255);
    }
}

inline const char* TrUi(bool th, const char* en, const char* th_txt) noexcept {
    return th ? th_txt : en;
}

bool LoadMuralTexture(const std::filesystem::path& asset_dir, const char* prefix, TextureImage& out) {
    out = {};
    out.width = 800u;
    out.height = 600u;
    out.bpp = 32u;
    out.bgra32.assign(800u * 600u * 4u, 0u);
    auto load_tile = [&](int idx, int dst_x, int dst_y, int max_h) -> bool {
        TextureImage tile{};
        std::string err;
        std::vector<uint8_t> bytes;
        for (const char* ext : {".ntb", ".ntt"}) {
            const auto p = asset_dir / "interface" / (std::string(prefix) + std::to_string(idx) + ext);
            std::error_code ec;
            if (!std::filesystem::exists(p, ec)) continue;
            std::ifstream f(p, std::ios::binary);
            if (!f) continue;
            bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            const bool ok = (ext[3] == 't') ? ParseNttFile(bytes, tile, err, true)
                                            : ParseNtbFile(bytes, tile, err, true);
            if (ok && !tile.bgra32.empty() && tile.width > 0 && tile.height > 0) {
                const int copy_w = std::min(static_cast<int>(tile.width), 800 - dst_x);
                const int copy_h = std::min({static_cast<int>(tile.height), max_h, 600 - dst_y});
                for (int y = 0; y < copy_h; ++y) {
                    const size_t si = static_cast<size_t>(y) * tile.width * 4u;
                    const size_t di = (static_cast<size_t>(dst_y + y) * 800u + static_cast<size_t>(dst_x)) * 4u;
                    std::memcpy(out.bgra32.data() + di, tile.bgra32.data() + si, static_cast<size_t>(copy_w) * 4u);
                }
                return true;
            }
        }
        return false;
    };
    int loaded = 0;
    const int xs[4] = {0, 256, 512, 768};
    for (int c = 0; c < 4; ++c) {
        if (load_tile(1 + c, xs[c], 0, 256)) ++loaded;
        if (load_tile(5 + c, xs[c], 256, 256)) ++loaded;
        if (load_tile(9 + c, xs[c], 512, 88)) ++loaded;
    }
    return loaded >= 8;
}

std::string ReadReleaseVersionTag(const std::filesystem::path& exe_dir) {
    const auto mp = exe_dir / "manifest.json";
    std::error_code ec;
    if (!std::filesystem::exists(mp, ec)) return "v0.5.0-dev";
    std::ifstream f(mp);
    if (!f) return "v0.5.0-dev";
    const std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const size_t k = s.find("\"version\"");
    if (k == std::string::npos) return "v0.5.0";
    const size_t q1 = s.find('"', s.find(':', k) + 1u);
    const size_t q2 = (q1 != std::string::npos) ? s.find('"', q1 + 1u) : std::string::npos;
    if (q1 == std::string::npos || q2 == std::string::npos || q2 <= q1 + 1u) return "v0.5.0";
    std::string ver = "v" + s.substr(q1 + 1u, q2 - q1 - 1u);
    // Verify N-Age64.exe file size against manifest.json entry for lightweight integrity feedback.
    const auto exe_p = exe_dir / "N-Age64.exe";
    if (std::filesystem::exists(exe_p, ec)) {
        const auto sz = std::filesystem::file_size(exe_p, ec);
        if (!ec && s.find("\"size\": " + std::to_string(sz)) != std::string::npos) ver += " [OK]";
    }
    return ver;
}

void DrawPanelArtBg(HDC hdc, const RECT& pr, const TextureImage* art, COLORREF base_bg, COLORREF border_col) {
    HBRUSH pbg = ::CreateSolidBrush(base_bg);
    HBRUSH pbd = ::CreateSolidBrush(border_col);
    ::FillRect(hdc, &pr, pbg);
    ::DeleteObject(pbg);
    if (art && !art->bgra32.empty() && art->width >= 32u && art->height >= 32u) {
        const int w = pr.right - pr.left;
        const int h = pr.bottom - pr.top;
        // Blend subtle top header strip from real N-Age .ntt panel texture so text stays sharp.
        const int sh = std::min(h, 28);
        std::vector<uint8_t> strip(static_cast<size_t>(w * sh * 4), 0u);
        const int br = GetRValue(base_bg), bg = GetGValue(base_bg), bb = GetBValue(base_bg);
        for (int y = 0; y < sh; ++y) {
            const uint32_t sy = static_cast<uint32_t>(y) * art->height / static_cast<uint32_t>(std::max(1, h));
            for (int x = 0; x < w; ++x) {
                const uint32_t sx = static_cast<uint32_t>(x) * art->width / static_cast<uint32_t>(std::max(1, w));
                const size_t si = (static_cast<size_t>(sy) * art->width + sx) * 4u;
                const size_t di = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
                const float a = static_cast<float>(art->bgra32[si + 3u]) / 255.0f * 0.14f;
                strip[di + 0u] = static_cast<uint8_t>(bb * (1.0f - a) + art->bgra32[si + 0u] * a);
                strip[di + 1u] = static_cast<uint8_t>(bg * (1.0f - a) + art->bgra32[si + 1u] * a);
                strip[di + 2u] = static_cast<uint8_t>(br * (1.0f - a) + art->bgra32[si + 2u] * a);
                strip[di + 3u] = 255u;
            }
        }
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -sh;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        ::StretchDIBits(hdc, pr.left, pr.top, w, sh, 0, 0, w, sh, strip.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
    }
    ::FrameRect(hdc, &pr, pbd);
    ::DeleteObject(pbd);
}

void DrawHudToDC(HDC hdc, const RendererCtx& r, const LiveSnapshot& snap, const std::string& chat_input,
                 const HudFlags& hf) {
    if (!snap.connected) return;
    HFONT font = ::CreateFontW(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                               THAI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ old_font = ::SelectObject(hdc, font);
    ::SetBkMode(hdc, OPAQUE);
    ::SetBkColor(hdc, RGB(14, 18, 26));

    auto fill_bar = [&](int x, int y, int w, int h, float frac, COLORREF fg) {
        frac = std::clamp(frac, 0.0f, 1.0f);
        RECT bg{x, y, x + w, y + h};
        HBRUSH b_bg = ::CreateSolidBrush(RGB(28, 30, 38));
        HBRUSH b_fg = ::CreateSolidBrush(fg);
        HBRUSH b_bd = ::CreateSolidBrush(RGB(80, 90, 110));
        ::FillRect(hdc, &bg, b_bg);
        if (frac > 0.01f) {
            RECT f{x + 1, y + 1, x + 1 + static_cast<int>((w - 2) * frac), y + h - 1};
            ::FillRect(hdc, &f, b_fg);
        }
        ::FrameRect(hdc, &bg, b_bd);
        ::DeleteObject(b_bg); ::DeleteObject(b_fg); ::DeleteObject(b_bd);
    };

    auto draw_label = [&](float ex, float ez, float head_h, const std::string& text, COLORREF color,
                          bool show_hp = false, uint32_t hp = 0, uint32_t max_hp = 0) {
        if (text.empty()) return;
        int sx = 0, sy = 0;
        if (!ProjectWorldToScreen(r, ex - r.map_half_w, head_h, ez - r.map_half_h, sx, sy)) return;
        SIZE sz{};
        ::GetTextExtentPoint32A(hdc, text.c_str(), static_cast<int>(text.size()), &sz);
        const int x = sx - sz.cx / 2;
        const int y = sy - sz.cy - 6;
        if (x < -80 || x > static_cast<int>(r.width) || y < -30 || y > static_cast<int>(r.height)) return;
        ::SetTextColor(hdc, color);
        DrawTextUtf8Len(hdc, x, y, text.c_str(), static_cast<int>(text.size()));
        if (show_hp && max_hp > 0u) {
            fill_bar(sx - 24, y + sz.cy + 1, 48, 5, static_cast<float>(hp) / static_cast<float>(max_hp), RGB(230, 52, 52));
        }
    };

    const float base_h = r.player_model.parts.empty() ? 16.0f : 5.2f;
    std::string self_tag = snap.self_name + " Lv." + std::to_string(snap.self_lv);
    draw_label(snap.self_x, snap.self_z, base_h, self_tag, RGB(255, 220, 64));

    int npc_idx = 0;
    int mob_labels_drawn = 0;
    // Sort candidate monster indices by distance so only the 6 closest nameplates show!
    std::vector<std::pair<float, size_t>> near_mobs;
    near_mobs.reserve(snap.entities.size());
    for (size_t i = 0; i < snap.entities.size(); ++i) {
        const auto& e = snap.entities[i];
        if (e.kind != LiveEntityKind::Monster) continue;
        const float dx = e.x - snap.self_x, dz = e.z - snap.self_z;
        const float d2 = dx * dx + dz * dz;
        if (e.id == snap.target_id || d2 <= 22.0f * 22.0f) near_mobs.emplace_back(d2, i);
    }
    std::sort(near_mobs.begin(), near_mobs.end());
    std::vector<bool> show_mob(snap.entities.size(), false);
    for (const auto& [d2, idx] : near_mobs) {
        if (snap.entities[idx].id == snap.target_id || mob_labels_drawn < 6) {
            show_mob[idx] = true;
            if (snap.entities[idx].id != snap.target_id) ++mob_labels_drawn;
        }
    }
    for (size_t i = 0; i < snap.entities.size(); ++i) {
        const auto& e = snap.entities[i];
        const float dx = e.x - snap.self_x, dz = e.z - snap.self_z;
        const float d2 = dx * dx + dz * dz;
        const bool is_tgt = (e.id == snap.target_id);
        if (e.kind == LiveEntityKind::Monster && !show_mob[i]) continue;
        if (e.kind != LiveEntityKind::Monster && !is_tgt && d2 > 42.0f * 42.0f) continue;
        const std::string label = e.name.empty() ? ("#" + std::to_string(e.id)) : e.name;
        const float stagger = (e.kind == LiveEntityKind::Npc) ? static_cast<float>((npc_idx++ % 3) * 1.1f) : 0.0f;
        if (e.kind == LiveEntityKind::Player) draw_label(e.x, e.z, 4.8f, label, RGB(100, 255, 120));
        else if (e.kind == LiveEntityKind::Npc) {
            std::string badge;
            COLORREF bcol = RGB(90, 230, 255);
            ClassifyNpcRole(r, snap.self_map, e.name, hf.lang_th, badge, bcol);
            draw_label(e.x, e.z, 5.45f + stagger, badge, bcol);
            draw_label(e.x, e.z, 4.55f + stagger, label, RGB(215, 245, 255));
        } else draw_label(e.x, e.z, 4.6f, label, RGB(255, 110, 110), true, e.hp, e.max_hp);
    }

    // Top-left Character Status Card skinned with real MainPanel.ntt + HP / SP / STM / EXP bars!
    RECT card{12, 12, 268, hf.show_debug ? 128 : 108};
    DrawPanelArtBg(hdc, card, &r.panel_main_tex, RGB(14, 18, 28), RGB(215, 175, 65));

    const std::string line1 = snap.self_name + "  Lv." + std::to_string(snap.self_lv) + "  [" + snap.status + "]";
    ::SetBkMode(hdc, TRANSPARENT);
    ::SetTextColor(hdc, RGB(255, 224, 96));
    DrawTextUtf8Len(hdc, 22, 17, line1.c_str(), static_cast<int>(line1.size()));
    ::SetBkMode(hdc, OPAQUE);
    const float hp_frac = snap.self_max_hp > 0 ? static_cast<float>(snap.self_hp) / static_cast<float>(snap.self_max_hp) : 1.0f;
    fill_bar(22, 38, 150, 12, hp_frac, RGB(220, 48, 48));
    fill_bar(22, 53, 150, 9, std::min(1.0f, static_cast<float>(snap.self_sp) / 300.0f), RGB(50, 130, 235));
    fill_bar(22, 65, 150, 7, std::min(1.0f, static_cast<float>(snap.self_stm) / 300.0f), RGB(60, 200, 100));
    const float exp_frac = static_cast<float>(snap.self_exp % 1000u) / 1000.0f;
    fill_bar(22, 75, 150, 6, std::max(0.06f, exp_frac), RGB(240, 195, 55));
    const std::string hp_txt = "HP " + std::to_string(snap.self_hp);
    const std::string sp_txt = "SP " + std::to_string(snap.self_sp);
    ::SetTextColor(hdc, RGB(255, 180, 180));
    DrawTextUtf8Len(hdc, 178, 35, hp_txt.c_str(), static_cast<int>(hp_txt.size()));
    ::SetTextColor(hdc, RGB(150, 205, 255));
    DrawTextUtf8Len(hdc, 178, 51, sp_txt.c_str(), static_cast<int>(sp_txt.size()));
    const std::string exp_txt = "EXP";
    ::SetTextColor(hdc, RGB(245, 210, 85));
    DrawTextUtf8Len(hdc, 178, 69, exp_txt.c_str(), 3);
    const std::string line2 = "Gold: " + std::to_string(snap.self_money);
    const std::string line3 = "Map " + std::to_string(snap.self_map) + "  (" +
                              std::to_string(static_cast<int>(snap.self_x)) + ", " +
                              std::to_string(static_cast<int>(snap.self_z)) + ")  Ents: " +
                              std::to_string(snap.entities.size());
    ::SetTextColor(hdc, RGB(255, 216, 105));
    DrawTextUtf8Len(hdc, 22, 86, line2.c_str(), static_cast<int>(line2.size()));
    if (hf.show_debug) {
        ::SetTextColor(hdc, RGB(195, 210, 232));
        DrawTextUtf8Len(hdc, 22, 105, line3.c_str(), static_cast<int>(line3.size()));
    }

    // Top-right Live Minimap (Map Name header + WorldMap toggle + real borbon.bmp + Portals + Click-to-Walk!)
    r.minimap_rect = RECT{0, 0, 0, 0};
    r.btn_worldmap_toggle = RECT{0, 0, 0, 0};
    if (!r.minimap_bgra.empty() && r.minimap_w > 0 && r.minimap_h > 0 && r.map_half_w > 1.0f && r.map_half_h > 1.0f) {
        const int mx0 = static_cast<int>(r.width) - r.minimap_w - 14;
        const int hdr_h = 20;
        const int my0 = 14 + hdr_h;
        RECT mhdr{mx0 - 1, 14, mx0 + r.minimap_w + 1, my0};
        r.btn_worldmap_toggle = mhdr;
        HBRUSH hbg = ::CreateSolidBrush(RGB(14, 18, 28));
        HBRUSH mb = ::CreateSolidBrush(RGB(215, 175, 65));
        ::FillRect(hdc, &mhdr, hbg);
        ::FrameRect(hdc, &mhdr, mb);
        ::DeleteObject(hbg);
        const std::string mtitle = std::string(MapIdToDisplayName(snap.self_map, hf.lang_th)) + " (" +
                                   std::to_string(static_cast<int>(snap.self_x)) + "," +
                                   std::to_string(static_cast<int>(snap.self_z)) + ") [M]";
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(255, 224, 110));
        DrawTextUtf8Len(hdc, mx0 + 4, 16, mtitle.c_str(), static_cast<int>(mtitle.size()));
        ::SetBkMode(hdc, OPAQUE);

        r.minimap_rect = RECT{mx0, my0, mx0 + r.minimap_w, my0 + r.minimap_h};
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = r.minimap_w;
        bmi.bmiHeader.biHeight = -r.minimap_h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        ::StretchDIBits(hdc, mx0, my0, r.minimap_w, r.minimap_h, 0, 0, r.minimap_w, r.minimap_h,
                        r.minimap_bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        RECT mframe{mx0 - 1, my0 - 1, mx0 + r.minimap_w + 1, my0 + r.minimap_h + 1};
        ::FrameRect(hdc, &mframe, mb);
        ::DeleteObject(mb);
        auto draw_dot = [&](float wx, float wz, COLORREF col, int rad) {
            const int px = mx0 + std::clamp(static_cast<int>(wx / (r.map_half_w * 2.0f) * r.minimap_w), 0, r.minimap_w - 1);
            const int py = my0 + std::clamp(static_cast<int>((1.0f - wz / (r.map_half_h * 2.0f)) * r.minimap_h), 0, r.minimap_h - 1);
            RECT dr{px - rad, py - rad, px + rad + 1, py + rad + 1};
            HBRUSH db = ::CreateSolidBrush(col);
            ::FillRect(hdc, &dr, db);
            ::DeleteObject(db);
        };
        // Portal warp markers (bright violet-cyan diamonds)
        for (const auto& pb : r.portals) {
            if (pb.map != snap.self_map) continue;
            draw_dot((pb.min_x + pb.max_x) * 0.5f, (pb.min_z + pb.max_z) * 0.5f, RGB(195, 110, 255), 3);
        }
        // Auto-Nav glowing guide line on Minimap!
        if (hf.nav_active) {
            const int x1 = mx0 + std::clamp(static_cast<int>(snap.self_x / (r.map_half_w * 2.0f) * r.minimap_w), 0, r.minimap_w - 1);
            const int y1 = my0 + std::clamp(static_cast<int>((1.0f - snap.self_z / (r.map_half_h * 2.0f)) * r.minimap_h), 0, r.minimap_h - 1);
            const int x2 = mx0 + std::clamp(static_cast<int>(hf.nav_x / (r.map_half_w * 2.0f) * r.minimap_w), 0, r.minimap_w - 1);
            const int y2 = my0 + std::clamp(static_cast<int>((1.0f - hf.nav_z / (r.map_half_h * 2.0f)) * r.minimap_h), 0, r.minimap_h - 1);
            HPEN np = ::CreatePen(PS_DOT, 1, RGB(80, 245, 255));
            HGDIOBJ op = ::SelectObject(hdc, np);
            ::MoveToEx(hdc, x1, y1, nullptr); ::LineTo(hdc, x2, y2);
            ::SelectObject(hdc, op); ::DeleteObject(np);
            draw_dot(hf.nav_x, hf.nav_z, RGB(80, 245, 255), 3);
        }
        for (const auto& e : snap.entities) {
            if (e.kind == LiveEntityKind::Npc) draw_dot(e.x, e.z, RGB(80, 235, 255), 2);
            else if (e.kind == LiveEntityKind::Player) {
                bool is_party = false;
                for (const auto& pm : snap.party_members) if (pm.char_id == e.id) { is_party = true; break; }
                draw_dot(e.x, e.z, is_party ? RGB(70, 255, 130) : RGB(150, 255, 170), is_party ? 3 : 2);
            } else {
                const bool is_b = IsBossEntity(e);
                draw_dot(e.x, e.z, is_b ? RGB(255, 175, 45) : RGB(255, 70, 70), is_b ? 3 : 2);
            }
        }
        draw_dot(snap.self_x, snap.self_z, RGB(255, 225, 60), 3);
    }

    // Active Smart Auto-Navigator status pill below Target Frame
    if (hf.nav_active && !hf.nav_label.empty()) {
        const float dx = hf.nav_x - snap.self_x, dz = hf.nav_z - snap.self_z;
        const int dist = static_cast<int>(std::sqrt(dx * dx + dz * dz));
        const std::string ntxt = std::string(hf.lang_th ? "นำทางอัตโนมัติ -> " : "Auto-Nav -> ") +
                                 hf.nav_label + " (" + std::to_string(dist) + "m)";
        const int nw = std::clamp(static_cast<int>(ntxt.size()) * 7 + 28, 190, 380);
        const int nx0 = static_cast<int>(r.width) / 2 - nw / 2;
        const int ny0 = 78;
        RECT nr{nx0, ny0, nx0 + nw, ny0 + 24};
        HBRUSH nbg = ::CreateSolidBrush(RGB(14, 34, 48));
        HBRUSH nbd = ::CreateSolidBrush(RGB(80, 235, 255));
        ::FillRect(hdc, &nr, nbg); ::FrameRect(hdc, &nr, nbd);
        ::DeleteObject(nbg); ::DeleteObject(nbd);
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(155, 248, 255));
        DrawTextUtf8Len(hdc, nx0 + 10, ny0 + 4, ntxt.c_str(), static_cast<int>(ntxt.size()));
        ::SetBkMode(hdc, OPAQUE);
    }

    // Bottom-center Potion/Item Quickbar (1..5) + Skill Bar (F1..F5) with real icons & counts!
    {
        const int slot_w = 44, slot_h = 44, gap = 5, sep = 14;
        const int total_w = 10 * slot_w + 8 * gap + sep;
        const int bx0 = static_cast<int>(r.width) / 2 - total_w / 2 - 48;
        const int by0 = static_cast<int>(r.height) - slot_h - 12;
        for (int i = 0; i < 5; ++i) {
            RECT qr{bx0 + i * (slot_w + gap), by0, bx0 + i * (slot_w + gap) + slot_w, by0 + slot_h};
            r.quickbar_rects[i] = qr;
            const uint16_t qid = hf.quick_items[static_cast<size_t>(i)];
            uint32_t qty = 0;
            if (qid != 0u) {
                for (const auto& sl : snap.bag) if (sl.id == qid) qty += std::max<uint32_t>(1u, sl.count);
            }
            HBRUSH qbg = ::CreateSolidBrush((qid && qty > 0u) ? RGB(26, 42, 34) : RGB(18, 22, 30));
            HBRUSH qbd = ::CreateSolidBrush((qid && qty > 0u) ? RGB(115, 225, 155) : RGB(80, 92, 110));
            ::FillRect(hdc, &qr, qbg);
            if (qid != 0u) {
                int qcell = 0;
                const TextureImage* qsh = &r.item_icon_sheets[0];
                if (auto it = r.item_icons.find(qid); it != r.item_icons.end() && it->second.sheet < 19u &&
                    !r.item_icon_sheets[it->second.sheet].bgra32.empty()) {
                    qcell = static_cast<int>(it->second.cell);
                    qsh = &r.item_icon_sheets[it->second.sheet];
                } else {
                    const size_t si = static_cast<size_t>((qid / 64u) % 19u);
                    qcell = static_cast<int>(qid % 64u);
                    if (!r.item_icon_sheets[si].bgra32.empty()) qsh = &r.item_icon_sheets[si];
                }
                BlitIconCell(hdc, *qsh, qcell, qr.left + 4, qr.top + 4, 36);
            }
            ::FrameRect(hdc, &qr, qbd);
            ::DeleteObject(qbg); ::DeleteObject(qbd);
            const std::string ql = std::to_string(i + 1);
            ::SetBkMode(hdc, TRANSPARENT);
            ::SetTextColor(hdc, (qid && qty > 0u) ? RGB(155, 255, 185) : RGB(130, 145, 165));
            DrawTextUtf8Len(hdc, qr.left + 3, qr.top + 1, ql.c_str(), 1);
            if (qid != 0u) {
                const std::string qt = "x" + std::to_string(qty);
                ::SetTextColor(hdc, qty > 0u ? RGB(255, 240, 130) : RGB(220, 90, 90));
                DrawTextUtf8Len(hdc, qr.left + 16, qr.bottom - 16, qt.c_str(), static_cast<int>(qt.size()));
            }
            ::SetBkMode(hdc, OPAQUE);
        }
        const int sx0 = bx0 + 5 * slot_w + 4 * gap + sep;
        for (int i = 0; i < 5; ++i) {
            RECT sr{sx0 + i * (slot_w + gap), by0, sx0 + i * (slot_w + gap) + slot_w, by0 + slot_h};
            r.hotbar_rects[i] = sr;
            const uint8_t sk = (i < static_cast<int>(snap.skill_keys.size())) ? snap.skill_keys[i] : 0u;
            HBRUSH sbg = ::CreateSolidBrush(sk ? RGB(26, 44, 72) : RGB(18, 22, 32));
            HBRUSH sbd = ::CreateSolidBrush(sk ? RGB(230, 190, 80) : RGB(90, 100, 120));
            ::FillRect(hdc, &sr, sbg);
            if (sk != 0u && !r.skill_icon_atlas.bgra32.empty()) {
                const int scell = r.valid_skill_cells.empty()
                                      ? static_cast<int>((sk - 1u) % 8u)
                                      : r.valid_skill_cells[static_cast<size_t>(sk - 1u) % r.valid_skill_cells.size()];
                BlitIconCell(hdc, r.skill_icon_atlas, scell, sr.left + 4, sr.top + 4, 36);
            }
            const float cd = hf.skill_cd[static_cast<size_t>(i)];
            if (cd > 0.01f) {
                const int vh = std::clamp(static_cast<int>((cd / 2.0f) * (slot_h - 4)), 2, slot_h - 4);
                RECT cdr{sr.left + 2, sr.bottom - 2 - vh, sr.right - 2, sr.bottom - 2};
                HBRUSH cdb = ::CreateSolidBrush(RGB(12, 18, 42));
                ::FillRect(hdc, &cdr, cdb);
                ::DeleteObject(cdb);
                char cb[16]{};
                std::snprintf(cb, sizeof(cb), "%.1f", cd);
                ::SetBkMode(hdc, TRANSPARENT);
                ::SetTextColor(hdc, RGB(255, 220, 110));
                DrawTextUtf8Len(hdc, sr.left + 11, sr.top + 14, cb, static_cast<int>(std::strlen(cb)));
                ::SetBkMode(hdc, OPAQUE);
            }
            ::FrameRect(hdc, &sr, sbd);
            ::DeleteObject(sbg); ::DeleteObject(sbd);
            const std::string lbl = "F" + std::to_string(i + 1);
            ::SetBkMode(hdc, TRANSPARENT);
            ::SetTextColor(hdc, sk ? RGB(255, 232, 130) : RGB(145, 160, 185));
            DrawTextUtf8Len(hdc, sr.left + 3, sr.top + 1, lbl.c_str(), static_cast<int>(lbl.size()));
            ::SetBkMode(hdc, OPAQUE);
        }
        // Clickable [R] Run / Walk Gait Toggle Pill + [F8] Day/Sunset/Night Cycle Pill right next to F1..F5!
        {
            const int rx0 = sx0 + 5 * (slot_w + gap) + 6;
            RECT gr{rx0, by0 + 4, rx0 + 86, by0 + 23};
            r.btn_run_toggle = gr;
            HBRUSH gbg = ::CreateSolidBrush(snap.self_run_mode ? RGB(30, 62, 46) : RGB(44, 48, 66));
            HBRUSH gbd = ::CreateSolidBrush(snap.self_run_mode ? RGB(105, 235, 160) : RGB(155, 180, 220));
            ::FillRect(hdc, &gr, gbg);
            ::FrameRect(hdc, &gr, gbd);
            ::DeleteObject(gbg); ::DeleteObject(gbd);
            ::SetBkMode(hdc, TRANSPARENT);
            ::SetTextColor(hdc, snap.self_run_mode ? RGB(150, 255, 195) : RGB(215, 230, 255));
            const char* gt = snap.self_run_mode ? (hf.lang_th ? "[R] วิ่ง" : "[R] RUN")
                                                : (hf.lang_th ? "[R] เดิน" : "[R] WALK");
            DrawTextUtf8Len(hdc, gr.left + 8, gr.top + 2, gt, static_cast<int>(std::strlen(gt)));

            RECT tr{rx0, by0 + 25, rx0 + 86, by0 + 44};
            r.btn_time_toggle = tr;
            const int tm = r.time_mode;
            HBRUSH tbg = ::CreateSolidBrush(tm == 3 ? RGB(24, 30, 64) : (tm == 2 ? RGB(74, 42, 24) : RGB(28, 52, 76)));
            HBRUSH tbd = ::CreateSolidBrush(tm == 3 ? RGB(145, 175, 255) : (tm == 2 ? RGB(255, 175, 95) : RGB(130, 210, 255)));
            ::FillRect(hdc, &tr, tbg);
            ::FrameRect(hdc, &tr, tbd);
            ::DeleteObject(tbg); ::DeleteObject(tbd);
            ::SetTextColor(hdc, tm == 3 ? RGB(190, 210, 255) : (tm == 2 ? RGB(255, 210, 145) : RGB(210, 240, 255)));
            const char* tt = nullptr;
            if (hf.lang_th) {
                tt = (tm == 0) ? "[F8] เวลาอัตโนมัติ" : (tm == 1 ? "[F8] กลางวัน" : (tm == 2 ? "[F8] ยามเย็น" : "[F8] กลางคืน"));
            } else {
                tt = (tm == 0) ? "[F8] Auto" : (tm == 1 ? "[F8] Day" : (tm == 2 ? "[F8] Dusk" : "[F8] Night"));
            }
            DrawTextUtf8Len(hdc, tr.left + 5, tr.top + 2, tt, static_cast<int>(std::strlen(tt)));

            // Clickable [Z] Auto-Hunt / Auto-Potion / Auto-Loot Bot Pill!
            RECT br{rx0 + 92, by0 + 4, rx0 + 188, by0 + 44};
            r.btn_bot_toggle = br;
            HBRUSH bbg = ::CreateSolidBrush(hf.auto_hunt ? RGB(26, 76, 44) : RGB(32, 34, 48));
            HBRUSH bbd = ::CreateSolidBrush(hf.auto_hunt ? RGB(115, 255, 165) : RGB(130, 145, 180));
            ::FillRect(hdc, &br, bbg);
            ::FrameRect(hdc, &br, bbd);
            ::DeleteObject(bbg); ::DeleteObject(bbd);
            ::SetTextColor(hdc, hf.auto_hunt ? RGB(155, 255, 195) : RGB(205, 215, 235));
            const char* bt1 = hf.lang_th ? "[Z] บอทออโต้" : "[Z] AUTO BOT";
            const char* bt2 = hf.auto_hunt ? (hf.lang_th ? "สถานะ: เปิด" : "STATUS: ON")
                                           : (hf.lang_th ? "สถานะ: ปิด" : "STATUS: OFF");
            DrawTextUtf8Len(hdc, br.left + 7, br.top + 3, bt1, static_cast<int>(std::strlen(bt1)));
            ::SetTextColor(hdc, hf.auto_hunt ? RGB(255, 235, 115) : RGB(155, 165, 190));
            DrawTextUtf8Len(hdc, br.left + 7, br.top + 21, bt2, static_cast<int>(std::strlen(bt2)));

            // Clickable [F7] Dynamic Weather Toggle Pill (Clear / Rain / Storm)!
            RECT wr2{rx0 + 194, by0 + 4, rx0 + 286, by0 + 44};
            r.btn_weather_toggle = wr2;
            const int wm = r.weather_mode;
            HBRUSH wbg = ::CreateSolidBrush(wm == 2 ? RGB(42, 32, 68) : (wm == 1 ? RGB(26, 48, 72) : RGB(30, 44, 58)));
            HBRUSH wbd = ::CreateSolidBrush(wm == 2 ? RGB(205, 155, 255) : (wm == 1 ? RGB(115, 205, 255) : RGB(155, 190, 225)));
            ::FillRect(hdc, &wr2, wbg);
            ::FrameRect(hdc, &wr2, wbd);
            ::DeleteObject(wbg); ::DeleteObject(wbd);
            ::SetTextColor(hdc, RGB(180, 225, 255));
            const char* wt1 = hf.lang_th ? "[F7] อากาศ" : "[F7] WEATHER";
            const char* wt2 = nullptr;
            if (hf.lang_th) wt2 = (wm == 0) ? "แดดออก" : (wm == 1 ? "ฝนตก" : "พายุฟ้าแลบ");
            else wt2 = (wm == 0) ? "Clear" : (wm == 1 ? "Rain" : "Storm");
            DrawTextUtf8Len(hdc, wr2.left + 7, wr2.top + 3, wt1, static_cast<int>(std::strlen(wt1)));
            ::SetTextColor(hdc, wm == 2 ? RGB(230, 190, 255) : (wm == 1 ? RGB(130, 235, 255) : RGB(255, 235, 130)));
            DrawTextUtf8Len(hdc, wr2.left + 7, wr2.top + 21, wt2, static_cast<int>(std::strlen(wt2)));

            // Clickable [U] 3D Vehicle Mount Pill + [F10] GM Studio Pill!
            RECT vr{rx0 + 292, by0 + 4, rx0 + 372, by0 + 23};
            r.btn_vehicle_toggle = vr;
            HBRUSH vbg = ::CreateSolidBrush(hf.vehicle_idx > 0 ? RGB(28, 66, 86) : RGB(32, 36, 52));
            HBRUSH vbd = ::CreateSolidBrush(hf.vehicle_idx > 0 ? RGB(105, 235, 255) : RGB(130, 150, 185));
            ::FillRect(hdc, &vr, vbg); ::FrameRect(hdc, &vr, vbd);
            ::DeleteObject(vbg); ::DeleteObject(vbd);
            ::SetTextColor(hdc, hf.vehicle_idx > 0 ? RGB(165, 250, 255) : RGB(205, 220, 240));
            const std::string vt = hf.vehicle_idx > 0
                                       ? ((hf.lang_th ? "[U] รถ #" : "[U] Ride #") + std::to_string(hf.vehicle_idx))
                                       : (hf.lang_th ? "[U] พาหนะ" : "[U] Mount");
            DrawTextUtf8Len(hdc, vr.left + 6, vr.top + 2, vt.c_str(), static_cast<int>(vt.size()));

            RECT gmr{rx0 + 292, by0 + 25, rx0 + 372, by0 + 44};
            r.btn_gm_toggle = gmr;
            HBRUSH gmbg = ::CreateSolidBrush(hf.show_gm ? RGB(78, 36, 98) : RGB(38, 28, 52));
            HBRUSH gmbd = ::CreateSolidBrush(hf.show_gm ? RGB(235, 165, 255) : RGB(165, 120, 205));
            ::FillRect(hdc, &gmr, gmbg); ::FrameRect(hdc, &gmr, gmbd);
            ::DeleteObject(gmbg); ::DeleteObject(gmbd);
            ::SetTextColor(hdc, hf.show_gm ? RGB(255, 228, 125) : RGB(220, 185, 255));
            const char* gmt = hf.lang_th ? "[F10] GM" : "[F10] GM";
            DrawTextUtf8Len(hdc, gmr.left + 10, gmr.top + 2, gmt, static_cast<int>(std::strlen(gmt)));
            ::SetBkMode(hdc, OPAQUE);
        }
    }

    // Combat Combo & Kill-Streak Counter Badge (mid-right during active combat!)
    if (hf.combo_hits >= 2 || hf.kill_streak >= 1) {
        const int cx0 = static_cast<int>(r.width) - 196;
        const int cy0 = 198;
        RECT cr{cx0, cy0, cx0 + 182, cy0 + 48};
        HBRUSH cbg = ::CreateSolidBrush(RGB(28, 14, 22));
        HBRUSH cbd = ::CreateSolidBrush(RGB(255, 185, 65));
        ::FillRect(hdc, &cr, cbg); ::FrameRect(hdc, &cr, cbd);
        ::DeleteObject(cbg); ::DeleteObject(cbd);
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(255, 228, 85));
        const std::string c1 = (hf.lang_th ? "คอมโบ x" : "COMBO x") + std::to_string(std::max(1, hf.combo_hits)) + "!";
        DrawTextUtf8Len(hdc, cx0 + 12, cy0 + 6, c1.c_str(), static_cast<int>(c1.size()));
        ::SetTextColor(hdc, RGB(255, 145, 125));
        const std::string c2 = (hf.lang_th ? "สังหารต่อเนื่อง: " : "Kill Streak: ") + std::to_string(hf.kill_streak);
        DrawTextUtf8Len(hdc, cx0 + 12, cy0 + 25, c2.c_str(), static_cast<int>(c2.size()));
        ::SetBkMode(hdc, OPAQUE);
    }

    // Screenshot / System Toast Notification Banner (top-center!)
    if (!hf.toast_msg.empty()) {
        const int tw = std::clamp(static_cast<int>(hf.toast_msg.size()) * 7 + 28, 220, 480);
        const int tx0 = static_cast<int>(r.width) / 2 - tw / 2;
        const int ty0 = 108;
        RECT tr{tx0, ty0, tx0 + tw, ty0 + 26};
        HBRUSH tbg = ::CreateSolidBrush(RGB(16, 38, 28));
        HBRUSH tbd = ::CreateSolidBrush(RGB(120, 245, 165));
        ::FillRect(hdc, &tr, tbg); ::FrameRect(hdc, &tr, tbd);
        ::DeleteObject(tbg); ::DeleteObject(tbd);
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(190, 255, 210));
        DrawTextUtf8Len(hdc, tx0 + 12, ty0 + 5, hf.toast_msg.c_str(), static_cast<int>(hf.toast_msg.size()));
        ::SetBkMode(hdc, OPAQUE);
    }

    // Top-center Target Frame / Grand Boss HP Bar!
    {
        const LiveEntity* boss_near = nullptr;
        for (const auto& e : snap.entities) {
            if (!IsBossEntity(e) || (e.max_hp > 0u && e.hp == 0u)) continue;
            const float dx = e.x - snap.self_x, dz = e.z - snap.self_z;
            if (e.id == snap.target_id || dx * dx + dz * dz <= 38.0f * 38.0f) { boss_near = &e; break; }
        }
        const LiveEntity* tgt = boss_near;
        if (!tgt && snap.target_id != 0u) {
            for (const auto& e : snap.entities) {
                if (e.id == snap.target_id) { tgt = &e; break; }
            }
        }
        if (tgt != nullptr) {
            const bool is_boss = IsBossEntity(*tgt);
            const int tw = is_boss ? 420 : 250, th = is_boss ? 58 : 50;
            const int tx0 = static_cast<int>(r.width) / 2 - tw / 2;
            const int ty0 = 14;
            RECT tr{tx0, ty0, tx0 + tw, ty0 + th};
            HBRUSH tbg = ::CreateSolidBrush(is_boss ? RGB(34, 12, 16) : RGB(20, 14, 18));
            HBRUSH tbd = ::CreateSolidBrush(is_boss ? RGB(255, 198, 60)
                                                    : (tgt->kind == LiveEntityKind::Monster ? RGB(230, 80, 80) : RGB(90, 210, 255)));
            ::FillRect(hdc, &tr, tbg);
            ::FrameRect(hdc, &tr, tbd);
            ::DeleteObject(tbg); ::DeleteObject(tbd);
            const float dx = tgt->x - snap.self_x, dz = tgt->z - snap.self_z;
            const int dist = static_cast<int>(std::sqrt(dx * dx + dz * dz));
            const std::string tname = (is_boss ? std::string("[BOSS] ") : std::string("")) +
                                      (tgt->name.empty() ? ("#" + std::to_string(tgt->id)) : tgt->name) +
                                      "  (" + std::to_string(dist) + "m)";
            ::SetBkMode(hdc, TRANSPARENT);
            ::SetTextColor(hdc, is_boss ? RGB(255, 224, 96)
                                        : (tgt->kind == LiveEntityKind::Monster ? RGB(255, 130, 130) : RGB(130, 235, 255)));
            DrawTextUtf8Len(hdc, tx0 + 12, ty0 + 6, tname.c_str(), static_cast<int>(tname.size()));
            ::SetBkMode(hdc, OPAQUE);
            const float tgt_hp_frac = tgt->max_hp > 0 ? static_cast<float>(tgt->hp) / static_cast<float>(tgt->max_hp) : 1.0f;
            fill_bar(tx0 + 12, ty0 + 28, tw - 24, is_boss ? 18 : 14, tgt_hp_frac, is_boss ? RGB(220, 38, 52) : RGB(225, 48, 48));
            const std::string htxt = std::to_string(tgt->hp) + " / " + std::to_string(tgt->max_hp);
            ::SetBkMode(hdc, TRANSPARENT);
            ::SetTextColor(hdc, RGB(255, 245, 240));
            DrawTextUtf8Len(hdc, tx0 + tw / 2 - static_cast<int>(htxt.size()) * 3, ty0 + (is_boss ? 29 : 26),
                            htxt.c_str(), static_cast<int>(htxt.size()));
            ::SetBkMode(hdc, OPAQUE);
        }
    }

    // Center-screen golden LEVEL UP! celebration banner!
    if (hf.levelup_vfx_t > 0.0f) {
        HFONT lvf = ::CreateFontW(34, 0, 0, 0, FW_EXTRABOLD, FALSE, FALSE, FALSE, THAI_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        HGDIOBJ prev_f = ::SelectObject(hdc, lvf);
        const std::string lvtxt = (hf.lang_th ? "★ เลเวลอัป! Lv." : "★ LEVEL UP! Lv.") + std::to_string(snap.self_lv) + " ★";
        const int lx = static_cast<int>(r.width) / 2 - 140;
        const int ly = 96;
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(20, 12, 6));
        DrawTextUtf8Len(hdc, lx + 2, ly + 2, lvtxt.c_str(), static_cast<int>(lvtxt.size()));
        ::SetTextColor(hdc, RGB(255, 232, 85));
        DrawTextUtf8Len(hdc, lx, ly, lvtxt.c_str(), static_cast<int>(lvtxt.size()));
        ::SetBkMode(hdc, OPAQUE);
        ::SelectObject(hdc, prev_f);
        ::DeleteObject(lvf);
    }

    auto resolve_item_name = [&](uint16_t id) -> std::string {
        if (id == 0u) return "(empty)";
        auto it = r.item_names.find(id);
        return (it != r.item_names.end()) ? it->second : ("Item #" + std::to_string(id));
    };

    auto resolve_item_price = [&](uint16_t id, uint8_t buy_pct) -> uint32_t {
        auto it = r.item_prices.find(id);
        if (it == r.item_prices.end()) return 0u;
        return static_cast<uint32_t>(static_cast<uint64_t>(it->second) * buy_pct / 100u);
    };

    // Inventory Panel (toggle I): Real N-Age PC Grid UI — 3x3 Equipment Paper-Doll + 6x3 Bag Icon Grid!
    r.bag_row_rects.fill(RECT{0, 0, 0, 0});
    r.equip_row_rects.fill(RECT{0, 0, 0, 0});
    auto get_item_icon = [&](uint16_t iid, int& out_cell) -> const TextureImage& {
        auto it = r.item_icons.find(iid);
        if (it != r.item_icons.end() && it->second.sheet < 19u &&
            !r.item_icon_sheets[it->second.sheet].bgra32.empty()) {
            out_cell = static_cast<int>(it->second.cell);
            return r.item_icon_sheets[it->second.sheet];
        }
        const size_t si = static_cast<size_t>((iid / 64u) % 19u);
        out_cell = static_cast<int>(iid % 64u);
        return r.item_icon_sheets[si].bgra32.empty() ? r.item_icon_sheets[0] : r.item_icon_sheets[si];
    };
    auto get_item_sheet = [&](uint16_t iid) -> const TextureImage& {
        int dummy = 0;
        return get_item_icon(iid, dummy);
    };
    std::string tooltip_title;
    std::string tooltip_sub;
    if (hf.show_bag) {
        const int pw = 312, ph = 398;
        const int px0 = static_cast<int>(r.width) - pw - 14;
        const int py0 = 174;
        RECT pr{px0, py0, px0 + pw, py0 + ph};
        DrawPanelArtBg(hdc, pr, &r.panel_inven_tex, RGB(16, 20, 30), RGB(215, 175, 65));
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(255, 224, 96));
        const std::string hdr = std::string(TrUi(hf.lang_th, "Inventory [I]", "กระเป๋า [I]")) + "  $" + std::to_string(snap.self_money);
        DrawTextUtf8Len(hdc, px0 + 12, py0 + 6, hdr.c_str(), static_cast<int>(hdr.size()));

        // 3x3 Equipment Paper-Doll (44x44px icon cells)
        static const char* kEqNames[9] = {"Head", "Suit", "Weapon", "Pants", "Shoes", "Glove", "Acc1", "Acc2", "Wing"};
        static const char* kEqShort[9] = {"HD", "ST", "WP", "PT", "SH", "GL", "A1", "A2", "WG"};
        ::SetTextColor(hdc, RGB(145, 215, 255));
        const char* eq_hdr = TrUi(hf.lang_th, "Equipment (9 slots - drag or click)", "อุปกรณ์ (9 ช่อง - ลากหรือคลิก)");
        DrawTextUtf8Len(hdc, px0 + 12, py0 + 32, eq_hdr, static_cast<int>(std::strlen(eq_hdr)));
        const int eq_cell = 44, eq_gap = 6;
        const int eq_x0 = px0 + (pw - (3 * eq_cell + 2 * eq_gap)) / 2;
        const int eq_y0 = py0 + 52;
        const POINT hpt{hf.hover_mx, hf.hover_my};
        for (size_t i = 0; i < 9u; ++i) {
            const int col = static_cast<int>(i % 3u), row = static_cast<int>(i / 3u);
            const int cx = eq_x0 + col * (eq_cell + eq_gap);
            const int cy = eq_y0 + row * (eq_cell + eq_gap);
            RECT sr{cx, cy, cx + eq_cell, cy + eq_cell};
            r.equip_row_rects[i] = sr;
            const bool hov = (hf.hover_mx >= 0 && ::PtInRect(&sr, hpt));
            HBRUSH sb = ::CreateSolidBrush(snap.equip[i].id ? RGB(30, 40, 58) : RGB(22, 26, 36));
            HBRUSH sbd = ::CreateSolidBrush(hov ? RGB(255, 225, 110) : (snap.equip[i].id ? RGB(110, 175, 225) : RGB(70, 82, 102)));
            ::FillRect(hdc, &sr, sb);
            if (snap.equip[i].id != 0u) {
                int ec_idx = 0;
                const auto& esh = get_item_icon(snap.equip[i].id, ec_idx);
                BlitIconCell(hdc, esh, ec_idx, cx + 4, cy + 4, 36);
            }
            ::FrameRect(hdc, &sr, sbd);
            ::DeleteObject(sb); ::DeleteObject(sbd);
            ::SetTextColor(hdc, RGB(145, 165, 195));
            DrawTextUtf8Len(hdc, cx + 3, cy + 1, kEqShort[i], static_cast<int>(std::strlen(kEqShort[i])));
            if (hov) {
                tooltip_title = std::string(kEqNames[i]) + ": " + (snap.equip[i].id ? resolve_item_name(snap.equip[i].id) : "(empty)");
                tooltip_sub = snap.equip[i].id ? "Click / Drag to Bag to Unequip" : "Drag an item here to Equip";
            }
        }

        // 6x3 Bag Icon Grid (18 beveled 44x44px slots)
        const int bag_y0 = eq_y0 + 3 * (eq_cell + eq_gap) + 22;
        ::SetTextColor(hdc, RGB(145, 215, 255));
        const char* bag_hdr = TrUi(hf.lang_th, "Bag (6x3 Grid - Drag / Click)", "กระเป๋า (6x3 - ลากหรือคลิก)");
        DrawTextUtf8Len(hdc, px0 + 12, bag_y0 - 18, bag_hdr, static_cast<int>(std::strlen(bag_hdr)));
        const int bcell = 44, bgap = 5;
        const int bx0 = px0 + (pw - (6 * bcell + 5 * bgap)) / 2;
        for (size_t i = 0; i < 18u; ++i) {
            const int col = static_cast<int>(i % 6u), row = static_cast<int>(i / 6u);
            const int cx = bx0 + col * (bcell + bgap);
            const int cy = bag_y0 + row * (bcell + bgap);
            RECT sr{cx, cy, cx + bcell, cy + bcell};
            r.bag_row_rects[i] = sr;
            const auto& sl = snap.bag[i];
            const bool sel = (static_cast<int>(i) == snap.bag_selected);
            const bool hov = (hf.hover_mx >= 0 && ::PtInRect(&sr, hpt));
            HBRUSH sb = ::CreateSolidBrush(sel ? RGB(46, 62, 92) : RGB(22, 26, 36));
            HBRUSH sbd = ::CreateSolidBrush((sel || hov) ? RGB(255, 215, 85) : RGB(76, 86, 108));
            ::FillRect(hdc, &sr, sb);
            if (sl.id != 0u) {
                int bc_idx = 0;
                const auto& bsh = get_item_icon(sl.id, bc_idx);
                BlitIconCell(hdc, bsh, bc_idx, cx + 4, cy + 4, 36);
                const bool eq = r.item_body_slot.count(sl.id) > 0u;
                const bool us = r.item_usable.count(sl.id) && r.item_usable.at(sl.id);
                if (eq || us) {
                    RECT dot{cx + 3, cy + 3, cx + 10, cy + 10};
                    HBRUSH db = ::CreateSolidBrush(eq ? RGB(95, 225, 255) : RGB(105, 245, 130));
                    ::FillRect(hdc, &dot, db); ::DeleteObject(db);
                }
                if (sl.count > 1) {
                    const std::string cnt = "x" + std::to_string(sl.count);
                    ::SetTextColor(hdc, RGB(255, 245, 140));
                    DrawTextUtf8Len(hdc, cx + bcell - static_cast<int>(cnt.size()) * 7 - 2, cy + bcell - 15, cnt.c_str(), static_cast<int>(cnt.size()));
                }
            }
            ::FrameRect(hdc, &sr, sbd);
            ::DeleteObject(sb); ::DeleteObject(sbd);
            if (hov && sl.id != 0u) {
                tooltip_title = resolve_item_name(sl.id) + (sl.count > 1 ? (" x" + std::to_string(sl.count)) : "");
                const uint32_t price = resolve_item_price(sl.id, 100u);
                const auto b_it = r.item_body_slot.find(sl.id);
                if (b_it != r.item_body_slot.end() && b_it->second >= 1u && b_it->second <= 9u) {
                    const uint16_t cur_eq = snap.equip[static_cast<size_t>(b_it->second - 1u)].id;
                    if (cur_eq != 0u) {
                        const uint32_t cur_p = resolve_item_price(cur_eq, 100u);
                        const char* cmp = (price > cur_p) ? " [▲UP]" : ((price < cur_p) ? " [▼]" : " [=]");
                        tooltip_sub = "$" + std::to_string(price) + cmp + " vs " + resolve_item_name(cur_eq);
                    } else {
                        tooltip_sub = "$" + std::to_string(price) + " | " +
                                      (hf.lang_th ? "ช่องอุปกรณ์ว่าง — คลิกใส่ได้เลย" : "Empty Slot — Click to Equip");
                    }
                } else {
                    tooltip_sub = "$" + std::to_string(price) + " | " +
                                  (snap.shop_npc_id ? "Click: Sell" : (hf.lang_th ? "คลิก: ใช้ | Shift+คลิก: ใส่แถบ [1-5]" : "Click: Use | Shift+Click: Quickbar"));
                }
            }
        }
        ::SetBkMode(hdc, OPAQUE);
        ::SetBkColor(hdc, RGB(16, 20, 30));
        const std::string hint = (snap.shop_npc_id != 0u)
                                     ? TrUi(hf.lang_th, "Hover=Info | Click=Sell | [X]=Sell", "ชี้=ข้อมูล | คลิก=ขาย | [X]=ขาย")
                                     : TrUi(hf.lang_th, "Hover=Info | Click/Drag=Equip/Use", "ชี้=ข้อมูล | คลิก/ลาก=ใส่หรือใช้");
        ::SetTextColor(hdc, RGB(150, 205, 255));
        DrawTextUtf8Len(hdc, px0 + 12, py0 + ph - 22, hint.c_str(), static_cast<int>(hint.size()));
        ::SetBkColor(hdc, RGB(14, 18, 26));
    }

    // Active Buff Badges directly below top-left status card (click card to stop aura)
    if (!snap.active_buffs.empty()) {
        int bx = 12, by = 114;
        for (const auto& bv : snap.active_buffs) {
            const int secs = std::max(0, bv.left_ms / 1000);
            const std::string bl = "B" + std::to_string(bv.no) + " " + std::to_string(secs) + "s";
            RECT br{bx, by, bx + 62, by + 18};
            HBRUSH bb = ::CreateSolidBrush(RGB(28, 62, 74));
            HBRUSH bd = ::CreateSolidBrush(RGB(90, 225, 255));
            ::FillRect(hdc, &br, bb); ::FrameRect(hdc, &br, bd);
            ::DeleteObject(bb); ::DeleteObject(bd);
            ::SetBkColor(hdc, RGB(28, 62, 74));
            ::SetTextColor(hdc, RGB(200, 250, 255));
            DrawTextUtf8Len(hdc, bx + 5, by + 2, bl.c_str(), static_cast<int>(bl.size()));
            bx += 66;
            if (bx > 260) break;
        }
        ::SetBkColor(hdc, RGB(14, 18, 26));
    }

    // Character Stats Panel (toggle C) with clickable [+] stat buttons & Hospital Heal button!
    r.btn_stat_plus.fill(RECT{0, 0, 0, 0});
    r.btn_heal_hosp = RECT{0, 0, 0, 0};
    if (hf.show_stats) {
        const int pw = 258, ph = 240;
        const int px0 = 12, py0 = 132;
        RECT pr{px0, py0, px0 + pw, py0 + ph};
        HBRUSH pbg = ::CreateSolidBrush(RGB(14, 18, 28));
        HBRUSH pbd = ::CreateSolidBrush(RGB(215, 175, 65));
        ::FillRect(hdc, &pr, pbg);
        ::FrameRect(hdc, &pr, pbd);
        ::DeleteObject(pbg); ::DeleteObject(pbd);
        const bool can = (snap.lv_points > 0u);
        const std::string rows[] = {
            TrUi(hf.lang_th, "Character Stats [C]", "ค่าพลังตัวละคร [C]"),
            "STR : " + std::to_string(snap.stat_str),
            "DEX : " + std::to_string(snap.stat_dex),
            "INT : " + std::to_string(snap.stat_int),
            "ESP : " + std::to_string(snap.stat_esp),
            "SPT : " + std::to_string(snap.stat_spt),
            std::string(TrUi(hf.lang_th, "Stat Pts  : ", "แต้มสเตตัส : ")) + std::to_string(snap.lv_points),
            std::string(TrUi(hf.lang_th, "Skill Pts : ", "แต้มสกิล   : ")) + std::to_string(snap.sk_points),
            std::string(TrUi(hf.lang_th, "Trade Lv  : ", "เลเวลการค้า: ")) + std::to_string(snap.ec_level),
            std::string(TrUi(hf.lang_th, "License   : ", "ใบอนุญาต  : ")) + std::to_string(snap.license),
            "EXP : " + std::to_string(snap.self_exp),
        };
        for (size_t i = 0; i < std::size(rows); ++i) {
            const int ry = py0 + 8 + static_cast<int>(i) * 18;
            ::SetTextColor(hdc, i == 0 ? RGB(255, 224, 96) : (i >= 6 && i <= 7 ? RGB(130, 245, 150) : RGB(225, 232, 244)));
            DrawTextUtf8Len(hdc, px0 + 12, ry, rows[i].c_str(), static_cast<int>(rows[i].size()));
            if (can && (i == 1 || i == 2 || i == 4 || i == 5)) {
                const size_t si = (i == 1) ? 0u : ((i == 2) ? 1u : ((i == 4) ? 2u : 3u));
                RECT pb{px0 + pw - 56, ry - 1, px0 + pw - 12, ry + 15};
                r.btn_stat_plus[si] = pb;
                HBRUSH bb = ::CreateSolidBrush(RGB(36, 108, 62));
                HBRUSH bbd = ::CreateSolidBrush(RGB(130, 245, 165));
                ::FillRect(hdc, &pb, bb); ::FrameRect(hdc, &pb, bbd);
                ::DeleteObject(bb); ::DeleteObject(bbd);
                ::SetBkMode(hdc, TRANSPARENT);
                ::SetTextColor(hdc, RGB(255, 255, 255));
                DrawTextUtf8Len(hdc, pb.left + 11, pb.top, "+1", 2);
                ::SetBkMode(hdc, OPAQUE);
            }
        }
        r.btn_heal_hosp = RECT{px0 + 12, py0 + ph - 30, px0 + pw - 12, py0 + ph - 8};
        HBRUSH hb = ::CreateSolidBrush(RGB(32, 96, 118));
        HBRUSH hbd = ::CreateSolidBrush(RGB(120, 230, 255));
        ::FillRect(hdc, &r.btn_heal_hosp, hb); ::FrameRect(hdc, &r.btn_heal_hosp, hbd);
        ::DeleteObject(hb); ::DeleteObject(hbd);
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(240, 252, 255));
        const char* hlbl = TrUi(hf.lang_th, "Hospital Full Heal [H]", "รักษาที่โรงพยาบาล [H]");
        DrawTextUtf8Len(hdc, px0 + 42, py0 + ph - 27, hlbl, static_cast<int>(std::strlen(hlbl)));
        ::SetBkMode(hdc, OPAQUE);
    }

    // NPC Shop Panel (open by clicking NPC or pressing N) with real 22x22 item icons & Thai/EN UI!
    r.shop_row_rects.clear();
    r.btn_shop_close = RECT{0, 0, 0, 0};
    if (snap.shop_npc_id != 0u) {
        const int pw = 360, ph = 320;
        const int px0 = static_cast<int>(r.width) / 2 - pw / 2;
        const int py0 = 84;
        RECT pr{px0, py0, px0 + pw, py0 + ph};
        HBRUSH pbg = ::CreateSolidBrush(RGB(16, 20, 32));
        HBRUSH pbd = ::CreateSolidBrush(RGB(90, 220, 255));
        ::FillRect(hdc, &pr, pbg);
        ::FrameRect(hdc, &pr, pbd);
        ::DeleteObject(pbg); ::DeleteObject(pbd);
        const std::string shdr = std::string(TrUi(hf.lang_th, "Shop: ", "ร้านค้า: ")) +
                                 snap.shop_npc_name + "  ($" + std::to_string(snap.self_money) + ")";
        ::SetTextColor(hdc, RGB(120, 235, 255));
        DrawTextUtf8Len(hdc, px0 + 10, py0 + 8, shdr.c_str(), static_cast<int>(shdr.size()));
        r.btn_shop_close = RECT{px0 + pw - 28, py0 + 6, px0 + pw - 8, py0 + 24};
        HBRUSH cb = ::CreateSolidBrush(RGB(130, 42, 46));
        ::FillRect(hdc, &r.btn_shop_close, cb); ::DeleteObject(cb);
        ::SetBkMode(hdc, TRANSPARENT); ::SetTextColor(hdc, RGB(255, 255, 255));
        DrawTextUtf8Len(hdc, r.btn_shop_close.left + 6, r.btn_shop_close.top + 1, "X", 1);
        ::SetBkMode(hdc, OPAQUE);
        int sy = py0 + 32;
        if (snap.shop_items.empty()) {
            ::SetTextColor(hdc, RGB(180, 190, 205));
            const char* ns = TrUi(hf.lang_th, "(No stock or out of range 12m)", "(ไม่มีสินค้า หรืออยู่ห่างเกิน 12m)");
            DrawTextUtf8Len(hdc, px0 + 12, sy, ns, static_cast<int>(std::strlen(ns)));
        } else {
            for (size_t i = 0; i < snap.shop_items.size() && sy + 24 < py0 + ph - 26; ++i) {
                const auto& si = snap.shop_items[i];
                const bool sel = (static_cast<int>(i) == snap.shop_selected);
                RECT rr{px0 + 8, sy, px0 + pw - 8, sy + 23};
                r.shop_row_rects.push_back(rr);
                if (sel) {
                    HBRUSH hbr = ::CreateSolidBrush(RGB(32, 68, 92));
                    ::FillRect(hdc, &rr, hbr);
                    ::DeleteObject(hbr);
                }
                int icell = 0;
                const auto& ish = get_item_icon(si.id, icell);
                BlitIconCell(hdc, ish, icell, px0 + 12, sy + 1, 20);
                const uint32_t price = resolve_item_price(si.id, si.buy_pct);
                const std::string ln = std::to_string(i + 1) + ". " + resolve_item_name(si.id) + "  $" + std::to_string(price);
                ::SetBkMode(hdc, TRANSPARENT);
                ::SetTextColor(hdc, sel ? RGB(255, 240, 130) : RGB(245, 240, 200));
                DrawTextUtf8Len(hdc, px0 + 38, sy + 3, ln.c_str(), static_cast<int>(ln.size()));
                ::SetBkMode(hdc, OPAQUE);
                sy += 24;
            }
        }
        ::SetBkColor(hdc, RGB(16, 20, 32));
        ::SetTextColor(hdc, RGB(140, 225, 255));
        const char* shint = TrUi(hf.lang_th, "Click item to Buy | Right-click Bag to Sell | [N] Close",
                                 "คลิกสินค้าเพื่อซื้อ | คลิกขวาในกระเป๋าเพื่อขาย | [N] ปิด");
        DrawTextUtf8Len(hdc, px0 + 10, py0 + ph - 21, shint, static_cast<int>(std::strlen(shint)));
    }

    // Ground item & money drops with rarity colors + [Alt] highlight + clickable labels!
    r.drop_label_rects.clear();
    for (const auto& d : snap.ground_drops) {
        int sx = 0, sy = 0;
        if (!ProjectWorldToScreen(r, d.x - r.map_half_w, 1.05f, d.z - r.map_half_h, sx, sy)) continue;
        const float dx = d.x - snap.self_x, dz = d.z - snap.self_z;
        const bool near_drop = (dx * dx + dz * dz <= 100.0f);
        if (!hf.alt_held && dx * dx + dz * dz > 900.0f) continue;
        const bool is_gold = (d.item_id == 0u);
        const bool is_rare = (!is_gold && (r.item_body_slot.count(d.item_id) > 0u ||
                                           (d.item_id >= 41000u && d.item_id <= 42000u)));
        const bool is_pot = (!is_gold && r.item_usable.count(d.item_id) > 0u && r.item_usable.at(d.item_id));
        const std::string lbl = (is_gold ? ("$" + std::to_string(d.money)) : resolve_item_name(d.item_id)) +
                                ((near_drop || hf.alt_held) ? " [Space]" : "");
        const int lw = std::max(58, static_cast<int>(lbl.size()) * 8 + 12);
        RECT dr{sx - lw / 2, sy - 2, sx + lw / 2, sy + 18};
        r.drop_label_rects.emplace_back(dr, d.handle);
        const COLORREF bd_col = is_gold ? RGB(245, 205, 65)
                                        : (is_rare ? RGB(220, 120, 255) : (is_pot ? RGB(105, 235, 130) : RGB(95, 220, 255)));
        const COLORREF tx_col = is_gold ? RGB(255, 232, 95)
                                        : (is_rare ? RGB(240, 175, 255) : (is_pot ? RGB(150, 255, 170) : RGB(150, 245, 255)));
        HBRUSH dbg = ::CreateSolidBrush(hf.alt_held ? RGB(26, 22, 42) : RGB(16, 20, 30));
        HBRUSH dbd = ::CreateSolidBrush(bd_col);
        ::FillRect(hdc, &dr, dbg); ::FrameRect(hdc, &dr, dbd);
        ::DeleteObject(dbg); ::DeleteObject(dbd);
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, tx_col);
        DrawTextUtf8Len(hdc, dr.left + 6, dr.top + 2, lbl.c_str(), static_cast<int>(lbl.size()));
        ::SetBkMode(hdc, OPAQUE);
    }
    ::SetBkColor(hdc, RGB(14, 18, 26));

    // Floating 3D-projected damage / EXP / stat / level-up numbers!
    if (!snap.floats.empty()) {
        HFONT float_font = ::CreateFontW(26, 0, 0, 0, FW_EXTRABOLD, FALSE, FALSE, FALSE,
                                         THAI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        HGDIOBJ prev_f = ::SelectObject(hdc, float_font);
        const int prev_bk = ::SetBkMode(hdc, TRANSPARENT);
        for (const auto& ft : snap.floats) {
            const float u = std::clamp(ft.age / std::max(0.1f, ft.duration), 0.0f, 1.0f);
            // Smooth parabolic jump-and-rise damage arc!
            const float arc = std::sin(u * 3.14159265f) * 1.4f;
            const float rise = 5.4f + u * 4.4f + arc;
            int sx = 0, sy = 0;
            if (!ProjectWorldToScreen(r, ft.x - r.map_half_w, rise, ft.z - r.map_half_h, sx, sy)) continue;
            const int len = static_cast<int>(ft.text.size());
            const int dx = sx - len * 6;
            ::SetTextColor(hdc, RGB(8, 8, 12));
            DrawTextUtf8Len(hdc, dx - 2, sy, ft.text.c_str(), len);
            DrawTextUtf8Len(hdc, dx + 2, sy, ft.text.c_str(), len);
            DrawTextUtf8Len(hdc, dx, sy - 2, ft.text.c_str(), len);
            DrawTextUtf8Len(hdc, dx, sy + 2, ft.text.c_str(), len);
            DrawTextUtf8Len(hdc, dx + 1, sy + 1, ft.text.c_str(), len);
            const COLORREF c = RGB((ft.rgb >> 16) & 0xFF, (ft.rgb >> 8) & 0xFF, ft.rgb & 0xFF);
            ::SetTextColor(hdc, c);
            DrawTextUtf8Len(hdc, dx, sy, ft.text.c_str(), len);
        }
        ::SetBkMode(hdc, prev_bk);
        ::SelectObject(hdc, prev_f);
        ::DeleteObject(float_font);
    }

    // Train Station Panel (open with T or click Railman) with real Thai/EN City Names!
    r.station_row_rects.clear();
    r.btn_station_close = RECT{0, 0, 0, 0};
    if (snap.station_npc_id != 0u) {
        const int pw = 350, ph = 264;
        const int px0 = static_cast<int>(r.width) / 2 - pw / 2;
        const int py0 = 104;
        RECT pr{px0, py0, px0 + pw, py0 + ph};
        HBRUSH pbg = ::CreateSolidBrush(RGB(14, 24, 30));
        HBRUSH pbd = ::CreateSolidBrush(RGB(100, 240, 175));
        ::FillRect(hdc, &pr, pbg); ::FrameRect(hdc, &pr, pbd);
        ::DeleteObject(pbg); ::DeleteObject(pbd);
        const std::string hdr = std::string(TrUi(hf.lang_th, "Station: ", "สถานีรถไฟ: ")) + snap.station_npc_name;
        ::SetTextColor(hdc, RGB(120, 255, 190));
        DrawTextUtf8Len(hdc, px0 + 10, py0 + 8, hdr.c_str(), static_cast<int>(hdr.size()));
        r.btn_station_close = RECT{px0 + pw - 28, py0 + 6, px0 + pw - 8, py0 + 24};
        HBRUSH cb = ::CreateSolidBrush(RGB(130, 42, 46));
        ::FillRect(hdc, &r.btn_station_close, cb); ::DeleteObject(cb);
        ::SetBkMode(hdc, TRANSPARENT); ::SetTextColor(hdc, RGB(255, 255, 255));
        DrawTextUtf8Len(hdc, r.btn_station_close.left + 6, r.btn_station_close.top + 1, "X", 1);
        ::SetBkMode(hdc, OPAQUE);
        int sy = py0 + 32;
        for (size_t i = 0; i < snap.station_dests.size() && sy + 20 < py0 + ph - 26; ++i) {
            const auto& st = snap.station_dests[i];
            const bool sel = (static_cast<int>(i) == snap.station_selected);
            RECT rr{px0 + 8, sy, px0 + pw - 8, sy + 19};
            r.station_row_rects.push_back(rr);
            if (sel) {
                HBRUSH hb = ::CreateSolidBrush(RGB(26, 70, 58));
                ::FillRect(hdc, &rr, hb); ::DeleteObject(hb);
            }
            const std::string ln = std::to_string(i + 1) + ". " + MapIdToDisplayName(st.target_map, hf.lang_th) +
                                   "  ($" + std::to_string(st.cost) + " | Lv." + std::to_string(st.need_level) + ")";
            ::SetBkMode(hdc, TRANSPARENT);
            ::SetTextColor(hdc, sel ? RGB(255, 240, 130) : RGB(220, 245, 230));
            DrawTextUtf8Len(hdc, px0 + 12, sy + 2, ln.c_str(), static_cast<int>(ln.size()));
            ::SetBkMode(hdc, OPAQUE);
            sy += 21;
        }
        ::SetBkColor(hdc, RGB(14, 24, 30));
        ::SetTextColor(hdc, RGB(140, 240, 190));
        const char* sthint = TrUi(hf.lang_th, "Click destination to board train | [T] Close",
                                  "คลิกเมืองปลายทางเพื่อขึ้นรถไฟ | [T] ปิด");
        DrawTextUtf8Len(hdc, px0 + 12, py0 + ph - 21, sthint, static_cast<int>(std::strlen(sthint)));
    }

    // Interactive World Map Overlay (click Minimap header or press M / F9) with Clickable Quick-Navigate POIs!
    r.worldmap_canvas_rect = RECT{0, 0, 0, 0};
    r.btn_worldmap_close = RECT{0, 0, 0, 0};
    r.worldmap_poi_rects.clear();
    if (hf.show_worldmap && !r.minimap_bgra.empty() && r.minimap_w > 0 && r.minimap_h > 0) {
        const int ww = 680, wh = 440;
        const int wx0 = static_cast<int>(r.width) / 2 - ww / 2;
        const int wy0 = static_cast<int>(r.height) / 2 - wh / 2 - 12;
        RECT wr{wx0, wy0, wx0 + ww, wy0 + wh};
        HBRUSH wbg = ::CreateSolidBrush(RGB(12, 16, 26));
        HBRUSH wbd = ::CreateSolidBrush(RGB(225, 185, 75));
        ::FillRect(hdc, &wr, wbg); ::FrameRect(hdc, &wr, wbd);
        ::DeleteObject(wbg);
        const std::string whdr = std::string(TrUi(hf.lang_th, "World Map — ", "แผนที่โลก — ")) +
                                 MapIdToDisplayName(snap.self_map, hf.lang_th) +
                                 TrUi(hf.lang_th, " (Click map to walk)", " (คลิกบนแผนที่เพื่อเดิน)");
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(255, 226, 105));
        DrawTextUtf8Len(hdc, wx0 + 14, wy0 + 10, whdr.c_str(), static_cast<int>(whdr.size()));
        r.btn_worldmap_close = RECT{wx0 + ww - 30, wy0 + 8, wx0 + ww - 8, wy0 + 26};
        HBRUSH cb = ::CreateSolidBrush(RGB(130, 42, 46));
        ::FillRect(hdc, &r.btn_worldmap_close, cb); ::DeleteObject(cb);
        ::SetTextColor(hdc, RGB(255, 255, 255));
        DrawTextUtf8Len(hdc, r.btn_worldmap_close.left + 7, r.btn_worldmap_close.top + 1, "X", 1);
        ::SetBkMode(hdc, OPAQUE);

        const int cw = 420, ch = 368;
        const int cx0 = wx0 + 14, cy0 = wy0 + 36;
        r.worldmap_canvas_rect = RECT{cx0, cy0, cx0 + cw, cy0 + ch};
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = r.minimap_w;
        bmi.bmiHeader.biHeight = -r.minimap_h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        ::StretchDIBits(hdc, cx0, cy0, cw, ch, 0, 0, r.minimap_w, r.minimap_h,
                        r.minimap_bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        ::FrameRect(hdc, &r.worldmap_canvas_rect, wbd);
        ::DeleteObject(wbd);
        auto draw_wdot = [&](float wx_, float wz_, COLORREF col, int rad, const std::string& tag = "") {
            const int px = cx0 + std::clamp(static_cast<int>(wx_ / (r.map_half_w * 2.0f) * cw), 2, cw - 3);
            const int py = cy0 + std::clamp(static_cast<int>((1.0f - wz_ / (r.map_half_h * 2.0f)) * ch), 2, ch - 3);
            RECT dr{px - rad, py - rad, px + rad + 1, py + rad + 1};
            HBRUSH db = ::CreateSolidBrush(col); ::FillRect(hdc, &dr, db); ::DeleteObject(db);
            if (!tag.empty()) {
                ::SetBkMode(hdc, TRANSPARENT);
                ::SetTextColor(hdc, col);
                DrawTextUtf8Len(hdc, px + rad + 3, py - 7, tag.c_str(), static_cast<int>(tag.size()));
                ::SetBkMode(hdc, OPAQUE);
            }
        };
        for (const auto& pb : r.portals) {
            if (pb.map != snap.self_map) continue;
            draw_wdot((pb.min_x + pb.max_x) * 0.5f, (pb.min_z + pb.max_z) * 0.5f,
                      RGB(210, 125, 255), 5, "-> " + std::string(MapIdToDisplayName(pb.target, hf.lang_th)));
        }
        for (const auto& e : snap.entities) {
            if (e.kind == LiveEntityKind::Npc) draw_wdot(e.x, e.z, RGB(90, 235, 255), 3);
            else if (e.kind == LiveEntityKind::Player) draw_wdot(e.x, e.z, RGB(105, 255, 130), 3);
            else draw_wdot(e.x, e.z, IsBossEntity(e) ? RGB(255, 165, 45) : RGB(255, 75, 75), IsBossEntity(e) ? 5 : 2);
        }
        if (hf.nav_active) {
            const int x1 = cx0 + std::clamp(static_cast<int>(snap.self_x / (r.map_half_w * 2.0f) * cw), 2, cw - 3);
            const int y1 = cy0 + std::clamp(static_cast<int>((1.0f - snap.self_z / (r.map_half_h * 2.0f)) * ch), 2, ch - 3);
            const int x2 = cx0 + std::clamp(static_cast<int>(hf.nav_x / (r.map_half_w * 2.0f) * cw), 2, cw - 3);
            const int y2 = cy0 + std::clamp(static_cast<int>((1.0f - hf.nav_z / (r.map_half_h * 2.0f)) * ch), 2, ch - 3);
            HPEN np = ::CreatePen(PS_DASH, 2, RGB(80, 245, 255));
            HGDIOBJ op = ::SelectObject(hdc, np);
            ::MoveToEx(hdc, x1, y1, nullptr); ::LineTo(hdc, x2, y2);
            ::SelectObject(hdc, op); ::DeleteObject(np);
            draw_wdot(hf.nav_x, hf.nav_z, RGB(80, 245, 255), 5, hf.nav_label);
        }
        draw_wdot(snap.self_x, snap.self_z, RGB(255, 228, 70), 5, snap.self_name);

        // Right-side Clickable Quick-Navigate POIs (Portals + NPCs) for Current Map!
        const int rx0 = cx0 + cw + 14;
        const int rw = wx0 + ww - rx0 - 12;
        int ry = cy0;
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(120, 235, 255));
        const char* dlbl = TrUi(hf.lang_th, "Quick Navigate (Click):", "นำทางด่วน (คลิกเพื่อวิ่งไป):");
        DrawTextUtf8Len(hdc, rx0, ry, dlbl, static_cast<int>(std::strlen(dlbl)));
        ry += 22;
        auto add_poi_row = [&](const std::string& label, float px, float pz, COLORREF col) {
            if (ry + 21 > cy0 + ch - 26) return;
            RECT pr{rx0, ry, rx0 + rw, ry + 20};
            r.worldmap_poi_rects.push_back({pr, RendererCtx::WorldPoi{label, px, pz}});
            HBRUSH pbg = ::CreateSolidBrush(RGB(20, 28, 44));
            HBRUSH pbd = ::CreateSolidBrush(RGB(68, 92, 130));
            ::FillRect(hdc, &pr, pbg); ::FrameRect(hdc, &pr, pbd);
            ::DeleteObject(pbg); ::DeleteObject(pbd);
            ::SetTextColor(hdc, col);
            std::string disp = label;
            if (disp.size() > 28u) disp = disp.substr(0, 25u) + "...";
            DrawTextUtf8Len(hdc, rx0 + 6, ry + 2, disp.c_str(), static_cast<int>(disp.size()));
            ry += 22;
        };
        for (const auto& pb : r.portals) {
            if (pb.map != snap.self_map) continue;
            add_poi_row(std::string(hf.lang_th ? "[วาร์ป] " : "[Warp] ") + MapIdToDisplayName(pb.target, hf.lang_th),
                        (pb.min_x + pb.max_x) * 0.5f, (pb.min_z + pb.max_z) * 0.5f, RGB(215, 145, 255));
        }
        int npc_poi_cnt = 0;
        for (const auto& e : snap.entities) {
            if (e.kind != LiveEntityKind::Npc || npc_poi_cnt >= 10) continue;
            std::string badge; COLORREF bcol = RGB(115, 235, 255);
            ClassifyNpcRole(r, snap.self_map, e.name, hf.lang_th, badge, bcol);
            const std::string nm = e.name.empty() ? ("NPC #" + std::to_string(e.id)) : e.name;
            add_poi_row(badge + " " + nm, e.x, e.z, bcol);
            ++npc_poi_cnt;
        }
        ::SetTextColor(hdc, RGB(210, 175, 255));
        const char* lgd = TrUi(hf.lang_th, "Purple=Warp | Cyan=NPC | Gold=You", "ม่วง=วาร์ป | ฟ้า=NPC | ทอง=คุณ");
        DrawTextUtf8Len(hdc, rx0, cy0 + ch - 20, lgd, static_cast<int>(std::strlen(lgd)));
        ::SetBkMode(hdc, OPAQUE);
    }

    // Skill Window Panel (toggle K): Learn & bind F1-F5!
    r.skill_row_rects.clear();
    r.skill_row_nos.clear();
    if (hf.show_skills) {
        const int pw = 278, ph = 248;
        const int px0 = 14, py0 = 370;
        RECT pr{px0, py0, px0 + pw, py0 + ph};
        DrawPanelArtBg(hdc, pr, &r.panel_skill_tex, RGB(18, 16, 30), RGB(185, 135, 255));
        ::SetBkMode(hdc, TRANSPARENT);
        const std::string hdr = std::string(TrUi(hf.lang_th, "Skills [K]  (Pts: ", "สกิล [K]  (แต้ม: ")) + std::to_string(snap.sk_points) + ")";
        ::SetTextColor(hdc, RGB(215, 175, 255));
        DrawTextUtf8Len(hdc, px0 + 12, py0 + 6, hdr.c_str(), static_cast<int>(hdr.size()));
        const int cell_w = 62, cell_h = 56, gap = 4;
        const int gx0 = px0 + (pw - (4 * cell_w + 3 * gap)) / 2;
        const int gy0 = py0 + 34;
        const POINT hpt{hf.hover_mx, hf.hover_my};
        int idx = 0;
        for (const auto& sp : r.specials) {
            if (sp.skill != snap.base_skill || idx >= 12) continue;
            const int col = idx % 4, row = idx / 4;
            const int cx = gx0 + col * (cell_w + gap), cy = gy0 + row * (cell_h + gap);
            const RECT rr{cx, cy, cx + cell_w, cy + cell_h};
            r.skill_row_rects.push_back(rr);
            r.skill_row_nos.push_back(sp.no);
            const bool hov = (hf.hover_mx >= 0 && ::PtInRect(&rr, hpt));
            HBRUSH sb = ::CreateSolidBrush(hov ? RGB(48, 36, 78) : RGB(28, 22, 46));
            HBRUSH sbd = ::CreateSolidBrush(hov ? RGB(255, 220, 110) : RGB(140, 105, 210));
            ::FillRect(hdc, &rr, sb);
            const int scell = r.valid_skill_cells.empty()
                                  ? static_cast<int>((sp.no > 0 ? sp.no - 1 : 0) % 8u)
                                  : r.valid_skill_cells[static_cast<size_t>(sp.no > 0 ? sp.no - 1 : 0) % r.valid_skill_cells.size()];
            BlitIconCell(hdc, r.skill_icon_atlas, scell, cx + 14, cy + 4, 34);
            ::FrameRect(hdc, &rr, sbd);
            ::DeleteObject(sb); ::DeleteObject(sbd);
            const char* sn = SkillDisplayName(sp.skill, sp.no);
            std::string nm = sn ? std::string(sn) : ("Sk#" + std::to_string(sp.no));
            if (nm.size() > 8u) nm.resize(8u);
            ::SetTextColor(hdc, RGB(230, 220, 255));
            DrawTextUtf8Len(hdc, cx + 4, cy + 40, nm.c_str(), static_cast<int>(nm.size()));
            RECT lbg{cx + 2, cy + 2, cx + 28, cy + 16};
            HBRUSH lb = ::CreateSolidBrush(RGB(12, 10, 22));
            ::FillRect(hdc, &lbg, lb); ::DeleteObject(lb);
            const std::string ltag = "L" + std::to_string(sp.need_level);
            ::SetTextColor(hdc, RGB(255, 232, 130));
            DrawTextUtf8Len(hdc, cx + 3, cy + 1, ltag.c_str(), static_cast<int>(ltag.size()));
            if (hov) {
                tooltip_title = (sn ? std::string(sn) : ("Skill #" + std::to_string(sp.no))) + (sp.kind == 4 ? " [AURA]" : "");
                tooltip_sub = "Lv." + std::to_string(sp.need_level) + " SP:" + std::to_string(sp.sp) + " | Click=Learn | Drag->F1-F5";
            }
            ++idx;
        }
        ::SetBkMode(hdc, OPAQUE);
        ::SetBkColor(hdc, RGB(18, 16, 30));
        ::SetTextColor(hdc, RGB(195, 175, 245));
        const char* skh = TrUi(hf.lang_th, "Click=Learn | Drag tile -> F1-F5", "คลิก=เรียน | ลากสกิล -> F1-F5");
        DrawTextUtf8Len(hdc, px0 + 10, py0 + ph - 20, skh, static_cast<int>(std::strlen(skh)));
        ::SetBkColor(hdc, RGB(14, 18, 26));
    }

    // Party Panel (toggle P)
    r.btn_party_invite = r.btn_party_accept = r.btn_party_reject = r.btn_party_leave = RECT{0, 0, 0, 0};
    if (hf.show_party) {
        const int pw = 250, ph = 180;
        const int px0 = 280, py0 = 132;
        RECT pr{px0, py0, px0 + pw, py0 + ph};
        HBRUSH pbg = ::CreateSolidBrush(RGB(14, 22, 26));
        HBRUSH pbd = ::CreateSolidBrush(RGB(90, 230, 140));
        ::FillRect(hdc, &pr, pbg); ::FrameRect(hdc, &pr, pbd);
        ::DeleteObject(pbg); ::DeleteObject(pbd);
        ::SetTextColor(hdc, RGB(120, 255, 160));
        const char* phdr = TrUi(hf.lang_th, "Party [P]", "ปาร์ตี้ [P]");
        DrawTextUtf8Len(hdc, px0 + 10, py0 + 8, phdr, static_cast<int>(std::strlen(phdr)));
        int py = py0 + 28;
        if (snap.party_members.empty()) {
            ::SetTextColor(hdc, RGB(170, 190, 185));
            const char* psolo = TrUi(hf.lang_th, "(solo - no party)", "(ไม่มีปาร์ตี้)");
            DrawTextUtf8Len(hdc, px0 + 12, py, psolo, static_cast<int>(std::strlen(psolo)));
            py += 18;
        } else {
            for (const auto& m : snap.party_members) {
                const std::string ln = (m.char_id == snap.party_leader_id ? "* " : "  ") + m.name +
                                       " Lv." + std::to_string(m.level) + (m.dead ? " [DEAD]" : "");
                ::SetTextColor(hdc, m.dead ? RGB(255, 110, 110) : RGB(220, 255, 230));
                DrawTextUtf8Len(hdc, px0 + 10, py, ln.c_str(), static_cast<int>(ln.size()));
                py += 17;
            }
        }
        auto draw_btn = [&](RECT& rc, int bx, int by, int bw, int bh, const char* txt, COLORREF bg) {
            rc = RECT{bx, by, bx + bw, by + bh};
            HBRUSH b = ::CreateSolidBrush(bg);
            HBRUSH bd = ::CreateSolidBrush(RGB(200, 220, 220));
            ::FillRect(hdc, &rc, b); ::FrameRect(hdc, &rc, bd);
            ::DeleteObject(b); ::DeleteObject(bd);
            ::SetBkColor(hdc, bg);
            ::SetTextColor(hdc, RGB(255, 255, 255));
            DrawTextUtf8Len(hdc, bx + 6, by + 3, txt, static_cast<int>(std::strlen(txt)));
            ::SetBkColor(hdc, RGB(14, 18, 26));
        };
        if (snap.party_invite_from != 0u) {
            draw_btn(r.btn_party_accept, px0 + 10, py0 + ph - 52, 85, 21, "Accept", RGB(35, 120, 65));
            draw_btn(r.btn_party_reject, px0 + 105, py0 + ph - 52, 85, 21, "Reject", RGB(130, 45, 45));
        }
        draw_btn(r.btn_party_invite, px0 + 10, py0 + ph - 27, 105, 21, TrUi(hf.lang_th, "Invite Target", "ชวนเป้าหมาย"), RGB(35, 95, 130));
        draw_btn(r.btn_party_leave, px0 + 125, py0 + ph - 27, 90, 21, TrUi(hf.lang_th, "Leave", "ออกจากตี้"), RGB(120, 50, 50));
    }

    // Warehouse & Bank Panel (toggle O)
    r.storage_row_rects.fill(RECT{0, 0, 0, 0});
    r.btn_bank_dep = r.btn_bank_wdr = r.btn_wh_put = RECT{0, 0, 0, 0};
    if (hf.show_bank) {
        const int pw = 300, ph = 186;
        const int px0 = static_cast<int>(r.width) - pw - 348;
        const int py0 = 280;
        RECT pr{px0, py0, px0 + pw, py0 + ph};
        DrawPanelArtBg(hdc, pr, &r.panel_bank_tex, RGB(22, 20, 14), RGB(235, 195, 85));
        const std::string hdr = std::string(TrUi(hf.lang_th, "Bank/Vault [O]  Bank: $", "คลัง/ธนาคาร [O]  เงินฝาก: $")) + std::to_string(snap.bank_money);
        ::SetTextColor(hdc, RGB(255, 224, 110));
        DrawTextUtf8Len(hdc, px0 + 10, py0 + 8, hdr.c_str(), static_cast<int>(hdr.size()));
        int sy = py0 + 30;
        for (size_t i = 0; i < 12u && sy + 16 < py0 + ph - 32; ++i) {
            const auto& sl = snap.storage[i];
            if (sl.id == 0u) continue;
            r.storage_row_rects[i] = RECT{px0 + 8, sy, px0 + pw - 8, sy + 15};
            const std::string ln = std::to_string(i + 1) + ". " + resolve_item_name(sl.id) + " (click take)";
            ::SetTextColor(hdc, RGB(245, 235, 195));
            DrawTextUtf8Len(hdc, px0 + 12, sy, ln.c_str(), static_cast<int>(ln.size()));
            sy += 16;
        }
        auto draw_b = [&](RECT& rc, int bx, int by, int bw, int bh, const char* txt, COLORREF bg) {
            rc = RECT{bx, by, bx + bw, by + bh};
            HBRUSH b = ::CreateSolidBrush(bg);
            HBRUSH bd = ::CreateSolidBrush(RGB(230, 200, 120));
            ::FillRect(hdc, &rc, b); ::FrameRect(hdc, &rc, bd);
            ::DeleteObject(b); ::DeleteObject(bd);
            ::SetBkColor(hdc, bg);
            ::SetTextColor(hdc, RGB(255, 255, 255));
            DrawTextUtf8Len(hdc, bx + 6, by + 3, txt, static_cast<int>(std::strlen(txt)));
            ::SetBkColor(hdc, RGB(14, 18, 26));
        };
        draw_b(r.btn_bank_dep, px0 + 10, py0 + ph - 27, 82, 21, TrUi(hf.lang_th, "Deposit", "ฝากเงิน"), RGB(40, 110, 65));
        draw_b(r.btn_bank_wdr, px0 + 98, py0 + ph - 27, 82, 21, TrUi(hf.lang_th, "Withdraw", "ถอนเงิน"), RGB(125, 85, 35));
        draw_b(r.btn_wh_put, px0 + 186, py0 + ph - 27, 102, 21, TrUi(hf.lang_th, "Put Bag Sel", "ฝากของที่เลือก"), RGB(45, 78, 120));
    }

    // Death & Revive Overlay
    r.btn_revive = RECT{0, 0, 0, 0};
    if (snap.is_dead) {
        const int dw = 340, dh = 128;
        const int dx0 = static_cast<int>(r.width) / 2 - dw / 2;
        const int dy0 = static_cast<int>(r.height) / 2 - dh / 2;
        RECT dr{dx0, dy0, dx0 + dw, dy0 + dh};
        HBRUSH dbg = ::CreateSolidBrush(RGB(36, 12, 16));
        HBRUSH dbd = ::CreateSolidBrush(RGB(255, 85, 85));
        ::FillRect(hdc, &dr, dbg); ::FrameRect(hdc, &dr, dbd);
        ::DeleteObject(dbg); ::DeleteObject(dbd);
        ::SetBkColor(hdc, RGB(36, 12, 16));
        ::SetTextColor(hdc, RGB(255, 110, 110));
        DrawTextUtf8Len(hdc, dx0 + 125, dy0 + 18, "YOU DIED", 8);
        const std::string dl = "EXP penalty: " + std::to_string(snap.death_exp_lost) + " | Revive costs 5% gold";
        ::SetTextColor(hdc, RGB(240, 220, 220));
        DrawTextUtf8Len(hdc, dx0 + 38, dy0 + 46, dl.c_str(), static_cast<int>(dl.size()));
        r.btn_revive = RECT{dx0 + 70, dy0 + 80, dx0 + dw - 70, dy0 + 110};
        HBRUSH rb = ::CreateSolidBrush(RGB(145, 38, 48));
        ::FillRect(hdc, &r.btn_revive, rb); ::FrameRect(hdc, &r.btn_revive, dbd);
        ::DeleteObject(rb);
        ::SetBkColor(hdc, RGB(145, 38, 48));
        ::SetTextColor(hdc, RGB(255, 250, 250));
        DrawTextUtf8Len(hdc, dx0 + 102, dy0 + 87, "Revive in Town [Space]", 22);
        ::SetBkColor(hdc, RGB(14, 18, 26));
    }

    // Modal Input Prompt (custom gold / shop title / price / union name / GM item / GM notice)
    if (hf.modal_kind != 0) {
        static const char* kTitles[10] = {
            "", "Bank Deposit Amount:", "Bank Withdraw Amount:",
            "Trade Gold Amount:", "Personal Shop Title:",
            "Personal Shop Price:", "New Union / Guild Name:",
            "Union Notice Message:", "GM Spawn Item (e.g. 1001 5):",
            "GM Broadcast Server Notice:"
        };
        const char* title = (hf.modal_kind >= 1 && hf.modal_kind <= 9) ? kTitles[hf.modal_kind] : "Enter value:";
        const int iw = 320, ih = 88;
        const int ix0 = static_cast<int>(r.width) / 2 - iw / 2;
        const int iy0 = static_cast<int>(r.height) / 2 - ih / 2;
        RECT ir{ix0, iy0, ix0 + iw, iy0 + ih};
        HBRUSH ibg = ::CreateSolidBrush(RGB(18, 22, 36));
        HBRUSH ibd = ::CreateSolidBrush(RGB(255, 215, 90));
        ::FillRect(hdc, &ir, ibg); ::FrameRect(hdc, &ir, ibd);
        ::DeleteObject(ibg); ::DeleteObject(ibd);
        ::SetBkColor(hdc, RGB(18, 22, 36));
        ::SetTextColor(hdc, RGB(255, 230, 120));
        DrawTextUtf8Len(hdc, ix0 + 14, iy0 + 12, title, static_cast<int>(std::strlen(title)));
        RECT bx{ix0 + 14, iy0 + 36, ix0 + iw - 14, iy0 + 58};
        HBRUSH bb = ::CreateSolidBrush(RGB(10, 12, 20));
        ::FillRect(hdc, &bx, bb); ::FrameRect(hdc, &bx, ibd);
        ::DeleteObject(bb);
        ::SetBkColor(hdc, RGB(10, 12, 20));
        ::SetTextColor(hdc, RGB(255, 255, 255));
        const std::string val = hf.modal_buf + "_";
        DrawTextUtf8Len(hdc, ix0 + 20, iy0 + 40, val.c_str(), static_cast<int>(val.size()));
        ::SetBkColor(hdc, RGB(18, 22, 36));
        ::SetTextColor(hdc, RGB(170, 190, 220));
        DrawTextUtf8Len(hdc, ix0 + 14, iy0 + 64, "Enter = Confirm   |   Esc = Cancel", 34);
        ::SetBkColor(hdc, RGB(14, 18, 26));
    }

    // Esc System Menu (Resume / Fullscreen / BGM + SFX + Volume / Dynamic Shadows / HDR Bloom / Lang / Exit)
    r.btn_esc_resume = r.btn_esc_fullscreen = r.btn_esc_bgm = r.btn_esc_sfx = r.btn_esc_vol_dn = r.btn_esc_vol_up =
        r.btn_esc_shadows = r.btn_esc_bloom = r.btn_esc_lang = r.btn_esc_exit = RECT{0, 0, 0, 0};
    if (hf.show_esc) {
        const int mw = 296, mh = 372;
        const int mx0 = static_cast<int>(r.width) / 2 - mw / 2;
        const int my0 = static_cast<int>(r.height) / 2 - mh / 2;
        RECT mr{mx0, my0, mx0 + mw, my0 + mh};
        HBRUSH mbg = ::CreateSolidBrush(RGB(14, 18, 30));
        HBRUSH mbd = ::CreateSolidBrush(RGB(225, 185, 75));
        ::FillRect(hdc, &mr, mbg); ::FrameRect(hdc, &mr, mbd);
        ::DeleteObject(mbg);
        auto mbtn = [&](RECT& rc, int by, const char* txt, COLORREF bg) {
            rc = RECT{mx0 + 20, by, mx0 + mw - 20, by + 30};
            HBRUSH b = ::CreateSolidBrush(bg);
            ::FillRect(hdc, &rc, b); ::FrameRect(hdc, &rc, mbd);
            ::DeleteObject(b);
            ::SetBkMode(hdc, TRANSPARENT);
            ::SetTextColor(hdc, RGB(255, 244, 210));
            DrawTextUtf8Len(hdc, mx0 + 32, by + 6, txt, static_cast<int>(std::strlen(txt)));
            ::SetBkMode(hdc, OPAQUE);
        };
        mbtn(r.btn_esc_resume, my0 + 16, TrUi(hf.lang_th, "Resume Game [Esc]", "เล่นต่อ [Esc]"), RGB(34, 96, 60));
        mbtn(r.btn_esc_fullscreen, my0 + 54,
             hf.fullscreen ? TrUi(hf.lang_th, "Windowed Mode [Alt+Enter]", "โหมดหน้าต่าง [Alt+Enter]")
                           : TrUi(hf.lang_th, "Borderless Fullscreen [Alt+Enter]", "เต็มจอไร้ขอบ [Alt+Enter]"),
             RGB(36, 56, 86));
        mbtn(r.btn_esc_bgm, my0 + 92,
             hf.audio_on ? TrUi(hf.lang_th, "Music BGM: ON", "เพลงประกอบ BGM: เปิด")
                         : TrUi(hf.lang_th, "Music BGM: OFF", "เพลงประกอบ BGM: ปิด"),
             RGB(38, 48, 72));
        mbtn(r.btn_esc_sfx, my0 + 130,
             hf.sfx_on ? TrUi(hf.lang_th, "Sound Effects (SFX): ON", "เสียงเอฟเฟกต์ SFX: เปิด")
                       : TrUi(hf.lang_th, "Sound Effects (SFX): OFF", "เสียงเอฟเฟกต์ SFX: ปิด"),
             hf.sfx_on ? RGB(34, 62, 74) : RGB(48, 42, 56));
        // BGM Volume row (- / XX% / +)
        {
            const int vy = my0 + 168;
            r.btn_esc_vol_dn = RECT{mx0 + 20, vy, mx0 + 62, vy + 30};
            r.btn_esc_vol_up = RECT{mx0 + mw - 62, vy, mx0 + mw - 20, vy + 30};
            RECT mid{mx0 + 66, vy, mx0 + mw - 66, vy + 30};
            HBRUSH vb = ::CreateSolidBrush(RGB(34, 44, 68));
            HBRUSH mb2 = ::CreateSolidBrush(RGB(20, 26, 42));
            ::FillRect(hdc, &r.btn_esc_vol_dn, vb); ::FrameRect(hdc, &r.btn_esc_vol_dn, mbd);
            ::FillRect(hdc, &r.btn_esc_vol_up, vb); ::FrameRect(hdc, &r.btn_esc_vol_up, mbd);
            ::FillRect(hdc, &mid, mb2); ::FrameRect(hdc, &mid, mbd);
            ::DeleteObject(vb); ::DeleteObject(mb2);
            ::SetBkMode(hdc, TRANSPARENT);
            ::SetTextColor(hdc, RGB(255, 240, 185));
            DrawTextUtf8Len(hdc, r.btn_esc_vol_dn.left + 16, vy + 6, "-", 1);
            DrawTextUtf8Len(hdc, r.btn_esc_vol_up.left + 15, vy + 6, "+", 1);
            const std::string vtxt = std::string(hf.lang_th ? "ระดับเพลง: " : "BGM Vol: ") +
                                     std::to_string(r.bgm_volume / 10) + "%";
            DrawTextUtf8Len(hdc, mid.left + 22, vy + 6, vtxt.c_str(), static_cast<int>(vtxt.size()));
            ::SetBkMode(hdc, OPAQUE);
        }
        mbtn(r.btn_esc_shadows, my0 + 206,
             r.shadows_enabled ? TrUi(hf.lang_th, "Dynamic Shadows (PCF): ON", "เงาตึกเรียลไทม์ (PCF): เปิด")
                               : TrUi(hf.lang_th, "Dynamic Shadows (PCF): OFF", "เงาตึกเรียลไทม์ (PCF): ปิด"),
             r.shadows_enabled ? RGB(34, 72, 62) : RGB(48, 42, 56));
        mbtn(r.btn_esc_bloom, my0 + 244,
             r.bloom_enabled ? TrUi(hf.lang_th, "HDR Bloom & ACES: ON", "แสงเรืองฟุ้ง HDR Bloom: เปิด")
                             : TrUi(hf.lang_th, "HDR Bloom & ACES: OFF", "แสงเรืองฟุ้ง HDR Bloom: ปิด"),
             r.bloom_enabled ? RGB(42, 64, 92) : RGB(48, 42, 56));
        mbtn(r.btn_esc_lang, my0 + 282,
             hf.lang_th ? "ภาษาเมนู: ไทย (สลับ EN)" : "Language: EN (Switch TH)",
             RGB(44, 52, 80));
        mbtn(r.btn_esc_exit, my0 + 320, TrUi(hf.lang_th, "Character Select / Exit", "กลับหน้าเลือกตัวละคร"), RGB(122, 42, 46));
        ::DeleteObject(mbd);
        ::SetBkColor(hdc, RGB(14, 18, 26));
    }

    // In-Game GM Control Studio Panel [F10] (Live Encrypted Server Commands: /heal /money /lv /item /notice /who /reload /warp!)
    r.btn_gm_heal = r.btn_gm_money = r.btn_gm_lv100 = r.btn_gm_lv200 = r.btn_gm_lv300 =
        r.btn_gm_item = r.btn_gm_notice = r.btn_gm_who = r.btn_gm_reload = r.btn_gm_close = RECT{0, 0, 0, 0};
    r.gm_warp_rects.clear();
    if (hf.show_gm) {
        const int gw = 430, gh = 342;
        const int gx0 = static_cast<int>(r.width) / 2 - gw / 2;
        const int gy0 = static_cast<int>(r.height) / 2 - gh / 2 - 14;
        RECT gr{gx0, gy0, gx0 + gw, gy0 + gh};
        HBRUSH gbg = ::CreateSolidBrush(RGB(18, 14, 28));
        HBRUSH gbd = ::CreateSolidBrush(RGB(215, 140, 255));
        ::FillRect(hdc, &gr, gbg); ::FrameRect(hdc, &gr, gbd);
        ::DeleteObject(gbg);
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(240, 195, 255));
        const char* ghdr = TrUi(hf.lang_th, "GM Control Studio [F10] — Live Server Commands",
                                "แผงควบคุม GM [F10] — สั่งเซิร์ฟเวอร์สด");
        DrawTextUtf8Len(hdc, gx0 + 12, gy0 + 8, ghdr, static_cast<int>(std::strlen(ghdr)));
        r.btn_gm_close = RECT{gx0 + gw - 28, gy0 + 6, gx0 + gw - 8, gy0 + 24};
        HBRUSH xbr = ::CreateSolidBrush(RGB(130, 42, 46));
        ::FillRect(hdc, &r.btn_gm_close, xbr); ::DeleteObject(xbr);
        ::SetTextColor(hdc, RGB(255, 255, 255));
        DrawTextUtf8Len(hdc, r.btn_gm_close.left + 6, r.btn_gm_close.top + 1, "X", 1);

        auto gbtn = [&](RECT& rc, int x, int y, int w, int h, const char* txt, COLORREF bg) {
            rc = RECT{x, y, x + w, y + h};
            HBRUSH b = ::CreateSolidBrush(bg);
            ::FillRect(hdc, &rc, b); ::FrameRect(hdc, &rc, gbd);
            ::DeleteObject(b);
            ::SetTextColor(hdc, RGB(255, 248, 255));
            DrawTextUtf8Len(hdc, x + 7, y + 4, txt, static_cast<int>(std::strlen(txt)));
        };
        gbtn(r.btn_gm_heal,   gx0 + 12,  gy0 + 36, 130, 26, TrUi(hf.lang_th, "Full Heal (/heal)", "ฮีลเต็ม (/heal)"), RGB(32, 108, 66));
        gbtn(r.btn_gm_money,  gx0 + 150, gy0 + 36, 130, 26, TrUi(hf.lang_th, "+1M Gold", "เสกเงิน 1M"), RGB(130, 96, 30));
        gbtn(r.btn_gm_item,   gx0 + 288, gy0 + 36, 130, 26, TrUi(hf.lang_th, "Spawn Item...", "เสกไอเทม..."), RGB(84, 52, 130));

        gbtn(r.btn_gm_lv100,  gx0 + 12,  gy0 + 68, 96,  26, "Lv.100", RGB(44, 64, 112));
        gbtn(r.btn_gm_lv200,  gx0 + 116, gy0 + 68, 96,  26, "Lv.200", RGB(54, 60, 122));
        gbtn(r.btn_gm_lv300,  gx0 + 220, gy0 + 68, 96,  26, "Lv.300", RGB(92, 46, 128));
        gbtn(r.btn_gm_who,    gx0 + 324, gy0 + 68, 94,  26, TrUi(hf.lang_th, "Who (/who)", "คนออนไลน์"), RGB(34, 78, 96));

        gbtn(r.btn_gm_notice, gx0 + 12,  gy0 + 100, 200, 26, TrUi(hf.lang_th, "Broadcast Notice (/notice)...", "ประกาศทั้งเซิร์ฟ (/notice)..."), RGB(112, 52, 74));
        gbtn(r.btn_gm_reload, gx0 + 220, gy0 + 100, 198, 26, TrUi(hf.lang_th, "Hot-Reload Server (/reload)", "รีโหลดตารางเซิร์ฟ (/reload)"), RGB(42, 86, 86));

        ::SetTextColor(hdc, RGB(150, 225, 255));
        const char* wlbl = TrUi(hf.lang_th, "Instant Map Warp (/warp <id>) — Click Any Map:",
                                "วาร์ปข้ามแมพทันที (/warp) — คลิกเลือกแมพ:");
        DrawTextUtf8Len(hdc, gx0 + 14, gy0 + 136, wlbl, static_cast<int>(std::strlen(wlbl)));
        static const uint8_t kGmMaps[12] = {1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 30};
        for (int i = 0; i < 12; ++i) {
            const int col = i % 3, row = i / 3;
            const int bx = gx0 + 12 + col * 138;
            const int by = gy0 + 158 + row * 38;
            RECT wr{bx, by, bx + 132, by + 32};
            r.gm_warp_rects.emplace_back(wr, kGmMaps[i]);
            const bool cur = (snap.self_map == kGmMaps[i]);
            HBRUSH wb = ::CreateSolidBrush(cur ? RGB(54, 42, 92) : RGB(24, 30, 48));
            ::FillRect(hdc, &wr, wb); ::FrameRect(hdc, &wr, gbd);
            ::DeleteObject(wb);
            ::SetTextColor(hdc, cur ? RGB(255, 232, 110) : RGB(215, 232, 255));
            std::string ml = std::to_string(kGmMaps[i]) + ". " + MapIdToDisplayName(kGmMaps[i], hf.lang_th);
            if (ml.size() > 17u) ml = ml.substr(0, 15u) + "..";
            DrawTextUtf8Len(hdc, bx + 6, by + 7, ml.c_str(), static_cast<int>(ml.size()));
        }
        ::SetTextColor(hdc, RGB(190, 175, 215));
        const char* ghint = TrUi(hf.lang_th, "Tip: Start peer_hub with --gm <CharName> to authorize GM!",
                                 "หมายเหตุ: บัญชีต้องอยู่ในรายชื่อ GM ของเซิร์ฟเวอร์ (--gm)");
        DrawTextUtf8Len(hdc, gx0 + 14, gy0 + gh - 22, ghint, static_cast<int>(std::strlen(ghint)));
        ::DeleteObject(gbd);
        ::SetBkMode(hdc, OPAQUE);
        ::SetBkColor(hdc, RGB(14, 18, 26));
    }

    // Floating Personal Shop Stall Banners (above players with active stalls)
    for (const auto& b : snap.pshop_banners) {
        for (const auto& e : snap.entities) {
            if (e.id != b.seller_id) continue;
            int sx = 0, sy = 0;
            if (!ProjectWorldToScreen(r, e.x - r.map_half_w, 6.2f, e.z - r.map_half_h, sx, sy)) break;
            const std::string lbl = "[SHOP] " + b.title;
            ::SetBkColor(hdc, RGB(24, 52, 84));
            ::SetTextColor(hdc, RGB(255, 240, 140));
            DrawTextUtf8Len(hdc, sx - 40, sy, lbl.c_str(), static_cast<int>(lbl.size()));
            break;
        }
    }
    ::SetBkColor(hdc, RGB(14, 18, 26));

    // Trade Panel (1-1 Exchange)
    r.btn_trade_start = r.btn_trade_add = r.btn_trade_money = r.btn_trade_ready = r.btn_trade_cancel = RECT{0, 0, 0, 0};
    if (hf.show_trade || snap.trade_peer_id != 0u) {
        const int pw = 290, ph = 178;
        const int px0 = 280, py0 = 320;
        RECT pr{px0, py0, px0 + pw, py0 + ph};
        HBRUSH pbg = ::CreateSolidBrush(RGB(18, 22, 30));
        HBRUSH pbd = ::CreateSolidBrush(RGB(245, 195, 85));
        ::FillRect(hdc, &pr, pbg); ::FrameRect(hdc, &pr, pbd);
        ::DeleteObject(pbg); ::DeleteObject(pbd);
        const std::string hdr = snap.trade_peer_id
                                    ? (std::string(TrUi(hf.lang_th, "Trade with #", "แลกเปลี่ยนกับ #")) + std::to_string(snap.trade_peer_id))
                                    : TrUi(hf.lang_th, "Trade (1-1 Exchange)", "แลกเปลี่ยน (1-1)");
        ::SetTextColor(hdc, RGB(255, 225, 110));
        DrawTextUtf8Len(hdc, px0 + 10, py0 + 8, hdr.c_str(), static_cast<int>(hdr.size()));
        const std::string st = std::string("You: ") + (snap.trade_my_ready ? "READY" : "wait") +
                               " | Peer: " + (snap.trade_peer_ready ? "READY" : "wait") +
                               "  $" + std::to_string(snap.trade_peer_money);
        ::SetTextColor(hdc, RGB(220, 235, 250));
        DrawTextUtf8Len(hdc, px0 + 10, py0 + 28, st.c_str(), static_cast<int>(st.size()));
        int ty = py0 + 48;
        for (size_t i = 0; i < snap.trade_peer_items.size() && ty + 16 < py0 + ph - 58; ++i) {
            const auto& ti = snap.trade_peer_items[i];
            const std::string ln = "Peer: " + resolve_item_name(ti.id) + " x" + std::to_string(ti.count);
            ::SetTextColor(hdc, RGB(150, 240, 255));
            DrawTextUtf8Len(hdc, px0 + 12, ty, ln.c_str(), static_cast<int>(ln.size()));
            ty += 16;
        }
        auto tbtn = [&](RECT& rc, int bx, int by, int bw, const char* txt, COLORREF bg) {
            rc = RECT{bx, by, bx + bw, by + 21};
            HBRUSH b = ::CreateSolidBrush(bg); HBRUSH bd = ::CreateSolidBrush(RGB(220, 220, 235));
            ::FillRect(hdc, &rc, b); ::FrameRect(hdc, &rc, bd);
            ::DeleteObject(b); ::DeleteObject(bd);
            ::SetBkColor(hdc, bg); ::SetTextColor(hdc, RGB(255, 255, 255));
            DrawTextUtf8Len(hdc, bx + 6, by + 3, txt, static_cast<int>(std::strlen(txt)));
            ::SetBkColor(hdc, RGB(14, 18, 26));
        };
        tbtn(r.btn_trade_start, px0 + 10, py0 + ph - 54, 128, TrUi(hf.lang_th, "Request Trade", "ขอแลกเปลี่ยน"), RGB(45, 92, 130));
        tbtn(r.btn_trade_add, px0 + 148, py0 + ph - 54, 130, TrUi(hf.lang_th, "Offer Bag Sel", "ใส่ของที่เลือก"), RGB(60, 105, 75));
        tbtn(r.btn_trade_money, px0 + 10, py0 + ph - 28, 86, TrUi(hf.lang_th, "Set Gold", "ใส่เงิน"), RGB(125, 90, 35));
        tbtn(r.btn_trade_ready, px0 + 104, py0 + ph - 28, 86, snap.trade_my_ready ? TrUi(hf.lang_th, "Unready", "ยังไม่พร้อม") : TrUi(hf.lang_th, "Ready", "พร้อม"), RGB(40, 120, 70));
        tbtn(r.btn_trade_cancel, px0 + 198, py0 + ph - 28, 80, TrUi(hf.lang_th, "Cancel", "ยกเลิก"), RGB(130, 45, 45));
    }

    // Personal Shop Panel (open/close own stall & inspect/buy peer stalls)
    r.pshop_row_rects.clear();
    r.btn_pshop_open = r.btn_pshop_close = r.btn_pshop_view = RECT{0, 0, 0, 0};
    if (hf.show_pshop || snap.pshop_view_seller != 0u) {
        const int pw = 300, ph = 156;
        const int px0 = 310, py0 = 506;
        RECT pr{px0, py0, px0 + pw, py0 + ph};
        HBRUSH pbg = ::CreateSolidBrush(RGB(16, 24, 34));
        HBRUSH pbd = ::CreateSolidBrush(RGB(110, 215, 255));
        ::FillRect(hdc, &pr, pbg); ::FrameRect(hdc, &pr, pbd);
        ::DeleteObject(pbg); ::DeleteObject(pbd);
        const std::string hdr = snap.pshop_view_seller
                                    ? (std::string(TrUi(hf.lang_th, "Stall #", "ร้าน #")) + std::to_string(snap.pshop_view_seller))
                                    : (snap.pshop_self_open ? TrUi(hf.lang_th, "My Stall [OPEN]", "ร้านของฉัน [เปิด]")
                                                            : TrUi(hf.lang_th, "Personal Shop", "ร้านค้าส่วนตัว"));
        ::SetTextColor(hdc, RGB(140, 230, 255));
        DrawTextUtf8Len(hdc, px0 + 10, py0 + 8, hdr.c_str(), static_cast<int>(hdr.size()));
        int sy = py0 + 30;
        for (size_t i = 0; i < snap.pshop_view_items.size() && sy + 16 < py0 + ph - 34; ++i) {
            const auto& pi = snap.pshop_view_items[i];
            RECT rr{px0 + 8, sy, px0 + pw - 8, sy + 15};
            r.pshop_row_rects.push_back(rr);
            const std::string ln = std::to_string(i + 1) + ". " + resolve_item_name(pi.id) + " $" + std::to_string(pi.price) +
                                   (pi.sold ? " [SOLD]" : " [Buy]");
            ::SetTextColor(hdc, pi.sold ? RGB(130, 140, 155) : RGB(245, 240, 195));
            DrawTextUtf8Len(hdc, px0 + 12, sy, ln.c_str(), static_cast<int>(ln.size()));
            sy += 16;
        }
        auto pbtn = [&](RECT& rc, int bx, int by, int bw, const char* txt, COLORREF bg) {
            rc = RECT{bx, by, bx + bw, by + 21};
            HBRUSH b = ::CreateSolidBrush(bg); HBRUSH bd = ::CreateSolidBrush(RGB(170, 225, 250));
            ::FillRect(hdc, &rc, b); ::FrameRect(hdc, &rc, bd);
            ::DeleteObject(b); ::DeleteObject(bd);
            ::SetBkColor(hdc, bg); ::SetTextColor(hdc, RGB(255, 255, 255));
            DrawTextUtf8Len(hdc, bx + 6, by + 3, txt, static_cast<int>(std::strlen(txt)));
            ::SetBkColor(hdc, RGB(14, 18, 26));
        };
        pbtn(r.btn_pshop_open, px0 + 10, py0 + ph - 28, 92, TrUi(hf.lang_th, "Open Stall", "เปิดร้าน"), RGB(40, 110, 85));
        pbtn(r.btn_pshop_close, px0 + 108, py0 + ph - 28, 86, TrUi(hf.lang_th, "Close", "ปิดร้าน"), RGB(130, 50, 50));
        pbtn(r.btn_pshop_view, px0 + 200, py0 + ph - 28, 90, TrUi(hf.lang_th, "View Near", "ดูร้านใกล้ๆ"), RGB(45, 85, 130));
    }

    // Item Upgrade NPC Panel (target bag slot + gem bag slot -> 0x29B2)
    r.btn_upgrade_go = RECT{0, 0, 0, 0};
    if (hf.show_upgrade) {
        const int pw = 300, ph = 132;
        const int px0 = static_cast<int>(r.width) - pw - 348;
        const int py0 = 132;
        RECT pr{px0, py0, px0 + pw, py0 + ph};
        HBRUSH pbg = ::CreateSolidBrush(RGB(28, 18, 14));
        HBRUSH pbd = ::CreateSolidBrush(RGB(255, 165, 70));
        ::FillRect(hdc, &pr, pbg); ::FrameRect(hdc, &pr, pbd);
        ::DeleteObject(pbg); ::DeleteObject(pbd);
        ::SetTextColor(hdc, RGB(255, 200, 110));
        const char* up_hdr = TrUi(hf.lang_th, "Item Upgrade NPC", "ตีบวกไอเทม (NPC)");
        DrawTextUtf8Len(hdc, px0 + 10, py0 + 8, up_hdr, static_cast<int>(std::strlen(up_hdr)));
        const auto& sl = snap.bag[static_cast<size_t>(std::clamp(snap.bag_selected, 0, 17))];
        const std::string t1 = std::string(TrUi(hf.lang_th, "Target: ", "เป้าหมาย: ")) +
                               (sl.id ? resolve_item_name(sl.id) : std::string(TrUi(hf.lang_th, "(select in Bag)", "(เลือกในกระเป๋า)")));
        ::SetTextColor(hdc, RGB(240, 230, 210));
        DrawTextUtf8Len(hdc, px0 + 10, py0 + 34, t1.c_str(), static_cast<int>(t1.size()));
        const char* st_txt = TrUi(hf.lang_th, "Stone : auto-detect in Bag", "หินตีบวก: ตรวจจับอัตโนมัติในเป๋า");
        DrawTextUtf8Len(hdc, px0 + 10, py0 + 54, st_txt, static_cast<int>(std::strlen(st_txt)));
        r.btn_upgrade_go = RECT{px0 + 60, py0 + 88, px0 + pw - 60, py0 + 114};
        HBRUSH ub = ::CreateSolidBrush(RGB(170, 95, 30));
        ::FillRect(hdc, &r.btn_upgrade_go, ub); ::FrameRect(hdc, &r.btn_upgrade_go, pbd);
        ::DeleteObject(ub);
        ::SetBkColor(hdc, RGB(170, 95, 30)); ::SetTextColor(hdc, RGB(255, 250, 235));
        const char* go_txt = TrUi(hf.lang_th, "Upgrade Now!", "เริ่มตีบวกเลย!");
        DrawTextUtf8Len(hdc, px0 + 100, py0 + 93, go_txt, static_cast<int>(std::strlen(go_txt)));
        ::SetBkColor(hdc, RGB(14, 18, 26));
    }

    // Union / Guild Panel
    r.btn_union_create = r.btn_union_leave = r.btn_union_notice = r.btn_union_refresh = RECT{0, 0, 0, 0};
    if (hf.show_union) {
        const int pw = 300, ph = 180;
        const int px0 = static_cast<int>(r.width) - pw - 348;
        const int py0 = 478;
        RECT pr{px0, py0, px0 + pw, py0 + ph};
        HBRUSH pbg = ::CreateSolidBrush(RGB(16, 20, 34));
        HBRUSH pbd = ::CreateSolidBrush(RGB(130, 175, 255));
        ::FillRect(hdc, &pr, pbg); ::FrameRect(hdc, &pr, pbd);
        ::DeleteObject(pbg); ::DeleteObject(pbd);
        const std::string hdr = snap.union_name.empty()
                                    ? std::string(TrUi(hf.lang_th, "Union / Guild (none)", "กิลด์ / ยูเนียน (ยังไม่มี)"))
                                    : (std::string(TrUi(hf.lang_th, "Union: ", "กิลด์: ")) + snap.union_name);
        ::SetTextColor(hdc, RGB(160, 205, 255));
        DrawTextUtf8Len(hdc, px0 + 10, py0 + 8, hdr.c_str(), static_cast<int>(hdr.size()));
        int uy = py0 + 28;
        if (!snap.union_leader.empty()) {
            const std::string ld = "Leader: " + snap.union_leader + (snap.union_vice.empty() ? "" : (" | Vice: " + snap.union_vice));
            ::SetTextColor(hdc, RGB(220, 232, 255));
            DrawTextUtf8Len(hdc, px0 + 10, uy, ld.c_str(), static_cast<int>(ld.size()));
            uy += 18;
        }
        for (size_t i = 0; i < snap.union_members.size() && uy + 15 < py0 + ph - 32; ++i) {
            const auto& um = snap.union_members[i];
            const std::string ln = (um.online ? "* " : "- ") + um.name + " Lv." + std::to_string(um.level);
            ::SetTextColor(hdc, um.online ? RGB(130, 255, 165) : RGB(155, 165, 180));
            DrawTextUtf8Len(hdc, px0 + 12, uy, ln.c_str(), static_cast<int>(ln.size()));
            uy += 15;
        }
        auto ubtn = [&](RECT& rc, int bx, int by, int bw, const char* txt, COLORREF bg) {
            rc = RECT{bx, by, bx + bw, by + 21};
            HBRUSH b = ::CreateSolidBrush(bg); HBRUSH bd = ::CreateSolidBrush(RGB(170, 205, 255));
            ::FillRect(hdc, &rc, b); ::FrameRect(hdc, &rc, bd);
            ::DeleteObject(b); ::DeleteObject(bd);
            ::SetBkColor(hdc, bg); ::SetTextColor(hdc, RGB(255, 255, 255));
            DrawTextUtf8Len(hdc, bx + 6, by + 3, txt, static_cast<int>(std::strlen(txt)));
            ::SetBkColor(hdc, RGB(14, 18, 26));
        };
        ubtn(r.btn_union_create, px0 + 10, py0 + ph - 28, 64, TrUi(hf.lang_th, "Create", "สร้าง"), RGB(45, 95, 145));
        ubtn(r.btn_union_leave, px0 + 79, py0 + ph - 28, 62, TrUi(hf.lang_th, "Leave", "ออก"), RGB(130, 48, 48));
        ubtn(r.btn_union_notice, px0 + 146, py0 + ph - 28, 66, TrUi(hf.lang_th, "Notice", "ประกาศ"), RGB(95, 75, 140));
        ubtn(r.btn_union_refresh, px0 + 217, py0 + ph - 28, 72, TrUi(hf.lang_th, "Refresh", "รีเฟรช"), RGB(50, 80, 120));
    }

    // Bottom-Right PC-Style Clickable Menu Toolbar (2 neat rows! TH/EN aware)
    const char* kMenu2En[4] = {"Trade", "PShop", "Upgr", "Union"};
    const char* kMenu2Th[4] = {"แลกของ", "ตั้งร้าน", "ตีบวก", "กิลด์"};
    int mx2 = static_cast<int>(r.width) - 4 * 58 - 10;
    const int my2 = static_cast<int>(r.height) - 62;
    for (size_t i = 0; i < 4u; ++i) {
        const char* lbl = hf.lang_th ? kMenu2Th[i] : kMenu2En[i];
        r.menu2_rects[i] = RECT{mx2, my2, mx2 + 54, my2 + 22};
        HBRUSH mb = ::CreateSolidBrush(RGB(28, 26, 48));
        HBRUSH bd = ::CreateSolidBrush(RGB(155, 140, 215));
        ::FillRect(hdc, &r.menu2_rects[i], mb); ::FrameRect(hdc, &r.menu2_rects[i], bd);
        ::DeleteObject(mb); ::DeleteObject(bd);
        ::SetBkColor(hdc, RGB(28, 26, 48));
        ::SetTextColor(hdc, RGB(240, 232, 255));
        DrawTextUtf8Len(hdc, mx2 + 5, my2 + 3, lbl, static_cast<int>(std::strlen(lbl)));
        mx2 += 58;
    }
    const char* kMenuEn[8] = {"[I]Bag", "[C]Stat", "[K]Skill", "[P]Party", "[O]Bank", "[N]Shop", "[T]Rail", "[M]BGM"};
    const char* kMenuTh[8] = {"[I]เป๋า", "[C]ค่าพลัง", "[K]สกิล", "[P]ตี้", "[O]คลัง", "[N]ร้าน", "[T]รถไฟ", "[M]เสียง"};
    int mx = static_cast<int>(r.width) - 8 * 58 - 10;
    const int my = static_cast<int>(r.height) - 34;
    for (size_t i = 0; i < 8u; ++i) {
        const char* lbl = hf.lang_th ? kMenuTh[i] : kMenuEn[i];
        r.menu_rects[i] = RECT{mx, my, mx + 54, my + 24};
        HBRUSH mb = ::CreateSolidBrush(RGB(22, 28, 42));
        HBRUSH bd = ::CreateSolidBrush(RGB(120, 150, 200));
        ::FillRect(hdc, &r.menu_rects[i], mb); ::FrameRect(hdc, &r.menu_rects[i], bd);
        ::DeleteObject(mb); ::DeleteObject(bd);
        ::SetBkColor(hdc, RGB(22, 28, 42));
        ::SetTextColor(hdc, RGB(230, 238, 255));
        DrawTextUtf8Len(hdc, mx + 4, my + 4, lbl, static_cast<int>(std::strlen(lbl)));
        mx += 58;
    }
    ::SetBkColor(hdc, RGB(14, 18, 26));

    // Ground selection ring & walk ring are now depth-tested 3D D3D11 meshes in RenderFrame.
    // Keep only crisp screen-space golden X strike flash on hit events.
    if (snap.target_id != 0u && hf.hit_flash_t > 0.0f) {
        for (const auto& e : snap.entities) {
            if (e.id != snap.target_id) continue;
            int sx = 0, sy = 0;
            if (ProjectWorldToScreen(r, e.x - r.map_half_w, 2.4f, e.z - r.map_half_h, sx, sy)) {
                HPEN hp = ::CreatePen(PS_SOLID, 3, RGB(255, 235, 95));
                HGDIOBJ op = ::SelectObject(hdc, hp);
                ::MoveToEx(hdc, sx - 16, sy - 16, nullptr); ::LineTo(hdc, sx + 16, sy + 16);
                ::MoveToEx(hdc, sx + 16, sy - 16, nullptr); ::LineTo(hdc, sx - 16, sy + 16);
                ::SelectObject(hdc, op); ::DeleteObject(hp);
            }
            break;
        }
    }

    // Floating hover tooltip & live drag-and-drop ghost icon (real MMORPG PC feel!)
    if (hf.drag_kind != 0 && hf.hover_mx >= 0 && hf.hover_my >= 0) {
        if (hf.drag_kind == 1 && hf.drag_index >= 0 && hf.drag_index < 18 && snap.bag[hf.drag_index].id != 0u) {
            int dc = 0; const auto& dsh = get_item_icon(snap.bag[hf.drag_index].id, dc);
            BlitIconCell(hdc, dsh, dc, hf.hover_mx - 18, hf.hover_my - 18, 36);
        } else if (hf.drag_kind == 2 && hf.drag_index >= 0 && hf.drag_index < 9 && snap.equip[hf.drag_index].id != 0u) {
            int dc = 0; const auto& dsh = get_item_icon(snap.equip[hf.drag_index].id, dc);
            BlitIconCell(hdc, dsh, dc, hf.hover_mx - 18, hf.hover_my - 18, 36);
        } else if (hf.drag_kind == 3 && hf.drag_index > 0) {
            BlitIconCell(hdc, r.skill_icon_atlas, (hf.drag_index - 1) % 8, hf.hover_mx - 18, hf.hover_my - 18, 36);
        }
    } else if (!tooltip_title.empty() && hf.hover_mx >= 0 && hf.hover_my >= 0) {
        const int tw = std::max(180, static_cast<int>(std::max(tooltip_title.size(), tooltip_sub.size())) * 8 + 20);
        const int th = 44;
        const int tx = std::clamp(hf.hover_mx + 14, 8, static_cast<int>(r.width) - tw - 8);
        const int ty = std::clamp(hf.hover_my - th - 6, 8, static_cast<int>(r.height) - th - 8);
        RECT tr{tx, ty, tx + tw, ty + th};
        HBRUSH tb = ::CreateSolidBrush(RGB(12, 16, 26));
        HBRUSH tbd = ::CreateSolidBrush(RGB(235, 195, 85));
        ::FillRect(hdc, &tr, tb); ::FrameRect(hdc, &tr, tbd);
        ::DeleteObject(tb); ::DeleteObject(tbd);
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(255, 228, 115));
        DrawTextUtf8Len(hdc, tx + 8, ty + 5, tooltip_title.c_str(), static_cast<int>(tooltip_title.size()));
        ::SetTextColor(hdc, RGB(195, 220, 248));
        DrawTextUtf8Len(hdc, tx + 8, ty + 23, tooltip_sub.c_str(), static_cast<int>(tooltip_sub.size()));
        ::SetBkMode(hdc, OPAQUE);
    }

    // Floating 3D Overhead Chat Bubbles above hero & players!
    for (const auto& [speaker, btext] : hf.chat_bubbles) {
        if (btext.empty()) continue;
        float bx = 0.0f, bz = 0.0f;
        bool found = false;
        if (speaker == "__self__" || speaker == snap.self_name) {
            bx = snap.self_x; bz = snap.self_z; found = true;
        } else {
            for (const auto& e : snap.entities) {
                if (e.kind == LiveEntityKind::Player && e.name == speaker) {
                    bx = e.x; bz = e.z; found = true; break;
                }
            }
        }
        if (!found) continue;
        int sx = 0, sy = 0;
        if (!ProjectWorldToScreen(r, bx - r.map_half_w, 6.4f, bz - r.map_half_h, sx, sy)) continue;
        std::string clipped = btext;
        if (clipped.size() > 64u) clipped = clipped.substr(0, 61u) + "...";
        const int bw = std::clamp(static_cast<int>(clipped.size()) * 7 + 18, 68, 280);
        const int bh = 24;
        RECT br{sx - bw / 2, sy - bh - 6, sx + bw / 2, sy - 6};
        HBRUSH bbg = ::CreateSolidBrush(RGB(18, 24, 38));
        HBRUSH bbd = ::CreateSolidBrush(RGB(240, 210, 110));
        ::FillRect(hdc, &br, bbg); ::FrameRect(hdc, &br, bbd);
        ::DeleteObject(bbg); ::DeleteObject(bbd);
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(255, 250, 225));
        DrawTextUtf8Len(hdc, br.left + 8, br.top + 4, clipped.c_str(), static_cast<int>(clipped.size()));
        ::SetBkMode(hdc, OPAQUE);
    }

    // Bottom-left live chat box with clickable channel tabs & Thai Unicode IME input!
    {
        const char* kTabsEn[4] = {"All", "Party", "Guild", "Sys"};
        const char* kTabsTh[4] = {"ทั้งหมด", "ปาร์ตี้", "กิลด์", "ระบบ"};
        const int tab_y = static_cast<int>(r.height) - 166;
        int tx = 12;
        for (int t = 0; t < 4; ++t) {
            const char* lbl = hf.lang_th ? kTabsTh[t] : kTabsEn[t];
            r.chat_tab_rects[static_cast<size_t>(t)] = RECT{tx, tab_y, tx + 64, tab_y + 20};
            const bool active = (hf.chat_tab == t);
            HBRUSH tb = ::CreateSolidBrush(active ? RGB(38, 62, 98) : RGB(18, 22, 32));
            HBRUSH tbd = ::CreateSolidBrush(active ? RGB(240, 200, 88) : RGB(86, 100, 128));
            ::FillRect(hdc, &r.chat_tab_rects[static_cast<size_t>(t)], tb);
            ::FrameRect(hdc, &r.chat_tab_rects[static_cast<size_t>(t)], tbd);
            ::DeleteObject(tb); ::DeleteObject(tbd);
            ::SetBkMode(hdc, TRANSPARENT);
            ::SetTextColor(hdc, active ? RGB(255, 235, 130) : RGB(180, 195, 220));
            DrawTextUtf8Len(hdc, tx + 8, tab_y + 2, lbl, static_cast<int>(std::strlen(lbl)));
            ::SetBkMode(hdc, OPAQUE);
            tx += 68;
        }
    }
    int cy = static_cast<int>(r.height) - 26;
    const std::string footer = hf.typing ? ("> " + chat_input + "_")
                                         : (std::string(TrUi(hf.lang_th, "[Enter] Chat | [Space] Loot | [M] Map | [Alt+Enter] Full",
                                                             "[Enter] แชทไทย | [Space] เก็บของ | [M] แผนที่ | [Alt+Enter] เต็มจอ")) +
                                            (snap.last_combat.empty() ? std::string("") : (" | " + snap.last_combat)));
    ::SetTextColor(hdc, hf.typing ? RGB(255, 240, 120) : RGB(210, 220, 235));
    DrawTextUtf8(hdc, 12, cy, footer);
    cy -= 19;
    int shown_lines = 0;
    for (auto it = snap.recent_chat.rbegin(); it != snap.recent_chat.rend() && shown_lines < 6; ++it) {
        const bool is_p = (it->rfind("[P]", 0) == 0 || it->rfind("[party]", 0) == 0);
        const bool is_g = (it->rfind("[G]", 0) == 0 || it->rfind("[union]", 0) == 0);
        const bool is_s = (it->rfind("[map]", 0) == 0 || it->rfind("[sys]", 0) == 0 || it->rfind("[BOSS]", 0) == 0);
        if (hf.chat_tab == 1 && !is_p) continue;
        if (hf.chat_tab == 2 && !is_g) continue;
        if (hf.chat_tab == 3 && !is_s) continue;
        COLORREF cc = RGB(240, 245, 255);
        if (is_p) cc = RGB(120, 255, 145);
        else if (it->rfind("[W", 0) == 0) cc = RGB(255, 145, 255);
        else if (is_g) cc = RGB(110, 235, 255);
        else if (is_s) cc = RGB(255, 220, 110);
        ::SetTextColor(hdc, cc);
        DrawTextUtf8(hdc, 12, cy, *it);
        cy -= 18;
        ++shown_lines;
    }

    ::SelectObject(hdc, old_font);
    ::DeleteObject(font);
}

void RenderHudToBgra(const RendererCtx& r, const LiveSnapshot& snap, const std::string& chat_input,
                     const HudFlags& hf, std::vector<uint8_t>& out_bgra, bool chroma_transparent) {
    out_bgra.resize(static_cast<size_t>(r.width) * r.height * 4u);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(r.width);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(r.height);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC memdc = ::CreateCompatibleDC(nullptr);
    HBITMAP bmp = ::CreateDIBSection(memdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
        if (bmp) ::DeleteObject(bmp);
        ::DeleteDC(memdc);
        return;
    }
    if (chroma_transparent) {
        // Key color (B=1, G=0, R=1) becomes alpha=0; all drawn HUD pixels become alpha=238.
        uint32_t* px = static_cast<uint32_t*>(bits);
        std::fill_n(px, static_cast<size_t>(r.width) * r.height, 0x00010001u);
    } else {
        std::memcpy(bits, out_bgra.data(), out_bgra.size());
    }
    HGDIOBJ old = ::SelectObject(memdc, bmp);
    DrawHudToDC(memdc, r, snap, chat_input, hf);
    ::GdiFlush();
    if (chroma_transparent) {
        const uint32_t* src = static_cast<const uint32_t*>(bits);
        uint32_t* dst = reinterpret_cast<uint32_t*>(out_bgra.data());
        const size_t total = static_cast<size_t>(r.width) * r.height;
        for (size_t i = 0; i < total; ++i) {
            const uint32_t v = src[i] & 0x00FFFFFFu;
            dst[i] = (v == 0x00010001u) ? 0x00000000u : (0xEE000000u | v);
        }
    } else {
        std::memcpy(out_bgra.data(), bits, out_bgra.size());
    }
    ::SelectObject(memdc, old);
    ::DeleteObject(bmp);
    ::DeleteDC(memdc);
}

void CompositeHudD3D11(RendererCtx& r, const LiveSnapshot& snap, const std::string& chat_input, const HudFlags& hf) {
    if (!snap.connected || !r.hud_vs || !r.hud_ps || !r.hud_blend || !r.hud_dss) return;
    if (!r.hud_tex) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = r.width;
        td.Height = r.height;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DYNAMIC;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(r.dev->CreateTexture2D(&td, nullptr, &r.hud_tex)) ||
            FAILED(r.dev->CreateShaderResourceView(r.hud_tex.Get(), nullptr, &r.hud_srv))) {
            return;
        }
    }
    RenderHudToBgra(r, snap, chat_input, hf, r.hud_bgra, true);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(r.ctx->Map(r.hud_tex.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        for (uint32_t y = 0; y < r.height; ++y) {
            std::memcpy(static_cast<uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
                        r.hud_bgra.data() + static_cast<size_t>(y) * r.width * 4u,
                        static_cast<size_t>(r.width) * 4u);
        }
        r.ctx->Unmap(r.hud_tex.Get(), 0);
    }
    const float blend_factor[4] = {0, 0, 0, 0};
    r.ctx->OMSetBlendState(r.hud_blend.Get(), blend_factor, 0xFFFFFFFFu);
    r.ctx->OMSetDepthStencilState(r.hud_dss.Get(), 0);
    r.ctx->IASetInputLayout(nullptr);
    r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    r.ctx->VSSetShader(r.hud_vs.Get(), nullptr, 0);
    r.ctx->PSSetShader(r.hud_ps.Get(), nullptr, 0);
    ID3D11ShaderResourceView* srvs[1] = {r.hud_srv.Get()};
    r.ctx->PSSetShaderResources(0, 1, srvs);
    r.ctx->PSSetSamplers(0, 1, r.samp.GetAddressOf());
    r.ctx->Draw(3, 0);
    r.ctx->OMSetBlendState(nullptr, blend_factor, 0xFFFFFFFFu);
    r.ctx->OMSetDepthStencilState(nullptr, 0);
}

struct WindowData {
    RendererCtx* r = nullptr;
    LiveWorldClient* live = nullptr;
    bool resized = false;
    uint32_t new_w = 1280;
    uint32_t new_h = 720;
    bool dragging = false;
    bool typing_chat = false;
    bool show_bag = false;
    bool show_stats = false;
    bool show_skills = false;
    bool show_party = false;
    bool show_bank = false;
    bool show_trade = false;
    bool show_pshop = false;
    bool show_upgrade = false;
    bool show_union = false;
    bool show_esc = false;
    bool show_worldmap = false;
    bool show_debug = false;
    bool follow_cam = true;
    float cam_dist = 20.0f;
    float cam_dist_target = 20.0f;
    float skill_vfx_t = 0.0f;
    int skill_vfx_kind = 0;
    float upgrade_vfx_t = 0.0f;
    bool nav_active = false;
    float nav_x = 0.0f;
    float nav_z = 0.0f;
    std::string nav_label;
    float nav_walk_cd = 0.0f;
    uint32_t last_self_hp = 0;
    float hit_flash_t = 0.0f;
    float shake_t = 0.0f;
    float hitstop_t = 0.0f;
    float smooth_yaw = 3.14159265f;
    bool smooth_yaw_init = false;
    float hero_stride_phase = 0.0f;
    float last_hero_x = 0.0f;
    float last_hero_z = 0.0f;
    bool hero_pos_init = false;
    int last_step_half = -1;
    int hero_anim_state = -1; // 0=Idle, 1=Walk, 2=AWalk, 3=Run, 4=ARun, 5=Atk, 6=Die
    float hero_prev_frame = 650.0f;
    float hero_cur_frame = 650.0f;
    float hero_blend_w = 1.0f;
    std::unordered_map<uint32_t, EntityAnimState> entity_anims;
    float levelup_vfx_t = 0.0f;
    uint16_t last_self_lv = 0;
    float step_sfx_cd = 0.0f;
    float atk_swing_t = 0.0f;
    float walk_ring_t = 0.0f;
    float walk_ring_x = 0.0f;
    float walk_ring_z = 0.0f;
    uint32_t chase_target_id = 0;
    float chase_walk_cd = 0.0f;
    float auto_atk_cd = 0.0f;
    bool auto_hunt = false;
    float auto_bot_cd = 0.0f;
    float auto_pot_cd = 0.0f;
    bool lmb_held = false;
    float lmb_walk_cd = 0.0f;
    int lmb_mx = 0;
    int lmb_my = 0;
    int hover_mx = -1;
    int hover_my = -1;
    int drag_kind = 0;   // 0=none, 1=bag, 2=equip, 3=skill
    int drag_index = -1;
    std::array<float, 5> skill_cd{};
    std::array<uint16_t, 5> quick_items{};
    bool quick_items_seeded = false;
    bool fullscreen = false;
    bool lang_th = true;
    WINDOWPLACEMENT saved_wp{sizeof(WINDOWPLACEMENT)};
    uint32_t interact_npc_id = 0;
    bool interact_npc_station = false;
    float interact_walk_cd = 0.0f;
    bool interact_pickup_pending = false;
    float pickup_target_x = 0.0f;
    float pickup_target_z = 0.0f;
    bool audio_on = true;
    bool sfx_on = true;
    int combo_hits = 0;
    float combo_timer = 0.0f;
    int kill_streak = 0;
    float storm_cd = 6.5f;
    bool capture_screenshot = false;
    std::string toast_msg;
    float toast_t = 0.0f;
    int vehicle_idx = 0;   // 0=Foot, 1..3=char\car00..02.bin
    int last_vehicle = 1;
    bool is_sitting = false;
    bool show_gm = false;
    uint8_t last_learned_skill = 0;
    int modal_kind = 0;
    std::string modal_buf;
    std::string pending_pshop_title;
    std::string chat_buf;
    int chat_tab = 0;
    struct ChatBubbleEntry { std::string text; float ttl = 5.0f; };
    std::unordered_map<std::string, ChatBubbleEntry> bubbles;
    std::string last_seen_chat;
    uint32_t last_target_hp = 0;
    uint32_t last_target_id = 0;
    POINT last_pt{};
    CameraState cam{};
};

void ToggleBorderlessFullscreen(HWND hwnd, WindowData& wd) {
    const DWORD style = static_cast<DWORD>(::GetWindowLongA(hwnd, GWL_STYLE));
    if (!wd.fullscreen) {
        wd.saved_wp.length = sizeof(WINDOWPLACEMENT);
        ::GetWindowPlacement(hwnd, &wd.saved_wp);
        MONITORINFO mi{sizeof(MONITORINFO)};
        if (::GetMonitorInfoA(::MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            ::SetWindowLongA(hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            ::SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                           mi.rcMonitor.right - mi.rcMonitor.left,
                           mi.rcMonitor.bottom - mi.rcMonitor.top,
                           SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            wd.fullscreen = true;
        }
    } else {
        ::SetWindowLongA(hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        ::SetWindowPlacement(hwnd, &wd.saved_wp);
        ::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        wd.fullscreen = false;
    }
}

bool UseQuickbarSlot(WindowData& wd, int slot_0to4) {
    if (!wd.live || slot_0to4 < 0 || slot_0to4 >= 5) return false;
    const uint16_t qid = wd.quick_items[static_cast<size_t>(slot_0to4)];
    if (qid == 0u) return false;
    const auto snap = wd.live->Snapshot();
    for (uint8_t b = 0; b < 18u; ++b) {
        if (snap.bag[b].id == qid) {
            if (wd.r) {
                if (auto it = wd.r->item_body_slot.find(qid); it != wd.r->item_body_slot.end())
                    wd.live->SendEquipBagSlot(b, it->second);
                else
                    wd.live->SendUseBagSlot(b);
                PlayGameSfx(wd.r->asset_dir, "12.wav", wd.audio_on);
            } else {
                wd.live->SendUseBagSlot(b);
            }
            return true;
        }
    }
    return false;
}

bool ScreenPointToGround(const WindowData& wd, int mx, int my, float& out_x, float& out_z) {
    if (!wd.r || wd.r->width == 0 || wd.r->height == 0) return false;
    const float ndc_x = (2.0f * static_cast<float>(mx) / static_cast<float>(wd.r->width)) - 1.0f;
    const float ndc_y = 1.0f - (2.0f * static_cast<float>(my) / static_cast<float>(wd.r->height));
    const XMMATRIX inv = XMMatrixInverse(nullptr, wd.r->last_vp);
    const XMVECTOR p0 = XMVector3TransformCoord(XMVectorSet(ndc_x, ndc_y, 0.0f, 1.0f), inv);
    const XMVECTOR p1 = XMVector3TransformCoord(XMVectorSet(ndc_x, ndc_y, 1.0f, 1.0f), inv);
    const float y0 = XMVectorGetY(p0);
    const float dy = XMVectorGetY(p1) - y0;
    if (std::fabs(dy) < 1e-4f) return false;
    const float t = -y0 / dy;
    if (t <= 0.0f) return false;
    const XMVECTOR hit = XMVectorAdd(p0, XMVectorScale(XMVectorSubtract(p1, p0), t));
    out_x = XMVectorGetX(hit) + wd.r->map_half_w;
    out_z = XMVectorGetZ(hit) + wd.r->map_half_h;
    return std::isfinite(out_x) && std::isfinite(out_z);
}

void AppendWideCharUtf8(std::string& dst, wchar_t wc, size_t max_bytes) {
    if (wc < 32) return;
    char utf8[8]{};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, &wc, 1, utf8, static_cast<int>(sizeof(utf8)), nullptr, nullptr);
    if (n > 0 && dst.size() + static_cast<size_t>(n) <= max_bytes) {
        dst.append(utf8, static_cast<size_t>(n));
    }
}

void PopUtf8Char(std::string& dst) {
    if (dst.empty()) return;
    while (!dst.empty() && (static_cast<unsigned char>(dst.back()) & 0xC0u) == 0x80u) {
        dst.pop_back();
    }
    if (!dst.empty()) dst.pop_back();
}

LRESULT CALLBACK D3DWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* wd = reinterpret_cast<WindowData*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE:
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        return 0;
    case WM_SIZE:
        if (wd) {
            wd->new_w = LOWORD(lp);
            wd->new_h = HIWORD(lp);
            wd->resized = true;
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (wd && wd->live && !wd->typing_chat) {
            const int mx = static_cast<short>(LOWORD(lp));
            const int my = static_cast<short>(HIWORD(lp));
            POINT pt{mx, my};
            bool handled = false;
            const auto snap = wd->live->Snapshot();
            auto open_nearest_npc = [&](bool station) {
                uint32_t best = 0; float best_d2 = 1e9f;
                for (const auto& e : snap.entities) {
                    if (e.kind != LiveEntityKind::Npc) continue;
                    const float dx = e.x - snap.self_x, dz = e.z - snap.self_z;
                    if (dx * dx + dz * dz < best_d2) { best_d2 = dx * dx + dz * dz; best = e.id; }
                }
                if (best != 0u) {
                    if (station) wd->live->SendOpenStation(best);
                    else wd->live->SendOpenShop(best);
                }
            };
            if (wd->r && snap.is_dead && ::PtInRect(&wd->r->btn_revive, pt)) {
                wd->live->SendRevive(); handled = true;
            }
            if (!handled && wd->r && wd->show_esc) {
                if (::PtInRect(&wd->r->btn_esc_resume, pt)) { wd->show_esc = false; handled = true; }
                else if (::PtInRect(&wd->r->btn_esc_fullscreen, pt)) {
                    ToggleBorderlessFullscreen(hwnd, *wd);
                    wd->show_esc = false;
                    handled = true;
                } else if (::PtInRect(&wd->r->btn_esc_bgm, pt)) {
                    wd->audio_on = !wd->audio_on;
                    StartMapBgm(wd->r->asset_dir, wd->r->loaded_map_id, wd->audio_on, wd->r->bgm_volume);
                    handled = true;
                } else if (::PtInRect(&wd->r->btn_esc_sfx, pt)) {
                    wd->sfx_on = !wd->sfx_on;
                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->sfx_on);
                    handled = true;
                } else if (::PtInRect(&wd->r->btn_esc_vol_dn, pt)) {
                    wd->r->bgm_volume = std::max(0, wd->r->bgm_volume - 100);
                    SetBgmVolume(wd->r->bgm_volume);
                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                    handled = true;
                } else if (::PtInRect(&wd->r->btn_esc_vol_up, pt)) {
                    wd->r->bgm_volume = std::min(1000, wd->r->bgm_volume + 100);
                    SetBgmVolume(wd->r->bgm_volume);
                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                    handled = true;
                } else if (::PtInRect(&wd->r->btn_esc_shadows, pt)) {
                    wd->r->shadows_enabled = !wd->r->shadows_enabled;
                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                    handled = true;
                } else if (::PtInRect(&wd->r->btn_esc_bloom, pt)) {
                    wd->r->bloom_enabled = !wd->r->bloom_enabled;
                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                    handled = true;
                } else if (::PtInRect(&wd->r->btn_esc_lang, pt)) {
                    wd->lang_th = !wd->lang_th;
                    handled = true;
                } else if (::PtInRect(&wd->r->btn_esc_exit, pt)) { ::DestroyWindow(hwnd); handled = true; }
            }
            // World Map toggle (minimap header) & World Map interactions (click large map to walk!)
            if (!handled && wd->r && ::PtInRect(&wd->r->btn_worldmap_toggle, pt)) {
                wd->show_worldmap = !wd->show_worldmap;
                PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                handled = true;
            }
            if (!handled && wd->r && wd->show_worldmap) {
                if (::PtInRect(&wd->r->btn_worldmap_close, pt)) {
                    wd->show_worldmap = false;
                    handled = true;
                } else if (!snap.is_dead && ::PtInRect(&wd->r->worldmap_canvas_rect, pt)) {
                    const int cw = std::max(1, static_cast<int>(wd->r->worldmap_canvas_rect.right - wd->r->worldmap_canvas_rect.left));
                    const int ch = std::max(1, static_cast<int>(wd->r->worldmap_canvas_rect.bottom - wd->r->worldmap_canvas_rect.top));
                    const float nx = static_cast<float>(pt.x - wd->r->worldmap_canvas_rect.left) / static_cast<float>(cw);
                    const float ny = static_cast<float>(pt.y - wd->r->worldmap_canvas_rect.top) / static_cast<float>(ch);
                    float wx = std::clamp(nx, 0.02f, 0.98f) * (wd->r->map_half_w * 2.0f);
                    float wz = std::clamp(1.0f - ny, 0.02f, 0.98f) * (wd->r->map_half_h * 2.0f);
                    ResolveObstacleCollision(wx, wz, wd->r->map_half_w * 2.0f, wd->r->map_half_h * 2.0f, wd->r->obstacles, 0.8f);
                    wd->chase_target_id = 0u;
                    wd->interact_npc_id = 0u;
                    wd->interact_pickup_pending = false;
                    wd->walk_ring_x = wx; wd->walk_ring_z = wz; wd->walk_ring_t = 0.8f;
                    wd->nav_active = true; wd->nav_x = wx; wd->nav_z = wz;
                    wd->nav_label = wd->lang_th ? "จุดหมายบนแผนที่" : "Map Waypoint";
                    wd->nav_walk_cd = 0.0f;
                    wd->live->SendWalk(wx, wz);
                    handled = true;
                } else if (!snap.is_dead) {
                    for (const auto& [prc, poi] : wd->r->worldmap_poi_rects) {
                        if (::PtInRect(&prc, pt)) {
                            wd->chase_target_id = 0u;
                            wd->interact_npc_id = 0u;
                            wd->interact_pickup_pending = false;
                            wd->nav_active = true;
                            wd->nav_x = poi.x; wd->nav_z = poi.z;
                            wd->nav_label = poi.label;
                            wd->nav_walk_cd = 0.0f;
                            wd->show_worldmap = false;
                            wd->live->SendWalk(poi.x, poi.z);
                            PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                            handled = true; break;
                        }
                    }
                }
            }
            // Clickable [+] Stat allocation buttons & Hospital Heal button in Stats panel
            if (!handled && wd->r && wd->show_stats) {
                for (uint8_t si = 0; si < 4u; ++si) {
                    if (::PtInRect(&wd->r->btn_stat_plus[si], pt)) {
                        wd->live->SendAddStat(si);
                        PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                        handled = true; break;
                    }
                }
                if (!handled && ::PtInRect(&wd->r->btn_heal_hosp, pt)) {
                    wd->live->SendHospitalHeal();
                    PlayGameSfx(wd->r->asset_dir, "12.wav", wd->audio_on);
                    handled = true;
                }
            }
            // Clickable Minimap: left-click anywhere on minimap to walk there!
            if (!handled && wd->r && !snap.is_dead && ::PtInRect(&wd->r->minimap_rect, pt) &&
                wd->r->minimap_w > 0 && wd->r->minimap_h > 0) {
                const float nx = static_cast<float>(pt.x - wd->r->minimap_rect.left) / static_cast<float>(wd->r->minimap_w);
                const float ny = static_cast<float>(pt.y - wd->r->minimap_rect.top) / static_cast<float>(wd->r->minimap_h);
                float wx = std::clamp(nx, 0.02f, 0.98f) * (wd->r->map_half_w * 2.0f);
                float wz = std::clamp(1.0f - ny, 0.02f, 0.98f) * (wd->r->map_half_h * 2.0f);
                ResolveObstacleCollision(wx, wz, wd->r->map_half_w * 2.0f, wd->r->map_half_h * 2.0f, wd->r->obstacles, 0.8f);
                wd->chase_target_id = 0u;
                wd->interact_npc_id = 0u;
                wd->interact_pickup_pending = false;
                wd->walk_ring_x = wx; wd->walk_ring_z = wz; wd->walk_ring_t = 0.8f;
                wd->live->SendWalk(wx, wz);
                handled = true;
            }
            // Clickable Potion Quickbar (1..5) and Skill Hotbar (F1..F5)
            if (!handled && wd->r && !snap.is_dead) {
                for (int q = 0; q < 5; ++q) {
                    if (::PtInRect(&wd->r->quickbar_rects[static_cast<size_t>(q)], pt)) {
                        (void)UseQuickbarSlot(*wd, q);
                        handled = true; break;
                    }
                }
                for (int s = 0; !handled && s < 5; ++s) {
                    if (::PtInRect(&wd->r->hotbar_rects[static_cast<size_t>(s)], pt)) {
                        wd->live->CastSkillSlot(s + 1);
                        wd->skill_cd[static_cast<size_t>(s)] = 2.0f;
                        wd->skill_vfx_t = 0.72f;
                        wd->skill_vfx_kind = (snap.base_skill == 2u) ? 1 : ((snap.base_skill == 5u) ? 2 : ((snap.base_skill == 6u) ? 3 : 0));
                        wd->atk_swing_t = 0.35f;
                        PlayGameSfx(wd->r->asset_dir, "10.wav", wd->audio_on);
                        handled = true; break;
                    }
                }
                if (!handled && ::PtInRect(&wd->r->btn_run_toggle, pt)) {
                    wd->live->ToggleRunMode();
                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                    handled = true;
                }
                if (!handled && ::PtInRect(&wd->r->btn_time_toggle, pt)) {
                    wd->r->time_mode = (wd->r->time_mode + 1) % 4;
                    if (wd->r->time_mode == 1) wd->r->time_of_day = 0.44f;
                    else if (wd->r->time_mode == 2) wd->r->time_of_day = 0.73f;
                    else if (wd->r->time_mode == 3) wd->r->time_of_day = 0.02f;
                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                    handled = true;
                }
                if (!handled && ::PtInRect(&wd->r->btn_bot_toggle, pt)) {
                    wd->auto_hunt = !wd->auto_hunt;
                    if (!wd->auto_hunt) wd->chase_target_id = 0u;
                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->sfx_on);
                    handled = true;
                }
                if (!handled && ::PtInRect(&wd->r->btn_weather_toggle, pt)) {
                    wd->r->weather_mode = (wd->r->weather_mode + 1) % 3;
                    if (wd->r->weather_mode == 2) wd->r->lightning_flash = 0.85f;
                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->sfx_on);
                    handled = true;
                }
                if (!handled && ::PtInRect(&wd->r->btn_vehicle_toggle, pt)) {
                    if (wd->vehicle_idx > 0) wd->vehicle_idx = 0;
                    else { wd->vehicle_idx = wd->last_vehicle; wd->is_sitting = false; }
                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->sfx_on);
                    handled = true;
                }
                if (!handled && ::PtInRect(&wd->r->btn_gm_toggle, pt)) {
                    wd->show_gm = !wd->show_gm;
                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->sfx_on);
                    handled = true;
                }
            }
            // In-Game GM Control Studio [F10] Clicks!
            if (!handled && wd->r && wd->show_gm) {
                auto send_gm = [&](const std::string& cmd, const char* msg_en, const char* msg_th) {
                    wd->live->SendChat(cmd);
                    wd->toast_msg = wd->lang_th ? msg_th : msg_en;
                    wd->toast_t = 2.6f;
                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->sfx_on);
                    handled = true;
                };
                if (::PtInRect(&wd->r->btn_gm_close, pt)) { wd->show_gm = false; handled = true; }
                else if (::PtInRect(&wd->r->btn_gm_heal, pt)) send_gm("/heal", "GM: /heal sent", "GM: ส่งคำสั่งฮีลเต็มแล้ว");
                else if (::PtInRect(&wd->r->btn_gm_money, pt)) send_gm("/money " + std::to_string(snap.self_money + 1000000u), "GM: +1,000,000 Gold", "GM: เพิ่มเงิน 1,000,000 แล้ว");
                else if (::PtInRect(&wd->r->btn_gm_lv100, pt)) send_gm("/lv 100", "GM: /lv 100", "GM: ตั้งเลเวล 100 แล้ว");
                else if (::PtInRect(&wd->r->btn_gm_lv200, pt)) send_gm("/lv 200", "GM: /lv 200", "GM: ตั้งเลเวล 200 แล้ว");
                else if (::PtInRect(&wd->r->btn_gm_lv300, pt)) send_gm("/lv 300", "GM: /lv 300", "GM: ตั้งเลเวล 300 แล้ว");
                else if (::PtInRect(&wd->r->btn_gm_who, pt)) send_gm("/who", "GM: /who sent", "GM: ตรวจรายชื่อออนไลน์แล้ว");
                else if (::PtInRect(&wd->r->btn_gm_reload, pt)) send_gm("/reload", "GM: /reload sent", "GM: รีโหลดตารางเซิร์ฟเวอร์แล้ว");
                else if (::PtInRect(&wd->r->btn_gm_item, pt)) { wd->modal_kind = 8; wd->modal_buf = "1001 5"; handled = true; }
                else if (::PtInRect(&wd->r->btn_gm_notice, pt)) { wd->modal_kind = 9; wd->modal_buf = ""; handled = true; }
                else {
                    for (const auto& [wrc, mid] : wd->r->gm_warp_rects) {
                        if (::PtInRect(&wrc, pt)) {
                            send_gm("/warp " + std::to_string(mid), "GM: Warping...", "GM: กำลังวาร์ปข้ามแมพ...");
                            wd->show_gm = false;
                            break;
                        }
                    }
                }
            }
            // Clickable Ground Drop labels: walk to item and auto-pickup!
            if (!handled && wd->r && !snap.is_dead) {
                for (const auto& [drc, dhandle] : wd->r->drop_label_rects) {
                    if (::PtInRect(&drc, pt)) {
                        for (const auto& d : snap.ground_drops) {
                            if (d.handle == dhandle) {
                                const float dx = d.x - snap.self_x, dz = d.z - snap.self_z;
                                if (dx * dx + dz * dz <= 49.0f) {
                                    wd->live->SendPickUpNearest();
                                    PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                                } else {
                                    wd->chase_target_id = 0u;
                                    wd->interact_npc_id = 0u;
                                    wd->interact_pickup_pending = true;
                                    wd->pickup_target_x = d.x;
                                    wd->pickup_target_z = d.z;
                                    wd->walk_ring_x = d.x; wd->walk_ring_z = d.z; wd->walk_ring_t = 0.8f;
                                    wd->live->SendWalk(d.x, d.z);
                                }
                                handled = true;
                                break;
                            }
                        }
                        if (handled) break;
                    }
                }
            }
            // Chat channel tabs (All / Party / Guild / Sys)
            if (!handled && wd->r) {
                for (int t = 0; t < 4; ++t) {
                    if (::PtInRect(&wd->r->chat_tab_rects[static_cast<size_t>(t)], pt)) {
                        wd->chat_tab = t;
                        PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                        handled = true; break;
                    }
                }
            }
            if (!handled && wd->r) {
                for (size_t i = 0; i < 4u; ++i) {
                    if (::PtInRect(&wd->r->menu2_rects[i], pt)) {
                        if (i == 0) wd->show_trade = !wd->show_trade;
                        else if (i == 1) wd->show_pshop = !wd->show_pshop;
                        else if (i == 2) wd->show_upgrade = !wd->show_upgrade;
                        else if (i == 3) { wd->show_union = !wd->show_union; if (wd->show_union) wd->live->SendUnionRefresh(); }
                        PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                        handled = true; break;
                    }
                }
            }
            if (!handled && wd->r && (wd->show_trade || snap.trade_peer_id != 0u)) {
                if (::PtInRect(&wd->r->btn_trade_start, pt)) {
                    uint32_t t = snap.target_id;
                    if (t == 0u) { for (const auto& e : snap.entities) if (e.kind == LiveEntityKind::Player) { t = e.id; break; } }
                    if (t != 0u) wd->live->SendTradeStart(t);
                    handled = true;
                } else if (::PtInRect(&wd->r->btn_trade_add, pt)) {
                    wd->live->SendTradeAddItem(static_cast<uint8_t>(std::clamp(snap.bag_selected, 0, 17))); handled = true;
                } else if (::PtInRect(&wd->r->btn_trade_money, pt)) {
                    wd->modal_kind = 3; wd->modal_buf = "1000"; handled = true;
                } else if (::PtInRect(&wd->r->btn_trade_ready, pt)) {
                    wd->live->SendTradeReady(!snap.trade_my_ready); handled = true;
                } else if (::PtInRect(&wd->r->btn_trade_cancel, pt)) {
                    wd->live->SendTradeCancel(); wd->show_trade = false; handled = true;
                }
            }
            if (!handled && wd->r && (wd->show_pshop || snap.pshop_view_seller != 0u)) {
                if (::PtInRect(&wd->r->btn_pshop_open, pt)) {
                    wd->modal_kind = 4; wd->modal_buf = "N-Age 64 Shop"; handled = true;
                } else if (::PtInRect(&wd->r->btn_pshop_close, pt)) {
                    if (snap.pshop_view_seller) wd->live->ClosePShopView();
                    else wd->live->SendPShopClose();
                    wd->show_pshop = false; handled = true;
                } else if (::PtInRect(&wd->r->btn_pshop_view, pt)) {
                    if (!snap.pshop_banners.empty()) wd->live->SendPShopInspect(snap.pshop_banners.front().seller_id);
                    handled = true;
                } else {
                    for (size_t i = 0; i < wd->r->pshop_row_rects.size(); ++i) {
                        if (::PtInRect(&wd->r->pshop_row_rects[i], pt)) {
                            wd->live->SendPShopBuy(static_cast<uint8_t>(i)); handled = true; break;
                        }
                    }
                }
            }
            if (!handled && wd->r && wd->show_upgrade && ::PtInRect(&wd->r->btn_upgrade_go, pt)) {
                uint32_t npc = 0; float best_d2 = 1e9f;
                for (const auto& e : snap.entities) {
                    if (e.kind != LiveEntityKind::Npc) continue;
                    const float dx = e.x - snap.self_x, dz = e.z - snap.self_z;
                    if (dx * dx + dz * dz < best_d2) { best_d2 = dx * dx + dz * dz; npc = e.id; }
                }
                const uint8_t tgt = static_cast<uint8_t>(std::clamp(snap.bag_selected, 0, 17));
                uint8_t stone = 0;
                for (uint8_t i = 0; i < 18u; ++i) {
                    if (i != tgt && snap.bag[i].id >= 41000u && snap.bag[i].id <= 42000u) { stone = i; break; }
                }
                if (npc != 0u) {
                    wd->live->SendUpgradeItem(npc, tgt, stone);
                    wd->upgrade_vfx_t = 2.2f;
                    PlayGameSfx(wd->r->asset_dir, "14.wav", wd->audio_on);
                }
                handled = true;
            }
            if (!handled && wd->r && wd->show_union) {
                if (::PtInRect(&wd->r->btn_union_create, pt)) { wd->modal_kind = 6; wd->modal_buf = "Nage64"; handled = true; }
                else if (::PtInRect(&wd->r->btn_union_leave, pt)) { wd->live->SendUnionLeave(); handled = true; }
                else if (::PtInRect(&wd->r->btn_union_notice, pt)) { wd->modal_kind = 7; wd->modal_buf = ""; handled = true; }
                else if (::PtInRect(&wd->r->btn_union_refresh, pt)) { wd->live->SendUnionRefresh(); handled = true; }
            }
            if (!handled && wd->r) {
                for (size_t i = 0; i < 8u; ++i) {
                    if (::PtInRect(&wd->r->menu_rects[i], pt)) {
                        if (i == 0) wd->show_bag = !wd->show_bag;
                        else if (i == 1) wd->show_stats = !wd->show_stats;
                        else if (i == 2) wd->show_skills = !wd->show_skills;
                        else if (i == 3) wd->show_party = !wd->show_party;
                        else if (i == 4) { wd->show_bank = !wd->show_bank; if (wd->show_bank) wd->live->SendBankRefresh(); }
                        else if (i == 5) { if (snap.shop_npc_id) wd->live->CloseShop(); else open_nearest_npc(false); }
                        else if (i == 6) { if (snap.station_npc_id) wd->live->CloseStation(); else open_nearest_npc(true); }
                        else if (i == 7) { wd->audio_on = !wd->audio_on; StartMapBgm(wd->r->asset_dir, wd->r->loaded_map_id, wd->audio_on); }
                        handled = true; break;
                    }
                }
            }
            if (!handled && wd->r && snap.shop_npc_id != 0u) {
                if (::PtInRect(&wd->r->btn_shop_close, pt)) {
                    wd->live->CloseShop();
                    handled = true;
                } else {
                    for (size_t i = 0; i < wd->r->shop_row_rects.size(); ++i) {
                        if (::PtInRect(&wd->r->shop_row_rects[i], pt)) {
                            wd->live->SelectShopIndex(static_cast<int>(i), true);
                            wd->live->SendBuyItem(i, 1u);
                            PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                            handled = true; break;
                        }
                    }
                }
            }
            if (!handled && wd->r && snap.station_npc_id != 0u) {
                if (::PtInRect(&wd->r->btn_station_close, pt)) {
                    wd->live->CloseStation();
                    handled = true;
                } else {
                    for (size_t i = 0; i < wd->r->station_row_rects.size(); ++i) {
                        if (::PtInRect(&wd->r->station_row_rects[i], pt)) {
                            wd->live->SendStationTravel(static_cast<uint8_t>(i));
                            PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                            handled = true; break;
                        }
                    }
                }
            }
            if (!handled && wd->r && wd->show_skills) {
                for (size_t i = 0; i < wd->r->skill_row_rects.size(); ++i) {
                    if (::PtInRect(&wd->r->skill_row_rects[i], pt)) {
                        wd->last_learned_skill = wd->r->skill_row_nos[i];
                        wd->drag_kind = 3;
                        wd->drag_index = static_cast<int>(wd->last_learned_skill);
                        wd->live->SendLearnSpecial(wd->last_learned_skill);
                        handled = true; break;
                    }
                }
            }
            if (!handled && wd->r && wd->show_party) {
                if (::PtInRect(&wd->r->btn_party_accept, pt)) { wd->live->SendPartyAccept(); handled = true; }
                else if (::PtInRect(&wd->r->btn_party_reject, pt)) { wd->live->SendPartyReject(); handled = true; }
                else if (::PtInRect(&wd->r->btn_party_leave, pt)) { wd->live->SendPartyLeave(); handled = true; }
                else if (::PtInRect(&wd->r->btn_party_invite, pt)) {
                    uint32_t target = snap.target_id;
                    if (target == 0u) {
                        for (const auto& e : snap.entities) {
                            if (e.kind == LiveEntityKind::Player) { target = e.id; break; }
                        }
                    }
                    if (target != 0u) wd->live->SendPartyInvite(target);
                    handled = true;
                }
            }
            if (!handled && wd->r && wd->show_bank) {
                if (::PtInRect(&wd->r->btn_bank_dep, pt)) { wd->modal_kind = 1; wd->modal_buf = "1000"; handled = true; }
                else if (::PtInRect(&wd->r->btn_bank_wdr, pt)) { wd->modal_kind = 2; wd->modal_buf = "1000"; handled = true; }
                else if (::PtInRect(&wd->r->btn_wh_put, pt)) {
                    for (uint8_t s = 0; s < 12u; ++s) {
                        if (snap.storage[s].id == 0u) {
                            wd->live->SendWarehousePut(static_cast<uint8_t>(std::clamp(snap.bag_selected, 0, 17)), s);
                            break;
                        }
                    }
                    handled = true;
                } else {
                    for (uint8_t s = 0; s < 12u; ++s) {
                        if (::PtInRect(&wd->r->storage_row_rects[s], pt)) {
                            for (uint8_t b = 0; b < 18u; ++b) {
                                if (snap.bag[b].id == 0u) { wd->live->SendWarehouseTake(s, b); break; }
                            }
                            handled = true; break;
                        }
                    }
                }
            }
            if (!handled && wd->r && wd->show_bag) {
                for (uint8_t eq = 0; eq < 9u; ++eq) {
                    if (::PtInRect(&wd->r->equip_row_rects[eq], pt) && snap.equip[eq].id != 0u) {
                        wd->drag_kind = 2;
                        wd->drag_index = static_cast<int>(eq);
                        handled = true; break;
                    }
                }
                for (size_t i = 0; !handled && i < wd->r->bag_row_rects.size(); ++i) {
                    if (::PtInRect(&wd->r->bag_row_rects[i], pt) && snap.bag[i].id != 0u) {
                        if (::GetAsyncKeyState(VK_SHIFT) & 0x8000) {
                            // Shift+Click bag item -> quick-bind to Quickbar [1..5]!
                            int slot_q = 4;
                            for (int q = 0; q < 5; ++q) {
                                if (wd->quick_items[static_cast<size_t>(q)] == 0u ||
                                    wd->quick_items[static_cast<size_t>(q)] == snap.bag[i].id) { slot_q = q; break; }
                            }
                            wd->quick_items[static_cast<size_t>(slot_q)] = snap.bag[i].id;
                            wd->toast_msg = (wd->lang_th ? "ผูกไอเทมลงช่องด่วน [" : "Bound to Quickbar [") +
                                            std::to_string(slot_q + 1) + "]";
                            wd->toast_t = 2.2f;
                            PlayGameSfx(wd->r->asset_dir, "11.wav", wd->sfx_on);
                            handled = true; break;
                        }
                        wd->live->SelectBagIndex(static_cast<int>(i), true);
                        wd->drag_kind = 1;
                        wd->drag_index = static_cast<int>(i);
                        handled = true; break;
                    }
                }
            }
            // 3D screen-space entity ray-pick (click monster=target/attack, NPC=shop/station, player=target)!
            if (!handled && wd->r && !snap.is_dead) {
                uint32_t picked = 0;
                LiveEntityKind pkind = LiveEntityKind::Monster;
                std::string pname;
                int best_d2 = 34 * 34;
                for (const auto& e : snap.entities) {
                    int sx = 0, sy = 0;
                    if (!ProjectWorldToScreen(*wd->r, e.x - wd->r->map_half_w, 2.2f, e.z - wd->r->map_half_h, sx, sy)) continue;
                    const int dx = mx - sx, dy = my - sy;
                    const int d2 = dx * dx + dy * dy;
                    if (d2 < best_d2) { best_d2 = d2; picked = e.id; pkind = e.kind; pname = e.name; }
                }
                if (picked != 0u) {
                    if (pkind == LiveEntityKind::Monster) {
                        wd->live->SelectTarget(picked);
                        wd->chase_target_id = picked;
                        wd->auto_atk_cd = 0.0f;
                        wd->chase_walk_cd = 0.0f;
                    } else if (pkind == LiveEntityKind::Npc) {
                        wd->chase_target_id = 0u;
                        wd->interact_pickup_pending = false;
                        bool is_station = false;
                        for (const auto& st : wd->r->stations) {
                            if (st.map == snap.self_map && st.npc == pname) { is_station = true; break; }
                        }
                        float nx = snap.self_x, nz = snap.self_z;
                        for (const auto& e : snap.entities) {
                            if (e.id == picked) { nx = e.x; nz = e.z; break; }
                        }
                        const float dx = nx - snap.self_x, dz = nz - snap.self_z;
                        if (dx * dx + dz * dz <= 56.0f) {
                            wd->interact_npc_id = 0u;
                            if (is_station) wd->live->SendOpenStation(picked);
                            else wd->live->SendOpenShop(picked);
                        } else {
                            wd->interact_npc_id = picked;
                            wd->interact_npc_station = is_station;
                            wd->interact_walk_cd = 0.0f;
                            wd->walk_ring_x = nx; wd->walk_ring_z = nz; wd->walk_ring_t = 0.8f;
                            wd->live->SendWalk(nx, nz);
                        }
                    } else {
                        wd->chase_target_id = 0u;
                        wd->live->SelectTarget(picked);
                    }
                    handled = true;
                }
            }
            if (!handled && !snap.is_dead) {
                float wx = 0.0f, wz = 0.0f;
                if (ScreenPointToGround(*wd, mx, my, wx, wz)) {
                    ResolveObstacleCollision(wx, wz, wd->r->map_half_w * 2.0f, wd->r->map_half_h * 2.0f,
                                             wd->r->obstacles, 0.8f);
                    wd->chase_target_id = 0u;
                    wd->interact_npc_id = 0u;
                    wd->interact_pickup_pending = false;
                    wd->nav_active = false;
                    wd->lmb_held = true;
                    wd->lmb_mx = mx; wd->lmb_my = my; wd->lmb_walk_cd = 0.16f;
                    wd->walk_ring_x = wx; wd->walk_ring_z = wz; wd->walk_ring_t = 0.8f;
                    wd->live->SendWalk(wx, wz);
                }
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (wd) {
            wd->lmb_held = false;
            if (wd->drag_kind != 0 && wd->r && wd->live) {
                const int mx = static_cast<short>(LOWORD(lp));
                const int my = static_cast<short>(HIWORD(lp));
                const POINT pt{mx, my};
                const auto snap = wd->live->Snapshot();
                if (wd->drag_kind == 1 && wd->drag_index >= 0 && wd->drag_index < 18) {
                    bool dropped = false;
                    for (uint8_t eq = 0; eq < 9u; ++eq) {
                        if (::PtInRect(&wd->r->equip_row_rects[eq], pt)) {
                            wd->live->SendEquipBagSlot(static_cast<uint8_t>(wd->drag_index), static_cast<uint8_t>(eq + 1u));
                            dropped = true; break;
                        }
                    }
                    // Drag Bag item onto Quickbar [1]..[5] to bind potion/item!
                    for (int q = 0; !dropped && q < 5; ++q) {
                        if (::PtInRect(&wd->r->quickbar_rects[static_cast<size_t>(q)], pt)) {
                            wd->quick_items[static_cast<size_t>(q)] = snap.bag[static_cast<size_t>(wd->drag_index)].id;
                            PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
                            dropped = true; break;
                        }
                    }
                    if (!dropped && ::PtInRect(&wd->r->bag_row_rects[static_cast<size_t>(wd->drag_index)], pt)) {
                        const uint16_t iid = snap.bag[static_cast<size_t>(wd->drag_index)].id;
                        if (snap.shop_npc_id != 0u) wd->live->SendSellBagSlot(static_cast<uint8_t>(wd->drag_index), 1u);
                        else if (auto it = wd->r->item_body_slot.find(iid); it != wd->r->item_body_slot.end())
                            wd->live->SendEquipBagSlot(static_cast<uint8_t>(wd->drag_index), it->second);
                        else wd->live->SendUseBagSlot(static_cast<uint8_t>(wd->drag_index));
                    }
                } else if (wd->drag_kind == 2 && wd->drag_index >= 0 && wd->drag_index < 9) {
                    wd->live->SendUnequipBodySlot(static_cast<uint8_t>(wd->drag_index + 1u));
                } else if (wd->drag_kind == 3 && wd->drag_index > 0) {
                    for (int h = 0; h < 5; ++h) {
                        if (::PtInRect(&wd->r->hotbar_rects[static_cast<size_t>(h)], pt)) {
                            wd->live->SendSetSkillKey(static_cast<uint8_t>(wd->drag_index), static_cast<uint8_t>(h + 1));
                            break;
                        }
                    }
                }
            }
            wd->drag_kind = 0;
            wd->drag_index = -1;
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (wd) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            wd->cam_dist_target = std::clamp(wd->cam_dist_target - static_cast<float>(delta) * 0.045f, 11.0f, 92.0f);
        }
        return 0;
    case WM_RBUTTONDOWN:
        if (wd && wd->r && wd->live && wd->show_bag) {
            const POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            const auto snap = wd->live->Snapshot();
            for (uint8_t i = 0; i < 18u; ++i) {
                if (::PtInRect(&wd->r->bag_row_rects[i], pt) && snap.bag[i].id != 0u) {
                    const uint16_t iid = snap.bag[i].id;
                    if (snap.shop_npc_id != 0u) wd->live->SendSellBagSlot(i, 1u);
                    else if (auto it = wd->r->item_body_slot.find(iid); it != wd->r->item_body_slot.end())
                        wd->live->SendEquipBagSlot(i, it->second);
                    else
                        wd->live->SendUseBagSlot(i);
                    PlayGameSfx(wd->r->asset_dir, "12.wav", wd->audio_on);
                    return 0;
                }
            }
        }
        if (wd) { wd->dragging = true; ::GetCursorPos(&wd->last_pt); ::SetCapture(hwnd); }
        return 0;
    case WM_RBUTTONUP:
        if (wd) { wd->dragging = false; ::ReleaseCapture(); }
        return 0;
    case WM_SETCURSOR:
        if (wd && wd->r && wd->r->cur_active && LOWORD(lp) == HTCLIENT) {
            ::SetCursor(wd->r->cur_active);
            return TRUE;
        }
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    case WM_MOUSEMOVE:
        if (wd) {
            wd->hover_mx = static_cast<short>(LOWORD(lp));
            wd->hover_my = static_cast<short>(HIWORD(lp));
            if (wd->r && wd->live && wd->r->cur_default) {
                const auto snap = wd->live->Snapshot();
                HCURSOR want = wd->r->cur_default;
                int best_d2 = 34 * 34;
                for (const auto& e : snap.entities) {
                    int sx = 0, sy = 0;
                    if (!ProjectWorldToScreen(*wd->r, e.x - wd->r->map_half_w, 2.2f, e.z - wd->r->map_half_h, sx, sy)) continue;
                    const int dx = wd->hover_mx - sx, dy = wd->hover_my - sy;
                    if (dx * dx + dy * dy < best_d2) {
                        best_d2 = dx * dx + dy * dy;
                        if (e.kind == LiveEntityKind::Monster && wd->r->cur_battle) want = wd->r->cur_battle;
                        else if (e.kind == LiveEntityKind::Npc && wd->r->cur_talk) want = wd->r->cur_talk;
                    }
                }
                if (want != wd->r->cur_active) {
                    wd->r->cur_active = want;
                    ::SetCursor(want);
                }
            }
        }
        if (wd && wd->lmb_held) {
            wd->lmb_mx = static_cast<short>(LOWORD(lp));
            wd->lmb_my = static_cast<short>(HIWORD(lp));
        }
        if (wd && wd->dragging) {
            POINT pt{};
            ::GetCursorPos(&pt);
            wd->cam.yaw += static_cast<float>(pt.x - wd->last_pt.x) * 0.006f;
            wd->cam.pitch = std::clamp(wd->cam.pitch - static_cast<float>(pt.y - wd->last_pt.y) * 0.006f, -1.45f, 1.45f);
            wd->last_pt = pt;
        }
        return 0;
    case WM_CHAR:
        if (wd && wd->modal_kind != 0) {
            if (wp == '\r') {
                const uint32_t amt = static_cast<uint32_t>(std::strtoul(wd->modal_buf.c_str(), nullptr, 10));
                if (wd->live) {
                    if (wd->modal_kind == 1 && amt > 0) { wd->live->SendBankDeposit(amt); wd->modal_kind = 0; }
                    else if (wd->modal_kind == 2 && amt > 0) { wd->live->SendBankWithdraw(amt); wd->modal_kind = 0; }
                    else if (wd->modal_kind == 3) { wd->live->SendTradeSetMoney(amt); wd->modal_kind = 0; }
                    else if (wd->modal_kind == 4 && !wd->modal_buf.empty()) {
                        wd->pending_pshop_title = wd->modal_buf;
                        wd->modal_kind = 5;
                        wd->modal_buf = "1000";
                    } else if (wd->modal_kind == 5 && amt > 0) {
                        const auto snap = wd->live->Snapshot();
                        wd->live->SendPShopOpen(wd->pending_pshop_title,
                                                static_cast<uint8_t>(std::clamp(snap.bag_selected, 0, 17)), amt);
                        wd->modal_kind = 0;
                    } else if (wd->modal_kind == 6 && !wd->modal_buf.empty()) {
                        wd->live->SendUnionCreate(wd->modal_buf);
                        wd->modal_kind = 0;
                    } else if (wd->modal_kind == 7 && !wd->modal_buf.empty()) {
                        wd->live->SendUnionNotice(wd->modal_buf);
                        wd->modal_kind = 0;
                    } else if (wd->modal_kind == 8 && !wd->modal_buf.empty()) {
                        wd->live->SendChat("/item " + wd->modal_buf);
                        wd->toast_msg = "GM: /item " + wd->modal_buf;
                        wd->toast_t = 2.5f;
                        wd->modal_kind = 0;
                    } else if (wd->modal_kind == 9 && !wd->modal_buf.empty()) {
                        wd->live->SendChat("/notice " + wd->modal_buf);
                        wd->toast_msg = "GM: /notice sent!";
                        wd->toast_t = 2.5f;
                        wd->modal_kind = 0;
                    } else { wd->modal_kind = 0; }
                } else { wd->modal_kind = 0; }
            } else if (wp == '\b') {
                PopUtf8Char(wd->modal_buf);
            } else if (wp == 27) { // Esc
                wd->modal_kind = 0;
            } else if (wp >= 32) {
                AppendWideCharUtf8(wd->modal_buf, static_cast<wchar_t>(wp), 80u);
            }
            return 0;
        }
        if (wd && wd->typing_chat) {
            if (wp == '\r') {
                if (!wd->chat_buf.empty() && wd->live) {
                    if (wd->chat_buf == "/sit") {
                        wd->is_sitting = !wd->is_sitting;
                        if (wd->is_sitting) wd->vehicle_idx = 0;
                    } else if (wd->chat_buf == "/wave") {
                        wd->bubbles["__self__"] = {wd->lang_th ? "*โบกมือทักทาย*" : "*waves hello*", 4.0f};
                        wd->atk_swing_t = 0.35f;
                    } else if (wd->chat_buf == "/cheer" || wd->chat_buf == "/dance") {
                        wd->bubbles["__self__"] = {wd->lang_th ? "*เฮ! สู้ๆ*" : "*cheers!*", 4.0f};
                        wd->levelup_vfx_t = 1.2f;
                    } else {
                        wd->live->SendChat(wd->chat_buf);
                        wd->bubbles["__self__"] = {wd->chat_buf, 5.0f};
                    }
                    if (wd->r) PlayGameSfx(wd->r->asset_dir, "13.wav", wd->sfx_on);
                }
                wd->chat_buf.clear();
                wd->typing_chat = false;
            } else if (wp == '\b') {
                PopUtf8Char(wd->chat_buf);
            } else if (wp >= 32) {
                AppendWideCharUtf8(wd->chat_buf, static_cast<wchar_t>(wp), 118u);
            }
            return 0;
        }
        return 0;
    case WM_SYSKEYDOWN:
        if (wd && wp == VK_RETURN && (lp & (1 << 29))) {
            ToggleBorderlessFullscreen(hwnd, *wd);
            return 0;
        }
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    case WM_KEYDOWN:
        if (wp == VK_F12 && wd) {
            wd->show_debug = !wd->show_debug;
        } else if (wp == VK_ESCAPE) {
            if (wd && wd->modal_kind != 0) { wd->modal_kind = 0; }
            else if (wd && wd->typing_chat) { wd->typing_chat = false; wd->chat_buf.clear(); }
            else if (wd && wd->show_worldmap) wd->show_worldmap = false;
            else if (wd && wd->show_gm) wd->show_gm = false;
            else if (wd && wd->show_bag) wd->show_bag = false;
            else if (wd && wd->show_stats) wd->show_stats = false;
            else if (wd && wd->show_skills) wd->show_skills = false;
            else if (wd && wd->show_party) wd->show_party = false;
            else if (wd && wd->show_bank) wd->show_bank = false;
            else if (wd) wd->show_esc = !wd->show_esc;
        } else if (wp == VK_SPACE && wd && wd->live) {
            if (wd->live->Snapshot().is_dead) wd->live->SendRevive();
            else {
                wd->live->SendPickUpNearest();
                if (wd->r) PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
            }
        } else if (wp == VK_RETURN && wd && wd->live && !wd->typing_chat) {
            wd->typing_chat = true;
            wd->chat_buf.clear();
        } else if (wd && wd->live && !wd->typing_chat) {
            if (wp == 'I') wd->show_bag = !wd->show_bag;
            else if (wp == 'C') wd->show_stats = !wd->show_stats;
            else if (wp == 'K' && !wd->show_stats) wd->show_skills = !wd->show_skills;
            else if (wp == 'P') wd->show_party = !wd->show_party;
            else if (wp == 'O') { wd->show_bank = !wd->show_bank; if (wd->show_bank) wd->live->SendBankRefresh(); }
            else if (wp == 'T') {
                const auto snap = wd->live->Snapshot();
                if (snap.station_npc_id != 0u) wd->live->CloseStation();
                else {
                    uint32_t best = 0; float best_d2 = 1e9f;
                    for (const auto& e : snap.entities) {
                        if (e.kind != LiveEntityKind::Npc) continue;
                        const float dx = e.x - snap.self_x, dz = e.z - snap.self_z;
                        if (dx * dx + dz * dz < best_d2) { best_d2 = dx * dx + dz * dz; best = e.id; }
                    }
                    if (best != 0u) wd->live->SendOpenStation(best);
                }
            } else if (wp == 'V') wd->follow_cam = !wd->follow_cam;
            else if (wp == 'Z') {
                wd->auto_hunt = !wd->auto_hunt;
                if (!wd->auto_hunt) wd->chase_target_id = 0u;
                if (wd->r) PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
            } else if (wp == VK_F7 && wd->r) {
                wd->r->weather_mode = (wd->r->weather_mode + 1) % 3;
                if (wd->r->weather_mode == 2) wd->r->lightning_flash = 0.85f;
                PlayGameSfx(wd->r->asset_dir, "11.wav", wd->sfx_on);
            } else if (wp == VK_F10) {
                wd->show_gm = !wd->show_gm;
                if (wd->r) PlayGameSfx(wd->r->asset_dir, "11.wav", wd->sfx_on);
            } else if (wp == VK_F11) {
                wd->capture_screenshot = true;
            } else if (wp == VK_INSERT) {
                wd->is_sitting = !wd->is_sitting;
                if (wd->is_sitting) wd->vehicle_idx = 0;
                if (wd->r) PlayGameSfx(wd->r->asset_dir, "11.wav", wd->sfx_on);
            } else if (wp == 'U' && !wd->show_stats) {
                if (::GetAsyncKeyState(VK_SHIFT) & 0x8000) {
                    wd->last_vehicle = (wd->last_vehicle % 3) + 1;
                    wd->vehicle_idx = wd->last_vehicle;
                    wd->is_sitting = false;
                } else if (wd->vehicle_idx > 0) {
                    wd->vehicle_idx = 0;
                } else {
                    wd->vehicle_idx = wd->last_vehicle;
                    wd->is_sitting = false;
                }
                if (wd->r) PlayGameSfx(wd->r->asset_dir, "11.wav", wd->sfx_on);
            } else if (wp == VK_F8 && wd->r) {
                wd->r->time_mode = (wd->r->time_mode + 1) % 4;
                if (wd->r->time_mode == 1) wd->r->time_of_day = 0.44f;
                else if (wd->r->time_mode == 2) wd->r->time_of_day = 0.73f;
                else if (wd->r->time_mode == 3) wd->r->time_of_day = 0.02f;
                PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
            } else if (wp == VK_F9) {
                wd->show_worldmap = !wd->show_worldmap;
            } else if (wp == 'M' && wd->r) {
                if (::GetAsyncKeyState(VK_SHIFT) & 0x8000) {
                    wd->audio_on = !wd->audio_on;
                    StartMapBgm(wd->r->asset_dir, wd->r->loaded_map_id, wd->audio_on);
                } else {
                    wd->show_worldmap = !wd->show_worldmap;
                }
            } else if (wp == 'H') {
                wd->live->SendHospitalHeal();
            } else if (wp == 'G') {
                wd->live->SendPickUpNearest();
                if (wd->r) PlayGameSfx(wd->r->asset_dir, "11.wav", wd->audio_on);
            } else if (wp == 'B') {
                const auto snap = wd->live->Snapshot();
                if (snap.shop_npc_id != 0u && !snap.shop_items.empty()) {
                    wd->live->SendBuyItem(static_cast<size_t>(std::max(0, snap.shop_selected)), 1u);
                }
            } else if (wp == 'R' && !wd->show_bag) {
                // Original N-Age PC client key: R toggles Run <-> Walk!
                wd->live->ToggleRunMode();
            } else if (wp == 'R' && wd->show_bag && wd->r) {
                const auto snap = wd->live->Snapshot();
                const uint8_t b = static_cast<uint8_t>(std::clamp(snap.bag_selected, 0, 17));
                const uint16_t iid = snap.bag[b].id;
                if (auto it = wd->r->item_body_slot.find(iid); it != wd->r->item_body_slot.end())
                    wd->live->SendEquipBagSlot(b, it->second);
                else wd->live->SendUseBagSlot(b);
            } else if (wp == 'X' && wd->show_bag) {
                const auto snap = wd->live->Snapshot();
                if (snap.shop_npc_id != 0u) {
                    wd->live->SendSellBagSlot(static_cast<uint8_t>(std::clamp(snap.bag_selected, 0, 17)), 1u);
                }
            } else if (wp == VK_UP) {
                const auto snap = wd->live->Snapshot();
                if (snap.shop_npc_id != 0u) wd->live->SelectShopIndex(-1);
                else if (snap.station_npc_id != 0u) wd->live->SelectStationIndex(-1);
            } else if (wp == VK_DOWN) {
                const auto snap = wd->live->Snapshot();
                if (snap.shop_npc_id != 0u) wd->live->SelectShopIndex(1);
                else if (snap.station_npc_id != 0u) wd->live->SelectStationIndex(1);
            } else if (wp == VK_OEM_4 && wd->show_bag) { // '['
                wd->live->SelectBagIndex(-1);
            } else if (wp == VK_OEM_6 && wd->show_bag) { // ']'
                wd->live->SelectBagIndex(1);
            } else if (wp == 'N') {
                const auto snap = wd->live->Snapshot();
                if (snap.shop_npc_id != 0u) {
                    wd->live->CloseShop();
                } else {
                    uint32_t best = 0;
                    float best_d2 = 1e9f;
                    for (const auto& e : snap.entities) {
                        if (e.kind != LiveEntityKind::Npc) continue;
                        const float dx = e.x - snap.self_x, dz = e.z - snap.self_z;
                        const float d2 = dx * dx + dz * dz;
                        if (d2 < best_d2) { best_d2 = d2; best = e.id; }
                    }
                    if (best != 0u) wd->live->SendOpenShop(best);
                }
            } else if (wd->show_stats && wp == 'U') wd->live->SendAddStat(0);
            else if (wd->show_stats && wp == 'J') wd->live->SendAddStat(1);
            else if (wd->show_stats && wp == 'K') wd->live->SendAddStat(2);
            else if (wd->show_stats && wp == 'L') wd->live->SendAddStat(3);
            else if (wp == VK_TAB) {
                const auto snap = wd->live->Snapshot();
                uint32_t next_id = 0;
                bool found = (snap.target_id == 0u);
                for (const auto& e : snap.entities) {
                    if (e.kind != LiveEntityKind::Monster) continue;
                    if (found) { next_id = e.id; break; }
                    if (e.id == snap.target_id) found = true;
                }
                if (next_id == 0u) {
                    for (const auto& e : snap.entities) {
                        if (e.kind == LiveEntityKind::Monster) { next_id = e.id; break; }
                    }
                }
                if (next_id != 0u) wd->live->SelectTarget(next_id);
            } else if (wp >= '1' && wp <= '5') {
                const int sidx = static_cast<int>(wp - '1');
                if (wd->show_skills && wd->last_learned_skill != 0u)
                    wd->live->SendSetSkillKey(wd->last_learned_skill, static_cast<uint8_t>(sidx + 1));
                else if (!UseQuickbarSlot(*wd, sidx)) {
                    wd->live->CastSkillSlot(sidx + 1);
                    wd->skill_cd[static_cast<size_t>(sidx)] = 2.0f;
                }
            } else if (wp >= VK_F1 && wp <= VK_F5) {
                const int sidx = static_cast<int>(wp - VK_F1);
                if (wd->show_skills && wd->last_learned_skill != 0u)
                    wd->live->SendSetSkillKey(wd->last_learned_skill, static_cast<uint8_t>(sidx + 1));
                else {
                    const auto snap = wd->live->Snapshot();
                    wd->live->CastSkillSlot(sidx + 1);
                    wd->skill_cd[static_cast<size_t>(sidx)] = 2.0f;
                    wd->skill_vfx_t = 0.72f;
                    wd->skill_vfx_kind = (snap.base_skill == 2u) ? 1 : ((snap.base_skill == 5u) ? 2 : ((snap.base_skill == 6u) ? 3 : 0));
                    wd->atk_swing_t = 0.35f;
                    if (wd->r) PlayGameSfx(wd->r->asset_dir, "10.wav", wd->audio_on);
                }
            } else if (wp == 'F') {
                const auto snap = wd->live->Snapshot();
                uint32_t best = snap.target_id;
                if (best == 0u) {
                    float best_d2 = 1e9f;
                    for (const auto& e : snap.entities) {
                        if (e.kind != LiveEntityKind::Monster) continue;
                        const float dx = e.x - snap.self_x, dz = e.z - snap.self_z;
                        const float d2 = dx * dx + dz * dz;
                        if (d2 < best_d2) { best_d2 = d2; best = e.id; }
                    }
                }
                if (best != 0u) { wd->live->SelectTarget(best); wd->live->SendAttack(best); }
            }
        }
        return 0;
    case WM_CLOSE:
        ::DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        ::PostQuitMessage(0);
        return 0;
    default:
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void DrainQuitMessages() {
    MSG qm{};
    while (::PeekMessageW(&qm, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE)) {}
}

} // namespace

int RunD3D11Window(
    const std::filesystem::path& asset_dir,
    const std::filesystem::path& map_path,
    const std::vector<std::filesystem::path>& mesh_paths,
    LiveWorldClient* live,
    bool lang_th
) {
    DrainQuitMessages();
    WindowData wd{};
    WNDCLASSW wc{};
    wc.lpfnWndProc = D3DWndProc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hIcon = ::LoadIconW(wc.hInstance, MAKEINTRESOURCEW(101));
    wc.hCursor = ::LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = L"Nage64D3D11ClassW";
    ::RegisterClassW(&wc);

    HWND hwnd = ::CreateWindowExW(0, wc.lpszClassName, L"N-Age Online 64-bit",
                                  WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
                                  1280, 720, nullptr, nullptr, wc.hInstance, &wd);
    if (!hwnd) return 1;
    ::ShowWindow(hwnd, SW_SHOW);
    ::SetForegroundWindow(hwnd);

    RendererCtx r{};
    wd.r = &r;
    wd.live = live;
    wd.lang_th = lang_th;
    std::string err;
    if (!InitDevice(r, hwnd, 1280, 720, err)) {
        ::MessageBoxA(hwnd, err.c_str(), "D3D11 Init Failed", MB_OK | MB_ICONERROR);
        return 1;
    }
    LoadScene(r, map_path, mesh_paths);
    InitActorModels(r, asset_dir);
    // Load persistent user preferences (camera zoom, day/night lock, BGM, quickbar) from nage64.ini!
    char ini_exe_buf[MAX_PATH]{};
    ::GetModuleFileNameA(nullptr, ini_exe_buf, MAX_PATH);
    const std::string live_ini_path = (std::filesystem::path(ini_exe_buf).parent_path() / "nage64.ini").string();
    {
        ClientIniConfig init_ini{};
        if (LoadClientIni(live_ini_path, init_ini)) {
            wd.audio_on = init_ini.bgm_on;
            wd.sfx_on = init_ini.sfx_on;
            r.bgm_volume = std::clamp(init_ini.bgm_volume, 0, 1000);
            r.shadows_enabled = init_ini.shadows_on;
            r.bloom_enabled = init_ini.bloom_on;
            r.weather_mode = std::clamp(init_ini.weather_mode, 0, 2);
            wd.cam_dist = std::clamp(init_ini.cam_dist, 11.0f, 92.0f);
            wd.cam_dist_target = wd.cam_dist;
            r.time_mode = std::clamp(init_ini.time_mode, 0, 3);
            if (r.time_mode == 1) r.time_of_day = 0.44f;
            else if (r.time_mode == 2) r.time_of_day = 0.73f;
            else if (r.time_mode == 3) r.time_of_day = 0.02f;
            bool has_saved_qb = false;
            for (int qi = 0; qi < 5; ++qi) {
                wd.quick_items[static_cast<size_t>(qi)] = init_ini.quick_items[static_cast<size_t>(qi)];
                if (init_ini.quick_items[static_cast<size_t>(qi)] != 0u) has_saved_qb = true;
            }
            if (has_saved_qb) wd.quick_items_seeded = true;
        }
    }
    StartMapBgm(asset_dir, r.loaded_map_id, wd.audio_on, r.bgm_volume);

    auto prev = std::chrono::steady_clock::now();
    auto fps_t = prev;
    int frames = 0;
    uint32_t last_hits = 0;
    bool cam_snapped = false;
    MSG msg{};
    bool running = true;
    while (running) {
        while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { running = false; break; }
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
        if (!running) break;

        if (wd.resized && wd.new_w > 0 && wd.new_h > 0) {
            wd.resized = false;
            r.rtv.Reset();
            r.hud_tex.Reset();
            r.hud_srv.Reset();
            r.swap->ResizeBuffers(0, wd.new_w, wd.new_h, DXGI_FORMAT_UNKNOWN, 0);
            r.width = wd.new_w;
            r.height = wd.new_h;
            (void)CreateDepthAndTargets(r, false, err);
        }

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::min(0.1f, std::chrono::duration<float>(now - prev).count());
        prev = now;
        r.anim_time += dt;
        if (live) live->TickMovement(dt);
        const float spd = wd.cam.move_speed * ((::GetAsyncKeyState(VK_SHIFT) & 0x8000) ? 4.0f : 1.0f) * dt;
        const float sx = std::sin(wd.cam.yaw), cz = std::cos(wd.cam.yaw);
        if (!wd.typing_chat) {
            if (::GetAsyncKeyState('W') & 0x8000) { wd.cam.x += sx * spd; wd.cam.z += cz * spd; wd.follow_cam = false; }
            if (::GetAsyncKeyState('S') & 0x8000) { wd.cam.x -= sx * spd; wd.cam.z -= cz * spd; wd.follow_cam = false; }
            if (::GetAsyncKeyState('D') & 0x8000) { wd.cam.x += cz * spd; wd.cam.z -= sx * spd; wd.follow_cam = false; }
            if (::GetAsyncKeyState('A') & 0x8000) { wd.cam.x -= cz * spd; wd.cam.z += sx * spd; wd.follow_cam = false; }
            if (::GetAsyncKeyState('E') & 0x8000) wd.cam.y += spd;
            if (::GetAsyncKeyState('Q') & 0x8000) wd.cam.y = std::max(1.0f, wd.cam.y - spd);
        }

        size_t draws = 0, tris = 0;
        const LiveSnapshot snap = live ? live->Snapshot() : LiveSnapshot{};
        if (snap.hit_events > last_hits) {
            last_hits = snap.hit_events;
            wd.hit_flash_t = 0.25f;
            wd.shake_t = 0.14f;
            wd.hitstop_t = 0.04f;
            wd.combo_hits = std::min(999, wd.combo_hits + 1);
            wd.combo_timer = 4.5f;
            PlayHitSfx(asset_dir, wd.sfx_on);
        }
        if (wd.combo_timer > 0.0f) {
            wd.combo_timer = std::max(0.0f, wd.combo_timer - dt);
            if (wd.combo_timer <= 0.0f) wd.combo_hits = 0;
        }
        if (wd.toast_t > 0.0f) {
            wd.toast_t = std::max(0.0f, wd.toast_t - dt);
            if (wd.toast_t <= 0.0f) wd.toast_msg.clear();
        }
        // Thunder storm periodic lightning flashes + real Rain Ambience & Thunder Audio!
        const auto audio_cache_dir = std::filesystem::path(ini_exe_buf).parent_path() / "cache";
        UpdateRainAmbience(audio_cache_dir, r.weather_mode, wd.sfx_on);
        if (r.lightning_flash > 0.0f) r.lightning_flash = std::max(0.0f, r.lightning_flash - dt * 3.2f);
        if (r.weather_mode == 2) {
            wd.storm_cd -= dt;
            if (wd.storm_cd <= 0.0f) {
                r.lightning_flash = 1.0f;
                PlayThunderSfx(audio_cache_dir, wd.sfx_on);
                wd.storm_cd = 6.5f + std::fmod(r.anim_time * 3.7f, 5.5f);
            }
        }
        if (snap.self_moving || wd.atk_swing_t > 0.0f) wd.is_sitting = false;
        if (wd.hitstop_t > 0.0f) {
            wd.hitstop_t = std::max(0.0f, wd.hitstop_t - dt);
        }
        if (wd.shake_t > 0.0f) wd.shake_t = std::max(0.0f, wd.shake_t - dt);
        if (wd.skill_vfx_t > 0.0f) wd.skill_vfx_t = std::max(0.0f, wd.skill_vfx_t - dt);
        if (wd.upgrade_vfx_t > 0.0f) wd.upgrade_vfx_t = std::max(0.0f, wd.upgrade_vfx_t - dt);
        // Smart Auto-Navigator loop: steers cleanly to chosen POI / Portal / NPC until within 5.5m!
        if (live && snap.connected && !snap.is_dead && wd.nav_active) {
            const float ndx = wd.nav_x - snap.self_x, ndz = wd.nav_z - snap.self_z;
            if (ndx * ndx + ndz * ndz <= 30.25f) {
                wd.nav_active = false;
                PlayGameSfx(asset_dir, "11.wav", wd.audio_on);
            } else {
                wd.nav_walk_cd -= dt;
                if (wd.nav_walk_cd <= 0.0f) {
                    live->SendWalk(wd.nav_x, wd.nav_z);
                    wd.nav_walk_cd = 0.85f;
                }
            }
        }
        // Smooth damped mouse-wheel zoom!
        wd.cam_dist += (wd.cam_dist_target - wd.cam_dist) * std::min(1.0f, dt * 11.0f);
        const bool hero_took_hit = (wd.last_self_hp > 0u && snap.self_hp < wd.last_self_hp);
        if (snap.connected) wd.last_self_hp = snap.self_hp;
        // Footsteps are triggered precisely on heel-strike crossings (0.0 & 0.5) of hero_stride_phase below!
        if (!snap.self_moving || snap.is_dead) {
            wd.last_step_half = -1;
        }
        if (snap.connected && snap.self_lv > 0u) {
            if (wd.last_self_lv > 0u && snap.self_lv > wd.last_self_lv) {
                wd.levelup_vfx_t = 3.2f;
                PlayGameSfx(asset_dir, "14.wav", wd.audio_on);
            }
            wd.last_self_lv = snap.self_lv;
        }
        if (wd.levelup_vfx_t > 0.0f) wd.levelup_vfx_t = std::max(0.0f, wd.levelup_vfx_t - dt);
        // Track monster kill SFX (17.wav) when targeted monster HP drops to 0!
        if (snap.target_id != 0u) {
            for (const auto& e : snap.entities) {
                if (e.id != snap.target_id) continue;
                if (wd.last_target_id == e.id && wd.last_target_hp > 0u && e.hp == 0u && e.kind == LiveEntityKind::Monster) {
                    ++wd.kill_streak;
                    wd.combo_timer = 6.0f;
                    PlayGameSfx(asset_dir, "17.wav", wd.sfx_on);
                }
                wd.last_target_id = e.id;
                wd.last_target_hp = e.hp;
                break;
            }
        } else {
            wd.last_target_id = 0u;
            wd.last_target_hp = 0u;
        }
        // Update 3D overhead chat bubbles from incoming chat messages
        if (!snap.recent_chat.empty() && snap.recent_chat.back() != wd.last_seen_chat) {
            wd.last_seen_chat = snap.recent_chat.back();
            const std::string& line = wd.last_seen_chat;
            if (line.rfind("[you] ", 0) == 0) {
                wd.bubbles["__self__"] = {line.substr(6), 5.0f};
            } else if (!line.empty() && line[0] != '[') {
                const size_t col = line.find(": ");
                if (col != std::string::npos && col > 0 && col < 24u) {
                    wd.bubbles[line.substr(0, col)] = {line.substr(col + 2), 5.0f};
                    PlayGameSfx(asset_dir, "13.wav", wd.audio_on);
                }
            }
        }
        for (auto it = wd.bubbles.begin(); it != wd.bubbles.end(); ) {
            it->second.ttl -= dt;
            if (it->second.ttl <= 0.0f) it = wd.bubbles.erase(it);
            else ++it;
        }
        if (wd.hit_flash_t > 0.0f) wd.hit_flash_t = std::max(0.0f, wd.hit_flash_t - dt);
        if (wd.atk_swing_t > 0.0f) wd.atk_swing_t = std::max(0.0f, wd.atk_swing_t - dt);
        if (wd.walk_ring_t > 0.0f) wd.walk_ring_t = std::max(0.0f, wd.walk_ring_t - dt);
        for (float& cd : wd.skill_cd) if (cd > 0.0f) cd = std::max(0.0f, cd - dt);
        // Hold-LMB continuous smooth ground steering
        if (live && snap.connected && !snap.is_dead && wd.lmb_held) {
            wd.lmb_walk_cd -= dt;
            if (wd.lmb_walk_cd <= 0.0f) {
                float wx = 0.0f, wz = 0.0f;
                if (ScreenPointToGround(wd, wd.lmb_mx, wd.lmb_my, wx, wz)) {
                    ResolveObstacleCollision(wx, wz, r.map_half_w * 2.0f, r.map_half_h * 2.0f, r.obstacles, 0.8f);
                    wd.walk_ring_x = wx; wd.walk_ring_z = wz; wd.walk_ring_t = 0.8f;
                    live->SendWalk(wx, wz);
                }
                wd.lmb_walk_cd = 0.16f;
            }
        }
        // Auto-seed Quickbar [1]..[5] with usable potions/consumables found in Bag
        if (live && snap.connected && !wd.quick_items_seeded) {
            wd.quick_items_seeded = true;
            int qi = 0;
            for (const auto& sl : snap.bag) {
                if (sl.id == 0u || qi >= 5) continue;
                const bool is_usable = (r.item_usable.count(sl.id) && r.item_usable[sl.id]);
                if (!is_usable) continue;
                bool dup = false;
                for (int k = 0; k < qi; ++k) if (wd.quick_items[static_cast<size_t>(k)] == sl.id) dup = true;
                if (!dup) wd.quick_items[static_cast<size_t>(qi++)] = sl.id;
            }
        }
        // Auto-walk & interact with clicked NPC upon reaching range
        if (live && snap.connected && !snap.is_dead && wd.interact_npc_id != 0u) {
            const LiveEntity* npc = nullptr;
            for (const auto& e : snap.entities) {
                if (e.id == wd.interact_npc_id && e.kind == LiveEntityKind::Npc) { npc = &e; break; }
            }
            if (!npc) {
                wd.interact_npc_id = 0u;
            } else {
                const float dx = npc->x - snap.self_x, dz = npc->z - snap.self_z;
                if (dx * dx + dz * dz <= 56.0f) {
                    const uint32_t nid = wd.interact_npc_id;
                    const bool is_st = wd.interact_npc_station;
                    wd.interact_npc_id = 0u;
                    if (is_st) live->SendOpenStation(nid);
                    else live->SendOpenShop(nid);
                    PlayGameSfx(asset_dir, "11.wav", wd.audio_on);
                } else {
                    wd.interact_walk_cd -= dt;
                    if (wd.interact_walk_cd <= 0.0f) {
                        live->SendWalk(npc->x, npc->z);
                        wd.interact_walk_cd = 0.6f;
                    }
                }
            }
        }
        // Auto-pickup clicked ground drop upon arrival
        if (live && snap.connected && !snap.is_dead && wd.interact_pickup_pending) {
            const float dx = wd.pickup_target_x - snap.self_x, dz = wd.pickup_target_z - snap.self_z;
            if (dx * dx + dz * dz <= 49.0f) {
                wd.interact_pickup_pending = false;
                live->SendPickUpNearest();
                PlayGameSfx(asset_dir, "11.wav", wd.audio_on);
            }
        }
        // Toggleable [Z] Auto-Hunt / Auto-Potion / Auto-Loot Bot!
        if (wd.auto_bot_cd > 0.0f) wd.auto_bot_cd = std::max(0.0f, wd.auto_bot_cd - dt);
        if (wd.auto_pot_cd > 0.0f) wd.auto_pot_cd = std::max(0.0f, wd.auto_pot_cd - dt);
        if (live && snap.connected && wd.auto_hunt) {
            if (snap.is_dead) {
                wd.auto_hunt = false;
                wd.chase_target_id = 0u;
            } else {
                // 1) Auto-Potion when HP drops below 58%
                if (snap.self_max_hp > 0u && snap.self_hp * 100u < snap.self_max_hp * 58u && wd.auto_pot_cd <= 0.0f) {
                    bool drank = false;
                    for (int q = 0; q < 5 && !drank; ++q) drank = UseQuickbarSlot(wd, q);
                    if (!drank) {
                        for (uint8_t b = 0; b < 18u; ++b) {
                            const uint16_t iid = snap.bag[b].id;
                            if (iid != 0u && r.item_usable.count(iid) && r.item_usable[iid]) {
                                live->SendUseBagSlot(b);
                                PlayGameSfx(asset_dir, "12.wav", wd.audio_on);
                                drank = true;
                                break;
                            }
                        }
                    }
                    wd.auto_pot_cd = 1.6f;
                }
                // 2) Auto-Loot nearby drops within 14m
                bool busy_looting = false;
                if (wd.chase_target_id == 0u && !snap.ground_drops.empty()) {
                    float best_d2 = 14.0f * 14.0f;
                    const GroundDropView* near_d = nullptr;
                    for (const auto& d : snap.ground_drops) {
                        const float dx = d.x - snap.self_x, dz = d.z - snap.self_z;
                        const float d2 = dx * dx + dz * dz;
                        if (d2 < best_d2) { best_d2 = d2; near_d = &d; }
                    }
                    if (near_d && wd.auto_bot_cd <= 0.0f) {
                        busy_looting = true;
                        if (best_d2 <= 42.0f) {
                            live->SendPickUpNearest();
                            PlayGameSfx(asset_dir, "11.wav", wd.audio_on);
                            wd.auto_bot_cd = 0.55f;
                        } else {
                            live->SendWalk(near_d->x, near_d->z);
                            wd.auto_bot_cd = 0.65f;
                        }
                    }
                }
                // 3) Auto-Target nearest living monster within 55m & cast F1 skill when in melee range!
                if (!busy_looting && wd.chase_target_id == 0u && wd.auto_bot_cd <= 0.0f) {
                    float best_d2 = 55.0f * 55.0f;
                    uint32_t best_id = 0u;
                    for (const auto& e : snap.entities) {
                        if (e.kind != LiveEntityKind::Monster) continue;
                        if (e.max_hp > 0u && e.hp == 0u) continue;
                        const float dx = e.x - snap.self_x, dz = e.z - snap.self_z;
                        const float d2 = dx * dx + dz * dz;
                        if (d2 < best_d2) { best_d2 = d2; best_id = e.id; }
                    }
                    if (best_id != 0u) {
                        live->SelectTarget(best_id);
                        wd.chase_target_id = best_id;
                        wd.chase_walk_cd = 0.0f;
                        wd.auto_atk_cd = 0.0f;
                        wd.auto_bot_cd = 0.35f;
                    }
                } else if (wd.chase_target_id != 0u && wd.skill_cd[0] <= 0.0f && wd.auto_bot_cd <= 0.0f) {
                    for (const auto& e : snap.entities) {
                        if (e.id != wd.chase_target_id) continue;
                        const float dx = e.x - snap.self_x, dz = e.z - snap.self_z;
                        if (dx * dx + dz * dz <= 32.0f) {
                            live->CastSkillSlot(1);
                            wd.skill_cd[0] = 3.2f;
                            wd.skill_vfx_t = 0.72f;
                            wd.skill_vfx_kind = (snap.base_skill == 2u) ? 1 : ((snap.base_skill == 5u) ? 2 : ((snap.base_skill == 6u) ? 3 : 0));
                            wd.atk_swing_t = 0.35f;
                            PlayGameSfx(asset_dir, "10.wav", wd.audio_on);
                            wd.auto_bot_cd = 0.8f;
                        }
                        break;
                    }
                }
            }
        }
        // Real N-Age click-to-chase & auto-attack loop
        if (live && snap.connected && !snap.is_dead && wd.chase_target_id != 0u) {
            const LiveEntity* tgt = nullptr;
            for (const auto& e : snap.entities) {
                if (e.id == wd.chase_target_id && e.kind == LiveEntityKind::Monster) { tgt = &e; break; }
            }
            if (!tgt || (tgt->max_hp > 0u && tgt->hp == 0u)) {
                wd.chase_target_id = 0u;
            } else {
                const float dx = tgt->x - snap.self_x, dz = tgt->z - snap.self_z;
                const float dist = std::sqrt(dx * dx + dz * dz);
                if (dist > 3.8f) {
                    wd.chase_walk_cd -= dt;
                    if (wd.chase_walk_cd <= 0.0f) {
                        live->SendWalk(tgt->x, tgt->z);
                        wd.chase_walk_cd = 0.45f;
                    }
                } else {
                    wd.auto_atk_cd -= dt;
                    if (wd.auto_atk_cd <= 0.0f) {
                        wd.atk_swing_t = 0.35f;
                        live->SendAttack(wd.chase_target_id);
                        wd.auto_atk_cd = 0.95f;
                    }
                }
            }
        }
        if (live && snap.connected && snap.self_map != 0u && snap.self_map != r.loaded_map_id) {
            const auto new_map = asset_dir / "map" / MapIdToFilename(snap.self_map);
            std::error_code ec;
            if (std::filesystem::exists(new_map, ec)) {
                r.meshes.clear();
                r.minimap_bgra.clear();
                LoadScene(r, new_map, {});
                r.loaded_map_id = snap.self_map;
                StartMapBgm(asset_dir, r.loaded_map_id, wd.audio_on, r.bgm_volume);
                cam_snapped = false;
            }
            if (snap.pending_travel_ready_op != 0u) live->SendMapReady();
        }
        // Auto-trigger portal box when player walks inside it (2s cooldown).
        static auto last_portal_t = std::chrono::steady_clock::now() - std::chrono::seconds(5);
        if (live && snap.connected && !snap.is_dead &&
            std::chrono::duration<float>(now - last_portal_t).count() > 2.5f) {
            for (const auto& pb : r.portals) {
                if (pb.map == snap.self_map &&
                    snap.self_x >= pb.min_x && snap.self_x <= pb.max_x &&
                    snap.self_z >= pb.min_z && snap.self_z <= pb.max_z) {
                    last_portal_t = now;
                    live->SendUsePortal(pb.no);
                    break;
                }
            }
        }
        if (live && snap.connected && (!cam_snapped || wd.follow_cam)) {
            const float px = snap.self_x - r.map_half_w;
            const float pz = snap.self_z - r.map_half_h;
            const float pitch_abs = std::clamp(-wd.cam.pitch, 0.15f, 1.25f);
            float eff_dist = wd.cam_dist;
            while (eff_dist > 8.5f) {
                const float h = eff_dist * std::cos(pitch_abs);
                const float cxw = snap.self_x - std::sin(wd.cam.yaw) * h;
                const float czw = snap.self_z - std::cos(wd.cam.yaw) * h;
                if (!SegmentHitsOccluder(snap.self_x, snap.self_z, cxw, czw, r.cam_occluders, 3.0f)) break;
                eff_dist -= 1.8f;
            }
            const float hdist = eff_dist * std::cos(pitch_abs);
            const float shake_j = (wd.shake_t > 0.0f) ? (std::sin(r.anim_time * 95.0f) * 0.24f * (wd.shake_t / 0.14f)) : 0.0f;
            const float tx_cam = px - std::sin(wd.cam.yaw) * hdist + shake_j;
            const float tz_cam = pz - std::cos(wd.cam.yaw) * hdist - shake_j * 0.5f;
            const float ty_cam = std::max(3.5f, 2.2f + eff_dist * std::sin(pitch_abs) + std::fabs(shake_j) * 0.35f);
            if (!cam_snapped) {
                wd.cam.x = tx_cam; wd.cam.y = ty_cam; wd.cam.z = tz_cam;
                cam_snapped = true;
            } else {
                // Silky spring-damped MMO follow camera (instant snap only on huge map teleport > 25u)
                const float d2 = (tx_cam - wd.cam.x) * (tx_cam - wd.cam.x) + (tz_cam - wd.cam.z) * (tz_cam - wd.cam.z);
                const float alpha = (d2 > 625.0f) ? 1.0f : std::min(1.0f, dt * 13.5f);
                wd.cam.x += (tx_cam - wd.cam.x) * alpha;
                wd.cam.y += (ty_cam - wd.cam.y) * alpha;
                wd.cam.z += (tz_cam - wd.cam.z) * alpha;
            }
        }
        // Smooth continuous human turning + stride-locked animation + heel-strike footsteps for hero & all entities!
        if (live && snap.connected) {
            float want_yaw = static_cast<float>(snap.self_dir & 31u) * (6.2831853f / 32.0f) + 3.14159265f;
            if (snap.self_moving) {
                const float dx = snap.self_tx - snap.self_x;
                const float dz = snap.self_tz - snap.self_z;
                if (dx * dx + dz * dz > 0.04f) want_yaw = std::atan2(dx, dz) + 3.14159265f;
            }
            if (!wd.smooth_yaw_init) {
                wd.smooth_yaw = want_yaw;
                wd.smooth_yaw_init = true;
            } else {
                float diff = want_yaw - wd.smooth_yaw;
                while (diff > 3.14159265f) diff -= 6.2831853f;
                while (diff < -3.14159265f) diff += 6.2831853f;
                wd.smooth_yaw += diff * std::min(1.0f, dt * 14.0f);
            }
            // Distance-driven stride-locked walk/run animation phase (ZERO foot-skating!)
            if (!wd.hero_pos_init) {
                wd.last_hero_x = snap.self_x;
                wd.last_hero_z = snap.self_z;
                wd.hero_pos_init = true;
            } else {
                const float ds = std::hypot(snap.self_x - wd.last_hero_x, snap.self_z - wd.last_hero_z);
                wd.last_hero_x = snap.self_x;
                wd.last_hero_z = snap.self_z;
                if (snap.self_moving && ds > 1e-4f && ds < 6.0f) {
                    const float stride_len = snap.self_run_mode ? 5.90f : 3.54f;
                    wd.hero_stride_phase = std::fmod(wd.hero_stride_phase + ds / stride_len, 1.0f);
                    const int half = (wd.hero_stride_phase >= 0.5f) ? 1 : 0;
                    if (!snap.is_dead && half != wd.last_step_half) {
                        wd.last_step_half = half;
                        PlayGameSfx(asset_dir, "0.wav", wd.audio_on);
                    }
                }
            }
            // Smooth turning & stride-locked walk phase for every visible NPC, monster & other player!
            for (const auto& e : snap.entities) {
                auto& ea = wd.entity_anims[e.id];
                float eyaw = static_cast<float>(e.dir & 31u) * (6.2831853f / 32.0f) + 3.14159265f;
                if (e.moving) {
                    const float edx = e.tx - e.x, edz = e.tz - e.z;
                    if (edx * edx + edz * edz > 0.04f) eyaw = std::atan2(edx, edz) + 3.14159265f;
                }
                if (!ea.init) {
                    ea.yaw = eyaw; ea.last_x = e.x; ea.last_z = e.z;
                    ea.stride = static_cast<float>(e.id % 16u) / 16.0f;
                    ea.last_hp = e.hp;
                    ea.init = true;
                } else {
                    float ediff = eyaw - ea.yaw;
                    while (ediff > 3.14159265f) ediff -= 6.2831853f;
                    while (ediff < -3.14159265f) ediff += 6.2831853f;
                    ea.yaw += ediff * std::min(1.0f, dt * 11.0f);
                    const float eds = std::hypot(e.x - ea.last_x, e.z - ea.last_z);
                    ea.last_x = e.x; ea.last_z = e.z;
                    if (e.moving && eds > 1e-4f && eds < 6.0f) {
                        const float estr = (e.kind == LiveEntityKind::Player && e.speed >= 5.5f) ? 5.6f : 3.6f;
                        ea.stride = std::fmod(ea.stride + eds / estr, 1.0f);
                    }
                    if (ea.atk_t > 0.0f) ea.atk_t = std::max(0.0f, ea.atk_t - dt);
                    if (ea.flinch_t > 0.0f) ea.flinch_t = std::max(0.0f, ea.flinch_t - dt);
                    if (e.kind == LiveEntityKind::Monster) {
                        if (ea.last_hp > 0u && e.hp < ea.last_hp) {
                            ea.flinch_t = 0.28f;
                        }
                        if (hero_took_hit && e.hp > 0u) {
                            const float mdx = e.x - snap.self_x, mdz = e.z - snap.self_z;
                            if (mdx * mdx + mdz * mdz < 12.0f * 12.0f) ea.atk_t = 0.35f;
                        }
                    }
                    ea.last_hp = e.hp;
                }
                if (e.kind == LiveEntityKind::Player) {
                    const bool r_female = ((e.model % 2u) == 1u) && r.female_rig.loaded;
                    const LiveCharacterRig& rrig = r_female ? r.female_rig : r.male_rig;
                    if (rrig.loaded && rrig.sqb.size() >= 16u) {
                        auto rlerp = [&](size_t ci, float u) {
                            const float s = static_cast<float>(rrig.sqb[ci].start);
                            const float en = static_cast<float>(rrig.sqb[ci].end);
                            return s + (en > s ? (en - s) : 0.0f) * std::clamp(u, 0.0f, 0.9999f);
                        };
                        int rstate = 0;
                        float rf = static_cast<float>(rrig.sqb[0].start);
                        if (ea.atk_t > 0.0f) {
                            rstate = 5;
                            rf = rlerp(15u, std::clamp(1.0f - (ea.atk_t / 0.35f), 0.0f, 0.999f));
                        } else if (e.moving) {
                            const bool run = (e.speed >= 5.5f);
                            rstate = run ? 4 : 2;
                            rf = rlerp(run ? 10u : 9u, ea.stride);
                        } else {
                            rstate = 0;
                            rf = rlerp(0u, std::fmod(r.anim_time * 0.72f + static_cast<float>(e.id % 7u) * 0.14f, 1.0f));
                        }
                        if (ea.anim_state < 0) {
                            ea.anim_state = rstate; ea.prev_frame = rf; ea.cur_frame = rf; ea.blend_w = 1.0f;
                        } else if (rstate != ea.anim_state) {
                            ea.prev_frame = ea.cur_frame; ea.anim_state = rstate; ea.blend_w = 0.0f; ea.cur_frame = rf;
                        } else {
                            ea.cur_frame = rf;
                            ea.blend_w = std::min(1.0f, ea.blend_w + dt / 0.14f);
                        }
                    }
                }
            }
        }
        // Advance Day/Night atmospheric cycle (~8 min/day in Auto mode, or locked via [F8])
        if (r.time_mode == 0) {
            r.time_of_day = std::fmod(r.time_of_day + dt / 480.0f, 1.0f);
        }
        // Compute continuous 60/144 FPS SLERP target frame + smooth 0.14s pose cross-fade for Hero!
        HeroBlendAnim hero_blend{};
        if (live && snap.connected) {
            const bool hero_female = ((snap.self_char_no % 2u) == 1u) && r.female_rig.loaded;
            const LiveCharacterRig& rig = hero_female ? r.female_rig : r.male_rig;
            if (rig.loaded && rig.sqb.size() >= 16u) {
                const bool armed = (snap.equip[2].id != 0u);
                int want_state = 0;
                float target_f = static_cast<float>(rig.sqb[0].start);
                auto range_lerp = [&](size_t clip_idx, float u) {
                    const float s = static_cast<float>(rig.sqb[clip_idx].start);
                    const float e = static_cast<float>(rig.sqb[clip_idx].end);
                    return s + (e > s ? (e - s) : 0.0f) * std::clamp(u, 0.0f, 0.9999f);
                };
                if (snap.is_dead) {
                    want_state = 6;
                    target_f = static_cast<float>(rig.sqb[3].end);
                } else if (wd.skill_vfx_t > 0.25f && rig.sqb.size() >= 17u) {
                    want_state = 7;
                    const float prog = std::clamp(1.0f - ((wd.skill_vfx_t - 0.25f) / 0.47f), 0.0f, 0.999f);
                    target_f = range_lerp(16u, prog);
                } else if (wd.atk_swing_t > 0.0f) {
                    want_state = 5;
                    const float prog = std::clamp(1.0f - (wd.atk_swing_t / 0.35f), 0.0f, 0.999f);
                    target_f = range_lerp(15u, prog);
                } else if (snap.self_moving) {
                    if (snap.self_run_mode) {
                        want_state = armed ? 4 : 3;
                        target_f = range_lerp(armed ? 10u : 8u, wd.hero_stride_phase);
                    } else {
                        want_state = armed ? 2 : 1;
                        target_f = range_lerp(armed ? 9u : 7u, wd.hero_stride_phase);
                    }
                } else {
                    want_state = 0;
                    target_f = range_lerp(0u, std::fmod(r.anim_time * 0.72f, 1.0f));
                }
                if (wd.hero_anim_state < 0) {
                    wd.hero_anim_state = want_state;
                    wd.hero_prev_frame = target_f;
                    wd.hero_cur_frame = target_f;
                    wd.hero_blend_w = 1.0f;
                } else if (want_state != wd.hero_anim_state) {
                    wd.hero_prev_frame = wd.hero_cur_frame;
                    wd.hero_anim_state = want_state;
                    wd.hero_blend_w = 0.0f;
                    wd.hero_cur_frame = target_f;
                } else {
                    wd.hero_cur_frame = target_f;
                    wd.hero_blend_w = std::min(1.0f, wd.hero_blend_w + dt / 0.14f);
                }
                hero_blend.active = true;
                hero_blend.frame_a = wd.hero_prev_frame;
                hero_blend.frame_b = wd.hero_cur_frame;
                hero_blend.blend_w = wd.hero_blend_w;
            }
        }
        float low_hp_pulse = 0.0f;
        if (live && snap.connected && !snap.is_dead && snap.self_max_hp > 0u &&
            snap.self_hp * 100u < snap.self_max_hp * 30u) {
            const float sev = std::clamp(1.0f - (static_cast<float>(snap.self_hp) / (static_cast<float>(snap.self_max_hp) * 0.30f)), 0.2f, 1.0f);
            low_hp_pulse = sev * (0.55f + 0.45f * std::sin(r.anim_time * 6.5f));
        }
        RenderFrame(r, wd.cam, draws, tris, live ? &snap : nullptr, wd.atk_swing_t,
                    wd.walk_ring_t, wd.walk_ring_x, wd.walk_ring_z, wd.levelup_vfx_t, wd.hit_flash_t,
                    wd.smooth_yaw_init, wd.smooth_yaw, wd.hero_stride_phase, &wd.entity_anims, &hero_blend,
                    wd.skill_vfx_t, wd.skill_vfx_kind, wd.upgrade_vfx_t, wd.nav_active, wd.nav_x, wd.nav_z,
                    low_hp_pulse, wd.vehicle_idx, wd.is_sitting);
        if (live && snap.connected) {
            const bool alt_held = (::GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
            std::vector<std::pair<std::string, std::string>> active_bubbles;
            active_bubbles.reserve(wd.bubbles.size());
            for (const auto& [spk, be] : wd.bubbles) active_bubbles.emplace_back(spk, be.text);
            const HudFlags hf{wd.typing_chat, wd.show_bag, wd.show_stats, wd.show_skills,
                              wd.show_party, wd.show_bank, wd.show_trade, wd.show_pshop,
                              wd.show_upgrade, wd.show_union, wd.show_esc, wd.show_debug, wd.audio_on,
                              wd.modal_kind, wd.modal_buf, wd.walk_ring_t, wd.walk_ring_x, wd.walk_ring_z,
                              wd.hit_flash_t, wd.hover_mx, wd.hover_my, wd.drag_kind, wd.drag_index, wd.skill_cd,
                              wd.lang_th, wd.fullscreen, wd.quick_items, wd.levelup_vfx_t, alt_held, wd.show_worldmap,
                              wd.chat_tab, std::move(active_bubbles), wd.auto_hunt,
                              wd.nav_active, wd.nav_x, wd.nav_z, wd.nav_label,
                              wd.sfx_on, wd.combo_hits, wd.kill_streak, wd.toast_msg,
                              wd.vehicle_idx, wd.is_sitting, wd.show_gm};
            CompositeHudD3D11(r, snap, wd.chat_buf, hf);
        }
        // [F11] Full-Res Live Screenshot capture -> <exe_dir>\Screenshots\Nage64_YYYYMMDD_HHMMSS.bmp!
        if (wd.capture_screenshot) {
            wd.capture_screenshot = false;
            ComPtr<ID3D11Texture2D> back;
            if (r.swap && SUCCEEDED(r.swap->GetBuffer(0, IID_PPV_ARGS(&back)))) {
                D3D11_TEXTURE2D_DESC sd{};
                back->GetDesc(&sd);
                sd.Usage = D3D11_USAGE_STAGING;
                sd.BindFlags = 0;
                sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                sd.MiscFlags = 0;
                ComPtr<ID3D11Texture2D> stg;
                if (SUCCEEDED(r.dev->CreateTexture2D(&sd, nullptr, &stg))) {
                    r.ctx->CopyResource(stg.Get(), back.Get());
                    D3D11_MAPPED_SUBRESOURCE mp{};
                    if (SUCCEEDED(r.ctx->Map(stg.Get(), 0, D3D11_MAP_READ, 0, &mp))) {
                        const auto ss_dir = std::filesystem::path(ini_exe_buf).parent_path() / "Screenshots";
                        std::error_code ec;
                        std::filesystem::create_directories(ss_dir, ec);
                        SYSTEMTIME st_now{};
                        ::GetLocalTime(&st_now);
                        char fname[64]{};
                        std::snprintf(fname, sizeof(fname), "Nage64_%04u%02u%02u_%02u%02u%02u.bmp",
                                      st_now.wYear, st_now.wMonth, st_now.wDay,
                                      st_now.wHour, st_now.wMinute, st_now.wSecond);
                        size_t nbg = 0;
                        if (WriteBmp24(ss_dir / fname, sd.Width, sd.Height,
                                       static_cast<const uint8_t*>(mp.pData), mp.RowPitch, nbg)) {
                            wd.toast_msg = std::string(wd.lang_th ? "บันทึกภาพแล้ว: Screenshots\\" : "Saved: Screenshots\\") + fname;
                            wd.toast_t = 3.2f;
                            PlayGameSfx(asset_dir, "11.wav", wd.sfx_on);
                        }
                        r.ctx->Unmap(stg.Get(), 0);
                    }
                }
            }
        }
        r.swap->Present(1, 0);
        ++frames;
        if (std::chrono::duration<float>(now - fps_t).count() >= 0.5f) {
            char title[320]{};
            if (live) {
                if (wd.show_debug) {
                    std::snprintf(title, sizeof(title),
                                  "N-Age Online 64-bit [DEBUG] | %s char=%s lv=%u hp=%u ents=%zu | tris=%zu FPS=%d",
                                  snap.status.c_str(), snap.self_name.c_str(), snap.self_lv, snap.self_hp,
                                  snap.entities.size(), tris, frames * 2);
                } else {
                    std::snprintf(title, sizeof(title),
                                  "N-Age Online 64-bit — %s | %s (Lv.%u)",
                                  MapIdToDisplayName(snap.self_map, wd.lang_th),
                                  snap.self_name.empty() ? "Connecting..." : snap.self_name.c_str(),
                                  snap.self_lv);
                }
            } else {
                std::snprintf(title, sizeof(title),
                              "N-Age Online 64-bit | %s | FPS=%d",
                              asset_dir.filename().string().c_str(), frames * 2);
            }
            const int wlen = ::MultiByteToWideChar(CP_UTF8, 0, title, -1, nullptr, 0);
            if (wlen > 0) {
                std::wstring wtitle(static_cast<size_t>(wlen), L'\0');
                ::MultiByteToWideChar(CP_UTF8, 0, title, -1, wtitle.data(), wlen);
                ::SetWindowTextW(hwnd, wtitle.c_str());
            } else {
                ::SetWindowTextA(hwnd, title);
            }
            frames = 0;
            fps_t = now;
        }
    }
    // Save persistent user settings (zoom, day/night mode, BGM, language, quickbar) to nage64.ini on exit!
    {
        ClientIniConfig save_ini{};
        LoadClientIni(live_ini_path, save_ini);
        save_ini.bgm_on = wd.audio_on;
        save_ini.sfx_on = wd.sfx_on;
        save_ini.bgm_volume = r.bgm_volume;
        save_ini.shadows_on = r.shadows_enabled;
        save_ini.bloom_on = r.bloom_enabled;
        save_ini.weather_mode = r.weather_mode;
        save_ini.lang = wd.lang_th ? "th" : "en";
        save_ini.cam_dist = wd.cam_dist_target;
        save_ini.time_mode = r.time_mode;
        save_ini.quick_items = wd.quick_items;
        (void)SaveClientIni(live_ini_path, save_ini);
    }
    ::mciSendStringA("close nage_rain", nullptr, 0, nullptr);
    ::mciSendStringA("close nage_bgm", nullptr, 0, nullptr);
    r = RendererCtx{};
    wd.r = nullptr;
    if (::IsWindow(hwnd)) ::DestroyWindow(hwnd);
    DrainQuitMessages();
    return 0;
}

RenderTestResult RunD3D11OffscreenTest(
    const std::filesystem::path& map_path,
    const std::vector<std::filesystem::path>& mesh_paths,
    const std::filesystem::path& out_bmp,
    uint32_t width,
    uint32_t height,
    const LiveSnapshot* live_snap,
    bool show_panels,
    bool lang_th,
    float time_of_day_override,
    int weather_override
) {
    RenderTestResult res{};
    res.width = width;
    res.height = height;
    RendererCtx r{};
    if (time_of_day_override >= 0.0f) {
        r.time_of_day = time_of_day_override;
        r.time_mode = 3;
    }
    r.weather_mode = std::clamp(weather_override, 0, 2);
    if (r.weather_mode == 2) r.lightning_flash = 0.35f;
    if (!InitDevice(r, nullptr, width, height, res.error)) return res;
    res.using_warp = r.using_warp;
    const auto asset_dir = map_path.parent_path().parent_path();
    LoadScene(r, map_path, mesh_paths);
    InitActorModels(r, asset_dir);
    res.textures_uploaded = r.textures_uploaded;
    if (r.meshes.empty()) {
        res.error = "no terrain or mesh geometry loaded";
        return res;
    }

    CameraState cam{};
    if (live_snap != nullptr && live_snap->connected) {
        // Pick the clearest unobstructed 3/4 action camera angle around the hero (no tree in face!).
        const float px = live_snap->self_x - r.map_half_w;
        const float pz = live_snap->self_z - r.map_half_h;
        float best_x = px + 9.0f, best_z = pz - 12.0f, best_y = 9.5f;
        bool found_clear = false;
        for (float dist : {15.0f, 11.5f, 8.5f}) {
            for (int k = 0; k < 16; ++k) {
                const float ang = static_cast<float>(k) * (6.2831853f / 16.0f);
                const float cxw = live_snap->self_x + std::sin(ang) * dist;
                const float czw = live_snap->self_z + std::cos(ang) * dist;
                if (!SegmentHitsOccluder(live_snap->self_x, live_snap->self_z, cxw, czw, r.cam_occluders, 2.5f)) {
                    best_x = cxw - r.map_half_w;
                    best_z = czw - r.map_half_h;
                    best_y = (dist > 12.0f) ? 9.5f : 7.2f;
                    found_clear = true;
                    break;
                }
            }
            if (found_clear) break;
        }
        cam.x = best_x;
        cam.y = best_y;
        cam.z = best_z;
        const float horiz = std::sqrt((px - cam.x) * (px - cam.x) + (pz - cam.z) * (pz - cam.z));
        cam.yaw = std::atan2(px - cam.x, pz - cam.z);
        cam.pitch = -std::atan2(cam.y - 2.0f, std::max(1.0f, horiz));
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
    RenderFrame(r, cam, res.draw_calls, res.triangles, live_snap, live_snap ? 0.22f : 0.0f,
                live_snap ? 0.5f : 0.0f, live_snap ? (live_snap->self_x + 3.0f) : 0.0f,
                live_snap ? (live_snap->self_z + 2.0f) : 0.0f);
    if (live_snap != nullptr && live_snap->connected) {
        std::array<uint16_t, 5> demo_quick{};
        int qi = 0;
        for (const auto& sl : live_snap->bag) {
            if (sl.id != 0u && qi < 5) demo_quick[static_cast<size_t>(qi++)] = sl.id;
        }
        const HudFlags hf{false, show_panels, show_panels, show_panels, show_panels, show_panels,
                          show_panels, show_panels, show_panels, show_panels, false, false, true, 0, "",
                          0.5f, live_snap->self_x + 3.0f, live_snap->self_z + 2.0f, 0.2f,
                          show_panels ? 985 : -1, show_panels ? 420 : -1, 0, -1, {0.0f, 1.3f, 0.0f, 0.0f, 0.0f},
                          lang_th, false, demo_quick, 0.0f, true, false, 0, {}};
        CompositeHudD3D11(r, *live_snap, "", hf);
    }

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

namespace {

struct DxLobbyState {
    int screen = 0;       // 0=LOGIN, 1=CHARSEL
    int focus_field = 0;  // 0=user, 1=pass, 2=host, 3=new_name
    bool show_settings = false;
    bool accepted = false;
    bool quit = false;
    bool spin_drag = false;
    int last_mx = 0;
    float spin_yaw = 0.35f;
    int selected_slot = 0; // 0..3
    int new_class = 0;     // 0=Martial,1=Brandish,2=Chakra,3=Prana
    int new_gender = 0;    // 0=Male, 1=Female
    int new_outfit = 0;    // 0..3 3D preview outfit
    std::string ini_path;
    std::string ver_tag;
    std::string status_msg;
    std::string user_buf;
    std::string pass_buf;
    std::string host_buf;
    std::string new_name_buf;
    ClientIniConfig ini{};
    ConnectConfig cfg{};
    std::vector<CharSlotSummary> chars;
    // Hitboxes (1280x720 logical coordinates)
    RECT rc_user{}, rc_pass{}, rc_host{}, rc_preset_local{}, rc_preset_lan{}, rc_preset_online{}, rc_saveid{}, rc_lang{}, rc_login{}, rc_settings{}, rc_exit{};
    RECT rc_slots[4]{};
    RECT rc_new_name{}, rc_gender{}, rc_outfit{}, rc_class{}, rc_create{}, rc_delete{}, rc_back{}, rc_play{};
};

static bool DxLobbyFetch(DxLobbyState& st) {
    st.cfg.host = st.host_buf;
    st.cfg.login_port = st.ini.login_port;
    st.cfg.agent_port = st.ini.agent_port;
    st.cfg.user = st.user_buf;
    st.cfg.password = st.pass_buf;
    st.ini.host = st.host_buf;
    st.ini.last_user = st.user_buf;
    SaveClientIni(st.ini_path, st.ini);
    std::string err;
    st.chars.clear();
    if (!LoginFetchChars(st.cfg, st.chars, err)) {
        st.status_msg = (st.ini.lang == "th" ? "เชื่อมต่อไม่สำเร็จ: " : "Login error: ") + err;
        return false;
    }
    st.status_msg = (st.ini.lang == "th" ? "เชื่อมต่อสำเร็จ! พบตัวละคร " : "Connected! Characters: ") +
                    std::to_string(st.chars.size());
    bool sel_occupied = false;
    for (const auto& c : st.chars) {
        if (c.slot == static_cast<uint8_t>(st.selected_slot + 1)) { sel_occupied = true; break; }
    }
    if (!sel_occupied && !st.chars.empty()) {
        st.selected_slot = std::clamp(static_cast<int>(st.chars.front().slot) - 1, 0, 3);
    }
    st.screen = 1;
    st.focus_field = 3;
    return true;
}

static bool DxLobbyTryPlay(DxLobbyState& st) {
    const uint8_t slot = static_cast<uint8_t>(std::clamp(st.selected_slot + 1, 1, 4));
    bool has_char = false;
    for (const auto& c : st.chars) {
        if (c.slot == slot) { has_char = true; break; }
    }
    if (!has_char) {
        st.status_msg = (st.ini.lang == "th")
                            ? "ช่องนี้ยังว่างอยู่ กรุณาเลือกช่องที่มีตัวละคร หรือกดสร้างตัวละคร"
                            : "Selected slot is empty — pick a character or click Create";
        return false;
    }
    st.cfg.host = st.host_buf;
    st.cfg.login_port = st.ini.login_port;
    st.cfg.agent_port = st.ini.agent_port;
    st.cfg.user = st.user_buf;
    st.cfg.password = st.pass_buf;
    st.cfg.slot = slot;
    st.accepted = true;
    return true;
}

LRESULT CALLBACK DxLobbyProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<DxLobbyState*>(::GetWindowLongPtrA(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE:
        ::SetWindowLongPtrA(hwnd, GWLP_USERDATA,
                            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTA*>(lp)->lpCreateParams));
        return 0;
    case WM_LBUTTONDOWN:
        if (!st) return 0;
        {
            const POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            if (st->screen == 0) {
                if (::PtInRect(&st->rc_user, pt)) st->focus_field = 0;
                else if (::PtInRect(&st->rc_pass, pt)) st->focus_field = 1;
                else if (st->show_settings && ::PtInRect(&st->rc_host, pt)) st->focus_field = 2;
                else if (::PtInRect(&st->rc_preset_local, pt)) {
                    st->host_buf = "127.0.0.10";
                    st->ini.host = st->host_buf;
                    SaveClientIni(st->ini_path, st->ini);
                    st->status_msg = (st->ini.lang == "th") ? "โปรไฟล์: เครื่องนี้ (127.0.0.10)" : "Profile: Local (127.0.0.10)";
                } else if (::PtInRect(&st->rc_preset_lan, pt)) {
                    std::string lan_ip = "192.168.1.10";
                    ClientIniConfig lan_cfg{};
                    const auto lan_ini = std::filesystem::path(st->ini_path).parent_path() / "nage64.lan.ready.ini";
                    if (LoadClientIni(lan_ini.string(), lan_cfg) && !lan_cfg.host.empty()) lan_ip = lan_cfg.host;
                    st->host_buf = lan_ip;
                    st->ini.host = st->host_buf;
                    SaveClientIni(st->ini_path, st->ini);
                    st->status_msg = (st->ini.lang == "th" ? "โปรไฟล์ LAN: " : "Profile LAN: ") + lan_ip;
                } else if (::PtInRect(&st->rc_preset_online, pt)) {
                    st->host_buf = "100.83.94.4";
                    st->ini.host = st->host_buf;
                    SaveClientIni(st->ini_path, st->ini);
                    st->status_msg = (st->ini.lang == "th") ? "โปรไฟล์ออนไลน์: 100.83.94.4" : "Profile Online: 100.83.94.4";
                } else if (::PtInRect(&st->rc_saveid, pt)) {
                    st->ini.save_id = !st->ini.save_id;
                    SaveClientIni(st->ini_path, st->ini);
                } else if (::PtInRect(&st->rc_lang, pt)) {
                    st->ini.lang = (st->ini.lang == "th") ? "en" : "th";
                    SaveClientIni(st->ini_path, st->ini);
                } else if (::PtInRect(&st->rc_settings, pt)) {
                    st->show_settings = !st->show_settings;
                } else if (::PtInRect(&st->rc_exit, pt)) {
                    st->quit = true;
                } else if (::PtInRect(&st->rc_login, pt)) {
                    if (st->user_buf.empty() || st->pass_buf.empty()) {
                        st->status_msg = (st->ini.lang == "th") ? "กรุณากรอกชื่อผู้ใช้และรหัสผ่าน" : "Enter Username & Password";
                    } else {
                        (void)DxLobbyFetch(*st);
                    }
                }
            } else {
                bool hit_ui = false;
                for (int i = 0; i < 4; ++i) {
                    if (::PtInRect(&st->rc_slots[i], pt)) { st->selected_slot = i; hit_ui = true; break; }
                }
                if (!hit_ui && ::PtInRect(&st->rc_new_name, pt)) { st->focus_field = 3; hit_ui = true; }
                else if (!hit_ui && ::PtInRect(&st->rc_gender, pt)) { st->new_gender = (st->new_gender + 1) % 2; hit_ui = true; }
                else if (!hit_ui && ::PtInRect(&st->rc_outfit, pt)) { st->new_outfit = (st->new_outfit + 1) % 4; hit_ui = true; }
                else if (!hit_ui && ::PtInRect(&st->rc_class, pt)) { st->new_class = (st->new_class + 1) % 4; hit_ui = true; }
                else if (!hit_ui && ::PtInRect(&st->rc_create, pt)) {
                    static const uint8_t kSkills[4] = {0u, 2u, 6u, 7u};
                    std::string err;
                    st->cfg.password = st->pass_buf;
                    if (st->new_name_buf.empty()) {
                        st->status_msg = (st->ini.lang == "th") ? "พิมพ์ชื่อตัวละครใหม่ก่อน" : "Enter a new character name";
                    } else if (LoginCreateChar(st->cfg, static_cast<uint8_t>(st->selected_slot + 1),
                                               st->new_name_buf, static_cast<uint8_t>(st->new_gender),
                                               kSkills[st->new_class], err)) {
                        st->new_name_buf.clear();
                        (void)DxLobbyFetch(*st);
                    } else {
                        st->status_msg = "Create fail: " + err;
                    }
                    hit_ui = true;
                } else if (!hit_ui && ::PtInRect(&st->rc_delete, pt)) {
                    const uint8_t slot = static_cast<uint8_t>(st->selected_slot + 1);
                    if (::MessageBoxA(hwnd, ("Delete Slot " + std::to_string(slot) + "?").c_str(),
                                      "Confirm Delete", MB_YESNO | MB_ICONWARNING) == IDYES) {
                        std::string err;
                        st->cfg.password = st->pass_buf;
                        if (LoginDeleteChar(st->cfg, slot, err)) (void)DxLobbyFetch(*st);
                        else st->status_msg = "Delete fail: " + err;
                    }
                    hit_ui = true;
                } else if (!hit_ui && ::PtInRect(&st->rc_back, pt)) {
                    st->screen = 0; st->focus_field = 1; hit_ui = true;
                } else if (!hit_ui && ::PtInRect(&st->rc_play, pt)) {
                    (void)DxLobbyTryPlay(*st);
                    hit_ui = true;
                }
                if (!hit_ui && pt.x < 720) {
                    st->spin_drag = true;
                    st->last_mx = pt.x;
                    ::SetCapture(hwnd);
                }
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (st && st->spin_drag) { st->spin_drag = false; ::ReleaseCapture(); }
        return 0;
    case WM_MOUSEMOVE:
        if (st && st->spin_drag) {
            const int mx = static_cast<short>(LOWORD(lp));
            st->spin_yaw += static_cast<float>(mx - st->last_mx) * 0.012f;
            st->last_mx = mx;
        }
        return 0;
    case WM_CHAR:
        if (!st) return 0;
        {
            std::string* dst = nullptr;
            size_t max_len = 24u;
            if (st->screen == 0) {
                if (st->focus_field == 0) { dst = &st->user_buf; max_len = 20u; }
                else if (st->focus_field == 1) { dst = &st->pass_buf; max_len = 24u; }
                else if (st->focus_field == 2 && st->show_settings) { dst = &st->host_buf; max_len = 32u; }
            } else if (st->focus_field == 3) {
                dst = &st->new_name_buf; max_len = 16u;
            }
            if (wp == '\t' && st->screen == 0) {
                st->focus_field = (st->focus_field + 1) % (st->show_settings ? 3 : 2);
            } else if (wp == '\r') {
                if (st->screen == 0) {
                    if (!st->user_buf.empty() && !st->pass_buf.empty()) (void)DxLobbyFetch(*st);
                } else {
                    (void)DxLobbyTryPlay(*st);
                }
            } else if (wp == 27) {
                if (st->screen == 1) { st->screen = 0; }
                else if (st->show_settings) { st->show_settings = false; }
                else { st->quit = true; }
            } else if (wp == '\b' && dst) {
                if (!dst->empty()) dst->pop_back();
            } else if (wp >= 32 && wp < 127 && dst && dst->size() < max_len) {
                dst->push_back(static_cast<char>(wp));
            }
        }
        return 0;
    case WM_CLOSE:
        if (st) st->quit = true;
        return 0;
    case WM_DESTROY:
        return 0;
    default:
        return ::DefWindowProcA(hwnd, msg, wp, lp);
    }
}

} // namespace

int RunD3D11UiLauncher(const std::filesystem::path& asset_dir) {
    char exe_buf[MAX_PATH]{};
    ::GetModuleFileNameA(nullptr, exe_buf, MAX_PATH);
    const std::filesystem::path exe_dir = std::filesystem::path(exe_buf).parent_path();
    const std::filesystem::path ini_file = exe_dir / "nage64.ini";

    DxLobbyState st{};
    st.ini_path = ini_file.string();
    st.ini.asset_dir = asset_dir.empty() ? "C:\\Nage9-Test64" : asset_dir.string();
    LoadClientIni(st.ini_path, st.ini);
    if (!asset_dir.empty()) st.ini.asset_dir = asset_dir.string();
    st.ver_tag = ReadReleaseVersionTag(exe_dir);
    st.user_buf = st.ini.save_id ? st.ini.last_user : "";
    st.host_buf = st.ini.host;
    st.focus_field = st.user_buf.empty() ? 0 : 1;
    st.status_msg = "Ready " + st.ver_tag + " | " + st.ini.host + ":" + std::to_string(st.ini.login_port);

    HINSTANCE hi = ::GetModuleHandleA(nullptr);
    WNDCLASSA wc{};
    wc.lpfnWndProc = DxLobbyProc;
    wc.hInstance = hi;
    wc.hIcon = ::LoadIconA(hi, MAKEINTRESOURCEA(101));
    wc.hCursor = ::LoadCursorA(nullptr, IDC_ARROW);
    wc.lpszClassName = "Nage64DxLobbyCls";
    ::RegisterClassA(&wc);

    while (!st.quit) {
        DrainQuitMessages();
        st.accepted = false;
        RECT wr{0, 0, 1280, 720};
        ::AdjustWindowRect(&wr, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
        HWND hwnd = ::CreateWindowExA(0, wc.lpszClassName, "N-Age 64-bit DirectX 11",
                                      WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE,
                                      CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
                                      nullptr, nullptr, hi, &st);
        if (!hwnd) return 1;
        ::ShowWindow(hwnd, SW_SHOW);
        ::SetForegroundWindow(hwnd);

        RendererCtx r{};
        std::string derr;
        if (!InitDevice(r, hwnd, 1280, 720, derr)) {
            ::DestroyWindow(hwnd);
            return 1;
        }
        InitActorModels(r, st.ini.asset_dir);

        // Load both full 800x600 murals once on GPU for instant zero-lag switching between Login & 3D CharSelect!
        auto upload_mural = [&](const char* prefix) -> ComPtr<ID3D11ShaderResourceView> {
            TextureImage tex{};
            if (!LoadMuralTexture(st.ini.asset_dir, prefix, tex) || tex.bgra32.empty()) return {};
            D3D11_TEXTURE2D_DESC td{};
            td.Width = tex.width; td.Height = tex.height; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA sd{tex.bgra32.data(), static_cast<UINT>(tex.width * 4u), 0};
            ComPtr<ID3D11Texture2D> gtex;
            ComPtr<ID3D11ShaderResourceView> srv;
            if (SUCCEEDED(r.dev->CreateTexture2D(&td, &sd, &gtex)))
                (void)r.dev->CreateShaderResourceView(gtex.Get(), nullptr, &srv);
            return srv;
        };
        const ComPtr<ID3D11ShaderResourceView> srv_login = upload_mural("loading");
        const ComPtr<ID3D11ShaderResourceView> srv_charsel = upload_mural("charcreate");

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = 1280; bmi.bmiHeader.biHeight = -720;
        bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HDC memdc = ::CreateCompatibleDC(nullptr);
        HBITMAP dib = ::CreateDIBSection(memdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ old_bmp = ::SelectObject(memdc, dib);
        HFONT f_title = ::CreateFontW(28, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, THAI_CHARSET,
                                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        HFONT f_body = ::CreateFontW(17, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, THAI_CHARSET,
                                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

        auto prev = std::chrono::steady_clock::now();
        MSG msg{};
        bool running = true;
        while (running && !st.accepted && !st.quit) {
            while (::PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) { running = false; break; }
                ::TranslateMessage(&msg);
                ::DispatchMessageA(&msg);
            }
            if (!running || st.accepted || st.quit) break;

            const auto now = std::chrono::steady_clock::now();
            const float dt = std::min(0.1f, std::chrono::duration<float>(now - prev).count());
            prev = now;
            if (st.screen == 1 && !st.spin_drag) st.spin_yaw += dt * 0.72f;

            const float clear_col[4] = {0.06f, 0.09f, 0.14f, 1.0f};
            r.ctx->ClearRenderTargetView(r.rtv.Get(), clear_col);
            r.ctx->ClearDepthStencilView(r.dsv.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
            D3D11_VIEWPORT vp{0.0f, 0.0f, 1280.0f, 720.0f, 0.0f, 1.0f};
            r.ctx->RSSetViewports(1, &vp);
            r.ctx->RSSetState(r.rs.Get());
            r.ctx->OMSetRenderTargets(1, r.rtv.GetAddressOf(), r.dsv.Get());

            // 1. Background 800x600 N-Age mural
            ID3D11ShaderResourceView* bg_srv = (st.screen == 0) ? srv_login.Get() : srv_charsel.Get();
            if (bg_srv && r.hud_vs && r.hud_ps && r.hud_dss) {
                r.ctx->OMSetDepthStencilState(r.hud_dss.Get(), 0);
                r.ctx->IASetInputLayout(nullptr);
                r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                r.ctx->VSSetShader(r.hud_vs.Get(), nullptr, 0);
                r.ctx->PSSetShader(r.hud_ps.Get(), nullptr, 0);
                r.ctx->PSSetShaderResources(0, 1, &bg_srv);
                r.ctx->PSSetSamplers(0, 1, r.samp.GetAddressOf());
                r.ctx->Draw(3, 0);
                r.ctx->OMSetDepthStencilState(nullptr, 0);
            }

            // 2. Live 3D rotating character (Gender + Outfit + 3D Weapon) on glowing gold pedestal during CharSelect!
            if (st.screen == 1) {
                const CharSlotSummary* sel_char = nullptr;
                for (const auto& c : st.chars) {
                    if (c.slot == static_cast<uint8_t>(st.selected_slot + 1)) { sel_char = &c; break; }
                }
                const bool show_female = sel_char ? ((sel_char->char_no % 2u) == 1u) : (st.new_gender == 1);
                const int outfit_idx = sel_char ? (st.selected_slot % 4) : (st.new_outfit % 4);
                const auto& preview_mdl = (show_female && !r.player_female_model.parts.empty())
                                              ? r.player_female_model
                                              : (!r.player_outfits[outfit_idx].parts.empty()
                                                     ? r.player_outfits[outfit_idx]
                                                     : r.player_model);
                if (!preview_mdl.parts.empty()) {
                    r.ctx->IASetInputLayout(r.layout.Get());
                    r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                    r.ctx->VSSetShader(r.vs.Get(), nullptr, 0);
                    r.ctx->PSSetShader(r.ps.Get(), nullptr, 0);
                    r.ctx->VSSetConstantBuffers(0, 1, r.cb.GetAddressOf());
                    r.ctx->PSSetConstantBuffers(0, 1, r.cb.GetAddressOf());
                    r.ctx->PSSetSamplers(0, 1, r.samp.GetAddressOf());
                    const XMMATRIX view = XMMatrixLookToLH(XMVectorSet(0.0f, 2.3f, -6.5f, 1.0f),
                                                           XMVectorSet(0.0f, -0.05f, 1.0f, 0.0f),
                                                           XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
                    const XMMATRIX vp_mat = view * XMMatrixPerspectiveFovLH(XMConvertToRadians(46.0f), 1280.0f / 720.0f, 0.2f, 100.0f);
                    const float s = r.char_model_scale;
                    const XMMATRIX w = XMMatrixTranslation(0.0f, -preview_mdl.min_y, 0.0f) *
                                       XMMatrixRotationY(st.spin_yaw) *
                                       XMMatrixScaling(s, s, s) *
                                       XMMatrixTranslation(-1.55f, 0.0f, 0.0f);
                    for (const auto& part : preview_mdl.parts) {
                        FrameCB cb{};
                        XMStoreFloat4x4(&cb.wvp, XMMatrixTranspose(w * vp_mat));
                        XMStoreFloat4x4(&cb.world, XMMatrixTranspose(w));
                        cb.sun_dir = XMFLOAT4(0.35f, 0.72f, -0.60f, 0.0f);
                        cb.use_tex = XMFLOAT4(part.has_tex ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
                        cb.tint = XMFLOAT4(1, 1, 1, 1);
                        r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &cb, 0, 0);
                        ID3D11ShaderResourceView* srvs[1] = {part.srv.Get()};
                        r.ctx->PSSetShaderResources(0, 1, srvs);
                        const UINT stride = sizeof(Vertex3D), offset = 0;
                        r.ctx->IASetVertexBuffers(0, 1, part.vb.GetAddressOf(), &stride, &offset);
                        r.ctx->IASetIndexBuffer(part.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                        r.ctx->DrawIndexed(part.index_count, 0, 0);
                    }
                    // Attach real 3D right-hand class weapon rotating with the preview character!
                    const int wi = sel_char ? (st.selected_slot % 6) : (st.new_class % 6);
                    const auto& wparts = !r.weapon_models[wi].empty() ? r.weapon_models[wi] : r.weapon_models[0];
                    if (!wparts.empty()) {
                        const float rx = -1.55f + std::cos(st.spin_yaw) * 0.62f + std::sin(st.spin_yaw) * 0.40f;
                        const float rz = -std::sin(st.spin_yaw) * 0.62f + std::cos(st.spin_yaw) * 0.40f;
                        const XMMATRIX ww = XMMatrixScaling(r.weapon_scale, r.weapon_scale, r.weapon_scale) *
                                            XMMatrixRotationX(-0.32f) *
                                            XMMatrixRotationY(st.spin_yaw) *
                                            XMMatrixTranslation(rx, 2.0f, rz);
                        for (const auto& wp : wparts) {
                            FrameCB wcb{};
                            XMStoreFloat4x4(&wcb.wvp, XMMatrixTranspose(ww * vp_mat));
                            XMStoreFloat4x4(&wcb.world, XMMatrixTranspose(ww));
                            wcb.sun_dir = XMFLOAT4(0.35f, 0.72f, -0.60f, 0.0f);
                            wcb.use_tex = XMFLOAT4(wp.has_tex ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
                            wcb.tint = XMFLOAT4(1, 1, 1, 1);
                            r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &wcb, 0, 0);
                            ID3D11ShaderResourceView* srvs[1] = {wp.srv.Get()};
                            r.ctx->PSSetShaderResources(0, 1, srvs);
                            const UINT stride = sizeof(Vertex3D), offset = 0;
                            r.ctx->IASetVertexBuffers(0, 1, wp.vb.GetAddressOf(), &stride, &offset);
                            r.ctx->IASetIndexBuffer(wp.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                            r.ctx->DrawIndexed(wp.index_count, 0, 0);
                        }
                    }
                    if (r.ring_vb && r.ring_ib && r.ring_idx_count > 0u) {
                        const XMMATRIX rw = XMMatrixScaling(1.55f, 1.0f, 1.55f) * XMMatrixTranslation(-1.55f, 0.0f, 0.0f);
                        FrameCB rcb{};
                        XMStoreFloat4x4(&rcb.wvp, XMMatrixTranspose(rw * vp_mat));
                        XMStoreFloat4x4(&rcb.world, XMMatrixTranspose(rw));
                        rcb.sun_dir = XMFLOAT4(0, 1, 0, 0);
                        rcb.tint = XMFLOAT4(1.0f, 0.84f, 0.28f, 1.0f);
                        r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &rcb, 0, 0);
                        const UINT stride = sizeof(Vertex3D), offset = 0;
                        r.ctx->IASetVertexBuffers(0, 1, r.ring_vb.GetAddressOf(), &stride, &offset);
                        r.ctx->IASetIndexBuffer(r.ring_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                        r.ctx->DrawIndexed(r.ring_idx_count, 0, 0);
                    }
                }
            }

            // 3. Crisp Thai/EN UI overlay composited onto DX11 backbuffer
            std::memset(bits, 0, 1280u * 720u * 4u);
            const bool th = (st.ini.lang == "th");
            HGDIOBJ old_f = ::SelectObject(memdc, f_title);
            ::SetBkMode(memdc, TRANSPARENT);
            auto box = [&](int x, int y, int w, int h, COLORREF bg, COLORREF bd) -> RECT {
                RECT rc{x, y, x + w, y + h};
                HBRUSH b = ::CreateSolidBrush(bg), br = ::CreateSolidBrush(bd);
                ::FillRect(memdc, &rc, b); ::FrameRect(memdc, &rc, br);
                ::DeleteObject(b); ::DeleteObject(br);
                return rc;
            };

            if (st.screen == 0) {
                const int cw = 440, ch = st.show_settings ? 470 : 412;
                const int cx = 640 - cw / 2, cy = 360 - ch / 2 + 16;
                box(cx, cy, cw, ch, RGB(14, 18, 28), RGB(225, 185, 75));
                ::SetTextColor(memdc, RGB(255, 224, 96));
                DrawTextUtf8(memdc, cx + 82, cy + 18, "N-Age Online 64-bit");
                ::SelectObject(memdc, f_body);
                ::SetTextColor(memdc, RGB(175, 215, 255));
                DrawTextUtf8(memdc, cx + 32, cy + 62, th ? "เข้าสู่ระบบ (Username / รหัสผ่าน)" : "Sign In (Username / Password)");
                st.rc_user = box(cx + 32, cy + 90, cw - 64, 34, RGB(22, 28, 42),
                                 st.focus_field == 0 ? RGB(255, 220, 95) : RGB(110, 140, 185));
                ::SetTextColor(memdc, RGB(240, 244, 252));
                DrawTextUtf8(memdc, cx + 44, cy + 98, st.user_buf + (st.focus_field == 0 ? "_" : ""));
                st.rc_pass = box(cx + 32, cy + 136, cw - 64, 34, RGB(22, 28, 42),
                                 st.focus_field == 1 ? RGB(255, 220, 95) : RGB(110, 140, 185));
                const std::string mask(st.pass_buf.size(), '*');
                DrawTextUtf8(memdc, cx + 44, cy + 144, mask + (st.focus_field == 1 ? "_" : ""));

                int yoff = cy + 182;
                // Always-visible 3-Profile Server Selector Bar (Local / LAN / Online)!
                {
                    const bool is_loc = (st.host_buf == "127.0.0.10" || st.host_buf == "127.0.0.1");
                    const bool is_onl = (st.host_buf == "100.83.94.4");
                    const bool is_lan = (!is_loc && !is_onl);
                    st.rc_preset_local = box(cx + 32, yoff, 120, 28,
                                             is_loc ? RGB(34, 72, 108) : RGB(22, 32, 48),
                                             is_loc ? RGB(130, 225, 255) : RGB(86, 112, 148));
                    ::SetTextColor(memdc, is_loc ? RGB(220, 248, 255) : RGB(175, 195, 220));
                    DrawTextUtf8(memdc, cx + 44, yoff + 5, th ? "เครื่องนี้ (Local)" : "Local 127");
                    st.rc_preset_lan = box(cx + 160, yoff, 120, 28,
                                           is_lan ? RGB(34, 78, 62) : RGB(22, 32, 48),
                                           is_lan ? RGB(125, 245, 175) : RGB(86, 112, 148));
                    ::SetTextColor(memdc, is_lan ? RGB(215, 255, 225) : RGB(175, 195, 220));
                    DrawTextUtf8(memdc, cx + 178, yoff + 5, th ? "วง LAN เพื่อน" : "LAN Party");
                    st.rc_preset_online = box(cx + 288, yoff, 120, 28,
                                              is_onl ? RGB(68, 46, 98) : RGB(22, 32, 48),
                                              is_onl ? RGB(205, 155, 255) : RGB(86, 112, 148));
                    ::SetTextColor(memdc, is_onl ? RGB(238, 220, 255) : RGB(175, 195, 220));
                    DrawTextUtf8(memdc, cx + 306, yoff + 5, th ? "เซิร์ฟออนไลน์" : "Online VPS");
                    yoff += 36;
                }
                if (st.show_settings) {
                    ::SetTextColor(memdc, RGB(175, 215, 255));
                    DrawTextUtf8(memdc, cx + 32, yoff, th ? "เซิร์ฟเวอร์ (Host):" : "Server Host:");
                    st.rc_host = box(cx + 152, yoff - 4, cw - 184, 30, RGB(22, 28, 42),
                                     st.focus_field == 2 ? RGB(255, 220, 95) : RGB(110, 140, 185));
                    ::SetTextColor(memdc, RGB(240, 244, 252));
                    DrawTextUtf8(memdc, cx + 162, yoff + 2, st.host_buf + (st.focus_field == 2 ? "_" : ""));
                    yoff += 40;
                }
                st.rc_saveid = box(cx + 32, yoff, 210, 28, RGB(20, 26, 38), RGB(95, 120, 160));
                ::SetTextColor(memdc, RGB(210, 225, 245));
                DrawTextUtf8(memdc, cx + 42, yoff + 5,
                             std::string(st.ini.save_id ? "[x] " : "[ ] ") + (th ? "จำชื่อผู้ใช้" : "Save ID"));
                st.rc_lang = box(cx + 256, yoff, cw - 288, 28, RGB(34, 48, 76), RGB(145, 185, 235));
                DrawTextUtf8(memdc, cx + 278, yoff + 5, th ? "ภาษา: ไทย (TH)" : "Lang: EN");

                st.rc_login = box(cx + 32, yoff + 42, cw - 64, 42, RGB(36, 108, 64), RGB(120, 235, 160));
                ::SetTextColor(memdc, RGB(255, 255, 255));
                DrawTextUtf8(memdc, cx + 148, yoff + 53, th ? "เข้าสู่เกม (Login)" : "LOGIN");
                st.rc_settings = box(cx + 32, yoff + 96, 180, 34, RGB(36, 54, 82), RGB(130, 165, 215));
                DrawTextUtf8(memdc, cx + 62, yoff + 104, th ? "ตั้งค่าเซิร์ฟเวอร์" : "Settings");
                st.rc_exit = box(cx + 228, yoff + 96, 180, 34, RGB(112, 38, 42), RGB(220, 115, 115));
                DrawTextUtf8(memdc, cx + 286, yoff + 104, th ? "ออก (Exit)" : "Exit");

                ::SetTextColor(memdc, RGB(230, 210, 130));
                DrawTextUtf8(memdc, cx + 32, yoff + 142, st.status_msg);
            } else {
                ::SetTextColor(memdc, RGB(255, 224, 96));
                DrawTextUtf8(memdc, 48, 30, th ? "เลือกตัวละคร 3D (ลากซ้าย-ขวาเพื่อหมุน)" : "3D Character Select (drag to rotate)");
                ::SelectObject(memdc, f_body);
                box(736, 74, 510, 578, RGB(12, 16, 26), RGB(95, 128, 175));
                const int px = 760, pw = 462;
                for (int i = 0; i < 4; ++i) {
                    std::string row = "Slot " + std::to_string(i + 1) + (th ? ": (ว่าง - สร้างตัวใหม่)" : ": (empty)");
                    for (const auto& c : st.chars) {
                        if (c.slot == static_cast<uint8_t>(i + 1)) {
                            row = "Slot " + std::to_string(i + 1) + ": " + c.name + "  Lv." + std::to_string(c.level) +
                                  "  (Map " + std::to_string(c.map_id) + ")";
                            break;
                        }
                    }
                    const bool sel = (i == st.selected_slot);
                    st.rc_slots[i] = box(px, 96 + i * 74, pw, 62, sel ? RGB(34, 48, 76) : RGB(18, 22, 32),
                                         sel ? RGB(240, 200, 88) : RGB(86, 102, 132));
                    ::SetTextColor(memdc, sel ? RGB(255, 232, 128) : RGB(185, 200, 222));
                    DrawTextUtf8(memdc, px + 18, 118 + i * 74, row);
                }
                static const char* kClsNamesEn[4] = {"Martial", "Brandish", "Chakra", "Prana"};
                static const char* kClsNamesTh[4] = {"หมัด (Martial)", "ดาบ (Brandish)", "พลังจิต (Chakra)", "ปราณ (Prana)"};
                st.rc_new_name = box(px, 386, 224, 34, RGB(22, 28, 42),
                                     st.focus_field == 3 ? RGB(255, 220, 95) : RGB(105, 130, 170));
                ::SetTextColor(memdc, RGB(240, 244, 252));
                DrawTextUtf8(memdc, px + 10, 394, st.new_name_buf.empty()
                                                      ? (th ? "พิมพ์ชื่อตัวละครใหม่..." : "New Char Name...")
                                                      : (st.new_name_buf + "_"));
                st.rc_gender = box(px + 232, 386, 110, 34, RGB(44, 36, 74), RGB(180, 145, 240));
                DrawTextUtf8(memdc, px + 242, 394, st.new_gender == 0
                                                       ? (th ? "เพศ: ชาย" : "Sex: Male")
                                                       : (th ? "เพศ: หญิง" : "Sex: Female"));
                st.rc_outfit = box(px + 350, 386, 112, 34, RGB(34, 52, 74), RGB(130, 185, 235));
                DrawTextUtf8(memdc, px + 362, 394, (th ? "ชุด: #" : "Look: #") + std::to_string(st.new_outfit + 1));

                st.rc_class = box(px, 428, 280, 34, RGB(34, 48, 76), RGB(130, 175, 235));
                DrawTextUtf8(memdc, px + 14, 436, std::string(th ? "สายอาชีพ: " : "Class: ") +
                                                      (th ? kClsNamesTh[st.new_class] : kClsNamesEn[st.new_class]));
                st.rc_create = box(px + 290, 428, 172, 34, RGB(34, 96, 132), RGB(115, 205, 245));
                ::SetTextColor(memdc, RGB(255, 255, 255));
                DrawTextUtf8(memdc, px + 324, 436, th ? "สร้างตัวละครใหม่" : "Create Char");

                st.rc_delete = box(px, 472, 224, 38, RGB(122, 42, 46), RGB(230, 115, 115));
                DrawTextUtf8(memdc, px + 62, 482, th ? "ลบตัวละคร" : "Delete Slot");
                st.rc_back = box(px + 238, 472, 224, 38, RGB(42, 54, 72), RGB(165, 185, 215));
                DrawTextUtf8(memdc, px + 318, 482, th ? "ย้อนกลับ" : "Back");
                st.rc_play = box(px, 520, pw, 52, RGB(36, 114, 68), RGB(130, 245, 168));
                DrawTextUtf8(memdc, px + 160, 536, th ? "เข้าสู่เกม (PLAY)" : "ENTER GAME (PLAY)");

                ::SetTextColor(memdc, RGB(230, 210, 130));
                DrawTextUtf8(memdc, px, 586, st.status_msg);
            }
            ::SelectObject(memdc, old_f);
            ::GdiFlush();

            const uint8_t* src_px = static_cast<const uint8_t*>(bits);
            r.hud_bgra.assign(src_px, src_px + 1280u * 720u * 4u);
            for (size_t i = 0; i < 1280u * 720u; ++i) {
                const size_t o = i * 4u;
                r.hud_bgra[o + 3u] = (r.hud_bgra[o] || r.hud_bgra[o + 1u] || r.hud_bgra[o + 2u]) ? 242u : 0u;
            }
            if (r.hud_vs && r.hud_ps && r.hud_blend && r.hud_dss) {
                if (!r.hud_tex) {
                    D3D11_TEXTURE2D_DESC td{};
                    td.Width = 1280u; td.Height = 720u; td.MipLevels = 1; td.ArraySize = 1;
                    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
                    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    (void)r.dev->CreateTexture2D(&td, nullptr, &r.hud_tex);
                    if (r.hud_tex) (void)r.dev->CreateShaderResourceView(r.hud_tex.Get(), nullptr, &r.hud_srv);
                }
                if (r.hud_tex && r.hud_srv) {
                    r.ctx->UpdateSubresource(r.hud_tex.Get(), 0, nullptr, r.hud_bgra.data(), 1280u * 4u, 0);
                    r.ctx->OMSetRenderTargets(1, r.rtv.GetAddressOf(), nullptr);
                    r.ctx->OMSetDepthStencilState(r.hud_dss.Get(), 0);
                    const float bf[4] = {0, 0, 0, 0};
                    r.ctx->OMSetBlendState(r.hud_blend.Get(), bf, 0xFFFFFFFFu);
                    r.ctx->IASetInputLayout(nullptr);
                    r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                    r.ctx->VSSetShader(r.hud_vs.Get(), nullptr, 0);
                    r.ctx->PSSetShader(r.hud_ps.Get(), nullptr, 0);
                    ID3D11ShaderResourceView* srvs[1] = {r.hud_srv.Get()};
                    r.ctx->PSSetShaderResources(0, 1, srvs);
                    r.ctx->PSSetSamplers(0, 1, r.samp.GetAddressOf());
                    r.ctx->Draw(3, 0);
                    r.ctx->OMSetBlendState(nullptr, bf, 0xFFFFFFFFu);
                    r.ctx->OMSetDepthStencilState(nullptr, 0);
                }
            }
            r.swap->Present(1, 0);
        }

        ::DeleteObject(f_title); ::DeleteObject(f_body);
        ::SelectObject(memdc, old_bmp); ::DeleteObject(dib); ::DeleteDC(memdc);
        r = RendererCtx{};
        if (::IsWindow(hwnd)) ::DestroyWindow(hwnd);
        DrainQuitMessages();
        if (st.quit || !st.accepted) {
            if (!st.pass_buf.empty()) ::SecureZeroMemory(st.pass_buf.data(), st.pass_buf.size());
            return 0;
        }

        const std::filesystem::path chosen_assets = st.ini.asset_dir;
        LiveWorldClient live;
        std::string err;
        ConnectConfig run_cfg = st.cfg;
        if (!live.Start(std::move(run_cfg), err)) {
            st.status_msg = (st.ini.lang == "th" ? "เข้าสู่เกมไม่สำเร็จ: " : "Enter world failed: ") + err;
            continue;
        }
        const int rc = RunD3D11Window(chosen_assets, chosen_assets / "map" / "borbon.MAP", {}, &live,
                                      st.ini.lang == "th");
        live.Stop();
        DrainQuitMessages();
        if (rc != 0) {
            if (!st.pass_buf.empty()) ::SecureZeroMemory(st.pass_buf.data(), st.pass_buf.size());
            return rc;
        }
        st.status_msg = (st.ini.lang == "th") ? "กลับสู่หน้าเลือกตัวละครแล้ว" : "Returned to Character Select";
        // Return cleanly to 3D CharSelect when leaving the world!
    }
    if (!st.pass_buf.empty()) ::SecureZeroMemory(st.pass_buf.data(), st.pass_buf.size());
    return 0;
}

bool RunD3D11ScreenPreview(const std::filesystem::path& asset_dir,
                           const std::filesystem::path& out_bmp,
                           bool is_charsel,
                           uint32_t width,
                           uint32_t height) {
    RendererCtx r{};
    std::string err;
    if (!InitDevice(r, nullptr, width, height, err)) return false;

    std::vector<uint8_t> bg_bytes;
    TextureImage bg_tex{};
    if (!LoadMuralTexture(asset_dir, is_charsel ? "charcreate" : "loading", bg_tex)) {
        for (const auto& rel : {is_charsel ? "interface\\charcreate1.ntb" : "interface\\loading1.ntb", "interface\\logo1.ntb"}) {
            const auto bp = asset_dir / rel;
            std::error_code ec;
            if (!std::filesystem::exists(bp, ec)) continue;
            std::ifstream f(bp, std::ios::binary);
            if (!f) continue;
            bg_bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            if (ParseNtbFile(bg_bytes, bg_tex, err, true) && !bg_tex.bgra32.empty()) break;
        }
    }

    if (is_charsel) {
        InitActorModels(r, asset_dir);
    }

    const float clear_col[4] = {0.06f, 0.09f, 0.14f, 1.0f};
    r.ctx->ClearRenderTargetView(r.rtv.Get(), clear_col);
    r.ctx->ClearDepthStencilView(r.dsv.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

    D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(r.width), static_cast<float>(r.height), 0.0f, 1.0f};
    r.ctx->RSSetViewports(1, &vp);
    r.ctx->RSSetState(r.rs.Get());
    r.ctx->OMSetRenderTargets(1, r.rtv.GetAddressOf(), r.dsv.Get());

    // Render full 800x600 mural behind the 3D rotating CharSelect hero!
    if (is_charsel && !bg_tex.bgra32.empty() && bg_tex.width > 0 && bg_tex.height > 0 &&
        r.hud_vs && r.hud_ps && r.hud_dss) {
        D3D11_TEXTURE2D_DESC btd{};
        btd.Width = bg_tex.width; btd.Height = bg_tex.height; btd.MipLevels = 1; btd.ArraySize = 1;
        btd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; btd.SampleDesc.Count = 1;
        btd.Usage = D3D11_USAGE_IMMUTABLE; btd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA bsd{bg_tex.bgra32.data(), static_cast<UINT>(bg_tex.width * 4u), 0};
        ComPtr<ID3D11Texture2D> btex;
        ComPtr<ID3D11ShaderResourceView> bsrv;
        if (SUCCEEDED(r.dev->CreateTexture2D(&btd, &bsd, &btex)) &&
            SUCCEEDED(r.dev->CreateShaderResourceView(btex.Get(), nullptr, &bsrv))) {
            r.ctx->OMSetDepthStencilState(r.hud_dss.Get(), 0);
            r.ctx->IASetInputLayout(nullptr);
            r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            r.ctx->VSSetShader(r.hud_vs.Get(), nullptr, 0);
            r.ctx->PSSetShader(r.hud_ps.Get(), nullptr, 0);
            ID3D11ShaderResourceView* srvs[1] = {bsrv.Get()};
            r.ctx->PSSetShaderResources(0, 1, srvs);
            r.ctx->PSSetSamplers(0, 1, r.samp.GetAddressOf());
            r.ctx->Draw(3, 0);
            r.ctx->OMSetDepthStencilState(nullptr, 0);
        }
    }

    if (is_charsel && !r.player_model.parts.empty()) {
        // Live 3D rotating character preview standing on a gold D3D11 pedestal ring!
        r.ctx->IASetInputLayout(r.layout.Get());
        r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        r.ctx->VSSetShader(r.vs.Get(), nullptr, 0);
        r.ctx->PSSetShader(r.ps.Get(), nullptr, 0);
        r.ctx->VSSetConstantBuffers(0, 1, r.cb.GetAddressOf());
        r.ctx->PSSetConstantBuffers(0, 1, r.cb.GetAddressOf());
        r.ctx->PSSetSamplers(0, 1, r.samp.GetAddressOf());

        const XMMATRIX view = XMMatrixLookToLH(XMVectorSet(0.0f, 2.3f, -6.5f, 1.0f),
                                               XMVectorSet(0.0f, -0.05f, 1.0f, 0.0f),
                                               XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
        const float aspect = static_cast<float>(r.width) / static_cast<float>(std::max(r.height, 1u));
        const XMMATRIX vp_mat = view * XMMatrixPerspectiveFovLH(XMConvertToRadians(46.0f), aspect, 0.2f, 100.0f);
        const float s = r.char_model_scale;
        const XMMATRIX w = XMMatrixTranslation(0.0f, -r.player_model.min_y, 0.0f) *
                           XMMatrixRotationY(0.38f) *
                           XMMatrixScaling(s, s, s) *
                           XMMatrixTranslation(-1.55f, 0.0f, 0.0f);
        for (const auto& part : r.player_model.parts) {
            FrameCB cb{};
            XMStoreFloat4x4(&cb.wvp, XMMatrixTranspose(w * vp_mat));
            XMStoreFloat4x4(&cb.world, XMMatrixTranspose(w));
            cb.sun_dir = XMFLOAT4(0.35f, 0.72f, -0.60f, 0.0f);
            cb.use_tex = XMFLOAT4(part.has_tex ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
            cb.tint = XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
            r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &cb, 0, 0);
            ID3D11ShaderResourceView* srvs[1] = {part.srv.Get()};
            r.ctx->PSSetShaderResources(0, 1, srvs);
            const UINT stride = sizeof(Vertex3D), offset = 0;
            r.ctx->IASetVertexBuffers(0, 1, part.vb.GetAddressOf(), &stride, &offset);
            r.ctx->IASetIndexBuffer(part.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
            r.ctx->DrawIndexed(part.index_count, 0, 0);
        }
        if (r.ring_vb && r.ring_ib && r.ring_idx_count > 0u) {
            const XMMATRIX rw = XMMatrixScaling(1.55f, 1.0f, 1.55f) * XMMatrixTranslation(-1.55f, 0.0f, 0.0f);
            FrameCB rcb{};
            XMStoreFloat4x4(&rcb.wvp, XMMatrixTranspose(rw * vp_mat));
            XMStoreFloat4x4(&rcb.world, XMMatrixTranspose(rw));
            rcb.sun_dir = XMFLOAT4(0.0f, 1.0f, 0.0f, 0.0f);
            rcb.use_tex = XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
            rcb.tint = XMFLOAT4(1.0f, 0.84f, 0.28f, 1.0f);
            r.ctx->UpdateSubresource(r.cb.Get(), 0, nullptr, &rcb, 0, 0);
            const UINT stride = sizeof(Vertex3D), offset = 0;
            r.ctx->IASetVertexBuffers(0, 1, r.ring_vb.GetAddressOf(), &stride, &offset);
            r.ctx->IASetIndexBuffer(r.ring_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
            r.ctx->DrawIndexed(r.ring_idx_count, 0, 0);
        }
    }

    // Composite sleek DX11 UI overlay (Login or CharSelect) with Thai Unicode (TextOutW)!
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(r.width);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(r.height);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC memdc = ::CreateCompatibleDC(nullptr);
    HBITMAP dib = ::CreateDIBSection(memdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old_bmp = ::SelectObject(memdc, dib);
    const size_t total_px = static_cast<size_t>(r.width) * static_cast<size_t>(r.height);
    std::memset(bits, 0, total_px * 4u);

    if (!is_charsel && !bg_tex.bgra32.empty() && bg_tex.width > 0 && bg_tex.height > 0) {
        BITMAPINFO bbmi{};
        bbmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bbmi.bmiHeader.biWidth = static_cast<LONG>(bg_tex.width);
        bbmi.bmiHeader.biHeight = -static_cast<LONG>(bg_tex.height);
        bbmi.bmiHeader.biPlanes = 1;
        bbmi.bmiHeader.biBitCount = 32;
        bbmi.bmiHeader.biCompression = BI_RGB;
        ::SetStretchBltMode(memdc, HALFTONE);
        ::StretchDIBits(memdc, 0, 0, static_cast<int>(r.width), static_cast<int>(r.height),
                        0, 0, static_cast<int>(bg_tex.width), static_cast<int>(bg_tex.height),
                        bg_tex.bgra32.data(), &bbmi, DIB_RGB_COLORS, SRCCOPY);
    }

    HFONT f_title = ::CreateFontW(30, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, THAI_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT f_body = ::CreateFontW(18, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, THAI_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ old_f = ::SelectObject(memdc, f_title);
    ::SetBkMode(memdc, TRANSPARENT);
    auto fill_box = [&](int x, int y, int w, int h, COLORREF bg, COLORREF bd) {
        RECT rc{x, y, x + w, y + h};
        HBRUSH b = ::CreateSolidBrush(bg), br = ::CreateSolidBrush(bd);
        ::FillRect(memdc, &rc, b); ::FrameRect(memdc, &rc, br);
        ::DeleteObject(b); ::DeleteObject(br);
    };

    // Sleek dark backing column on the right so baked-in buttons of charcreate1..12 do not peek through!
    if (is_charsel) {
        fill_box(736, 86, 508, 550, RGB(12, 16, 26), RGB(95, 128, 175));
    }
    if (!is_charsel) {
        const int cw = 420, ch = 360;
        const int cx = static_cast<int>(r.width) / 2 - cw / 2;
        const int cy = static_cast<int>(r.height) / 2 - ch / 2 + 40;
        fill_box(cx, cy, cw, ch, RGB(14, 18, 28), RGB(225, 185, 75));
        ::SetTextColor(memdc, RGB(255, 224, 96));
        DrawTextUtf8(memdc, cx + 82, cy + 20, "N-Age 64-bit Login");
        ::SelectObject(memdc, f_body);
        ::SetTextColor(memdc, RGB(175, 215, 255));
        DrawTextUtf8(memdc, cx + 36, cy + 68, "เข้าสู่ระบบ (Username / รหัสผ่าน)");
        fill_box(cx + 36, cy + 98, cw - 72, 36, RGB(22, 28, 42), RGB(110, 140, 185));
        ::SetTextColor(memdc, RGB(240, 244, 252));
        DrawTextUtf8(memdc, cx + 48, cy + 106, "test64");
        fill_box(cx + 36, cy + 148, cw - 72, 36, RGB(22, 28, 42), RGB(110, 140, 185));
        DrawTextUtf8(memdc, cx + 48, cy + 156, "••••••••");
        ::SetTextColor(memdc, RGB(190, 205, 228));
        DrawTextUtf8(memdc, cx + 36, cy + 196, "[x] จำชื่อผู้ใช้ (Save ID)   |   TH / EN");
        fill_box(cx + 36, cy + 236, cw - 72, 44, RGB(36, 102, 62), RGB(120, 230, 155));
        ::SetTextColor(memdc, RGB(255, 255, 255));
        DrawTextUtf8(memdc, cx + 142, cy + 248, "เข้าสู่เกม (Login)");
        fill_box(cx + 36, cy + 294, 166, 36, RGB(36, 54, 82), RGB(130, 165, 215));
        DrawTextUtf8(memdc, cx + 74, cy + 302, "ตั้งค่า (Settings)");
        fill_box(cx + 218, cy + 294, 166, 36, RGB(112, 38, 42), RGB(220, 115, 115));
        DrawTextUtf8(memdc, cx + 272, cy + 302, "ออก (Exit)");
    } else {
        ::SetTextColor(memdc, RGB(255, 224, 96));
        DrawTextUtf8(memdc, 56, 36, "เลือกตัวละคร 3D (Character Select)");
        ::SelectObject(memdc, f_body);
        const int px = 760, pw = 460;
        const char* slots[4] = {
            "Slot 1: Hero64  Lv.12  (Central Field 1)",
            "Slot 2: (ว่าง - Create New)",
            "Slot 3: (ว่าง - Create New)",
            "Slot 4: (ว่าง - Create New)"
        };
        for (int i = 0; i < 4; ++i) {
            fill_box(px, 110 + i * 92, pw, 76, i == 0 ? RGB(34, 48, 76) : RGB(18, 22, 32),
                     i == 0 ? RGB(240, 200, 88) : RGB(90, 108, 138));
            ::SetTextColor(memdc, i == 0 ? RGB(255, 232, 128) : RGB(175, 190, 212));
            DrawTextUtf8(memdc, px + 20, 136 + i * 92, slots[i]);
        }
        fill_box(px, 496, 144, 44, RGB(34, 92, 128), RGB(115, 205, 245));
        ::SetTextColor(memdc, RGB(255, 255, 255));
        DrawTextUtf8(memdc, px + 24, 508, "สร้างตัวละคร");
        fill_box(px + 158, 496, 144, 44, RGB(122, 42, 46), RGB(230, 115, 115));
        DrawTextUtf8(memdc, px + 188, 508, "ลบตัวละคร");
        fill_box(px + 316, 496, 144, 44, RGB(42, 54, 72), RGB(165, 185, 215));
        DrawTextUtf8(memdc, px + 356, 508, "ย้อนกลับ");
        fill_box(px, 558, pw, 54, RGB(36, 112, 66), RGB(130, 240, 165));
        DrawTextUtf8(memdc, px + 152, 574, "เข้าสู่เกม (PLAY)");
    }

    ::GdiFlush();
    const uint8_t* src_px = static_cast<const uint8_t*>(bits);
    if (!is_charsel) {
        r.hud_bgra.assign(src_px, src_px + total_px * 4u);
        for (size_t i = 0; i < total_px; ++i) r.hud_bgra[i * 4u + 3u] = 255u;
    } else {
        r.hud_bgra.assign(src_px, src_px + total_px * 4u);
        for (size_t i = 0; i < total_px; ++i) {
            const size_t o = i * 4u;
            r.hud_bgra[o + 3u] = (r.hud_bgra[o] || r.hud_bgra[o + 1u] || r.hud_bgra[o + 2u]) ? 240u : 0u;
        }
    }
    ::SelectObject(memdc, old_f);
    ::DeleteObject(f_title); ::DeleteObject(f_body);
    ::SelectObject(memdc, old_bmp);
    ::DeleteObject(dib);
    ::DeleteDC(memdc);

    if (r.hud_vs && r.hud_ps && r.hud_blend && r.hud_dss) {
        if (!r.hud_tex) {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = r.width; td.Height = r.height; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            (void)r.dev->CreateTexture2D(&td, nullptr, &r.hud_tex);
            if (r.hud_tex) (void)r.dev->CreateShaderResourceView(r.hud_tex.Get(), nullptr, &r.hud_srv);
        }
        if (r.hud_tex && r.hud_srv) {
            r.ctx->UpdateSubresource(r.hud_tex.Get(), 0, nullptr, r.hud_bgra.data(), r.width * 4u, 0);
            r.ctx->OMSetRenderTargets(1, r.rtv.GetAddressOf(), nullptr);
            r.ctx->OMSetDepthStencilState(r.hud_dss.Get(), 0);
            const float bf[4] = {0, 0, 0, 0};
            r.ctx->OMSetBlendState(r.hud_blend.Get(), bf, 0xFFFFFFFFu);
            r.ctx->IASetInputLayout(nullptr);
            r.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            r.ctx->VSSetShader(r.hud_vs.Get(), nullptr, 0);
            r.ctx->PSSetShader(r.hud_ps.Get(), nullptr, 0);
            ID3D11ShaderResourceView* srvs[1] = {r.hud_srv.Get()};
            r.ctx->PSSetShaderResources(0, 1, srvs);
            r.ctx->PSSetSamplers(0, 1, r.samp.GetAddressOf());
            r.ctx->Draw(3, 0);
        }
    }

    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = r.width; sd.Height = r.height; sd.MipLevels = 1; sd.ArraySize = 1;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(r.dev->CreateTexture2D(&sd, nullptr, &staging))) return false;
    r.ctx->CopyResource(staging.Get(), r.color_tex.Get());
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(r.ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
    size_t non_bg = 0;
    const bool ok = WriteBmp24(out_bmp, r.width, r.height, static_cast<const uint8_t*>(map.pData), map.RowPitch, non_bg);
    r.ctx->Unmap(staging.Get(), 0);
    return ok;
}

} // namespace nage64c
