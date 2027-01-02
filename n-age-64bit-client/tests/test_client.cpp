#include "nage64c/assets.hpp"
#include "nage64c/mesh_loader.hpp"
#include "nage64c/net_client.hpp"
#include "nage64c/world_scene.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_fails = 0;

void Check(bool cond, const char* name) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", name);
        ++g_fails;
    }
}

void PushU16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(static_cast<uint8_t>(x & 0xFFu));
    v.push_back(static_cast<uint8_t>((x >> 8u) & 0xFFu));
}

void PushU32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back(static_cast<uint8_t>(x & 0xFFu));
    v.push_back(static_cast<uint8_t>((x >> 8u) & 0xFFu));
    v.push_back(static_cast<uint8_t>((x >> 16u) & 0xFFu));
    v.push_back(static_cast<uint8_t>((x >> 24u) & 0xFFu));
}

void PushI32(std::vector<uint8_t>& v, int32_t x) {
    uint32_t u = 0;
    std::memcpy(&u, &x, sizeof(u));
    PushU32(v, u);
}

void TestTblDecoding() {
    // 2 cols, 1 data row -> 2 * (1 + 1) = 4 cells
    std::vector<uint8_t> raw;
    PushI32(raw, 2);
    PushI32(raw, 1);
    auto push_cell = [&](const std::string& s) {
        raw.push_back(static_cast<uint8_t>(s.size()));
        for (char c : s) {
            raw.push_back(static_cast<uint8_t>(static_cast<uint8_t>(c) + 0x64u));
        }
    };
    push_cell("ViewID");
    push_cell("SkinName");
    push_cell("10106");
    push_cell("NFG-42");

    nage64c::TblDocument doc;
    std::string err;
    Check(nage64c::ParseStringTbl(raw, doc, err), "ParseStringTbl valid");
    Check(doc.cols == 2 && doc.data_rows == 1 && doc.rows.size() == 2u, "ParseStringTbl dimensions");
    Check(doc.rows[0][0] == "ViewID" && doc.rows[0][1] == "SkinName", "ParseStringTbl header row");
    Check(doc.rows[1][0] == "10106" && doc.rows[1][1] == "NFG-42", "ParseStringTbl data row");

    // Truncated fails
    std::vector<uint8_t> bad = raw;
    bad.pop_back();
    Check(!nage64c::ParseStringTbl(bad, doc, err), "ParseStringTbl truncated rejected");
}

void TestItemTables() {
    std::vector<uint8_t> cnt_bytes;
    PushU32(cnt_bytes, 27277u);
    uint32_t cnt = 0;
    std::string err;
    Check(nage64c::ParseItemCountTbl(cnt_bytes, cnt, err) && cnt == 27277u, "ParseItemCountTbl");

    std::vector<uint8_t> item_devide(376u * 3u, 0u);
    std::memcpy(item_devide.data(), "TestSword", 9u);
    nage64c::ItemDevideTable tbl;
    Check(nage64c::ParseItemDevideTbl(item_devide, tbl, err) && tbl.record_count == 3u, "ParseItemDevideTbl 3x376B");
    Check(!tbl.sample_names.empty() && tbl.sample_names[0] == "TestSword", "ParseItemDevideTbl name");

    item_devide.push_back(0u);
    Check(!nage64c::ParseItemDevideTbl(item_devide, tbl, err), "ParseItemDevideTbl bad stride rejected");
}

