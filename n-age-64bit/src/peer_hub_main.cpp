#include "nage64/game_store.hpp"
#include "nage64/legacy_client_crypto.hpp"
#include "nage64/legacy_enter_world.hpp"
#include "nage64/packet_framing.hpp"
#include "nage64/spawn_world.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

struct PendingHandoff {
    uint32_t prop_id = 0;
    uint32_t char_id = 0;
    std::array<uint32_t, 4> keys{};
};

struct ActiveClient {
    SOCKET sock = INVALID_SOCKET;
    std::mutex send_mu;
    // Guarded by g_world_mu. self.id stays 0 until 0x0C32 has been sent.
    nage64::WorldEntity self{};
    nage64::EntityView view{};
    std::vector<uint8_t> move_packet; // latest walk/stop, not yet relayed to others
    uint16_t sp = 0;
    uint16_t weapon_durability = 0;
    int64_t last_hit_ms = 0;
};

std::atomic<bool> g_stop{false};
std::mutex g_agent_mu;
std::mutex g_handoff_mu;
std::mutex g_cli_mu;
std::unordered_map<uint32_t, PendingHandoff> g_handoffs;
std::unordered_map<uint32_t, std::shared_ptr<ActiveClient>> g_active_clients;
std::unordered_map<uint32_t, nage64::EnterWorldSnapshot> g_pending_snapshots;
std::mutex g_world_mu; // lock order: g_cli_mu, g_world_mu, ActiveClient::send_mu
nage64::SpawnWorld g_world{static_cast<uint32_t>(::GetTickCount64())};
std::string g_spawn_path;
nage64::ShopTable g_shops;                                             // g_world_mu

// A character in play. With a database it lives here until its last change is saved and the player has left;
// without one it stays until the server stops.
struct LiveChar {
    bool stored = false; // comes from the database
    bool dirty = false;  // has changes the database does not have yet
    nage64::CharSave data{};
    std::shared_ptr<ActiveClient> owner; // the session playing it now
    std::shared_ptr<std::mutex> save_mu = std::make_shared<std::mutex>(); // lock before g_world_mu
};
std::unordered_map<uint32_t, LiveChar> g_chars; // g_world_mu
std::unique_ptr<nage64::GameStore> g_store;     // null = offline, synthetic characters
uint32_t g_next_serial = 0x10000000u;           // g_world_mu
uint32_t g_serial_end = 0xFFFFFFFFu;            // g_world_mu; first serial not reserved for us
constexpr uint32_t kSerialBlock = 1000u;
SOCKET g_agent_sock = INVALID_SOCKET;
std::string g_map_host = "127.0.0.1";
std::atomic<uint16_t> g_map_port{0};
std::atomic<int> g_sys_rx_count{0};
std::atomic<int> g_agent_rx_count{0};
std::atomic<int> g_client_conns{0};
std::atomic<int> g_be0_rx_count{0};
std::atomic<int> g_bfb_rx_count{0};
std::atomic<int> g_handoff_count{0};
std::atomic<int> g_agent_auth_ok{0};
std::atomic<int> g_agent_auth_fail{0};
std::atomic<int> g_legacy_fwd_pkts{0};
std::atomic<int> g_enter_world_ok{0};
std::atomic<bool> g_log_client_ops{false}; // --log-client-ops: hex dump of decrypted client -> map packets
std::atomic<uint64_t> g_crypto_seed{0x64616765ULL};

constexpr uint16_t kAgentClientLoginReq = 0x0BC2u; // FUN_00410670
constexpr uint16_t kAgentClientKeyReply = 0x0BC3u; // FUN_004114C0 (66B)
constexpr uint16_t kAgentClientErrReply = 0x0BC4u; // FUN_00411530 (4B)
constexpr uint16_t kMapNotifyCharLogin  = 0x0005u; // 7B: [0x05 0x00 0x01][char_id u32]

void LogClientOp(uint32_t char_id, std::span<const uint8_t> plain) {
    constexpr size_t kMaxDump = 64;
    const unsigned op = plain.size() >= 2 ? plain[0] | (static_cast<unsigned>(plain[1]) << 8u) : 0u;
    std::string hex;
    char two[3]{};
    for (size_t i = 0; i < std::min(plain.size(), kMaxDump); ++i) {
        std::snprintf(two, sizeof(two), "%02X", plain[i]);
        hex += two;
    }
    std::printf("[peer-hub:c2m] t=%llu char_id=%u op=0x%04X len=%zu hex=%s%s\n",
                static_cast<unsigned long long>(::GetTickCount64()), char_id, op, plain.size(), hex.c_str(),
                plain.size() > kMaxDump ? "..." : "");
    std::fflush(stdout);
}

// Writes one character as it is right now. Never call with g_world_mu held.
// A failed save stays dirty and SaveLoop tries again.
bool SaveChar(uint32_t char_id) {
    std::shared_ptr<std::mutex> save_mu;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        const auto it = g_chars.find(char_id);
        if (it == g_chars.end() || !it->second.stored) return true;
        save_mu = it->second.save_mu;
    }
    std::lock_guard<std::mutex> one_at_a_time(*save_mu); // so an older copy can never overwrite a newer one
    nage64::CharSave copy;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        const auto it = g_chars.find(char_id);
        if (it == g_chars.end()) return true;
        auto& c = it->second;
        if (c.owner && c.owner->self.id != 0) {
            c.data.map_id = c.owner->self.map_id;
            c.data.x = c.owner->self.x;
            c.data.z = c.owner->self.z;
        }
        copy = c.data;
        c.dirty = false;
    }
    std::string error;
    const auto r = g_store->Save(copy, error);
    if (r == nage64::StoreResult::Ok) return true;
    std::shared_ptr<ActiveClient> owner;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        const auto it = g_chars.find(char_id);
        if (it == g_chars.end()) return true;
        if (r == nage64::StoreResult::Error) it->second.dirty = true;
        else owner = it->second.owner;
    }
    if (r == nage64::StoreResult::Error) {
        std::printf("[peer-hub:save] FAILED char_id=%u, will try again: %s\n", char_id, error.c_str());
        std::fflush(stdout);
        return false;
    }
    std::printf("[peer-hub:save] char_id=%u was deleted from the database, ending its session\n", char_id);
    std::fflush(stdout);
    if (owner) {
        std::lock_guard<std::mutex> lock(owner->send_mu);
        if (owner->sock != INVALID_SOCKET) ::shutdown(owner->sock, SD_BOTH);
    }
    return true;
}

// Forgets a stored character once nobody plays it and everything is saved.
void ReleaseChar(uint32_t char_id) {
    std::scoped_lock lock(g_cli_mu, g_world_mu);
    const auto it = g_chars.find(char_id);
    if (it == g_chars.end() || !it->second.stored) return;
    if (!g_active_clients.contains(char_id) && !it->second.dirty) g_chars.erase(it);
}

