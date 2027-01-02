#include "nage64c/assets.hpp"
#include "nage64c/mesh_loader.hpp"
#include "nage64c/net_client.hpp"
#include "nage64c/renderer_d3d11.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace {

void PrintUsage() {
    std::printf(
        "nage64_client (native x64 C++20 N-Age client prototype)\n"
        "Usage:\n"
        "  nage64_client.exe --verify-assets <dir>\n"
        "  nage64_client.exe --connect-test <host> <login_port> <agent_port> <user> <pass> [--slot N]\n"
        "  nage64_client.exe --window <dir>\n"
        "  nage64_client.exe --d3d11 <dir> [--map file.MAP] [--mesh file.bin]\n"
        "  nage64_client.exe --ui <dir>\n"
        "  nage64_client.exe --d3d11-live <dir> <host> <login_port> <agent_port> <user> <pass> [--slot N]\n"
        "  nage64_client.exe --live-render-test <dir> <out.bmp> <host> <login_port> <agent_port> <user> <pass> [--slot N] [--combat] [--panels]\n"
        "  nage64_client.exe --render-test <dir> <out.bmp> [--map file.MAP] [--mesh file.bin]\n"
    );
}

int RunVerifyAssets(const std::filesystem::path& dir) {
    const auto s = nage64c::VerifyAssetDirectory(dir);
    std::printf("[VERIFY-ASSETS] dir=%s\n", dir.string().c_str());
    std::printf("  .tbl (string tables) : %zu ok\n", s.tbl_string_ok);
    std::printf("  ItemTable/*.tbl      : %zu ok (declared ITCnt=%u, ItemDevide records=%zu)\n",
                s.tbl_item_ok, s.item_total_count_declared, s.item_devide_records);
    std::printf("  .MAP (terrain)       : %zu ok\n", s.map_ok);
    std::printf("  .fif (field/floor)   : %zu ok (legacy=%zu, CDFF=%zu)\n",
                s.fif_legacy_ok + s.fif_cdff_ok, s.fif_legacy_ok, s.fif_cdff_ok);
    std::printf("  .ntb (textures)      : %zu ok (8bpp=%zu, 24bpp=%zu, 32bpp=%zu)\n",
                s.ntb_ok, s.ntb_bpp8, s.ntb_bpp24, s.ntb_bpp32);
    std::printf("  .ntt (textures)      : %zu ok (32bpp=%zu, 24bpp_4B=%zu, 24bpp_3B=%zu)\n",
                s.ntt_ok, s.ntt_32, s.ntt_24_4byte, s.ntt_24_3byte);
    std::printf("  .bin (meshes)        : %zu ok, %zu skipped non-mesh\n",
                s.bin_mesh_ok, s.bin_skipped_non_mesh);
    if (!s.skipped_files.empty()) {
        std::printf("  skipped non-mesh .bin:");
        for (const auto& f : s.skipped_files) {
            std::printf(" %s", f.c_str());
        }
        std::printf("\n");
    }
    std::printf("  total_verified=%zu errors=%zu\n", s.total_verified(), s.error_count);
    for (const auto& err : s.errors) {
        std::fprintf(stderr, "  ERROR: %s\n", err.c_str());
    }
    return (s.error_count == 0u && s.total_verified() > 0u) ? 0 : 1;
}