void TestTextures() {
    std::string err;
    nage64c::TextureImage tex;

    // 8bpp .ntb (2x2)
    std::vector<uint8_t> ntb8(6u + 1024u + 4u, 0u);
    ntb8[0] = 1u;
    ntb8[1] = 2u; ntb8[2] = 0u;
    ntb8[3] = 2u; ntb8[4] = 0u;
    ntb8[5] = 8u;
    // Palette entry 5 -> BGR(10, 20, 30)
    ntb8[6u + 5u * 4u + 0u] = 10u;
    ntb8[6u + 5u * 4u + 1u] = 20u;
    ntb8[6u + 5u * 4u + 2u] = 30u;
    ntb8[6u + 1024u] = 5u;
    Check(nage64c::ParseNtbFile(ntb8, tex, err, true), "ParseNtbFile 8bpp");
    Check(tex.bgra32.size() == 16u && tex.bgra32[0] == 10u && tex.bgra32[1] == 20u && tex.bgra32[2] == 30u,
          "ParseNtbFile 8bpp palette lookup");

    // 24bpp .ntb (3x2)
    std::vector<uint8_t> ntb24(6u + 6u * 3u, 0x55u);
    ntb24[1] = 3u; ntb24[2] = 0u;
    ntb24[3] = 2u; ntb24[4] = 0u;
    ntb24[5] = 24u;
    Check(nage64c::ParseNtbFile(ntb24, tex, err, true) && tex.bgra32.size() == 24u, "ParseNtbFile 24bpp");

    // 32bpp .ntb (2x2)
    std::vector<uint8_t> ntb32(6u + 4u * 4u, 0xAAu);
    ntb32[1] = 2u; ntb32[2] = 0u;
    ntb32[3] = 2u; ntb32[4] = 0u;
    ntb32[5] = 32u;
    Check(nage64c::ParseNtbFile(ntb32, tex, err, true) && tex.bgra32.size() == 16u, "ParseNtbFile 32bpp");

    // .ntt 24bpp with 4B/px RGBA payload + 24bpp 3B/px + 32bpp 4B/px
    std::vector<uint8_t> ntt24_4(6u + 4u * 4u, 0x77u);
    ntt24_4[1] = 2u; ntt24_4[2] = 0u;
    ntt24_4[3] = 2u; ntt24_4[4] = 0u;
    ntt24_4[5] = 24u;
    Check(nage64c::ParseNttFile(ntt24_4, tex, err, true) && tex.storage_bytes_per_pixel == 4u, "ParseNttFile 24bpp 4B/px");

    std::vector<uint8_t> ntt24_3(6u + 4u * 3u, 0x88u);
    ntt24_3[1] = 2u; ntt24_3[2] = 0u;
    ntt24_3[3] = 2u; ntt24_3[4] = 0u;
    ntt24_3[5] = 24u;
    Check(nage64c::ParseNttFile(ntt24_3, tex, err, true) && tex.storage_bytes_per_pixel == 3u, "ParseNttFile 24bpp 3B/px");

    ntt24_3.pop_back();
    Check(!nage64c::ParseNttFile(ntt24_3, tex, err, false), "ParseNttFile bad size rejected");
}

void TestMapAndFifAndBin() {
    std::string err;

    // .MAP 4x3
    const uint16_t w = 4u, h = 3u;
    std::vector<uint8_t> map_raw(0x134u + static_cast<size_t>(w) * h * 192u, 0u);
    map_raw[0x80] = static_cast<uint8_t>(w);
    map_raw[0x82] = static_cast<uint8_t>(h);
    const float ts = 8.0f;
    std::memcpy(map_raw.data() + 0x84u, &ts, sizeof(ts));
    const float nz = 1.0f;
    std::memcpy(map_raw.data() + 0x134u + 8u, &nz, sizeof(nz));

    nage64c::MapTerrain map;
    Check(nage64c::ParseMapFile(map_raw, map, err, true), "ParseMapFile valid");
    Check(map.width == 4u && map.height == 3u && map.tile_size == 8.0f, "ParseMapFile header");
    Check(map.tile_nz.size() == 12u && map.tile_nz[0] == 1.0f, "ParseMapFile tile decode");

    map_raw.pop_back();
    Check(!nage64c::ParseMapFile(map_raw, map, err, false), "ParseMapFile bad size rejected");

    // .fif Legacy + CDFF
    std::vector<uint8_t> fif_legacy(132u + 2u * 32u, 0u);
    std::memcpy(fif_legacy.data(), "borbon\\test.fif", 15u);
    fif_legacy[128] = 2u;
    nage64c::FifDocument fif;
    Check(nage64c::ParseFifFile(fif_legacy, fif, err) && fif.variant == nage64c::FifVariant::LegacyPath && fif.count_a == 2u,
          "ParseFifFile legacy");

    std::vector<uint8_t> fif_cdff(32u, 0u);
    fif_cdff[0] = 'C'; fif_cdff[1] = 'D'; fif_cdff[2] = 'F'; fif_cdff[3] = 'F';
    fif_cdff[4] = 0x00u; fif_cdff[6] = 0x04u;
    Check(nage64c::ParseFifFile(fif_cdff, fif, err) && fif.variant == nage64c::FifVariant::Cdff, "ParseFifFile CDFF");

    // .bin mesh headers + non-mesh classification
    Check(nage64c::IsNonMeshBin("C:\\Nage9-Test64\\data.bin"), "IsNonMeshBin data.bin");
    Check(nage64c::IsNonMeshBin("C:\\Nage9-Test64\\char\\filter.bin"), "IsNonMeshBin filter.bin");
    Check(!nage64c::IsNonMeshBin("C:\\Nage9-Test64\\item\\sword.bin"), "IsNonMeshBin mesh item");

    for (int32_t ver : {6, 21, 101, 3301}) {
        std::vector<uint8_t> bin_raw;
        PushI32(bin_raw, 4);
        PushI32(bin_raw, 2);
        PushI32(bin_raw, 0);
        PushI32(bin_raw, ver);
        nage64c::BinMeshHeader hdr;
        Check(nage64c::ParseBinMeshHeader(bin_raw, hdr, err) && hdr.version == ver, "ParseBinMeshHeader version");
    }
}