// Positions every 30 s, and once a second whatever could not be saved before.
void SaveLoop() {
    int64_t last_full = static_cast<int64_t>(::GetTickCount64());
    while (!g_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        const int64_t now = static_cast<int64_t>(::GetTickCount64());
        const bool full = now - last_full >= 30'000;
        if (full) last_full = now;
        std::vector<uint32_t> due;
        {
            std::lock_guard<std::mutex> lock(g_world_mu);
            for (const auto& [id, c] : g_chars) {
                if (c.stored && (c.dirty || (full && c.owner))) due.push_back(id);
            }
        }
        for (const uint32_t id : due) {
            if (!SaveChar(id)) break; // the database is away; the rest would only wait for it too
            ReleaseChar(id);
        }
    }
}

// Keeps the server-side copy of a player's position in step with what that client reports.
void TrackPlayerMove(ActiveClient& ac, std::span<const uint8_t> plain) {
    if (plain.size() < 2) return;
    const auto u16 = [&](size_t off) {
        return static_cast<uint16_t>(plain[off] | (static_cast<unsigned>(plain[off + 1]) << 8u));
    };
    const uint16_t op = u16(0);
    std::lock_guard<std::mutex> lock(g_world_mu);
    auto& e = ac.self;
    if (e.id == 0) return;
    if (op == nage64::kOpClientWalk && plain.size() >= 12) {
        e.speed = static_cast<float>(u16(2)) * 0.1f;
        e.x = static_cast<float>(u16(4)) * 0.05f;
        e.z = static_cast<float>(u16(6)) * 0.05f;
        e.tx = static_cast<float>(u16(8)) * 0.05f;
        e.tz = static_cast<float>(u16(10)) * 0.05f;
        e.direction = nage64::DirectionTo(e.tx - e.x, e.tz - e.z);
        e.moving = true;
        ac.move_packet = nage64::EncodeEntityWalk(e);
    } else if (op == nage64::kOpEntityStop && plain.size() >= 7) {
        e.direction = static_cast<uint8_t>(plain[2] & 31u);
        e.x = static_cast<float>(u16(3)) * 0.05f;
        e.z = static_cast<float>(u16(5)) * 0.05f;
        e.moving = false;
        ac.move_packet = nage64::EncodeEntityStop(e);
    }
}

void OnSignal(int) {
    g_stop.store(true);
}

std::atomic<bool> g_finished{false};

// Closing the console window would otherwise end the process before the last save.
BOOL WINAPI OnConsole(DWORD) {
    g_stop.store(true);
    for (int i = 0; i < 90 && !g_finished.load(); ++i) ::Sleep(50);
    return TRUE;
}