int RunConnectCli(int argc, char** argv) {
    if (argc < 7) {
        PrintUsage();
        return 2;
    }
    nage64c::ConnectConfig cfg{};
    cfg.host = argv[2];
    const int lport = std::atoi(argv[3]);
    const int aport = std::atoi(argv[4]);
    if (lport <= 0 || lport > 65535 || aport <= 0 || aport > 65535) {
        std::fprintf(stderr, "[CONNECT-TEST] FAIL invalid port\n");
        return 2;
    }
    cfg.login_port = static_cast<uint16_t>(lport);
    cfg.agent_port = static_cast<uint16_t>(aport);
    cfg.user = argv[5];
    cfg.password = argv[6];
    // Scrub argv[6] immediately after copying so password does not linger in argv
    if (argv[6] != nullptr) {
        const size_t plen = std::strlen(argv[6]);
        if (plen > 0u) ::SecureZeroMemory(argv[6], plen);
    }

    for (int i = 7; i < argc; ++i) {
        if (std::strcmp(argv[i], "--slot") == 0 && i + 1 < argc) {
            const int slot = std::atoi(argv[++i]);
            if (slot >= 1 && slot <= 4) {
                cfg.slot = static_cast<uint8_t>(slot);
            }
        }
    }

    nage64c::ConnectResult res{};
    const bool ok = nage64c::RunConnectTest(cfg, res);
    // Double-ensure password is wiped
    if (!cfg.password.empty()) {
        ::SecureZeroMemory(cfg.password.data(), cfg.password.size());
        cfg.password.clear();
    }

    if (!ok) {
        std::fprintf(stderr, "[CONNECT-TEST] FAIL: %s\n", res.error.c_str());
        return 1;
    }
    std::printf(
        "[CONNECT-TEST] PASS login_var=0x%02X agent_var=0x%02X prop_id=%u chars=%u ver=0x%08X "
        "char_id=%u name=%s lv=%u map=%u pos=(%.2f,%.2f) hp=%u money=%u ping_ack=%d world_frames=%zu\n",
        res.login_variant, res.agent_variant, res.prop_id, res.char_count, res.server_version,
        res.char_id, res.char_name.c_str(), res.char_level, res.enter_map,
        res.enter_x, res.enter_z, res.enter_hp, res.enter_money,
        res.ping_acked ? 1 : 0, res.world_frames_seen
    );
    return 0;
}

struct PreviewState {
    std::string dir_label;
    std::string map_label;
    std::string tex_label;
    nage64c::MapTerrain map;
    std::vector<uint8_t> map_bgra;
    nage64c::TextureImage tex;
};

void BuildMapMinimapBgra(const nage64c::MapTerrain& map, std::vector<uint8_t>& out_bgra) {
    const size_t w = map.width;
    const size_t h = map.height;
    out_bgra.resize(w * h * 4u);
    for (size_t y = 0; y < h; ++y) {
        for (size_t x = 0; x < w; ++x) {
            const size_t idx = y * w + x;
            const float nz = (idx < map.tile_nz.size()) ? map.tile_nz[idx] : 1.0f;
            const float nx = (idx < map.tile_nx.size()) ? map.tile_nx[idx] : 0.0f;
            const uint8_t attr = (idx < map.tile_attr0.size()) ? map.tile_attr0[idx] : 0u;
            const float shade = std::clamp(0.45f + 0.55f * nz + 0.25f * nx, 0.1f, 1.0f);
            const uint8_t b = static_cast<uint8_t>(std::clamp(static_cast<int>(shade * 120.0f) + (attr ? 40 : 0), 0, 255));
            const uint8_t g = static_cast<uint8_t>(std::clamp(static_cast<int>(shade * 190.0f), 0, 255));
            const uint8_t r = static_cast<uint8_t>(std::clamp(static_cast<int>(shade * 100.0f) + ((attr & 1u) ? 90 : 0), 0, 255));
            out_bgra[idx * 4u + 0u] = b;
            out_bgra[idx * 4u + 1u] = g;
            out_bgra[idx * 4u + 2u] = r;
            out_bgra[idx * 4u + 3u] = 255u;
        }
    }
}

void DrawBgraImage(HDC hdc, int dst_x, int dst_y, int dst_w, int dst_h,
                   int src_w, int src_h, const std::vector<uint8_t>& bgra) {
    if (src_w <= 0 || src_h <= 0 || bgra.size() < static_cast<size_t>(src_w) * static_cast<size_t>(src_h) * 4u) {
        return;
    }
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = src_w;
    bmi.bmiHeader.biHeight = -src_h; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    ::SetStretchBltMode(hdc, COLORONCOLOR);
    ::StretchDIBits(
        hdc, dst_x, dst_y, dst_w, dst_h,
        0, 0, src_w, src_h,
        bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY
    );
}