void TestCryptoAndFraming() {
    for (uint32_t variant : {0x10u, 0x20u, 0x40u, 0x80u}) {
        for (bool shuffle : {true, false}) {
            nage64c::LegacyClientCrypto srv, cli;
            Check(srv.InitServerRandom(0x123456u + variant, variant, shuffle), "Crypto InitServerRandom");
            const auto hs = srv.BuildHandshakePacket();
            Check(hs.size() == 66u && hs[0] == 0x2Bu && hs[1] == 0x29u, "Crypto handshake header");
            Check(cli.InitFromDescriptor(std::span<const uint8_t>(hs.data() + 2u, 64u)), "Crypto InitFromDescriptor");

            // Multi-packet round-trip verifying LCG synchronization across packets of varying tail sizes
            for (size_t len : {2u, 3u, 11u, 36u, 67u, 128u}) {
                std::vector<uint8_t> plain(len);
                for (size_t i = 0; i < len; ++i) {
                    plain[i] = static_cast<uint8_t>((i * 37u + variant) & 0xFFu);
                }
                std::vector<uint8_t> env, dec;
                Check(cli.SealEnvelope(plain, env), "Crypto SealEnvelope");
                Check(srv.OpenEnvelope(env, dec) && dec == plain, "Crypto OpenEnvelope exact match");
            }

            // Tamper test
            std::vector<uint8_t> plain{0x11u, 0x27u, 0x06u, 0x06u, 'a', 'b', 'c', 'd'};
            std::vector<uint8_t> env, dec;
            Check(cli.SealEnvelope(plain, env), "Crypto SealEnvelope tamper");
            env[0] ^= 0x01u; // corrupt CRC
            Check(!srv.OpenEnvelope(env, dec), "Crypto OpenEnvelope rejects corrupted CRC");
        }
    }

    // Framing test
    nage64c::PacketWriter w;
    w.WriteU16(0x2711u);
    w.WriteU32(0x12345678u);
    std::vector<uint8_t> frame;
    Check(w.BuildFrame(frame) && frame.size() == 8u, "PacketWriter BuildFrame");
    std::array<nage64c::PacketView, 4> views{};
    const auto ex = nage64c::ExtractFrames(frame, views, true);
    Check(ex.packet_count == 1u && ex.consumed_bytes == 8u && views[0].payload_size == 6u, "ExtractFrames");
}