bool SendAllRaw(SOCKET s, const uint8_t* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        const int n = ::send(s, reinterpret_cast<const char*>(data + sent), static_cast<int>(len - sent), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool SendFrame(SOCKET s, std::span<const uint8_t> payload) {
    if (s == INVALID_SOCKET || payload.size() > 0xFFFFu) return false;
    std::vector<uint8_t> f;
    f.reserve(2 + payload.size());
    const uint16_t len = static_cast<uint16_t>(payload.size());
    f.push_back(static_cast<uint8_t>(len & 0xFFu));
    f.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
    f.insert(f.end(), payload.begin(), payload.end());
    return SendAllRaw(s, f.data(), f.size());
}

bool SendBootTableBurst(SOCKET s) {
    // Exact live N-Age 9.0 boot table sequence captured from map30/map31
    const uint8_t ef0[] = {0xF0, 0x0E, 0xF6, 0x02}; // 758
    if (!SendFrame(s, ef0)) return false;
    const uint8_t d5b[] = {0x5B, 0x0D, 0x01, 0x00, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00};
    for (int i = 0; i < 758; ++i) {
        if (!SendFrame(s, d5b)) return false;
    }
    const uint8_t ef1[] = {0xF1, 0x0E};
    const uint8_t e1a[] = {0x1A, 0x0E, 0x16, 0x49}; // 18710
    const uint8_t e85[] = {0x85, 0x0E, 0x1F, 0x10, 0x49}; // 31, 18704
    const uint8_t d83[] = {0x83, 0x0D, 0x11}; // 17
    const uint8_t d85[] = {0x85, 0x0D};
    const uint8_t ed6[] = {0xD6, 0x0E, 0x06}; // 6
    const uint8_t ed8[] = {0xD8, 0x0E};
    const uint8_t dfd[] = {0xFD, 0x0D, 0x40, 0x42, 0x0F, 0x00, 0x80, 0x84, 0x1E, 0x00, 0x40, 0x42, 0x0F, 0x00, 0xCC, 0xCC, 0xCC, 0xCC};
    nage64::PacketWriter d3c; d3c.WriteU16(0x0D3C); d3c.WriteU16(20);
    nage64::PacketWriter db5; db5.WriteU16(0x0DB5); db5.WriteU16(6);
    nage64::PacketWriter f96; f96.WriteU16(0x0F96); f96.WriteU16(200);
    nage64::PacketWriter d5c; d5c.WriteU16(0x0D5C); d5c.WriteU16(3);
    d5c.WriteU32(0); d5c.WriteU32(1'000'000); d5c.WriteU32(2'000'000);

    return SendFrame(s, ef1) && SendFrame(s, e1a) && SendFrame(s, e85) &&
           SendFrame(s, d83) && SendFrame(s, d85) && SendFrame(s, ed6) &&
           SendFrame(s, ed8) && SendFrame(s, dfd) &&
           SendFrame(s, d3c.payload()) && SendFrame(s, db5.payload()) &&
           SendFrame(s, f96.payload()) && SendFrame(s, d5c.payload());
}

// Reloads the spawn table and npc_shops.tsv beside it when a time stamp changes. A bad file keeps the old data.
bool ReloadSpawnsIfChanged(std::filesystem::file_time_type& last, std::filesystem::file_time_type& last_shops, int64_t now_ms) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(std::filesystem::path(g_spawn_path), ec);
    if (ec) return false;
    const auto shop_path = std::filesystem::path(g_spawn_path).replace_filename("npc_shops.tsv");
    const auto st = std::filesystem::last_write_time(shop_path, ec);
    const bool shops_changed = !ec && st != last_shops;
    if (t == last && !shops_changed) return false;
    if (shops_changed) {
        std::ifstream sf(shop_path, std::ios::binary);
        if (!sf) return false;
        const std::string stext((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>());
        last_shops = st;
        nage64::ShopTable shops;
        std::string serror;
        std::string items;
        if (std::ifstream f(std::filesystem::path(g_spawn_path).replace_filename("items.tsv"), std::ios::binary); f) {
            items.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        }
        if (shops.Parse(stext, serror) && (items.empty() || shops.ParseItems(items, serror))) {
            std::lock_guard<std::mutex> lock(g_world_mu);
            g_shops = std::move(shops);
            std::printf("[peer-hub:world] loaded %zu npc shops, %zu items\n", g_shops.shops().size(), g_shops.item_count());
        } else {
            std::printf("[peer-hub:world] npc shops NOT loaded, keeping the old ones: %s\n", serror.c_str());
        }
        std::fflush(stdout);
    }
    std::ifstream f(std::filesystem::path(g_spawn_path), std::ios::binary);
    if (!f) return false;
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    last = t;
    std::vector<nage64::SpawnDef> defs;
    std::string error;
    if (!nage64::ParseSpawnTable(text, defs, error)) {
        std::printf("[peer-hub:world] spawn table NOT loaded, keeping the old one: %s\n", error.c_str());
        std::fflush(stdout);
        return false;
    }
    std::lock_guard<std::mutex> lock(g_world_mu);
    g_world.Reset(defs, now_ms, &g_shops);
    std::printf("[peer-hub:world] loaded %zu spawn rows -> %zu entities\n", defs.size(), g_world.entities().size());
    std::fflush(stdout);
    return true;
}

void WorldLoop() {
    std::filesystem::file_time_type last{}, last_shops{};
    int64_t last_check = 0, last_ms = static_cast<int64_t>(::GetTickCount64());
    while (!g_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const int64_t now = static_cast<int64_t>(::GetTickCount64());
        bool reloaded = false;
        if (!g_spawn_path.empty() && now - last_check >= 1000) {
            last_check = now;
            reloaded = ReloadSpawnsIfChanged(last, last_shops, now);
        }
        std::vector<std::shared_ptr<ActiveClient>> clients;
        {
            std::lock_guard<std::mutex> lock(g_cli_mu);
            for (const auto& [id, ac] : g_active_clients) clients.push_back(ac);
        }
        std::vector<std::pair<std::shared_ptr<ActiveClient>, std::vector<std::vector<uint8_t>>>> outbox;
        {
            std::lock_guard<std::mutex> lock(g_world_mu);
            auto updates = g_world.Tick(now);
            const float dt = static_cast<float>(now - last_ms) / 1000.0f;
            last_ms = now;
            std::vector<const nage64::WorldEntity*> all;
            for (const auto& e : g_world.entities()) all.push_back(&e);
            for (const auto& ac : clients) {
                if (ac->self.id == 0) continue;
                nage64::AdvanceEntity(ac->self, dt);
                all.push_back(&ac->self);
                if (!ac->move_packet.empty()) updates.push_back({ac->self.id, std::move(ac->move_packet)});
                ac->move_packet.clear();
            }
            for (const auto& ac : clients) {
                if (ac->self.id == 0) continue;
                std::vector<std::vector<uint8_t>> out;
                if (reloaded) { // ids are reused by the new table, so clear the old ones first
                    for (const uint32_t id : ac->view.known) out.push_back(nage64::EncodeEntityRemove(id));
                    ac->view.known.clear();
                }
                const auto before = ac->view.known;
                auto view = nage64::RefreshView(ac->view, ac->self.id, ac->self.map_id, ac->self.x, ac->self.z, all);
                out.insert(out.end(), std::make_move_iterator(view.begin()), std::make_move_iterator(view.end()));
                // Newly shown entities already carry their current movement in 0x0BE5.
                for (const auto& u : updates) {
                    if (before.contains(u.id) && ac->view.known.contains(u.id)) out.push_back(u.packet);
                }
                if (!out.empty()) outbox.emplace_back(ac, std::move(out));
            }
        }
        for (auto& [ac, packets] : outbox) {
            std::lock_guard<std::mutex> lock(ac->send_mu);
            if (ac->sock == INVALID_SOCKET) continue; // the client left meanwhile
            for (const auto& p : packets) {
                if (!SendFrame(ac->sock, p)) break;
            }
        }
    }
}

// Attacks and animations. Returns true when the packet is dealt with here and must not go to the map server.
bool HandleCombat(const std::shared_ptr<ActiveClient>& ac, std::span<const uint8_t> plain) {
    if (plain.size() < 2) return false;
    const auto u16 = [&](size_t off) {
        return static_cast<uint16_t>(plain[off] | (static_cast<unsigned>(plain[off + 1]) << 8u));
    };
    const auto u32 = [&](size_t off) { return u16(off) | (static_cast<uint32_t>(u16(off + 2)) << 16u); };
    const uint16_t op = u16(0);
    const bool single = op == nage64::kOpClientHit && plain.size() >= 19;
    const bool area = op == nage64::kOpClientAreaHit && plain.size() >= 16;
    const bool anim = op == nage64::kOpEntityAnim && plain.size() >= 9;
    if (!single && !area && !anim) return false;

    std::vector<std::shared_ptr<ActiveClient>> clients;
    {
        std::lock_guard<std::mutex> lock(g_cli_mu);
        for (const auto& [id, c] : g_active_clients) clients.push_back(c);
    }
    std::vector<std::pair<std::shared_ptr<ActiveClient>, std::vector<std::vector<uint8_t>>>> outbox;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        const auto& me = ac->self;
        if (me.id == 0) return !anim;
        std::vector<uint8_t> mine, seen;
        std::vector<nage64::SpawnWorld::Update> stops;
        if (anim) {
            seen = nage64::EncodeEntityAnim(me.id, u16(6), plain[8]);
        } else {
            const int64_t now = static_cast<int64_t>(::GetTickCount64());
            if (now - ac->last_hit_ms < 100) return true;
            ac->last_hit_ms = now;
            const uint16_t skill = u16(single ? 6 : 2);
            std::vector<uint32_t> ids;
            if (single) {
                ids.push_back(u32(2));
            } else {
                const size_t n = std::min({static_cast<size_t>(plain[4]), (plain.size() - 16) / 4, nage64::kMaxAreaTargets});
                for (size_t i = 0; i < n; ++i) {
                    const uint32_t id = u32(16 + 4 * i);
                    if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
                }
            }
            std::vector<nage64::HitTarget> hits;
            for (const uint32_t id : ids) {
                nage64::HitTarget h{};
                const auto r = g_world.Hit(id, me.map_id, me.x, me.z, now, h, stops);
                if (r == nage64::SpawnWorld::HitOutcome::Hit) hits.push_back(h);
                else if (single && r == nage64::SpawnWorld::HitOutcome::OutOfRange) mine = nage64::EncodeMissResult(id, skill, ac->sp);
            }
            if (single && !hits.empty()) {
                mine = nage64::EncodeHitResult(hits[0], skill, ac->sp, ac->weapon_durability);
                seen = nage64::EncodeHitSeen(me.id, hits[0], skill);
            } else if (area && !hits.empty()) {
                mine = nage64::EncodeAreaResult(hits, skill, ac->sp, ac->weapon_durability);
                seen = nage64::EncodeAreaSeen(me.id, hits, skill);
            }
            for (const auto& h : hits) {
                std::printf("[peer-hub:hit] char_id=%u target=0x%08X skill=%u hp=%u%s%s\n", me.id, h.id, skill, h.hp,
                            h.critical ? " CRIT" : "", h.hp == 0 ? " DEAD" : "");
            }
            std::fflush(stdout);
        }
        for (const auto& c : clients) {
            if (c->self.id == 0) continue;
            std::vector<std::vector<uint8_t>> out;
            for (const auto& s : stops) {
                if (c->view.known.contains(s.id)) out.push_back(s.packet);
            }
            if (c == ac) {
                if (!mine.empty()) out.push_back(mine);
            } else if (!seen.empty() && c->view.known.contains(me.id)) {
                out.push_back(seen);
            }
            if (!out.empty()) outbox.emplace_back(c, std::move(out));
        }
    }
    for (auto& [c, packets] : outbox) {
        std::lock_guard<std::mutex> lock(c->send_mu);
        if (c->sock == INVALID_SOCKET) continue;
        for (const auto& p : packets) {
            if (!SendFrame(c->sock, p)) break;
        }
    }
    return true;
}

// Shops, the bag and worn items. Returns true when the packet must not go to the map server.
bool HandleShop(const std::shared_ptr<ActiveClient>& ac, std::span<const uint8_t> plain) {
    std::vector<std::shared_ptr<ActiveClient>> clients;
    {
        std::lock_guard<std::mutex> lock(g_cli_mu);
        for (const auto& [id, c] : g_active_clients) clients.push_back(c);
    }
    std::optional<nage64::BagReply> r;
    std::vector<std::shared_ptr<ActiveClient>> watchers;
    uint32_t me_id = 0;
    bool changed = false;
    const uint16_t op = plain.size() < 2 ? uint16_t{0} : static_cast<uint16_t>(plain[0] | (plain[1] << 8));
    if (op == nage64::kOpBuyItem && g_store) { // new items need serials the database has set aside
        bool empty = false;
        {
            std::lock_guard<std::mutex> lock(g_world_mu);
            empty = g_next_serial >= g_serial_end;
        }
        std::string error;
        const uint32_t first = empty ? g_store->ReserveSerials(kSerialBlock, error) : 0;
        if (first != 0) {
            std::lock_guard<std::mutex> lock(g_world_mu);
            g_next_serial = first;
            g_serial_end = first + kSerialBlock;
        } else if (empty) {
            std::printf("[peer-hub:save] no item serials: %s\n", error.c_str());
            std::fflush(stdout);
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        auto& me = ac->self;
        const auto live = g_chars.find(me.id);
        if (me.id == 0 || live == g_chars.end()) return false;
        if (live->second.owner != ac) return true; // a newer login of this character took over
        me_id = me.id;
        auto& inv = live->second.data.inventory;
        const auto before = inv;
        const auto shop_near = [&](uint32_t npc) -> const nage64::Shop* {
            for (const auto& e : g_world.entities()) {
                if (e.id != npc) continue;
                const bool near_by = e.map_id == me.map_id && std::hypot(e.x - me.x, e.z - me.z) <= nage64::kShopRange;
                return near_by ? g_shops.FindByNpc(e.shop) : nullptr;
            }
            return nullptr;
        };
        if (op == nage64::kOpBuyItem && g_next_serial >= g_serial_end) {
            r = nage64::BagReply{{static_cast<uint8_t>(nage64::kOpBuyItemReject & 0xFFu), static_cast<uint8_t>(nage64::kOpBuyItemReject >> 8u), 0, 0}, false};
        } else {
            r = nage64::HandleShopPacket(inv, g_shops, shop_near, g_next_serial, plain);
        }
        if (!r) return false;
        changed = !(inv == before);
        if (changed && live->second.stored) live->second.dirty = true;
        const uint16_t answer = r->packet.size() < 2 ? uint16_t{0} : static_cast<uint16_t>(r->packet[0] | (r->packet[1] << 8));
        std::printf("[peer-hub:shop] char_id=%u op=0x%04X -> 0x%04X money=%u\n", me_id, op, answer, inv.money);
        std::fflush(stdout);
        if (r->equipment_changed) {
            nage64::EnterWorldSnapshot worn{};
            std::memcpy(worn.equipment.data(), inv.equipment.data(), worn.equipment.size());
            me.weapon = nage64::EquippedWeaponId(worn);
            ac->weapon_durability = nage64::EquippedWeaponDurability(worn);
            // Others learn the new look when the player appears again, which WorldLoop does next.
            for (const auto& c : clients) {
                if (c != ac && c->view.known.erase(me_id) != 0) watchers.push_back(c);
            }
        }
    }
    if (changed) SaveChar(me_id); // before the player hears about it
    const auto send = [](const std::shared_ptr<ActiveClient>& c, const std::vector<uint8_t>& packet) {
        std::lock_guard<std::mutex> lock(c->send_mu);
        if (c->sock != INVALID_SOCKET) SendFrame(c->sock, packet);
    };
    if (!r->packet.empty()) send(ac, r->packet);
    for (const auto& c : watchers) send(c, nage64::EncodeEntityRemove(me_id));
    return true;
}

SOCKET BindListen(const std::string& host, uint16_t port, uint16_t& out_port) {
    SOCKET ls = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int yes = 1;
    ::setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1 ||
        ::bind(ls, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(ls, 64) != 0) {
        ::closesocket(ls);
        return INVALID_SOCKET;
    }
    int len = sizeof(addr);
    ::getsockname(ls, reinterpret_cast<sockaddr*>(&addr), &len);
    out_port = ntohs(addr.sin_port);
    return ls;
}

SOCKET ConnectUpstream(const std::string& host, uint16_t port) {
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return INVALID_SOCKET;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1 ||
        ::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

void HandleSystemClient(SOCKET s, bool trigger_probe) {
    std::vector<uint8_t> rx;
    uint8_t tmp[4096]{};
    nage64::PacketView views[64]{};
    bool boot_sent = false;
    while (!g_stop.load()) {
        const int n = ::recv(s, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
        if (n <= 0) break;
        rx.insert(rx.end(), tmp, tmp + n);
        while (!rx.empty()) {
            const auto ex = nage64::ExtractFrames(rx, views, true);
            if (ex.packet_count == 0) break;
            for (size_t i = 0; i < ex.packet_count; ++i) {
                if (views[i].payload_size < 2) continue;
                const uint16_t op = static_cast<uint16_t>(views[i].payload[0]) |
                                    (static_cast<uint16_t>(views[i].payload[1]) << 8);
                g_sys_rx_count.fetch_add(1);
                if (op == 0x0004 && !boot_sent) {
                    boot_sent = true;
                    uint16_t map_port = 0;
                    if (views[i].payload_size >= 4) {
                        std::memcpy(&map_port, views[i].payload + 2, 2);
                        g_map_port.store(map_port);
                    }
                    std::printf("[peer-hub:sys] 0x0004 map startup port=%u -> sending 771 boot frames\n", map_port);
                    std::fflush(stdout);
                    SendBootTableBurst(s);
                    if (trigger_probe) {
                        const uint8_t cb2[] = {0xB2, 0x0C, 0x94, 0x1A, 0x06, 0x00};
                        const uint8_t bfb[] = {0xFB, 0x0B, 0x03, 0x00};
                        SendFrame(s, cb2);
                        SendFrame(s, bfb);
                    }
                } else if (op == 0x0005 && views[i].payload_size >= 7) {
                    // map_server forwarded 0x0005 [op u16][status u8][char_id u32] from agent_server!
                    // Act as system_server: load CharInfo (or a synthetic character when offline),
                    // register player on map_server via 0x0BD1, then trigger 0x0CB2 -> 0x0BE0!
                    uint32_t char_id = 0;
                    std::memcpy(&char_id, views[i].payload + 3, 4);
                    nage64::EnterWorldSnapshot snap{};
                    std::string error;
                    if (!g_store) {
                        snap = nage64::BuildSyntheticEnterWorldSnapshot(char_id);
                    } else if (g_store->Load(char_id, snap, error) != nage64::StoreResult::Ok) {
                        std::printf("[peer-hub:sys] char_id=%u NOT loaded, closing its connection: %s\n", char_id,
                                    error.empty() ? "no such character" : error.c_str());
                        std::fflush(stdout);
                        std::shared_ptr<ActiveClient> ac;
                        {
                            std::lock_guard<std::mutex> lock(g_cli_mu);
                            const auto it = g_active_clients.find(char_id);
                            if (it != g_active_clients.end()) ac = it->second;
                        }
                        if (ac) {
                            std::lock_guard<std::mutex> lock(ac->send_mu);
                            if (ac->sock != INVALID_SOCKET) ::shutdown(ac->sock, SD_BOTH);
                        }
                        continue;
                    }
                    {
                        std::lock_guard<std::mutex> lock(g_cli_mu);
                        g_pending_snapshots[char_id] = snap;
                    }
                    const auto bd1 = nage64::EncodeMapRegister0BD1(snap);
                    SendFrame(s, bd1);
                    nage64::PacketWriter cb2(6);
                    cb2.WriteU16(0x0CB2u);
                    cb2.WriteU32(char_id);
                    SendFrame(s, cb2.payload());
                    std::printf("[peer-hub:sys] 0x0005 char_id=%u from_db=%d lv=%u -> sent 0x0BD1 + 0x0CB2\n",
                                char_id, snap.from_database ? 1 : 0, snap.level);
                    std::fflush(stdout);
                }
            }
            rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
        }
    }
    ::closesocket(s);
}

void HandleAgentClient(SOCKET s) {
    // Do NOT overwrite g_agent_sock on accept — short-lived 0x0BBF handoff connections
    // from login_server also connect to agent_port! Only assign g_agent_sock on 0x0004.
    std::vector<uint8_t> rx;
    uint8_t tmp[4096]{};
    nage64::PacketView views[64]{};
    while (!g_stop.load()) {
        const int n = ::recv(s, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
        if (n <= 0) break;
        rx.insert(rx.end(), tmp, tmp + n);
        while (!rx.empty()) {
            const auto ex = nage64::ExtractFrames(rx, views, true);
            if (ex.packet_count == 0) break;
            for (size_t i = 0; i < ex.packet_count; ++i) {
                if (views[i].payload_size < 2) continue;
                const uint16_t op = static_cast<uint16_t>(views[i].payload[0]) |
                                    (static_cast<uint16_t>(views[i].payload[1]) << 8);
                g_agent_rx_count.fetch_add(1);
                if (op == 0x0004) {
                    {
                        std::lock_guard<std::mutex> lock(g_agent_mu);
                        g_agent_sock = s;
                    }
                    uint16_t map_port = 0;
                    if (views[i].payload_size >= 4) {
                        std::memcpy(&map_port, views[i].payload + 2, 2);
                        g_map_port.store(map_port);
                    }
                    std::printf("[peer-hub:agt] 0x0004 map startup port=%u\n", map_port);
                    std::fflush(stdout);
                } else if (op == 0x0BBF && views[i].payload_size >= 27) {
                    PendingHandoff h{};
                    std::memcpy(&h.prop_id, views[i].payload + 2, 4);
                    std::memcpy(&h.char_id, views[i].payload + 6, 4);
                    std::memcpy(h.keys.data(), views[i].payload + 11, 16);
                    {
                        std::lock_guard<std::mutex> lock(g_handoff_mu);
                        g_handoffs[h.char_id] = h;
                    }
                    g_handoff_count.fetch_add(1);
                    std::printf("[peer-hub:agt] 0x0BBF handoff registered prop_id=%u char_id=%u\n",
                                h.prop_id, h.char_id);
                    std::fflush(stdout);
                } else if (op == 0x0BE0) {
                    g_be0_rx_count.fetch_add(1);
                    uint32_t char_id = 0;
                    if (views[i].payload_size >= 6) {
                        std::memcpy(&char_id, views[i].payload + 2, 4);
                    }
                    std::shared_ptr<ActiveClient> ac;
                    nage64::EnterWorldSnapshot snap{};
                    bool has_snap = false;
                    {
                        std::lock_guard<std::mutex> lock(g_cli_mu);
                        auto it = g_active_clients.find(char_id);
                        if (it != g_active_clients.end()) ac = it->second;
                        auto sit = g_pending_snapshots.find(char_id);
                        if (sit != g_pending_snapshots.end()) {
                            snap = sit->second;
                            has_snap = true;
                        }
                    }
                    if (ac && has_snap) { // what is in memory is newer than what was loaded
                        std::lock_guard<std::mutex> wlock(g_world_mu);
                        const auto [it, fresh] = g_chars.try_emplace(char_id);
                        auto& c = it->second;
                        if (fresh) {
                            c.stored = snap.from_database;
                            c.data = {char_id, snap.char_name, snap.level, snap.exp, snap.map_id, snap.x, snap.z,
                                      nage64::PlayerInventory::From(snap)};
                        } else if (c.stored) {
                            if (c.owner && c.owner->self.id != 0) {
                                c.data.x = c.owner->self.x;
                                c.data.z = c.owner->self.z;
                            }
                            snap.level = c.data.level;
                            snap.exp = c.data.exp;
                            snap.x = c.data.x;
                            snap.z = c.data.z;
                        }
                        c.data.inventory.ApplyTo(snap);
                        c.owner = ac;
                    }
                    if (ac) {
                        {
                        std::lock_guard<std::mutex> slock(ac->send_mu);
                        if (has_snap) {
                            // Send legacy N-Age 9.0 S2C 0x0C32 (2760B) enter-world packet!
                            // Triggers N-Age-Play.exe VA 0x00574408 -> g_GameState = 0x101D (3D world)!
                            const auto c32 = nage64::EncodeLegacyEnterWorld0C32(snap);
                            SendFrame(ac->sock, c32);
                        }
                        }
                        if (has_snap) { // from here on WorldLoop shows this player the world, and others this player
                            std::lock_guard<std::mutex> wlock(g_world_mu);
                            auto& e = ac->self;
                            e.player = true;
                            e.map_id = snap.map_id;
                            e.appearance = snap.appearance;
                            e.weapon = nage64::EquippedWeaponId(snap);
                            ac->weapon_durability = nage64::EquippedWeaponDurability(snap);
                            e.body = snap.char_no;
                            e.client_name = snap.char_name;
                            e.hp = e.max_hp = static_cast<uint32_t>(std::max(snap.hp, 1));
                            ac->sp = static_cast<uint16_t>(std::clamp(snap.sp, 0, 32767));
                            e.x = snap.x;
                            e.z = snap.z;
                            e.direction = snap.direction;
                            e.id = char_id;
                        }
                        g_enter_world_ok.fetch_add(1);
                        std::printf("[peer-hub:agt] 0x0C32 (%zuB) enter-world sent char_id=%u map=%u x=%.0f z=%.0f from_db=%d\n",
                                    nage64::kLegacyEnterWorldSize, char_id, snap.map_id, snap.x, snap.z, snap.from_database ? 1 : 0);
                        std::fflush(stdout);
                    } else {
                        std::printf("[peer-hub:agt] 0x0BE0 received (from 0x0CB2 relay!)\n");
                        std::fflush(stdout);
                    }
                } else if (op == 0x0BFB) {
                    g_bfb_rx_count.fetch_add(1);
                    std::printf("[peer-hub:agt] 0x0BFB broadcast relay received!\n");
                    std::fflush(stdout);
                }
            }
            rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_agent_mu);
        if (g_agent_sock == s) g_agent_sock = INVALID_SOCKET;
    }
    ::closesocket(s);
}

// Client-facing gateway bridge:
// - Legacy N-Age 9.0 client flow (first opcode 0x0BC2): verifies (char_id, k0..k3)
//   against pending 0x0BBF handoff from login_server, sends 0x0005 to map_server,
//   replies 0x0BC3 (66B crypto descriptor), decrypts/CRC-checks client->map frames,
//   and relays map->client frames unencrypted.
// - Native 0xFE01..0xFE08 flow: transparent framed bridge straight to map_server.
void HandlePlayerClient(SOCKET cli) {
    auto send_agent_err = [&](uint16_t code) {
        uint8_t err[4] = {
            static_cast<uint8_t>(kAgentClientErrReply & 0xFFu),
            static_cast<uint8_t>((kAgentClientErrReply >> 8u) & 0xFFu),
            static_cast<uint8_t>(code & 0xFFu),
            static_cast<uint8_t>((code >> 8u) & 0xFFu)
        };
        SendFrame(cli, err);
    };

    std::vector<uint8_t> rx;
    uint8_t init_buf[4096]{};
    fd_set fds{};
    FD_ZERO(&fds);
    FD_SET(cli, &fds);
    timeval tv{5, 0};
    if (::select(0, &fds, nullptr, nullptr, &tv) <= 0) {
        ::closesocket(cli);
        return;
    }
    const int n0 = ::recv(cli, reinterpret_cast<char*>(init_buf), sizeof(init_buf), 0);
    if (n0 <= 0) {
        ::closesocket(cli);
        return;
    }
    rx.assign(init_buf, init_buf + n0);

    nage64::PacketView one_view[1]{};
    const auto ex0 = nage64::ExtractFrames(rx, one_view, true);
    const bool is_legacy_0bc2 = (ex0.packet_count > 0 && one_view[0].payload_size >= 2 &&
        (static_cast<uint16_t>(one_view[0].payload[0]) |
         (static_cast<uint16_t>(one_view[0].payload[1]) << 8u)) == kAgentClientLoginReq);

    if (is_legacy_0bc2) {
        if (one_view[0].payload_size < 22) {
            g_agent_auth_fail.fetch_add(1);
            send_agent_err(0x03EAu);
            ::closesocket(cli);
            return;
        }
        uint32_t char_id = 0;
        std::array<uint32_t, 4> cli_keys{};
        std::memcpy(&char_id, one_view[0].payload + 2, 4);
        std::memcpy(cli_keys.data(), one_view[0].payload + 6, 16);
        rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(ex0.consumed_bytes));

        bool key_ok = false;
        // The login server tells us about the key on another connection, so a fast client can get here first.
        for (int tries = 0; tries < 100 && !key_ok && !g_stop.load(); ++tries) {
            if (tries > 0) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            std::lock_guard<std::mutex> lock(g_handoff_mu);
            auto it = g_handoffs.find(char_id);
            if (it != g_handoffs.end() && it->second.keys == cli_keys) {
                key_ok = true;
                g_handoffs.erase(it); // Single-use token prevents replay
            }
        }
        if (!key_ok) {
            g_agent_auth_fail.fetch_add(1);
            std::printf("[peer-hub:cli] 0x0BC2 REJECT bad/missing key char_id=%u\n", char_id);
            std::fflush(stdout);
            send_agent_err(0x03EAu);
            ::closesocket(cli);
            return;
        }

        const uint16_t mport = g_map_port.load();
        if (mport == 0) {
            g_agent_auth_fail.fetch_add(1);
            send_agent_err(1000u);
            ::closesocket(cli);
            return;
        }
        SOCKET up = ConnectUpstream(g_map_host, mport);
        if (up == INVALID_SOCKET) {
            g_agent_auth_fail.fetch_add(1);
            send_agent_err(1000u);
            ::closesocket(cli);
            return;
        }

        // Register active client socket BEFORE sending 0x0005 so 0x0BE0 push cannot race!
        auto ac = std::make_shared<ActiveClient>();
        ac->sock = cli;
        std::shared_ptr<ActiveClient> older;
        {
            std::lock_guard<std::mutex> lock(g_cli_mu);
            auto& slot = g_active_clients[char_id];
            older = std::exchange(slot, ac);
        }
        if (older) {
            std::lock_guard<std::mutex> lock(older->send_mu);
            if (older->sock != INVALID_SOCKET) ::shutdown(older->sock, SD_BOTH);
        }

        // Notify map_server via 0x0005 [op u16][status u8=1][char_id u32] (7B exact live wire format)
        {
            std::lock_guard<std::mutex> lock(g_agent_mu);
            if (g_agent_sock != INVALID_SOCKET) {
                nage64::PacketWriter n5(7);
                n5.WriteU16(kMapNotifyCharLogin);
                n5.WriteU8(1);
                n5.WriteU32(char_id);
                SendFrame(g_agent_sock, n5.payload());
            }
        }

        // Initialize per-client N-Age 9.0 cipher and reply 0x0BC3 (66B unencrypted)
        nage64::LegacyClientCrypto crypto;
        const uint32_t seed = static_cast<uint32_t>(
            g_crypto_seed.fetch_add(0x9E3779B97F4A7C15ULL) ^
            static_cast<uint64_t>(::GetTickCount64()));
        crypto.InitServerRandom(seed, 0, true);
        std::array<uint8_t, nage64::LegacyClientCrypto::kHandshakeBytes> bc3{};
        bc3[0] = static_cast<uint8_t>(kAgentClientKeyReply & 0xFFu);
        bc3[1] = static_cast<uint8_t>((kAgentClientKeyReply >> 8u) & 0xFFu);
        const auto desc = crypto.ExportDescriptor();
        std::memcpy(bc3.data() + 2, desc.data(), desc.size());
        {
            std::lock_guard<std::mutex> slock(ac->send_mu);
            if (!SendFrame(cli, bc3)) {
                std::lock_guard<std::mutex> clock(g_cli_mu);
                g_active_clients.erase(char_id);
                ::closesocket(up);
                ::closesocket(cli);
                return;
            }
        }

        g_agent_auth_ok.fetch_add(1);
        g_client_conns.fetch_add(1);
        std::printf("[peer-hub:cli] 0x0BC2 AUTH OK char_id=%u variant=0x%02X -> 0x0BC3 + map %s:%u\n",
                    char_id, crypto.variant(), g_map_host.c_str(), mport);
        std::fflush(stdout);

        std::thread t_up([&]() {
            uint8_t buf[4096]{};
            nage64::PacketView views[32]{};
            while (!g_stop.load()) {
                while (!rx.empty()) {
                    const auto ex = nage64::ExtractFrames(rx, views, true);
                    if (ex.packet_count == 0) break;
                    for (size_t i = 0; i < ex.packet_count; ++i) {
                        std::vector<uint8_t> plain;
                        const auto env = std::span<const uint8_t>(views[i].payload, views[i].payload_size);
                        if (!crypto.OpenEnvelope(env, plain) || plain.empty()) {
                            std::fprintf(stderr, "[peer-hub:cli] decrypt/CRC fail char_id=%u -> drop\n", char_id);
                            ::shutdown(up, SD_SEND);
                            return;
                        }
                        if (g_log_client_ops.load()) LogClientOp(char_id, plain);
                        TrackPlayerMove(*ac, plain);
                        if (HandleCombat(ac, plain) || HandleShop(ac, plain)) continue;
                        if (!SendFrame(up, plain)) {
                            ::shutdown(up, SD_SEND);
                            return;
                        }
                        g_legacy_fwd_pkts.fetch_add(1);
                    }
                    rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
                }
                const int n = ::recv(cli, reinterpret_cast<char*>(buf), sizeof(buf), 0);
                if (n <= 0) break;
                rx.insert(rx.end(), buf, buf + n);
            }
            ::shutdown(up, SD_SEND);
        });

        // Map -> Client (unencrypted, matching legacy agent_server)
        // Only whole [u16 size][payload] frames go out: WorldLoop writes to the same socket.
        uint8_t dbuf[4096]{};
        std::vector<uint8_t> down;
        while (!g_stop.load()) {
            const int n = ::recv(up, reinterpret_cast<char*>(dbuf), sizeof(dbuf), 0);
            if (n <= 0) break;
            down.insert(down.end(), dbuf, dbuf + n);
            size_t whole = 0;
            while (down.size() - whole >= 2) {
                const size_t frame = 2u + down[whole] + (static_cast<size_t>(down[whole + 1]) << 8u);
                if (down.size() - whole < frame) break;
                whole += frame;
            }
            if (whole == 0) continue;
            {
                std::lock_guard<std::mutex> slock(ac->send_mu);
                if (!SendAllRaw(cli, down.data(), whole)) break;
            }
            down.erase(down.begin(), down.begin() + static_cast<std::ptrdiff_t>(whole));
        }
        ::shutdown(cli, SD_SEND);
        t_up.join();
        {
            std::lock_guard<std::mutex> lock(g_cli_mu);
            auto it = g_active_clients.find(char_id);
            if (it != g_active_clients.end() && it->second == ac) { // not a newer login of the same character
                g_active_clients.erase(it);
                g_pending_snapshots.erase(char_id);
            }
        }
        {
            std::lock_guard<std::mutex> slock(ac->send_mu);
            ac->sock = INVALID_SOCKET; // WorldLoop may still hold ac
        }
        SaveChar(char_id);
        {
            std::lock_guard<std::mutex> wlock(g_world_mu);
            const auto it = g_chars.find(char_id);
            if (it != g_chars.end() && it->second.owner == ac) it->second.owner = nullptr;
        }
        ReleaseChar(char_id);
        ::closesocket(up);
        ::closesocket(cli);
        return;
    }

    // Native passthrough bridge (preserves 0xFE01..0xFE08 and raw probes)
    const uint16_t mport = g_map_port.load();
    if (mport == 0) {
        std::fprintf(stderr, "[peer-hub:cli] No map_server registered yet; closing client\n");
        ::closesocket(cli);
        return;
    }
    SOCKET up = ConnectUpstream(g_map_host, mport);
    if (up == INVALID_SOCKET) {
        std::fprintf(stderr, "[peer-hub:cli] Failed to connect map_server %s:%u\n", g_map_host.c_str(), mport);
        ::closesocket(cli);
        return;
    }
    g_client_conns.fetch_add(1);
    std::printf("[peer-hub:cli] player connected -> bridged to map_server %s:%u\n", g_map_host.c_str(), mport);
    std::fflush(stdout);

    if (!SendAllRaw(up, rx.data(), rx.size())) {
        ::closesocket(up);
        ::closesocket(cli);
        return;
    }
    auto pipe_fn = [](SOCKET src, SOCKET dst) {
        uint8_t buf[4096]{};
        while (!g_stop.load()) {
            const int n = ::recv(src, reinterpret_cast<char*>(buf), sizeof(buf), 0);
            if (n <= 0) break;
            if (!SendAllRaw(dst, buf, static_cast<size_t>(n))) break;
        }
        ::shutdown(dst, SD_SEND);
    };
    std::thread t_up([&]() { pipe_fn(cli, up); });
    pipe_fn(up, cli);
    t_up.join();
    ::closesocket(up);
    ::closesocket(cli);
}

void AcceptLoop(SOCKET ls, int role, bool trigger_probe) {
    while (!g_stop.load()) {
        fd_set fds{};
        FD_ZERO(&fds);
        FD_SET(ls, &fds);
        timeval tv{0, 200000};
        if (::select(0, &fds, nullptr, nullptr, &tv) <= 0) continue;
        SOCKET c = ::accept(ls, nullptr, nullptr);
        if (c == INVALID_SOCKET) continue;
        std::thread([c, role, trigger_probe]() {
            if (role == 0) HandleSystemClient(c, trigger_probe);
            else if (role == 1) HandleAgentClient(c);
            else HandlePlayerClient(c);
        }).detach();
    }
}

} // namespace

int main(int argc, char* argv[]) {
    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;

    std::string host = "127.0.0.1";
    uint16_t sys_port = 15001;
    uint16_t agt_port = 17001;
    uint16_t cli_port = 17200;
    bool selftest = false;
    bool probe = false;
    int run_sec = 0;
    std::string game_connstr;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--selftest") selftest = true;
        else if (arg == "--probe") probe = true;
        else if (arg == "--log-client-ops") g_log_client_ops.store(true);
        else if (arg == "--spawns" && i + 1 < argc) g_spawn_path = argv[++i];
        else if (arg == "--host" && i + 1 < argc) host = argv[++i];
        else if (arg == "--sys-port" && i + 1 < argc) sys_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--agent-port" && i + 1 < argc) agt_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--client-port" && i + 1 < argc) cli_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--game-connstr" && i + 1 < argc) game_connstr = argv[++i];
        else if (arg == "--duration-sec" && i + 1 < argc) run_sec = std::stoi(argv[++i]);
    }
    g_map_host = host;

    uint16_t bound_sys = 0, bound_agt = 0, bound_cli = 0;
    SOCKET ls_sys = BindListen(host, selftest ? 0 : sys_port, bound_sys);
    SOCKET ls_agt = BindListen(host, selftest ? 0 : agt_port, bound_agt);
    SOCKET ls_cli = BindListen(host, selftest ? 0 : cli_port, bound_cli);
    if (ls_sys == INVALID_SOCKET || ls_agt == INVALID_SOCKET || ls_cli == INVALID_SOCKET) {
        std::fprintf(stderr, "[peer-hub] FAIL bind listeners\n");
        if (ls_sys != INVALID_SOCKET) ::closesocket(ls_sys);
        if (ls_agt != INVALID_SOCKET) ::closesocket(ls_agt);
        if (ls_cli != INVALID_SOCKET) ::closesocket(ls_cli);
        ::WSACleanup();
        return 2;
    }

    if (selftest) {
        std::printf("[PEER-HUB SELFTEST] PASS sys_port=%u agent_port=%u client_port=%u\n",
                    bound_sys, bound_agt, bound_cli);
        ::closesocket(ls_sys);
        ::closesocket(ls_agt);
        ::closesocket(ls_cli);
        ::WSACleanup();
        return 0;
    }

    if (!game_connstr.empty()) { // a database that was asked for but does not answer must not look like a working server
        g_store = std::make_unique<nage64::GameStore>(game_connstr);
        std::string error;
        if (!g_store->Prepare(error)) {
            std::fprintf(stderr, "[peer-hub] FAIL database: %s\n", error.c_str());
            g_store.reset();
            ::WSACleanup();
            return 3;
        }
        g_next_serial = g_serial_end = 0; // reserve on the first purchase
        std::printf("[peer-hub] characters are loaded from and saved to NAGE_TEST\n");
    }

    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);
    ::SetConsoleCtrlHandler(OnConsole, TRUE);
    std::printf("[peer-hub] READY sys=%s:%u agent=%s:%u client=%s:%u probe=%d\n",
                host.c_str(), bound_sys, host.c_str(), bound_agt, host.c_str(), bound_cli, probe ? 1 : 0);
    std::fflush(stdout);

    std::thread t_sys([&]() { AcceptLoop(ls_sys, 0, probe); });
    std::thread t_agt([&]() { AcceptLoop(ls_agt, 1, false); });
    std::thread t_cli([&]() { AcceptLoop(ls_cli, 2, false); });
    std::thread t_world(WorldLoop);
    std::thread t_save([]() { if (g_store) SaveLoop(); });

    const auto start = std::chrono::steady_clock::now();
    while (!g_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (run_sec > 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count();
            if (elapsed >= run_sec) break;
        }
    }
    g_stop.store(true);
    t_sys.join();
    t_agt.join();
    t_cli.join();
    t_world.join();
    t_save.join();
    if (g_store) { // positions and anything still unsaved
        std::vector<uint32_t> ids;
        {
            std::lock_guard<std::mutex> lock(g_world_mu);
            for (const auto& [id, c] : g_chars) ids.push_back(id);
        }
        size_t saved = 0;
        for (const uint32_t id : ids) saved += SaveChar(id) ? 1u : 0u;
        std::printf("[peer-hub:save] saved %zu of %zu characters on shutdown\n", saved, ids.size());
    }
    ::closesocket(ls_sys);
    ::closesocket(ls_agt);
    ::closesocket(ls_cli);
    std::printf("[peer-hub] SUMMARY sys_rx=%d agent_rx=%d client_conns=%d be0=%d bfb=%d handoffs=%d agent_auth_ok=%d agent_auth_fail=%d legacy_fwd=%d enter_world=%d\n",
                g_sys_rx_count.load(), g_agent_rx_count.load(), g_client_conns.load(),
                g_be0_rx_count.load(), g_bfb_rx_count.load(), g_handoff_count.load(),
                g_agent_auth_ok.load(), g_agent_auth_fail.load(), g_legacy_fwd_pkts.load(),
                g_enter_world_ok.load());
    std::fflush(stdout);
    g_finished.store(true);
    ::WSACleanup();
    return 0;
}