LRESULT CALLBACK PreviewWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<PreviewState*>(::GetWindowLongPtrA(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CREATE: {
            const auto* cs = reinterpret_cast<const CREATESTRUCTA*>(lp);
            ::SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = ::BeginPaint(hwnd, &ps);
            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            HBRUSH bg = ::CreateSolidBrush(RGB(22, 26, 32));
            ::FillRect(hdc, &rc, bg);
            ::DeleteObject(bg);

            ::SetBkMode(hdc, TRANSPARENT);
            ::SetTextColor(hdc, RGB(230, 236, 244));
            if (state != nullptr) {
                const std::string header = "N-Age 64-bit Client Prototype | Dir: " + state->dir_label;
                ::TextOutA(hdc, 16, 14, header.c_str(), static_cast<int>(header.size()));
                ::TextOutA(hdc, 16, 40, state->map_label.c_str(), static_cast<int>(state->map_label.size()));
                ::TextOutA(hdc, 460, 40, state->tex_label.c_str(), static_cast<int>(state->tex_label.size()));

                if (!state->map_bgra.empty()) {
                    DrawBgraImage(hdc, 16, 70, 400, 400,
                                  state->map.width, state->map.height, state->map_bgra);
                }
                if (!state->tex.bgra32.empty()) {
                    DrawBgraImage(hdc, 460, 70, 320, 320,
                                  state->tex.width, state->tex.height, state->tex.bgra32);
                }
            }
            ::EndPaint(hwnd, &ps);
            return 0;
        }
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

int RunWindowPreview(const std::filesystem::path& dir) {
    PreviewState state{};
    state.dir_label = dir.string();

    std::error_code ec;
    std::filesystem::path map_path = dir / "map" / "borbon.MAP";
    if (!std::filesystem::exists(map_path, ec)) {
        for (std::filesystem::recursive_directory_iterator it(dir, ec), end; it != end; it.increment(ec)) {
            if (it->is_regular_file(ec) && it->path().extension() == ".MAP") {
                map_path = it->path();
                break;
            }
        }
    }
    if (std::filesystem::exists(map_path, ec)) {
        std::vector<uint8_t> bytes;
        std::string err;
        if (nage64c::ReadFileBytes(map_path, bytes, err) &&
            nage64c::ParseMapFile(bytes, state.map, err, true)) {
            BuildMapMinimapBgra(state.map, state.map_bgra);
            state.map_label = map_path.filename().string() + " (" +
                              std::to_string(state.map.width) + "x" + std::to_string(state.map.height) +
                              ", tile=" + std::to_string(static_cast<int>(state.map.tile_size)) + ")";
        }
    }
    if (state.map_label.empty()) state.map_label = "No .MAP found";

    std::filesystem::path tex_path = dir / "loading1.ntb";
    if (!std::filesystem::exists(tex_path, ec)) tex_path = dir / "logo.ntb";
    if (!std::filesystem::exists(tex_path, ec)) {
        for (std::filesystem::recursive_directory_iterator it(dir, ec), end; it != end; it.increment(ec)) {
            if (it->is_regular_file(ec) &&
                (it->path().extension() == ".ntb" || it->path().extension() == ".ntt")) {
                tex_path = it->path();
                break;
            }
        }
    }
    if (std::filesystem::exists(tex_path, ec)) {
        std::vector<uint8_t> bytes;
        std::string err;
        const bool is_ntt = (tex_path.extension() == ".ntt");
        if (nage64c::ReadFileBytes(tex_path, bytes, err) &&
            (is_ntt ? nage64c::ParseNttFile(bytes, state.tex, err, true)
                    : nage64c::ParseNtbFile(bytes, state.tex, err, true))) {
            state.tex_label = tex_path.filename().string() + " (" +
                              std::to_string(state.tex.width) + "x" + std::to_string(state.tex.height) +
                              ", " + std::to_string(state.tex.bpp) + "bpp)";
        }
    }
    if (state.tex_label.empty()) state.tex_label = "No .ntb/.ntt found";

    WNDCLASSA wc{};
    wc.lpfnWndProc = PreviewWndProc;
    wc.hInstance = ::GetModuleHandleA(nullptr);
    wc.hCursor = ::LoadCursorA(nullptr, IDC_ARROW);
    wc.lpszClassName = "Nage64ClientPreviewWnd";
    ::RegisterClassA(&wc);

    HWND hwnd = ::CreateWindowExA(
        0, wc.lpszClassName, "N-Age 64-bit Client Asset Preview",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 820, 540,
        nullptr, nullptr, wc.hInstance, &state
    );
    if (hwnd == nullptr) return 1;

    MSG msg{};
    while (::GetMessageA(&msg, nullptr, 0, 0) > 0) {
        ::TranslateMessage(&msg);
        ::DispatchMessageA(&msg);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    // Double-clicking nage64_client.exe (no CLI flags) launches the GUI Login / Char Manager using nage64.ini!
    if (argc < 2) {
        return nage64c::RunD3D11UiLauncher({});
    }
    const std::string mode = argv[1];
    if (mode == "--verify-assets" && argc >= 3) {
        return RunVerifyAssets(argv[2]);
    }
    if (mode == "--connect-test") {
        return RunConnectCli(argc, argv);
    }
    if (mode == "--window" && argc >= 3) {
        return RunWindowPreview(argv[2]);
    }
    if (mode == "--ui" && argc >= 3) {
        return nage64c::RunD3D11UiLauncher(argv[2]);
    }
    if (mode == "--d3d11" && argc >= 3) {
        const std::filesystem::path dir = argv[2];
        std::filesystem::path map_path = dir / "map" / "borbon.MAP";
        std::vector<std::filesystem::path> meshes;
        for (int i = 3; i < argc; ++i) {
            if (std::strcmp(argv[i], "--map") == 0 && i + 1 < argc) map_path = argv[++i];
            else if (std::strcmp(argv[i], "--mesh") == 0 && i + 1 < argc) meshes.push_back(argv[++i]);
        }
        return nage64c::RunD3D11Window(dir, map_path, meshes);
    }
    if (mode == "--d3d11-live" && argc >= 8) {
        const std::filesystem::path dir = argv[2];
        nage64c::ConnectConfig cfg{};
        cfg.host = argv[3];
        cfg.login_port = static_cast<uint16_t>(std::atoi(argv[4]));
        cfg.agent_port = static_cast<uint16_t>(std::atoi(argv[5]));
        cfg.user = argv[6];
        cfg.password = argv[7];
        if (argv[7] != nullptr) ::SecureZeroMemory(argv[7], std::strlen(argv[7]));
        for (int i = 8; i < argc; ++i) {
            if (std::strcmp(argv[i], "--slot") == 0 && i + 1 < argc) {
                const int s = std::atoi(argv[++i]);
                if (s >= 1 && s <= 4) cfg.slot = static_cast<uint8_t>(s);
            }
        }
        nage64c::LiveWorldClient live;
        std::string err;
        (void)live.Start(std::move(cfg), err);
        const int rc = nage64c::RunD3D11Window(dir, dir / "map" / "borbon.MAP", {}, &live);
        live.Stop();
        return rc;
    }
    if (mode == "--live-render-test" && argc >= 9) {
        const std::filesystem::path dir = argv[2];
        const std::filesystem::path out_bmp = argv[3];
        nage64c::ConnectConfig cfg{};
        cfg.host = argv[4];
        cfg.login_port = static_cast<uint16_t>(std::atoi(argv[5]));
        cfg.agent_port = static_cast<uint16_t>(std::atoi(argv[6]));
        cfg.user = argv[7];
        cfg.password = argv[8];
        if (argv[8] != nullptr) ::SecureZeroMemory(argv[8], std::strlen(argv[8]));
        bool do_combat = false;
        bool show_panels = false;
        bool lang_th = false;
        for (int i = 9; i < argc; ++i) {
            if (std::strcmp(argv[i], "--slot") == 0 && i + 1 < argc) {
                const int s = std::atoi(argv[++i]);
                if (s >= 1 && s <= 4) cfg.slot = static_cast<uint8_t>(s);
            } else if (std::strcmp(argv[i], "--combat") == 0) {
                do_combat = true;
            } else if (std::strcmp(argv[i], "--panels") == 0) {
                show_panels = true;
            } else if (std::strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
                lang_th = (std::strcmp(argv[++i], "th") == 0);
            }
        }
        nage64c::LiveWorldClient live;
        std::string err;
        (void)live.Start(std::move(cfg), err);
        nage64c::LiveSnapshot snap{};
        for (int i = 0; i < 40; ++i) {
            ::Sleep(200);
            snap = live.Snapshot();
            if (snap.connected) {
                // Collect initial 0x0BE5 appear burst, then exercise real C2S Walk + Chat (+ optional Combat)!
                ::Sleep(900);
                snap = live.Snapshot();
                if (do_combat) {
                    // Walk right up to Mad-dog I spawn area in Central City (215.5, 514.9).
                    live.SendWalk(215.5f, 514.9f);
                    for (int w = 0; w < 10; ++w) {
                        ::Sleep(300);
                        live.TickMovement(2.5f);
                        snap = live.Snapshot();
                        uint32_t mob_id = 0;
                        for (const auto& e : snap.entities) {
                            if (e.kind == nage64c::LiveEntityKind::Monster) { mob_id = e.id; break; }
                        }
                        if (mob_id != 0u) {
                            live.SelectTarget(mob_id);
                            live.SendAttack(mob_id, 0);
                            break;
                        }
                    }
                } else {
                    live.SendWalk(snap.self_x + 2.0f, snap.self_z);
                    live.TickMovement(0.5f);
                }
                live.SendChat("Hello from nage64 native x64 D3D11 client!");
                ::Sleep(800);
                snap = live.Snapshot();
                break;
            }
            if (snap.status.find("failed") != std::string::npos) break;
        }
        live.Stop();
        size_t npcs = 0, monsters = 0, players = 0;
        for (const auto& e : snap.entities) {
            if (e.kind == nage64c::LiveEntityKind::Npc) ++npcs;
            else if (e.kind == nage64c::LiveEntityKind::Monster) ++monsters;
            else ++players;
        }
        std::printf("[LIVE-TEST] connected=%d status=\"%s\" self=%s lv=%u map=%u pos=(%.1f,%.1f) ents=%zu (players=%zu npcs=%zu monsters=%zu) walk_sent=%u chat_sent=%u hit_sent=%u combat=\"%s\" chat_lines=%zu\n",
                    snap.connected ? 1 : 0, snap.status.c_str(), snap.self_name.c_str(),
                    snap.self_lv, snap.self_map, snap.self_x, snap.self_z,
                    snap.entities.size(), players, npcs, monsters,
                    snap.walk_sent, snap.chat_sent, snap.hit_sent, snap.last_combat.c_str(), snap.recent_chat.size());
        if (!snap.connected) return 1;
        const auto res = nage64c::RunD3D11OffscreenTest(dir / "map" / "borbon.MAP", {}, out_bmp, 1280, 720, &snap, show_panels, lang_th);
        if (!res.ok) {
            std::fprintf(stderr, "[LIVE-RENDER-TEST] FAIL: %s\n", res.error.c_str());
            return 1;
        }
        std::printf("[LIVE-RENDER-TEST] PASS driver=%s draws=%zu tris=%zu textures=%zu out=%s\n",
                    res.using_warp ? "WARP" : "HW", res.draw_calls, res.triangles,
                    res.textures_uploaded, out_bmp.string().c_str());
        return 0;
    }
    if (mode == "--char-crud-test" && argc >= 8) {
        nage64c::ConnectConfig cfg{};
        cfg.host = argv[2];
        cfg.login_port = static_cast<uint16_t>(std::atoi(argv[3]));
        cfg.agent_port = static_cast<uint16_t>(std::atoi(argv[4]));
        cfg.user = argv[5];
        cfg.password = argv[6];
        const uint8_t slot = static_cast<uint8_t>(std::atoi(argv[7]));
        if (argv[6] != nullptr) ::SecureZeroMemory(argv[6], std::strlen(argv[6]));
        const std::string cname = "Crud64T";
        std::string err;
        std::vector<nage64c::CharSlotSummary> list;
        if (!nage64c::LoginCreateChar(cfg, slot, cname, 0u, 2u, err)) {
            std::fprintf(stderr, "[CRUD-TEST] create FAIL: %s\n", err.c_str()); return 1;
        }
        if (!nage64c::LoginFetchChars(cfg, list, err)) {
            std::fprintf(stderr, "[CRUD-TEST] list FAIL: %s\n", err.c_str()); return 1;
        }
        bool found = false;
        for (const auto& c : list) if (c.slot == slot && c.name == cname) found = true;
        if (!nage64c::LoginDeleteChar(cfg, slot, err)) {
            std::fprintf(stderr, "[CRUD-TEST] delete FAIL: %s\n", err.c_str()); return 1;
        }
        std::printf("[CRUD-TEST] create=1 list_found=%d total=%zu delete=1\n", found ? 1 : 0, list.size());
        return found ? 0 : 1;
    }
    if (mode == "--two-player-test" && argc >= 9) {
        nage64c::ConnectConfig cfgA{}, cfgB{};
        cfgA.host = cfgB.host = argv[2];
        cfgA.login_port = cfgB.login_port = static_cast<uint16_t>(std::atoi(argv[3]));
        cfgA.agent_port = cfgB.agent_port = static_cast<uint16_t>(std::atoi(argv[4]));
        cfgA.user = cfgB.user = argv[5];
        cfgA.password = cfgB.password = argv[6];
        cfgA.slot = static_cast<uint8_t>(std::atoi(argv[7]));
        cfgB.slot = static_cast<uint8_t>(std::atoi(argv[8]));
        if (argv[6] != nullptr) ::SecureZeroMemory(argv[6], std::strlen(argv[6]));
        nage64c::LiveWorldClient a, b;
        std::string errA, errB;
        if (!a.Start(cfgA, errA) || !b.Start(cfgB, errB)) {
            std::fprintf(stderr, "[2P-TEST] FAIL start: %s %s\n", errA.c_str(), errB.c_str());
            return 1;
        }
        nage64c::LiveSnapshot sa{}, sb{};
        for (int i = 0; i < 40; ++i) {
            ::Sleep(200);
            sa = a.Snapshot(); sb = b.Snapshot();
            if (sa.connected && sb.connected) break;
        }
        if (!sa.connected || !sb.connected) {
            std::fprintf(stderr, "[2P-TEST] FAIL connect A=%d(%s) B=%d(%s)\n",
                         sa.connected, sa.status.c_str(), sb.connected, sb.status.c_str());
            return 1;
        }
        ::Sleep(800);
        sa = a.Snapshot(); sb = b.Snapshot();
        // 1. Whisper A -> B
        a.SendChat("/w " + sb.self_name + " hi-whisper");
        // 2. Party Invite A -> B -> Accept -> Party Chat -> Leave
        a.SendPartyInvite(sb.self_id);
        ::Sleep(400);
        b.SendPartyAccept();
        ::Sleep(400);
        a.SendChat("/p hi-party");
        ::Sleep(400);
        // 3. Union Create + Info + Union Chat + Leave
        a.SendUnionCreate("Tst64U");
        ::Sleep(400);
        a.SendUnionRefresh();
        ::Sleep(300);
        a.SendChat("/g hi-union");
        ::Sleep(300);
        // 4. Trade Start A -> B -> Set Money -> Cancel
        a.SendTradeStart(sb.self_id);
        ::Sleep(400);
        a.SendTradeSetMoney(500u);
        ::Sleep(300);
        const auto s_trade = b.Snapshot();
        a.SendTradeCancel();
        ::Sleep(300);
        // 5. Personal Shop Open (if bag slot 0 has item) -> Inspect -> Close
        bool pshop_ok = false;
        if (sa.bag[0].id != 0u) {
            a.SendPShopOpen("TestStall", 0u, 1000u);
            ::Sleep(400);
            b.SendPShopInspect(sa.self_id);
            ::Sleep(400);
            pshop_ok = !b.Snapshot().pshop_view_items.empty();
            b.ClosePShopView();
            a.SendPShopClose();
            ::Sleep(200);
        }
        a.SendPartyLeave();
        a.SendUnionLeave();
        ::Sleep(300);
        sa = a.Snapshot(); sb = b.Snapshot();
        auto has_chat = [](const std::vector<std::string>& lines, const std::string& sub) {
            for (const auto& l : lines) if (l.find(sub) != std::string::npos) return true;
            return false;
        };
        const bool ok_w = has_chat(sb.recent_chat, "hi-whisper");
        const bool ok_p = has_chat(sb.recent_chat, "hi-party");
        const bool ok_t = (s_trade.trade_peer_id == sa.self_id && s_trade.trade_peer_money == 500u);
        const bool ok_u = !sa.union_name.empty() || has_chat(sa.recent_chat, "[G]");
        std::printf("[2P-TEST] A=%s B=%s whisper=%d party=%d trade=%d(peer=%u,money=%u) pshop=%d union=%d\n",
                    sa.self_name.c_str(), sb.self_name.c_str(),
                    ok_w ? 1 : 0, ok_p ? 1 : 0, ok_t ? 1 : 0,
                    s_trade.trade_peer_id, s_trade.trade_peer_money,
                    pshop_ok ? 1 : 0, ok_u ? 1 : 0);
        a.Stop(); b.Stop();
        return (ok_w && ok_p && ok_t && ok_u) ? 0 : 1;
    }
    if (mode == "--render-test" && argc >= 4) {
        const std::filesystem::path dir = argv[2];
        const std::filesystem::path out_bmp = argv[3];
        std::filesystem::path map_path = dir / "map" / "borbon.MAP";
        std::vector<std::filesystem::path> meshes;
        float tod_override = -1.0f;
        int weather_override = 0;
        for (int i = 4; i < argc; ++i) {
            if (std::strcmp(argv[i], "--map") == 0 && i + 1 < argc) map_path = argv[++i];
            else if (std::strcmp(argv[i], "--mesh") == 0 && i + 1 < argc) meshes.push_back(argv[++i]);
            else if (std::strcmp(argv[i], "--night") == 0) tod_override = 0.02f;
            else if (std::strcmp(argv[i], "--dusk") == 0) tod_override = 0.73f;
            else if (std::strcmp(argv[i], "--rain") == 0) weather_override = 1;
            else if (std::strcmp(argv[i], "--storm") == 0) weather_override = 2;
        }
        const auto res = nage64c::RunD3D11OffscreenTest(map_path, meshes, out_bmp, 1280, 720, nullptr, false, false, tod_override, weather_override);
        if (!res.ok) {
            std::fprintf(stderr, "[RENDER-TEST] FAIL: %s\n", res.error.c_str());
            return 1;
        }
        std::printf("[RENDER-TEST] PASS driver=%s size=%ux%u draws=%zu tris=%zu textures=%zu non_bg_pixels=%zu out=%s\n",
                    res.using_warp ? "WARP" : "HW", res.width, res.height,
                    res.draw_calls, res.triangles, res.textures_uploaded, res.non_bg_pixels,
                    out_bmp.string().c_str());
        return 0;
    }
    if (mode == "--render-login-test" && argc >= 4) {
        const bool ok = nage64c::RunD3D11ScreenPreview(argv[2], argv[3], false, 1280, 720);
        std::printf("[LOGIN-PREVIEW] %s out=%s\n", ok ? "PASS" : "FAIL", argv[3]);
        return ok ? 0 : 1;
    }
    if (mode == "--render-charsel-test" && argc >= 4) {
        const bool ok = nage64c::RunD3D11ScreenPreview(argv[2], argv[3], true, 1280, 720);
        std::printf("[CHARSEL-PREVIEW] %s out=%s\n", ok ? "PASS" : "FAIL", argv[3]);
        return ok ? 0 : 1;
    }
    PrintUsage();
    return 2;
}