bool SendTestFrame(SOCKET s, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> frame;
    frame.reserve(2u + payload.size());
    const uint16_t len = static_cast<uint16_t>(payload.size());
    frame.push_back(static_cast<uint8_t>(len & 0xFFu));
    frame.push_back(static_cast<uint8_t>((len >> 8u) & 0xFFu));
    frame.insert(frame.end(), payload.begin(), payload.end());
    size_t sent = 0;
    while (sent < frame.size()) {
        const int n = ::send(s, reinterpret_cast<const char*>(frame.data() + sent),
                             static_cast<int>(frame.size() - sent), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool RecvTestFrame(SOCKET s, std::vector<uint8_t>& rx, std::vector<uint8_t>& out) {
    uint8_t tmp[2048]{};
    std::array<nage64c::PacketView, 1> views{};
    for (int i = 0; i < 40; ++i) {
        if (!rx.empty()) {
            const auto ex = nage64c::ExtractFrames(rx, views, true);
            if (ex.packet_count > 0u) {
                out.assign(views[0].payload, views[0].payload + views[0].payload_size);
                rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
                return true;
            }
        }
        const int n = ::recv(s, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
        if (n <= 0) return false;
        rx.insert(rx.end(), tmp, tmp + n);
    }
    return false;
}

SOCKET BindLoopbackEphemeral(uint16_t& out_port) {
    SOCKET ls = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) return INVALID_SOCKET;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = 0;
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::bind(ls, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(ls, 1) != 0) {
        ::closesocket(ls);
        return INVALID_SOCKET;
    }
    int alen = sizeof(addr);
    if (::getsockname(ls, reinterpret_cast<sockaddr*>(&addr), &alen) != 0) {
        ::closesocket(ls);
        return INVALID_SOCKET;
    }
    out_port = ntohs(addr.sin_port);
    return ls;
}

void TestConnectLoopback() {
    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        Check(false, "TestConnectLoopback WSAStartup");
        return;
    }

    uint16_t login_port = 0, agent_port = 0;
    SOCKET login_ls = BindLoopbackEphemeral(login_port);
    SOCKET agent_ls = BindLoopbackEphemeral(agent_port);
    Check(login_ls != INVALID_SOCKET && agent_ls != INVALID_SOCKET, "BindLoopbackEphemeral");
    if (login_ls == INVALID_SOCKET || agent_ls == INVALID_SOCKET) {
        if (login_ls != INVALID_SOCKET) ::closesocket(login_ls);
        if (agent_ls != INVALID_SOCKET) ::closesocket(agent_ls);
        ::WSACleanup();
        return;
    }

    std::thread server_thread([&]() {
        // 1. Login handshake
        SOCKET lc = ::accept(login_ls, nullptr, nullptr);
        if (lc != INVALID_SOCKET) {
            nage64c::LegacyClientCrypto lcrypto;
            lcrypto.InitServerRandom(0xBEEFu, 0x80u, true);
            const auto hs = lcrypto.BuildHandshakePacket();
            SendTestFrame(lc, std::vector<uint8_t>(hs.begin(), hs.end()));

            std::vector<uint8_t> rx, env, plain;
            if (RecvTestFrame(lc, rx, env) && lcrypto.OpenEnvelope(env, plain) &&
                plain.size() >= 36u && plain[0] == 0x11u && plain[1] == 0x27u) {
                nage64c::PacketWriter ok(8 + 45);
                ok.WriteU16(0x2712u);
                ok.WriteU8(1u);
                ok.WriteU32(199001u);
                ok.WriteU8(1u);
                std::vector<uint8_t> char45(45u, 0u);
                char45[6] = 1u;
                ok.WriteBytes(char45);
                SendTestFrame(lc, std::vector<uint8_t>(ok.payload().begin(), ok.payload().end()));

                nage64c::PacketWriter ver(6);
                ver.WriteU16(0x0009u);
                ver.WriteU32(0x04082401u);
                SendTestFrame(lc, std::vector<uint8_t>(ver.payload().begin(), ver.payload().end()));

                if (RecvTestFrame(lc, rx, env) && lcrypto.OpenEnvelope(env, plain) &&
                    plain.size() == 2u && plain[0] == 0x0Au &&
                    RecvTestFrame(lc, rx, env) && lcrypto.OpenEnvelope(env, plain) &&
                    plain.size() == 3u && plain[0] == 0x17u && plain[1] == 0x27u && plain[2] == 1u) {
                    SendTestFrame(lc, std::vector<uint8_t>{0x1Au, 0x27u, 1u});
                    if (RecvTestFrame(lc, rx, env) && lcrypto.OpenEnvelope(env, plain) &&
                        plain.size() == 3u && plain[0] == 0xBCu && plain[1] == 0x0Bu) {
                        nage64c::PacketWriter bbd(37);
                        bbd.WriteU16(0x0BBDu);
                        bbd.WriteU32(777u);
                        bbd.WriteU32(11u); bbd.WriteU32(22u); bbd.WriteU32(33u); bbd.WriteU32(44u);
                        bbd.WriteFixedString("127.0.0.1", 15);
                        SendTestFrame(lc, std::vector<uint8_t>(bbd.payload().begin(), bbd.payload().end()));
                    }
                }
            }
            ::closesocket(lc);
        }
        ::closesocket(login_ls);

        // 2. Agent handshake
        SOCKET ac = ::accept(agent_ls, nullptr, nullptr);
        if (ac != INVALID_SOCKET) {
            std::vector<uint8_t> rx, pkt;
            if (RecvTestFrame(ac, rx, pkt) && pkt.size() == 22u && pkt[0] == 0xC2u && pkt[1] == 0x0Bu) {
                nage64c::LegacyClientCrypto acrypto;
                acrypto.InitServerRandom(0xCAFEu, 0x20u, true);
                auto hs = acrypto.BuildHandshakePacket();
                hs[0] = 0xC3u; hs[1] = 0x0Bu;
                SendTestFrame(ac, std::vector<uint8_t>(hs.begin(), hs.end()));

                std::vector<uint8_t> c32(2760u, 0u);
                c32[0] = 0x32u; c32[1] = 0x0Cu;
                c32[0x0Du] = 1u;
                c32[0x1Au] = 5u; // level 5
                c32[0x6Fu] = 8u;
                std::memcpy(c32.data() + 0x70u, "LoopHero", 8u);
                SendTestFrame(ac, c32);

                std::vector<uint8_t> env, plain;
                if (RecvTestFrame(ac, rx, env) && acrypto.OpenEnvelope(env, plain) &&
                    plain.size() == 6u && plain[0] == 0x20u && plain[1] == 0x0Cu) {
                    SendTestFrame(ac, std::vector<uint8_t>{0x20u, 0x0Cu, 0x01u, 0x00u});
                }
            }
            ::closesocket(ac);
        }
        ::closesocket(agent_ls);
    });

    nage64c::ConnectConfig cfg{};
    cfg.host = "127.0.0.1";
    cfg.login_port = login_port;
    cfg.agent_port = agent_port;
    cfg.user = "test64";
    cfg.password = "test64";
    cfg.slot = 1u;
    cfg.timeout_ms = 3000;

    nage64c::ConnectResult res{};
    const bool ok = nage64c::RunConnectTest(cfg, res);
    server_thread.join();
    ::WSACleanup();

    Check(ok, "RunConnectTest loopback ok");
    Check(cfg.password.empty(), "RunConnectTest scrubbed password");
    Check(res.prop_id == 199001u && res.char_id == 777u && res.char_level == 5u &&
          res.char_name == "LoopHero" && res.ping_acked, "RunConnectTest enter-world fields");
}

} // namespace

void TestTerrainAndMeshBuilder() {
    // 2x2 synthetic .MAP
    constexpr size_t kW = 2, kH = 2;
    std::vector<uint8_t> map(nage64c::MapTerrain::kHeaderSize + kW * kH * nage64c::MapTerrain::kTileStride, 0u);
    map[0x80] = 2u; map[0x82] = 2u;
    const float ts = 8.0f;
    std::memcpy(map.data() + 0x84, &ts, 4);
    nage64c::MeshSubpart terrain;
    uint16_t ow = 0, oh = 0; float ots = 0.0f; std::string err;
    Check(nage64c::BuildTerrainMeshFromMap(map, terrain, ow, oh, ots, err) &&
          ow == 2 && oh == 2 && terrain.vertices.size() == 16u && terrain.indices.size() == 24u,
          "BuildTerrainMeshFromMap 2x2");
    nage64c::BinMesh3D bm;
    Check(!nage64c::ParseBinMesh3D(std::vector<uint8_t>(16, 0u), bm, err), "ParseBinMesh3D rejects too-small");

    // Synthetic .bif (1 entry) + .imp (1 row)
    std::vector<uint8_t> bif(0x26u + 82u, 0u);
    bif[0x22] = 1u;
    bif[0x26] = 0x05u; bif[0x27] = 0x10u; // 4101
    std::memcpy(bif.data() + 0x28, "1ab17.eif", 9u);
    std::unordered_map<uint16_t, std::string> bif_map;
    Check(nage64c::ParseBifFile(bif, bif_map, err) && bif_map[4101u] == "1ab17.eif", "ParseBifFile valid");
    std::vector<nage64c::ImpPlacement> imps;
    Check(nage64c::ParseImpFile("200\nIMPORT_INFORMATION\n0, 473.0, 22.0, 517.0, 1.5, 4101, 0, -1, -1\n", imps, err) &&
          imps.size() == 1u && imps[0].building_id == 4101u && imps[0].x == 473.0f, "ParseImpFile valid");

    // Obstacle wall-slide collision & camera occlusion ray
    std::vector<nage64c::ObstacleDisc> obs = {{100.0f, 100.0f, 6.0f, 10.0f}};
    float wx = 102.0f, wz = 100.0f;
    nage64c::ResolveObstacleCollision(wx, wz, 500.0f, 500.0f, obs, 0.8f);
    Check(wx >= 106.8f && std::fabs(wz - 100.0f) < 0.01f, "ResolveObstacleCollision pushes out cleanly");
    float cx = -5.0f, cz = 999.0f;
    nage64c::ResolveObstacleCollision(cx, cz, 500.0f, 500.0f, obs, 0.8f);
    Check(cx == 4.0f && cz == 496.0f, "ResolveObstacleCollision clamps map bounds");
    Check(nage64c::SegmentHitsOccluder(80.0f, 100.0f, 120.0f, 100.0f, obs), "SegmentHitsOccluder hits center");
    Check(!nage64c::SegmentHitsOccluder(80.0f, 120.0f, 120.0f, 120.0f, obs), "SegmentHitsOccluder misses clear ray");

    // Synthetic .sqb (2 entries)
    std::vector<uint8_t> sqb(4u + 2u * 28u, 0u);
    sqb[0] = 2u;
    sqb[4] = 10u; sqb[8] = 20u;
    sqb[32] = 57u; sqb[36] = 67u;
    std::vector<nage64c::SqbRange> ranges;
    Check(nage64c::ParseSqbFile(sqb, ranges, err) && ranges.size() == 2u &&
          ranges[0].start == 10u && ranges[0].end == 20u &&
          ranges[1].start == 57u && ranges[1].end == 67u, "ParseSqbFile valid");

    // Exact ItemDevide icon map check against real Square Stick (21001 -> item00, row 4, col 2 = cell 25)
    std::unordered_map<uint16_t, nage64c::ItemIconRef> icon_map;
    if (std::filesystem::exists("C:\\Nage9-Test64\\ItemTable\\ItemDevide42.tbl")) {
        Check(nage64c::LoadItemIconMap("C:\\Nage9-Test64", icon_map) &&
              icon_map.count(21001u) == 1u &&
              icon_map[21001u].sheet == 0u &&
              icon_map[21001u].cell == 25u, "LoadItemIconMap Square Stick exact");
    }
}

int main() {
    TestTblDecoding();
    TestTerrainAndMeshBuilder();
    TestItemTables();
    TestTextures();
    TestMapAndFifAndBin();
    TestCryptoAndFraming();
    TestConnectLoopback();
    std::printf("[nage64_client_tests] fails=%d\n", g_fails);
    return g_fails == 0 ? 0 : 1;
}
