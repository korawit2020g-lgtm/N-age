#include "nage64/boss_rules.hpp"
#include "nage64/chat_rules.hpp"
#include "nage64/game_store.hpp"
#include "nage64/legacy_client_crypto.hpp"
#include "nage64/legacy_enter_world.hpp"
#include "nage64/map_rules.hpp"
#include "nage64/packet_framing.hpp"
#include "nage64/party_rules.hpp"
#include "nage64/personal_shop.hpp"
#include "nage64/gm_commands.hpp"
#include "nage64/player_rules.hpp"
#include "nage64/spawn_world.hpp"
#include "nage64/trade_rules.hpp"
#include "nage64/union_rules.hpp"
#include "nage64/upgrade_rules.hpp"
#include "nage64/warehouse_rules.hpp"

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
    std::unordered_map<uint32_t, nage64::Packet> ground; // items on screen, and how to take each away
    std::vector<uint8_t> move_packet; // latest walk/stop, not yet relayed to others
    int64_t last_hit_ms = 0;
    std::optional<nage64::Journey> journey; // changing maps; self.id is 0 until the client has loaded the new one
    std::atomic<uint32_t> stay{0};          // counts the maps visited, see Outbox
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
nage64::BossSchedule g_bosses; // g_world_mu
nage64::BossDrops g_boss_drops; // g_world_mu
std::string g_spawn_path;
nage64::ShopTable g_shops;                                             // g_world_mu
nage64::CombatTables g_tables;                                         // g_world_mu
nage64::MapTable g_maps;                                               // g_world_mu
nage64::PartyTable g_parties;                                          // g_world_mu
nage64::PersonalShopTable g_personal_shops;                            // g_world_mu
nage64::TradeTable g_trades;                                           // g_world_mu
nage64::UnionTable g_unions;                                           // g_world_mu
nage64::GmAllowList g_gms;                                             // g_world_mu
nage64::UpgradeTable g_upgrades;                                       // g_world_mu
nage64::GroundItems g_ground;                                          // g_world_mu
nage64::Rng g_rng{std::random_device{}()};                             // g_world_mu

// A character in play. With a database it lives here until its last change is saved and the player has left;
// without one it stays until the server stops.
struct LiveChar {
    bool stored = false; // comes from the database
    bool dirty = false;  // has changes the database does not have yet
    nage64::CharSave data{};
    std::shared_ptr<ActiveClient> owner; // the session playing it now
    std::array<int64_t, 30> ready_ms{};  // when each special may be used again
    uint8_t aura = 0;                    // number of the special it keeps up
    int64_t aura_pay_ms = 0;
    bool tell_buffs = false;             // its client has just entered and does not know its buffs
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

// Sets aside item numbers before they run out, so that drops never wait for the database.
void TopUpSerials() {
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        if (g_next_serial < g_serial_end && g_serial_end - g_next_serial >= kSerialBlock / 5u) return;
    }
    std::string error;
    if (const uint32_t first = g_store->ReserveSerials(kSerialBlock, error); first != 0) {
        std::lock_guard<std::mutex> lock(g_world_mu);
        g_next_serial = first;
        g_serial_end = first + kSerialBlock;
    } else {
        std::printf("[peer-hub:save] no item serials: %s\n", error.c_str());
        std::fflush(stdout);
    }
}

// Positions and HP every 30 s, and once a second whatever could not be saved before.
void SaveLoop() {
    int64_t last_full = static_cast<int64_t>(::GetTickCount64());
    while (!g_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        TopUpSerials();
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
// Returns true if the packet should be dropped (e.g. player has a Personal Shop open).
bool TrackPlayerMove(ActiveClient& ac, std::span<const uint8_t> plain) {
    if (plain.size() < 2) return false;
    const auto u16 = [&](size_t off) {
        return static_cast<uint16_t>(plain[off] | (static_cast<unsigned>(plain[off + 1]) << 8u));
    };
    const uint16_t op = u16(0);
    if (op != nage64::kOpClientWalk && op != nage64::kOpEntityStop) return false;
    std::lock_guard<std::mutex> lock(g_world_mu);
    auto& e = ac.self;
    if (e.id == 0 || e.hp == 0) return false;
    if (g_personal_shops.InShop(e.id)) return true;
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
    return false;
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

// Loads the combat tables beside the spawn table when one of them changes. All or nothing.
bool ReloadCombatIfChanged(std::filesystem::file_time_type& last, int64_t now_ms) {
    struct Table { const char* file; bool (nage64::CombatTables::*parse)(std::string_view, std::string&); };
    constexpr Table files[] = {
        {"monsters.tsv", &nage64::CombatTables::ParseMonsters}, {"levels.tsv", &nage64::CombatTables::ParseLevels},
        {"skills.tsv", &nage64::CombatTables::ParseSkills},     {"acts.tsv", &nage64::CombatTables::ParseActs},
        {"item_stats.tsv", &nage64::CombatTables::ParseItemStats}, {"specials.tsv", &nage64::CombatTables::ParseSpecials},
        {"drops.tsv", &nage64::CombatTables::ParseDrops}};
    const std::filesystem::path base(g_spawn_path);
    std::filesystem::file_time_type newest{};
    std::error_code ec;
    const auto look = [&](const char* file) {
        const auto w = std::filesystem::last_write_time(std::filesystem::path(base).replace_filename(file), ec);
        if (!ec) newest = std::max(newest, w);
    };
    const auto read = [&](const char* file) {
        std::ifstream f(std::filesystem::path(base).replace_filename(file), std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    for (const Table& t : files) look(t.file);
    look("boss_drops.tsv");
    look("boss_quests.tsv");
    if (newest == last) return false;
    last = newest;
    nage64::CombatTables tables;
    nage64::BossDrops boss_drops;
    std::vector<nage64::BossQuest> quests;
    std::string error;
    const char* bad = nullptr;
    for (const Table& t : files) {
        if (bad == nullptr && !(tables.*t.parse)(read(t.file), error)) bad = t.file;
    }
    if (bad == nullptr && !boss_drops.Parse(read("boss_drops.tsv"), error)) bad = "boss_drops.tsv";
    const std::string quest_text = read("boss_quests.tsv");
    if (bad == nullptr && !nage64::ParseBossQuests(quest_text, quests, error)) bad = "boss_quests.tsv";
    if (bad != nullptr) {
        std::printf("[peer-hub:world] combat tables NOT loaded, keeping the old ones: %s: %s\n", bad, error.c_str());
        std::fflush(stdout);
        return false;
    }
    std::lock_guard<std::mutex> lock(g_world_mu);
    g_tables = std::move(tables);
    g_boss_drops = std::move(boss_drops);
    static std::string last_quests;
    if (quest_text != last_quests) { // otherwise the bosses keep their times
        g_bosses.Reset(std::move(quests), now_ms);
        last_quests = quest_text;
    }
    std::printf("[peer-hub:world] loaded combat tables, %zu monsters, %zu bosses on a schedule\n", g_tables.monster_count(), g_bosses.size());
    return true;
}

// Loads maps.tsv, portals.tsv and stations.tsv when one of them changes. All or nothing.
bool ReloadMapsIfChanged(std::filesystem::file_time_type& last) {
    std::filesystem::file_time_type newest{};
    std::array<std::string, 3> text;
    constexpr const char* files[] = {"maps.tsv", "portals.tsv", "stations.tsv"};
    for (const char* file : files) {
        std::error_code ec;
        const auto w = std::filesystem::last_write_time(std::filesystem::path(g_spawn_path).replace_filename(file), ec);
        if (!ec) newest = std::max(newest, w);
    }
    if (newest == last) return false;
    last = newest;
    for (size_t i = 0; i < text.size(); ++i) {
        std::ifstream f(std::filesystem::path(g_spawn_path).replace_filename(files[i]), std::ios::binary);
        text[i].assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }
    nage64::MapTable maps;
    std::string error;
    if (!maps.Parse(text[0], text[1], text[2], error)) {
        std::printf("[peer-hub:world] map tables NOT loaded, keeping the old ones: %s\n", error.c_str());
        std::fflush(stdout);
        return false;
    }
    std::lock_guard<std::mutex> lock(g_world_mu);
    g_maps = std::move(maps);
    const auto open = std::count_if(g_maps.portals().begin(), g_maps.portals().end(), [](const auto& p) { return g_maps.Open(p); });
    std::printf("[peer-hub:world] loaded map tables, %zu portals (%zu open), %zu station trips\n", g_maps.portals().size(),
                static_cast<size_t>(open), g_maps.stations().size());
    return true;
}

// Reloads the spawn table and npc_shops.tsv beside it when a time stamp changes. A bad file keeps the old data.
bool ReloadSpawnsIfChanged(std::filesystem::file_time_type& last, std::filesystem::file_time_type& last_shops,
                           std::filesystem::file_time_type& last_combat, int64_t now_ms) {
    static std::filesystem::file_time_type last_maps{}; // only WorldLoop comes here
    const bool maps_changed = ReloadMapsIfChanged(last_maps);
    const bool combat_changed = ReloadCombatIfChanged(last_combat, now_ms) || maps_changed;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(std::filesystem::path(g_spawn_path), ec);
    if (ec) return false;
    const auto shop_path = std::filesystem::path(g_spawn_path).replace_filename("npc_shops.tsv");
    const auto st = std::filesystem::last_write_time(shop_path, ec);
    const bool shops_changed = !ec && st != last_shops;
    if (t == last && !shops_changed && !combat_changed) return false;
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
        // Load upgrade tables beside npc_shops.tsv if present.
        auto read_file = [](const std::filesystem::path& p) {
            std::ifstream uf(p, std::ios::binary);
            return uf ? std::string((std::istreambuf_iterator<char>(uf)), std::istreambuf_iterator<char>()) : std::string{};
        };
        const auto up_dir = shop_path.parent_path();
        const std::string up_p = read_file(up_dir / "upgrade_probs.tsv");
        const std::string up_c = read_file(up_dir / "upgrade_chains.tsv");
        const std::string up_s = read_file(up_dir / "upgrade_stones.tsv");
        if (!up_p.empty() && !up_c.empty() && !up_s.empty()) {
            nage64::UpgradeTable ut;
            std::string uerr;
            if (ut.ParseProbs(up_p, uerr) && ut.ParseChains(up_c, uerr) && ut.ParseStones(up_s, uerr)) {
                std::lock_guard<std::mutex> lock(g_world_mu);
                g_upgrades = std::move(ut);
                std::printf("[peer-hub:world] loaded upgrade tables: %zu probs, %zu chains, %zu stones\n",
                            g_upgrades.prob_count(), g_upgrades.chain_count(), g_upgrades.stone_count());
            } else {
                std::printf("[peer-hub:world] upgrade tables NOT loaded: %s\n", uerr.c_str());
            }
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
    g_world.Reset(defs, now_ms, &g_shops, &g_tables, &g_maps);
    g_bosses.Attach(g_world);
    const auto plain = std::count_if(g_world.entities().begin(), g_world.entities().end(),
                                     [](const nage64::WorldEntity& e) { return e.monster && e.stats.name.empty(); });
    std::printf("[peer-hub:world] loaded %zu spawn rows -> %zu entities, %zu monsters without combat data\n", defs.size(),
                g_world.entities().size(), static_cast<size_t>(plain));
    std::fflush(stdout);
    return true;
}

using Clients = std::vector<std::shared_ptr<ActiveClient>>;

Clients OnlineClients() {
    std::lock_guard<std::mutex> lock(g_cli_mu);
    Clients out;
    for (const auto& [id, c] : g_active_clients) out.push_back(c);
    return out;
}

// Packets collected under g_world_mu and sent after it is released. What was meant for a player who has left
// for another map meanwhile is dropped: it would show things of the old map on the new one.
class Outbox {
public:
    std::vector<nage64::Packet>& To(const std::shared_ptr<ActiveClient>& c) {
        for (auto& e : list_) {
            if (e.who == c) return e.packets;
        }
        return list_.emplace_back(c, c->stay.load()).packets;
    }
    // Everyone who has entity `id` on screen, except that player.
    void Watchers(const Clients& clients, uint32_t id, const nage64::Packet& p, const ActiveClient* except = nullptr) {
        for (const auto& c : clients) {
            if (c.get() != except && c->self.id != 0 && c->self.id != id && c->view.known.contains(id)) To(c).push_back(p);
        }
    }
    void Flush() {
        for (auto& [c, stay, packets] : list_) {
            std::lock_guard<std::mutex> lock(c->send_mu);
            if (c->sock == INVALID_SOCKET || c->stay.load() != stay) continue; // the client left meanwhile
            for (const auto& p : packets) {
                if (!SendFrame(c->sock, p)) break;
            }
        }
    }

private:
    struct Entry {
        std::shared_ptr<ActiveClient> who;
        uint32_t stay = 0;
        std::vector<nage64::Packet> packets{};
    };
    std::vector<Entry> list_;
};

// The functions below need g_world_mu.

void BroadcastPersonalShopArea(const Clients& clients, uint32_t seller_id, uint8_t map_id,
                               const std::vector<uint8_t>& pkt, Outbox& out) {
    if (pkt.empty()) return;
    for (const auto& c : clients) {
        if (c->self.id == 0 || c->self.map_id != map_id) continue;
        if (c->self.id == seller_id || c->view.known.contains(seller_id)) {
            out.To(c).push_back(pkt);
        }
    }
}

void EmitPersonalShopOutcome(const Clients& clients, const nage64::PersonalShopOutcome& outcome, Outbox& out) {
    for (const auto& n : outcome.notices) {
        for (const auto& c : clients) {
            if (c->self.id == n.to_char_id) {
                out.To(c).push_back(n.packet);
                break;
            }
        }
    }
    if (!outcome.area_packet.empty()) {
        BroadcastPersonalShopArea(clients, outcome.area_seller_id, outcome.area_map, outcome.area_packet, out);
    }
}

void ClosePersonalShopIfOpen(const Clients& clients, uint32_t char_id, bool notify_seller, Outbox& out) {
    const auto outcome = g_personal_shops.ForceClose(char_id, notify_seller);
    EmitPersonalShopOutcome(clients, outcome, out);
}

void EmitViewAndPersonalShops(const std::shared_ptr<ActiveClient>& ac, const Clients& clients,
                              std::span<const nage64::WorldEntity* const> all, Outbox& out_box) {
    if (ac->self.id == 0) return;
    const auto before = ac->view.known;
    auto view = nage64::RefreshView(ac->view, ac->self.id, ac->self.map_id, ac->self.x, ac->self.z, all);
    auto& out = out_box.To(ac);
    out.insert(out.end(), std::make_move_iterator(view.begin()), std::make_move_iterator(view.end()));
    for (const uint32_t id : ac->view.known) {
        if (!before.contains(id) && g_personal_shops.InShop(id)) {
            auto banner = g_personal_shops.EncodeBanner(id);
            if (!banner.empty()) out.push_back(std::move(banner));
        }
    }
    for (const uint32_t id : before) {
        if (!ac->view.known.contains(id) && g_personal_shops.InShop(id)) {
            g_personal_shops.RemoveViewerFromShop(ac->self.id, id);
            out.push_back(nage64::PersonalShopTable::EncodeEndArea(id));
        }
    }
    (void)clients;
}

nage64::Fighter FighterOf(const LiveChar& c) {
    return {c.data.progress, nage64::SumGear(c.data.inventory, g_tables, c.data.progress.job), nage64::SumBuffs(c.data.buffs)};
}

LiveChar* FindLive(const std::shared_ptr<ActiveClient>& ac) {
    const auto it = g_chars.find(ac->self.id);
    return ac->self.id == 0 || it == g_chars.end() || it->second.owner != ac ? nullptr : &it->second;
}

// What others see of a player follows from its own state.
void SyncSelf(ActiveClient& ac, LiveChar& c) {
    auto& p = c.data.progress;
    const auto f = FighterOf(c);
    const int max_hp = f.MaxHp();
    p.hp = std::clamp(p.hp, 0, max_hp);
    p.sp = std::clamp(p.sp, 0, f.MaxSp());
    ac.self.hp = static_cast<uint32_t>(p.hp);
    ac.self.max_hp = static_cast<uint32_t>(max_hp);
    nage64::EnterWorldSnapshot worn{};
    std::memcpy(worn.equipment.data(), c.data.inventory.equipment.data(), worn.equipment.size());
    ac.self.weapon = nage64::EquippedWeaponId(worn);
}

// Makes everyone draw this player anew. WorldLoop shows it again in its next step.
void Redraw(const Clients& clients, uint32_t id, Outbox& out) {
    for (const auto& c : clients) {
        if (c->self.id != id && c->view.known.erase(id) != 0) out.To(c).push_back(nage64::EncodeEntityRemove(id));
    }
}

void TellSkills(const nage64::SkillChanges& changes, std::vector<nage64::Packet>& to) {
    for (const auto& [skill, level] : changes) to.push_back(nage64::EncodeSkillLevel(skill, level));
}

// Points for specials come with the level of the class skill and with high character levels.
void TellPoints(nage64::Progress& p, std::vector<nage64::Packet>& to) {
    if (nage64::GrantSpecialPoints(p)) to.push_back(nage64::EncodeWord(nage64::kOpSpecialPoints, p.sk_points));
}

// To everyone who sees `id`, and to that player.
void Show(const Clients& clients, uint32_t id, const nage64::Packet& p, Outbox& out) {
    for (const auto& c : clients) {
        if (c->self.id == id) out.To(c).push_back(p);
    }
    out.Watchers(clients, id, p);
}

void ShowFaded(const Clients& clients, uint32_t id, const std::vector<nage64::Buff>& faded, Outbox& out) {
    for (const auto& b : faded) Show(clients, id, nage64::EncodeBuffOff(id, b), out);
}

void EndAura(const Clients& clients, ActiveClient& ac, LiveChar& live, Outbox& out) {
    if (live.aura == 0) return;
    live.aura = 0;
    ShowFaded(clients, ac.self.id, nage64::TakeBuffs(live.data.buffs, [](const nage64::Buff& b) { return b.aura; }), out);
    out.Watchers(clients, ac.self.id, nage64::EncodeId(nage64::kOpAuraEnded, ac.self.id));
    SyncSelf(ac, live);
}

// Buffs of players: time runs out, auras cost SP.
void TickPlayerBuffs(const Clients& clients, int64_t now, int64_t passed, Outbox& out) {
    for (const auto& ac : clients) {
        LiveChar* live = FindLive(ac);
        if (live == nullptr) continue;
        if (live->tell_buffs) {
            for (const auto& b : live->data.buffs) out.To(ac).push_back(nage64::EncodeBuffOn(ac->self.id, b, 0, 0));
        }
        live->tell_buffs = false;
        if (live->data.buffs.empty()) continue;
        const auto faded = nage64::TickBuffs(live->data.buffs, passed);
        ShowFaded(clients, ac->self.id, faded, out);
        if (!faded.empty()) SyncSelf(*ac, *live);
        if (live->aura == 0 || now < live->aura_pay_ms) continue;
        auto& p = live->data.progress;
        const nage64::Special* s = g_tables.FindSpecial(p.job, live->aura);
        const int cost = s == nullptr ? 0 : nage64::SpecialCost(*s, nage64::SpecialLevel(FighterOf(*live), live->aura));
        if (s == nullptr || p.sp < cost) {
            EndAura(clients, *ac, *live, out);
            continue;
        }
        live->aura_pay_ms = now + nage64::kAuraPayMs;
        p.sp -= cost;
        out.To(ac).push_back(nage64::EncodeGauges(p.hp, p.sp));
    }
}

// Whoever a special works on: a monster or a player.
struct Target {
    uint32_t id = 0;
    nage64::WorldEntity* monster = nullptr;
    std::shared_ptr<ActiveClient> ac;
    LiveChar* live = nullptr;
    std::vector<nage64::Buff>& Buffs() const { return monster ? monster->buffs : live->data.buffs; }
    int32_t Hp() const { return monster ? static_cast<int32_t>(monster->hp) : live->data.progress.hp; }
};

// What a special leaves on one target besides damage. `x`, `z`: where the caster pointed at.
void ApplyEffects(const nage64::Special& s, int level, const Target& caster, const Target& t, float x, float z, int64_t now,
                  const Clients& clients, Outbox& out) {
    using namespace nage64;
    auto& buffs = t.Buffs();
    const bool self = t.id == caster.id;
    if (s.skill == kSkillMartial || s.skill == kSkillBrandish) {
        Buff b = TimedBuff(s, level, caster.id, caster.monster ? caster.monster->stats.level : caster.live->data.progress.level);
        if (AddTimedBuff(buffs, b, s)) Show(clients, t.id, EncodeBuffOn(t.id, b, 0, 0), out);
    }
    for (const SpecialEffect& e : s.effects) {
        if (e.need_level > level && caster.monster == nullptr) continue; // monsters have no levels and need none
        if (!self && s.kind == kSpecialAttack && !EffectTakes(e, level, SumBuffs(buffs), g_rng)) continue;
        const Buff b = EffectBuff(s, e, level, caster.id);
        ShowFaded(clients, t.id, TakeBuffs(buffs, [&](const Buff& o) {
                      return !o.Timed() && std::find(e.clears.begin(), e.clears.end(), o.kind) != e.clears.end();
                  }), out);
        float to_x = 0.0f, to_z = 0.0f;
        if (e.kind == kBuffTeleport && self && caster.live != nullptr) {
            auto& me = caster.ac->self;
            if (std::hypot(x - me.x, z - me.z) > SpecialReach(s, level)) continue;
            me.x = to_x = x;
            me.z = to_z = z;
            me.moving = false;
            out.Watchers(clients, me.id, EncodeEntityStop(me));
        } else if (e.kind == kBuffPushed && t.monster != nullptr && caster.live != nullptr) {
            auto& m = *t.monster;
            const float dx = m.x - caster.ac->self.x, dz = m.z - caster.ac->self.z, far_off = std::hypot(dx, dz);
            m.x = to_x = std::max(0.0f, m.x + (far_off < 0.1f ? 0.0f : dx / far_off * b.value));
            m.z = to_z = std::max(0.0f, m.z + (far_off < 0.1f ? 0.0f : dz / far_off * b.value));
            m.moving = false;
        } else if (e.kind == kBuffDrainHp && caster.monster != nullptr && t.live != nullptr) {
            auto& p = t.live->data.progress;
            const int taken = static_cast<int>(p.hp * e.value);
            p.hp -= taken;
            auto& m = *caster.monster;
            m.hp = static_cast<uint32_t>(std::min<uint64_t>(m.max_hp, uint64_t{m.hp} + static_cast<uint64_t>(taken)));
            out.To(t.ac).push_back(EncodeGauges(p.hp, p.sp));
        } else if (e.kind == kBuffDrainHp && t.monster != nullptr && caster.live != nullptr) {
            const auto taken = static_cast<uint32_t>(static_cast<double>(t.monster->hp) * e.value);
            g_world.Damage(*t.monster, caster.id, taken, now);
            caster.live->data.progress.hp += static_cast<int>(std::min<uint32_t>(taken, 1'000'000'000u));
            SyncSelf(*caster.ac, *caster.live); // not above its maximum
            out.To(caster.ac).push_back(EncodeGauges(caster.live->data.progress.hp, caster.live->data.progress.sp));
        } else if (e.kind == kBuffRevive && t.live != nullptr && t.live->data.progress.hp <= 0) {
            auto& p = t.live->data.progress;
            p.hp = std::max(1, static_cast<int>(b.value));
            SyncSelf(*t.ac, *t.live);
            t.live->dirty = t.live->stored;
            out.To(t.ac).push_back(EncodeRevived(t.ac->self.x, t.ac->self.z, p.hp, 0));
            Redraw(clients, t.id, out);
        }
        if (b.left_ms > 0 || b.aura) {
            TakeBuffs(buffs, [&](const Buff& o) { return !o.Timed() && o.kind == b.kind; });
            if (buffs.size() >= kMaxBuffs) continue;
            buffs.push_back(b);
        }
        Show(clients, t.id, EncodeBuffOn(t.id, b, to_x, to_z), out);
    }
    if (t.live != nullptr) SyncSelf(*t.ac, *t.live);
}

// Checks that a player may use this special now and takes the SP for it. nullptr = not now.
const nage64::Special* StartSpecial(LiveChar& live, const nage64::Fighter& f, const nage64::ActRule& act, int64_t now) {
    auto& p = live.data.progress;
    const nage64::Special* s = act.skill == p.job ? g_tables.FindSpecial(act.skill, act.special) : nullptr;
    const int level = nage64::SpecialLevel(f, act.special);
    if (s == nullptr || s->passive || level == 0 || f.SkillLevel(act.skill) < std::max<int>(act.need_level, s->need_level)) return nullptr;
    const bool mind = p.job == nage64::kSkillChakra || p.job == nage64::kSkillPrana;
    const auto& weapon = live.data.inventory.equipment[nage64::kLegacyWeaponSlot];
    if (mind && (weapon[0] | weapon[1]) == 0) return nullptr;
    const int cost = nage64::SpecialCost(*s, level);
    if (now < live.ready_ms[act.special] || p.sp < cost) return nullptr;
    p.sp -= cost;
    live.ready_ms[act.special] = now + nage64::SpecialCooldown(*s, level, f.buffs);
    return s;
}

void TellAll(const Clients& clients, const std::vector<nage64::Announcement>& all, Outbox& out) {
    for (const auto& a : all) {
        for (const auto& c : clients) {
            if (c->self.id != 0 && (a.all_maps || c->self.map_id == a.map_id)) out.To(c).push_back(a.packet);
        }
    }
}

// Helper: notifies party members of char_id's level/pos/map/alive status via 0x27BE.
void NotifyPartyStatus(uint32_t char_id, uint8_t status, const Clients& clients, Outbox& out) {
    const auto members = g_parties.MembersOf(char_id);
    if (members.size() < 2u) return;
    const auto it = g_chars.find(char_id);
    if (it == g_chars.end()) return;
    const auto& self = it->second;
    nage64::PartyMemberInfo info{};
    info.char_id = char_id;
    info.char_no = self.owner ? self.owner->self.appearance[0] : uint8_t{0};
    info.level = self.data.progress.level;
    info.name = self.data.name;
    info.x = self.owner ? self.owner->self.x : self.data.x;
    info.z = self.owner ? self.owner->self.z : self.data.z;
    info.map_id = self.owner ? self.owner->self.map_id : self.data.map_id;
    const uint32_t hp_val = static_cast<uint32_t>(std::max(self.data.progress.hp, 0));
    const auto pkt = nage64::EncodePartyStatus(status, info, hp_val);
    for (uint32_t mid : members) {
        if (mid == char_id) continue;
        for (const auto& c : clients) {
            if (c->self.id == mid) { out.To(c).push_back(pkt); break; }
        }
    }
}

// Experience, luck and the drop for a monster that just died (with party EXP share in range).
void RewardKill(const nage64::WorldEntity& m, uint32_t last_hitter, const Clients& clients, int64_t now, Outbox& out) {
    uint32_t owner = last_hitter, most = 0;
    for (const auto& [id, dealt] : m.dealt) {
        if (dealt > most) {
            most = dealt;
            owner = id;
        }
    }
    // Check if the top hitter/killer is in a party with nearby alive members on the same map.
    std::vector<uint32_t> recipients;
    bool party_shared = false;
    const auto killer_party = g_parties.MembersOf(last_hitter);
    if (killer_party.size() >= 2u) {
        for (uint32_t mid : killer_party) {
            const auto c = std::find_if(clients.begin(), clients.end(), [&](const auto& x) { return x->self.id == mid; });
            LiveChar* live = c == clients.end() ? nullptr : FindLive(*c);
            if (live == nullptr || live->data.progress.hp <= 0 || (*c)->self.map_id != m.map_id) continue;
            const float dx = (*c)->self.x - m.x, dz = (*c)->self.z - m.z;
            if (dx * dx + dz * dz <= nage64::kPartyExpRange * nage64::kPartyExpRange) {
                recipients.push_back(mid);
            }
        }
        if (recipients.size() >= 2u) party_shared = true;
    }
    if (!party_shared) {
        recipients.clear();
        for (const auto& [id, dealt] : m.dealt) recipients.push_back(id);
    }

    for (uint32_t id : recipients) {
        const auto c = std::find_if(clients.begin(), clients.end(), [&, who = id](const auto& x) { return x->self.id == who; });
        LiveChar* live = c == clients.end() ? nullptr : FindLive(*c);
        if (live == nullptr || live->data.progress.hp <= 0 || (*c)->self.map_id != m.map_id) continue;
        auto& p = live->data.progress;
        auto& mine = out.To(*c);
        uint32_t dealt = 0u;
        for (const auto& [did, dam] : m.dealt) {
            if (did == id) { dealt = dam; break; }
        }
        uint64_t gain = 0;
        if (party_shared) {
            const uint64_t base = nage64::KillExp(m.stats, m.max_hp, m.max_hp, p.level);
            gain = nage64::CalcPartyExpShare(base, recipients.size());
        } else {
            gain = nage64::KillExp(m.stats, m.max_hp, dealt, p.level);
        }
        const uint64_t bonus = id == last_hitter ? nage64::LastHitBonus(m.stats, p.level) : 0;
        mine.push_back(nage64::EncodeAmount(nage64::kOpExpGained, gain));
        if (bonus != 0) mine.push_back(nage64::EncodeAmount(nage64::kOpExpBonus, bonus));
        if (nage64::GainExp(p, g_tables, gain + bonus)) {
            const auto f = FighterOf(*live);
            p.hp = f.MaxHp();
            p.sp = f.MaxSp();
            p.stm = f.MaxStm();
            SyncSelf(**c, *live);
            mine.push_back(nage64::EncodeAmount(nage64::kOpLevelUp, p.exp));
            TellPoints(p, mine);
            out.Watchers(clients, id, nage64::EncodeId(nage64::kOpSomeoneLevelUp, id));
            NotifyPartyStatus(id, nage64::kPartyStatusUpdate, clients, out);
        }
        if (id == last_hitter) TellSkills(nage64::GainOnKill(p, g_tables), mine);
        live->dirty = live->stored;
        std::printf("[peer-hub:kill] char_id=%u exp=+%llu+%llu left=%llu lv=%u party=%d\n", id,
                    static_cast<unsigned long long>(gain), static_cast<unsigned long long>(bonus),
                    static_cast<unsigned long long>(p.exp), p.level, party_shared ? 1 : 0);
    }
    std::vector<nage64::Drop> drops;
    std::vector<nage64::Announcement> news;
    const auto killer = std::find_if(clients.begin(), clients.end(), [&](const auto& x) { return x->self.id == last_hitter; });
    if (g_bosses.Killed(m, killer == clients.end() ? std::string{} : (*killer)->self.client_name, now, news)) {
        drops = g_boss_drops.Roll(m.stats.boss_drops, g_rng);
        std::printf("[peer-hub:boss] %s fell to char_id=%u, %zu drops\n", m.stats.name.c_str(), last_hitter, drops.size());
        TellAll(clients, news, out);
    } else if (nage64::Drop drop{}; g_tables.RollDrop(m.stats.drops, g_rng, drop)) {
        drops.push_back(drop);
    }
    for (const nage64::Drop& drop : drops) {
        const nage64::ShopItem* item = g_shops.FindItem(drop.item);
        uint32_t serial = 0;
        if (drop.item != nage64::kMoneyItem) {
            if (item == nullptr || g_next_serial >= g_serial_end) continue;
            serial = g_next_serial++;
        }
        g_ground.DropFrom(drop, item ? item->durability : uint16_t{0}, serial, m.map_id, m.x, m.z, {owner}, now, g_rng);
        std::printf("[peer-hub:drop] item=%u money=%u owner=%u\n", drop.item, drop.money, owner);
    }
}

// Martial special 8 sometimes returns what a monster dealt.
void CounterBlow(uint32_t monster, uint32_t damage, const std::shared_ptr<ActiveClient>& ac, LiveChar& live, const nage64::Fighter& f,
                 const Clients& clients, int64_t now, Outbox& out) {
    constexpr uint8_t kNo = 8;
    constexpr uint16_t kAct = 53;
    const int level = live.data.progress.job == nage64::kSkillMartial ? nage64::SpecialLevel(f, kNo) : 0;
    const nage64::Special* s = level == 0 ? nullptr : g_tables.FindSpecial(nage64::kSkillMartial, kNo);
    nage64::WorldEntity* m = nullptr;
    if (s == nullptr || s->need_level > f.SkillLevel(nage64::kSkillMartial) ||
        g_world.Aim(monster, ac->self.map_id, ac->self.x, ac->self.z, m) != nage64::SpawnWorld::HitOutcome::Hit) return;
    const auto sums = nage64::SumBuffs(m->buffs);
    const int chance = static_cast<int>(level * s->dice_up + s->dice + f.buffs[nage64::kBuffHitUp] - f.buffs[nage64::kBuffHitDown] -
                                        sums[nage64::kBuffEvadeUp] + sums[nage64::kBuffEvadeDown]);
    if (chance < static_cast<int>(g_rng() % 100u)) return;
    const int back = static_cast<int>(damage * (level * s->ap_up)) - nage64::MonsterDefence(m->stats, sums);
    g_world.Damage(*m, ac->self.id, static_cast<uint32_t>(std::max(0, back)), now);
    const nage64::HitTarget hit{m->id, m->hp, false};
    const nage64::Buff mark{ac->self.id, nage64::kSkillMartial, kNo, nage64::kTimedCounter, static_cast<uint8_t>(level), 0.0f, 0, false};
    Show(clients, m->id, nage64::EncodeBuffOn(m->id, mark, 0, 0), out);
    const auto& weapon = live.data.inventory.equipment[nage64::kLegacyWeaponSlot];
    out.To(ac).push_back(nage64::EncodeHitResult(hit, kAct, static_cast<uint16_t>(std::clamp(live.data.progress.sp, 0, 32767)),
                                                 static_cast<uint16_t>(weapon[8] | weapon[9] << 8)));
    out.Watchers(clients, ac->self.id, nage64::EncodeHitSeen(ac->self.id, hit, kAct));
    if (m->hp == 0) RewardKill(*m, ac->self.id, clients, now, out);
}

// One monster swings at one player. skill: nullptr = a plain blow.
void MonsterAttack(nage64::WorldEntity& m, uint32_t player, const nage64::MonsterSkill* skill, const Clients& clients, int64_t now, Outbox& out) {
    const auto c = std::find_if(clients.begin(), clients.end(), [&](const auto& x) { return x->self.id == player; });
    LiveChar* live = c == clients.end() ? nullptr : FindLive(*c);
    if (live == nullptr || live->data.progress.hp <= 0) return;
    auto& p = live->data.progress;
    auto& mine = out.To(*c);
    const auto f = FighterOf(*live);
    // The original picks one of four plain blows.
    const auto act = skill != nullptr ? skill->act : static_cast<uint16_t>(36 + g_rng() % 4u);
    const nage64::ActRule* rule = skill == nullptr ? nullptr : g_tables.FindAct(act);
    const nage64::Special* special = rule == nullptr ? nullptr : g_tables.FindSpecial(rule->skill, rule->special);
    const bool harmless = special != nullptr && special->kind != nage64::kSpecialAttack; // only its effects count, and it cannot miss
    const auto own = nage64::SumBuffs(m.buffs);
    if (!harmless && static_cast<int>(g_rng() % 100u) > nage64::MonsterHitChance(m.stats, f, own, skill != nullptr)) {
        const auto swing = nage64::EncodeEntityAnim(m.id, act, m.direction);
        mine.push_back(swing);
        out.Watchers(clients, m.id, swing, c->get());
        TellSkills(nage64::GainOnDodge(p, f, g_tables, m.stats, g_rng), mine);
        return;
    }
    if (special != nullptr) ApplyEffects(*special, 0, {m.id, &m}, {player, nullptr, *c, live}, m.x, m.z, now, clients, out);
    const uint32_t damage = harmless ? 0 : nage64::RollMonsterDamage(m.stats, f, g_rng, own, skill);
    p.hp = std::max(0, p.hp - static_cast<int>(std::min<uint32_t>(damage, 0x7FFFFFFFu)));
    const uint8_t part = nage64::StruckPart(g_rng);
    const auto wear = nage64::WearItem(live->data.inventory, part, 1 + static_cast<int>(g_rng() % 2u));
    mine.push_back(nage64::EncodePlayerHit(m.id, act, p.hp, part, wear.left));
    if (wear.broken) mine.push_back(nage64::EncodeWornBroken(player, part));
    SyncSelf(**c, *live);
    out.Watchers(clients, player, nage64::EncodeHitSeen(m.id, {player, static_cast<uint32_t>(p.hp), false}, act));
    if (p.hp > 0) {
        if (!harmless && !m.stats.no_counter && (skill == nullptr || !skill->no_counter)) CounterBlow(m.id, damage, *c, *live, f, clients, now, out);
        return;
    }
    (*c)->self.moving = false;
    ClosePersonalShopIfOpen(clients, player, true, out);
    EndAura(clients, **c, *live, out);
    ShowFaded(clients, player, nage64::TakeBuffs(live->data.buffs, [](const nage64::Buff&) { return true; }), out);
    TellSkills(nage64::LoseOnDeath(p, g_tables, g_rng), mine);
    mine.push_back(nage64::EncodePlayerDied(m.id, p.exp));
    out.Watchers(clients, player, nage64::EncodeSomeoneDied(player, m.id));
    NotifyPartyStatus(player, nage64::kPartyStatusDead, clients, out);
    live->dirty = live->stored;
    std::printf("[peer-hub:death] char_id=%u by 0x%08X exp left=%llu\n", player, m.id, static_cast<unsigned long long>(p.exp));
    std::fflush(stdout);
}

// A monster acts: on itself, on everyone around it, or on the one it is after.
void MonsterActs(const nage64::SpawnWorld::Swing& s, std::span<const nage64::PlayerPos> players, const Clients& clients, int64_t now, Outbox& out) {
    nage64::WorldEntity* m = g_world.Find(s.monster);
    if (m == nullptr || m->hp == 0) return; // a counter blow got it
    if (s.skill == nullptr || s.skill->kind == nage64::MonsterSkill::Single) {
        MonsterAttack(*m, s.player, s.skill, clients, now, out);
    } else if (s.skill->kind == nage64::MonsterSkill::Itself) {
        out.Watchers(clients, m->id, nage64::EncodeEntityAnim(m->id, s.skill->act, m->direction));
        const nage64::ActRule* rule = g_tables.FindAct(s.skill->act);
        const nage64::Special* special = rule == nullptr ? nullptr : g_tables.FindSpecial(rule->skill, rule->special);
        if (special != nullptr) ApplyEffects(*special, 0, {m->id, m}, {m->id, m}, m->x, m->z, now, clients, out);
    } else {
        const float reach = s.skill->range + nage64::kMonsterReach;
        for (const auto& p : players) {
            if (p.map_id == m->map_id && m->hp > 0 && std::abs(p.x - m->x) <= reach && std::abs(p.z - m->z) <= reach)
                MonsterAttack(*m, p.id, s.skill, clients, now, out);
        }
    }
}

void WorldLoop() {
    std::filesystem::file_time_type last{}, last_shops{}, last_combat{};
    int64_t last_check = 0, last_ms = static_cast<int64_t>(::GetTickCount64());
    while (!g_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const int64_t now = static_cast<int64_t>(::GetTickCount64());
        bool reloaded = false;
        if (!g_spawn_path.empty() && now - last_check >= 1000) {
            last_check = now;
            reloaded = ReloadSpawnsIfChanged(last, last_shops, last_combat, now);
        }
        const Clients clients = OnlineClients();
        Outbox outbox;
        {
            std::lock_guard<std::mutex> lock(g_world_mu);
            const int64_t passed = now - last_ms;
            const float dt = static_cast<float>(passed) / 1000.0f;
            last_ms = now;
            std::vector<nage64::PlayerPos> players;
            for (const auto& ac : clients) {
                const LiveChar* live = FindLive(ac);
                if (live == nullptr) continue;
                nage64::AdvanceEntity(ac->self, dt);
                if (live->data.progress.hp > 0)
                    players.push_back({ac->self.id, ac->self.map_id, live->data.progress.level, ac->self.x, ac->self.z});
            }
            TickPlayerBuffs(clients, now, passed, outbox);
            for (const auto& f : g_world.TickBuffs(passed)) Show(clients, f.id, nage64::EncodeBuffOff(f.id, f.buff), outbox);
            std::vector<nage64::SpawnWorld::Swing> swings;
            auto updates = g_world.Tick(now, players, &swings);
            g_ground.Tick(now);
            std::vector<const nage64::WorldEntity*> all;
            for (const auto& e : g_world.entities()) all.push_back(&e);
            for (const auto& ac : clients) {
                if (ac->self.id == 0) continue;
                all.push_back(&ac->self);
                if (!ac->move_packet.empty()) updates.push_back({ac->self.id, std::move(ac->move_packet)});
                ac->move_packet.clear();
            }
            for (const auto& ac : clients) {
                if (ac->self.id == 0) continue;
                auto& out = outbox.To(ac);
                if (reloaded) { // ids are reused by the new table, so clear the old ones first
                    for (const uint32_t id : ac->view.known) out.push_back(nage64::EncodeEntityRemove(id));
                    ac->view.known.clear();
                }
                const auto before = ac->view.known;
                EmitViewAndPersonalShops(ac, clients, all, outbox);
                // Newly shown entities already carry their current movement in 0x0BE5.
                for (const auto& u : updates) {
                    if (before.contains(u.id) && ac->view.known.contains(u.id)) out.push_back(u.packet);
                }
                for (auto& p : g_ground.Refresh(ac->ground, ac->self.map_id, ac->self.x, ac->self.z)) out.push_back(std::move(p));
            }
            for (const auto& s : swings) MonsterActs(s, players, clients, now, outbox);
            std::vector<nage64::Announcement> news;
            g_bosses.Tick(g_world, now, news);
            TellAll(clients, news, outbox);
        }
        outbox.Flush();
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

    const Clients clients = OnlineClients();
    Outbox out;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        auto& me = ac->self;
        LiveChar* live = FindLive(ac);
        if (live == nullptr) return !anim;
        auto& p = live->data.progress;
        if (p.hp <= 0) return true;
        const int64_t now = static_cast<int64_t>(::GetTickCount64());
        if (g_personal_shops.InShop(me.id)) {
            if (single) out.To(ac).push_back(nage64::EncodeMissResult(u32(2), u16(6), static_cast<uint16_t>(std::clamp(p.sp, 0, 32767))));
            else if (area) out.To(ac).push_back(nage64::EncodeWord(nage64::kOpAreaReject, 0));
        } else if (anim) {
            out.Watchers(clients, me.id, nage64::EncodeEntityAnim(me.id, u16(6), plain[8]));
        } else if (now - ac->last_hit_ms >= 100) {
            ac->last_hit_ms = now;
            const uint16_t act_no = u16(single ? 6 : 2);
            const nage64::ActRule* known = g_tables.FindAct(act_no);
            const nage64::ActRule act = known ? *known : nage64::ActRule{};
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
            auto& mine = out.To(ac);
            const auto f = FighterOf(*live);
            const nage64::Special* special = nullptr;
            const bool held = nage64::IsHeld(live->data.buffs);
            if (!held && act.special != 0) {
                const nage64::Special* s = g_tables.FindSpecial(act.skill, act.special);
                nage64::WorldEntity* m = nullptr;
                const bool far_off = single && s != nullptr && // costs nothing then
                    g_world.Aim(ids[0], me.map_id, me.x, me.z, m, nage64::SpecialReach(*s, nage64::SpecialLevel(f, act.special))) ==
                        nage64::SpawnWorld::HitOutcome::OutOfRange;
                if (!far_off) special = StartSpecial(*live, f, act, now);
            }
            const auto sp = static_cast<uint16_t>(std::clamp(p.sp, 0, 32767));
            if (held || (act.special != 0 && special == nullptr)) {
                std::printf("[peer-hub:hit] char_id=%u act=%u special=%u refused sp=%u\n", me.id, act_no, act.special, sp);
                mine.push_back(single ? nage64::EncodeMissResult(ids[0], act_no, sp) : nage64::EncodeWord(nage64::kOpAreaReject, 0));
                ids.clear();
            }
            const int level = special ? nage64::SpecialLevel(f, act.special) : 0;
            const Target self{me.id, nullptr, ac, live};
            const float x = static_cast<float>(u16(single ? 10 : 5)) * 0.05f, z = static_cast<float>(u16(single ? 12 : 7)) * 0.05f;
            const bool able = f.SkillLevel(act.skill) >= act.need_level;
            std::vector<nage64::HitTarget> hits;
            std::vector<nage64::WorldEntity*> dead;
            const bool on_self = special != nullptr && (special->kind == nage64::kSpecialAura ||
                (special->kind != nage64::kSpecialAttack && special->target == 0) || special->effect == nage64::kTimedAp ||
                special->effect == nage64::kTimedDp || special->effect == nage64::kTimedSpeed);
            if (special != nullptr && (on_self || special->kind != nage64::kSpecialAttack)) { // helps or hinders, no damage
                if (special->kind == nage64::kSpecialAura) {
                    EndAura(clients, *ac, *live, out);
                    live->aura = act.special;
                    live->aura_pay_ms = now + nage64::kAuraPayMs;
                }
                if (on_self || ids.empty()) ids.assign(1, me.id);
                for (const uint32_t id : ids) {
                    Target t{id};
                    if (id == me.id) {
                        if (!on_self && special->kind == 1) continue;
                        t = self;
                    } else if (special->kind == 1) {
                        if (g_world.Aim(id, me.map_id, me.x, me.z, t.monster, nage64::SpecialReach(*special, level)) !=
                            nage64::SpawnWorld::HitOutcome::Hit) continue;
                    } else if (special->kind == 3) {
                        const auto c = std::find_if(clients.begin(), clients.end(), [&](const auto& o) { return o->self.id == id; });
                        if (c == clients.end() || (t.live = FindLive(*c)) == nullptr || (*c)->self.map_id != me.map_id ||
                            std::hypot((*c)->self.x - me.x, (*c)->self.z - me.z) > nage64::SpecialReach(*special, level)) continue;
                        t.ac = *c;
                        const bool revives = std::any_of(special->effects.begin(), special->effects.end(),
                                                         [](const auto& e) { return e.kind == nage64::kBuffRevive; });
                        if (revives != (t.live->data.progress.hp <= 0)) continue;
                    } else {
                        continue; // against other players, which comes later
                    }
                    ApplyEffects(*special, level, self, t, x, z, now, clients, out);
                    hits.push_back({id, static_cast<uint32_t>(std::max(0, t.Hp())), false});
                    std::printf("[peer-hub:special] char_id=%u target=0x%08X special=%u/%u level=%d sp=%u buffs=%zu\n", me.id, id,
                                act.skill, act.special, level, sp, t.Buffs().size());
                }
                if (hits.empty() && single) mine.push_back(nage64::EncodeMissResult(ids[0], act_no, sp));
                live->dirty = live->stored;
                ids.clear();
            }
            // Martial special 9 makes some normal blows much stronger.
            const nage64::Special* marvel = act.special == 0 && act.skill == nage64::kSkillMartial && p.job == nage64::kSkillMartial &&
                                            nage64::SpecialLevel(f, 9) > 0 ? g_tables.FindSpecial(nage64::kSkillMartial, 9) : nullptr;
            for (const uint32_t id : ids) {
                nage64::WorldEntity* m = nullptr;
                const auto r = g_world.Aim(id, me.map_id, me.x, me.z, m,
                                           special ? nage64::SpecialReach(*special, level) : nage64::kMaxHitRange);
                if (r == nage64::SpawnWorld::HitOutcome::Ignored) continue;
                bool hit = m != nullptr && able;
                if (hit) {
                    const auto sums = nage64::SumBuffs(m->buffs);
                    const int chance = special ? nage64::SpecialHitChance(f, *special, level, sums, m->stats.level)
                                               : nage64::HitChance(f, act, m->stats, sums);
                    hit = static_cast<int>(g_rng() % 100u) <= chance;
                }
                if (!hit) {
                    if (m != nullptr && able) g_world.Damage(*m, me.id, 0, now);
                    if (single) {
                        mine.push_back(nage64::EncodeMissResult(id, act_no, sp));
                        out.Watchers(clients, me.id, nage64::EncodeEntityAnim(me.id, act_no, me.direction));
                    }
                    continue;
                }
                // A blow wakes the stunned.
                ShowFaded(clients, id, nage64::TakeBuffs(m->buffs, [](const nage64::Buff& b) { return b.kind == nage64::kTimedStunned; }), out);
                const int defence = nage64::MonsterDefence(m->stats, nage64::SumBuffs(m->buffs));
                int highest = special ? nage64::SpecialAp(f, g_tables, *special, level, act, static_cast<int>(std::min<uint32_t>(m->hp, 1'000'000'000u)) + defence)
                                      : nage64::NormalAp(f, g_tables, act);
                if (marvel != nullptr && static_cast<int>(g_rng() % 100u) <= marvel->dice + nage64::SpecialLevel(f, 9) * marvel->dice_up) {
                    highest = static_cast<int>(highest * marvel->ap_up);
                }
                const auto d = nage64::RollDamage(highest, act, defence, g_rng);
                TellSkills(nage64::GainOnHit(p, f, g_tables, act.skill, m->stats.dodge, g_rng), mine);
                TellPoints(p, mine);
                g_world.Damage(*m, me.id, d.amount, now);
                if (special != nullptr && m->hp > 0) ApplyEffects(*special, level, self, {id, m}, x, z, now, clients, out);
                hits.push_back({id, m->hp, d.critical});
                if (m->hp == 0) dead.push_back(m);
                std::printf("[peer-hub:hit] char_id=%u target=0x%08X act=%u special=%u damage=%u hp=%u%s%s\n", me.id, id, act_no,
                            act.special, d.amount, m->hp, d.critical ? " CRIT" : "", m->hp == 0 ? " DEAD" : "");
            }
            if (!hits.empty()) {
                const auto weapon = static_cast<uint8_t>(nage64::kLegacyWeaponSlot + 1);
                const auto wear = nage64::WearItem(live->data.inventory, weapon, nage64::WeaponWear(act, g_rng));
                mine.push_back(single ? nage64::EncodeHitResult(hits[0], act_no, sp, wear.left)
                                      : nage64::EncodeAreaResult(hits, act_no, sp, wear.left));
                out.Watchers(clients, me.id, single ? nage64::EncodeHitSeen(me.id, hits[0], act_no)
                                                    : nage64::EncodeAreaSeen(me.id, hits, act_no));
                if (wear.broken) {
                    mine.push_back(nage64::EncodeWornBroken(me.id, weapon));
                    SyncSelf(*ac, *live);
                    live->dirty = live->stored;
                    Redraw(clients, me.id, out);
                }
            }
            for (const auto* m : dead) RewardKill(*m, me.id, clients, now, out);
            std::fflush(stdout);
        }
    }
    out.Flush();
    return true;
}

// Coming back to life, healing, stat points and picking things up. Returns true when the packet is dealt with.
bool HandlePlayer(const std::shared_ptr<ActiveClient>& ac, std::span<const uint8_t> plain) {
    if (plain.size() < 2) return false;
    const auto op = static_cast<uint16_t>(plain[0] | (plain[1] << 8));
    const Clients clients = OnlineClients();
    Outbox out;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        LiveChar* live = FindLive(ac);
        if (live == nullptr) return false;
        auto& me = ac->self;
        auto& p = live->data.progress;
        auto& inv = live->data.inventory;
        std::optional<nage64::Packet> reply;
        if (op == nage64::kOpReviveInTown) {
            if (p.hp > 0) return true;
            const uint32_t lost = nage64::Revive(p, FighterOf(*live).MaxHp(), inv.money);
            nage64::BaseLoginPos(me.map_id, me.x, me.z);
            me.moving = false;
            out.To(ac).push_back(nage64::EncodeRevived(me.x, me.z, p.hp, lost));
            reply = nage64::EncodeMoveTo(me.direction, me.x, me.z);
            Redraw(clients, me.id, out);
            NotifyPartyStatus(me.id, nage64::kPartyStatusAlive, clients, out);
        } else if (op == nage64::kOpStopAura) {
            EndAura(clients, *ac, *live, out);
            reply = nage64::Packet{static_cast<uint8_t>(nage64::kOpAuraStopped & 0xFFu), static_cast<uint8_t>(nage64::kOpAuraStopped >> 8u)};
        } else if (auto learned = nage64::HandleLearnSpecial(p, g_tables, plain)) {
            reply = std::move(learned);
        } else if (auto key = nage64::HandleSpecialKey(p, plain)) {
            reply = std::move(key);
        } else if (auto stat = nage64::HandleAddStat(p, plain)) {
            reply = std::move(stat);
        } else if (auto heal = nage64::HandleHospitalHeal(p, FighterOf(*live).MaxHp(), inv.money, plain)) {
            reply = std::move(heal);
        } else if (p.hp > 0) {
            if (g_personal_shops.InShop(me.id)) {
                if (op == nage64::kOpPickUp || op == nage64::kOpPickUpToBag ||
                    op == nage64::kOpPickUpToStack || op == nage64::kOpPickUpMoney) {
                    const uint16_t rej = op == nage64::kOpPickUp ? uint16_t{0x272Eu}
                                       : op == nage64::kOpPickUpToBag ? uint16_t{0x2755u}
                                       : op == nage64::kOpPickUpToStack ? uint16_t{0x2758u}
                                       : uint16_t{0x274Bu};
                    reply = nage64::Packet{static_cast<uint8_t>(rej & 0xFFu), static_cast<uint8_t>(rej >> 8u),
                                           static_cast<uint8_t>(nage64::kPickUpFailed & 0xFFu),
                                           static_cast<uint8_t>(nage64::kPickUpFailed >> 8u)};
                }
            } else {
                const int64_t now = static_cast<int64_t>(::GetTickCount64());
                reply = g_ground.PickUp(inv, g_shops, me.id, me.map_id, me.x, me.z, now, plain);
            }
        }
        if (!reply) return false;
        SyncSelf(*ac, *live);
        live->dirty = live->stored;
        std::printf("[peer-hub:player] char_id=%u op=0x%04X -> 0x%04X hp=%d money=%u\n", me.id, op,
                    (*reply)[0] | (*reply)[1] << 8, p.hp, inv.money);
        std::fflush(stdout);
        out.To(ac).push_back(std::move(*reply));
    }
    out.Flush();
    return true;
}

// Takes a player out of the world. The client gets `go`, loads the map and then reports with journey.ready_op.
void Depart(const Clients& clients, const std::shared_ptr<ActiveClient>& ac, LiveChar& live, const nage64::Journey& journey, nage64::Packet go, Outbox& out) {
    auto& me = ac->self;
    ClosePersonalShopIfOpen(clients, me.id, false, out);
    ac->stay.fetch_add(1);
    auto& mine = out.To(ac);
    for (const uint32_t id : ac->view.known) mine.push_back(nage64::EncodeEntityRemove(id));
    for (auto& [serial, take_away] : ac->ground) mine.push_back(std::move(take_away));
    ac->view.known.clear();
    ac->ground.clear();
    ac->move_packet.clear();
    mine.push_back(std::move(go));
    std::printf("[peer-hub:map] char_id=%u map %u -> %u x=%.0f z=%.0f\n", me.id, me.map_id, journey.map, journey.x, journey.z);
    std::fflush(stdout);
    live.data.map_id = me.map_id = journey.map;
    live.data.x = me.x = journey.x;
    live.data.z = me.z = journey.z;
    live.dirty = live.stored;
    me.moving = false;
    me.id = 0;
    ac->journey = journey;
}

// Portals, stations, and waking up on another map. Returns true when the packet is dealt with here.
bool HandleTravel(const std::shared_ptr<ActiveClient>& ac, uint32_t char_id, std::span<const uint8_t> plain) {
    if (plain.size() < 2) return false;
    const auto op = static_cast<uint16_t>(plain[0] | (plain[1] << 8));
    const Clients clients = OnlineClients();
    Outbox out;
    bool left = false;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        auto& me = ac->self;
        if (ac->journey) { // nothing else counts until the new map is there
            if (op != ac->journey->ready_op) return true;
            me.id = char_id;
            out.To(ac).push_back({static_cast<uint8_t>(ac->journey->arrived_op & 0xFFu), static_cast<uint8_t>(ac->journey->arrived_op >> 8u)});
            ac->journey.reset();
            if (LiveChar* live = FindLive(ac)) SyncSelf(*ac, *live);
            {
                std::vector<const nage64::WorldEntity*> all;
                for (const auto& e : g_world.entities()) all.push_back(&e);
                for (const auto& c : clients) if (c->self.id != 0) all.push_back(&c->self);
                EmitViewAndPersonalShops(ac, clients, all, out);
            }
            std::printf("[peer-hub:map] char_id=%u is on map %u\n", char_id, me.map_id);
            std::fflush(stdout);
            out.Flush(); // before WorldLoop can show what is there
            return true;
        }
        LiveChar* live = FindLive(ac);
        if (live == nullptr) return false;
        auto& p = live->data.progress;
        auto& money = live->data.inventory.money;
        const nage64::Traveller who{me.map_id, p.level, live->data.trade_level, live->data.license};
        const auto station_near = [&](uint32_t npc) {
            const auto& all = g_world.entities();
            return std::any_of(all.begin(), all.end(), [&](const nage64::WorldEntity& e) {
                return e.id == npc && e.role == nage64::kStationRole && e.map_id == me.map_id &&
                       std::hypot(e.x - me.x, e.z - me.z) <= nage64::kStationRange;
            });
        };
        const auto npc = [&]() {
            return plain[2] | (static_cast<uint32_t>(plain[3]) << 8u) | (static_cast<uint32_t>(plain[4]) << 16u) | (static_cast<uint32_t>(plain[5]) << 24u);
        };
        nage64::TravelReply r;
        if (op == nage64::kOpReviveInTown && p.hp <= 0) {
            r.journey = g_maps.AfterDeath(me.map_id);
            if (!r.journey) return false;
            const uint32_t lost = nage64::Revive(p, FighterOf(*live).MaxHp(), money);
            r.packet = nage64::EncodeReviveGo(*r.journey, lost);
        } else if (op == nage64::kOpUsePortal || op == nage64::kOpUsePortalDriving || op == nage64::kOpUsePortalRiding) {
            if (p.hp <= 0) return true;
            r = g_maps.UsePortal(who, plain);
        } else if (op == nage64::kOpStationList && plain.size() >= 6) {
            r.packet = station_near(npc()) ? g_maps.StationList(me.map_id) : nage64::EncodeStationReject(nage64::kOpStationListReject, 1);
        } else if (op == nage64::kOpStationTravel && plain.size() >= 7) {
            if (p.hp <= 0) return true;
            if (station_near(npc())) r = g_maps.UseStation(who, money, plain[6]);
            else r.packet = nage64::EncodeStationReject(nage64::kOpStationReject, 1);
        } else {
            return op == nage64::kOpPortalReady || op == nage64::kOpStationReady || op == nage64::kOpReviveReady;
        }
        if (r.journey) {
            money -= r.cost;
            Depart(clients, ac, *live, *r.journey, std::move(r.packet), out);
            SyncSelf(*ac, *live);
            left = true;
        } else {
            std::printf("[peer-hub:map] char_id=%u op=0x%04X -> 0x%04X reason=%u\n", char_id, op, r.packet[0] | r.packet[1] << 8,
                        r.packet.size() == 4 ? r.packet[2] | r.packet[3] << 8 : 0);
            std::fflush(stdout);
            if (const auto* box = op == nage64::kOpUsePortal && plain.size() >= 7 ? g_maps.Box(me.map_id, plain[2]) : nullptr) {
                me.x = box->x; // the client steps back to here
                me.z = box->z;
                me.moving = false;
                out.Watchers(clients, me.id, nage64::EncodeEntityStop(me));
            }
            out.To(ac).push_back(std::move(r.packet));
        }
    }
    out.Flush();
    if (left) SaveChar(char_id); // the login server reads the map from the database
    return true;
}

// Party invite/accept/reject/cancel/leave (0x27A5..0x27AF). Returns true when handled.
bool HandleParty(const std::shared_ptr<ActiveClient>& ac, std::span<const uint8_t> plain) {
    if (!nage64::IsPartyOpcode(plain)) return false;
    const Clients clients = OnlineClients();
    Outbox out;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        const auto& me = ac->self;
        if (me.id == 0) return true;
        const uint16_t op = static_cast<uint16_t>(plain[0] | (static_cast<uint16_t>(plain[1]) << 8u));
        const auto read_u32 = [&]() -> uint32_t {
            if (plain.size() < 6u) return 0u;
            uint32_t v = 0u;
            std::memcpy(&v, plain.data() + 2u, 4u);
            return v;
        };
        const auto find_cli = [&](uint32_t id) -> std::shared_ptr<ActiveClient> {
            for (const auto& c : clients) {
                if (c->self.id == id) return c;
            }
            return nullptr;
        };
        const auto make_info = [&](uint32_t id) -> std::optional<nage64::PartyMemberInfo> {
            const auto c = find_cli(id);
            if (!c) return std::nullopt;
            nage64::PartyMemberInfo info{};
            info.char_id = c->self.id;
            info.name = c->self.client_name;
            info.x = c->self.x;
            info.z = c->self.z;
            info.map_id = c->self.map_id;
            if (const auto cit = g_chars.find(id); cit != g_chars.end()) {
                info.char_no = cit->second.data.progress.job;
                info.level = cit->second.data.progress.level;
            }
            return info;
        };
        std::vector<nage64::PartyNotice> notices;
        if (op == nage64::kOpPartyInvite && plain.size() >= 6u) {
            const uint32_t target_id = read_u32();
            notices = g_parties.Invite(me.id, target_id, find_cli(target_id) != nullptr);
        } else if (op == nage64::kOpPartyCancelReq && plain.size() >= 6u) {
            notices = g_parties.Cancel(me.id, read_u32());
        } else if (op == nage64::kOpPartyAccept && plain.size() >= 6u) {
            const uint32_t inviter_id = read_u32();
            std::vector<nage64::PartyMemberInfo> infos;
            if (auto i = make_info(me.id)) infos.push_back(*i);
            if (auto i = make_info(inviter_id)) infos.push_back(*i);
            for (uint32_t mid : g_parties.MembersOf(inviter_id)) {
                if (mid == inviter_id) continue;
                if (auto i = make_info(mid)) infos.push_back(*i);
            }
            notices = g_parties.Accept(inviter_id, me.id, infos);
        } else if (op == nage64::kOpPartyRejectReq && plain.size() >= 6u) {
            notices = g_parties.Reject(read_u32(), me.id);
        } else if (op == nage64::kOpPartyLeaveReq) {
            notices = g_parties.Leave(me.id, true);
        }
        std::printf("[peer-hub:party] char_id=%u op=0x%04X notices=%zu\n", me.id, op, notices.size());
        std::fflush(stdout);
        for (auto& n : notices) {
            if (const auto dst = find_cli(n.to_char_id)) out.To(dst).push_back(std::move(n.packet));
        }
    }
    out.Flush();
    return true;
}

// Union/Guild management and 0x2A0A guild chat fanout.
bool HandleUnion(const std::shared_ptr<ActiveClient>& ac, std::span<const uint8_t> plain) {
    if (!nage64::IsUnionOpcode(plain)) return false;
    const Clients clients = OnlineClients();
    std::vector<uint32_t> online_ids;
    online_ids.reserve(clients.size());
    for (const auto& c : clients) if (c->self.id != 0) online_ids.push_back(c->self.id);
    const uint16_t op = static_cast<uint16_t>(plain[0] | (static_cast<uint16_t>(plain[1]) << 8u));
    const auto read_u32 = [&](size_t off) -> uint32_t {
        if (plain.size() < off + 4u) return 0;
        return static_cast<uint32_t>(plain[off]) | (static_cast<uint32_t>(plain[off + 1]) << 8u) |
               (static_cast<uint32_t>(plain[off + 2]) << 16u) | (static_cast<uint32_t>(plain[off + 3]) << 24u);
    };
    const auto read_str = [&](size_t len_off, size_t data_off, size_t max_len) -> std::string_view {
        if (plain.size() <= len_off) return {};
        const size_t n = std::min<size_t>({plain[len_off], max_len, plain.size() > data_off ? plain.size() - data_off : 0u});
        return {reinterpret_cast<const char*>(plain.data() + data_off), n};
    };

    Outbox out;
    nage64::UnionResult res;
    std::optional<nage64::UnionRecord> to_save;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        const auto& me = ac->self;
        const auto live = g_chars.find(me.id);
        if (me.id == 0 || live == g_chars.end() || live->second.owner != ac) return true;
        switch (op) {
        case nage64::kOpUnionCreateReq:
            res = g_unions.Create(me.id, me.client_name, live->second.data.progress.level, read_str(2, 3, 16u));
            break;
        case nage64::kOpUnionInfoReq:
            res = g_unions.Info(me.id);
            break;
        case nage64::kOpUnionListReq:
            res = g_unions.MemberList(me.id, plain.size() >= 3u ? plain[2] : uint8_t{0}, online_ids);
            break;
        case nage64::kOpUnionApplyReq:
            res = g_unions.Apply(me.id, me.client_name, live->second.data.progress.level, read_str(2, 5, 16u));
            break;
        case nage64::kOpUnionAppListReq:
            res = g_unions.AppList(me.id, plain.size() >= 3u ? plain[2] : uint8_t{0});
            break;
        case nage64::kOpUnionAcceptReq:
            res = g_unions.AcceptApp(me.id, read_u32(2));
            break;
        case nage64::kOpUnionRejectReq:
            res = g_unions.RejectApp(me.id, read_u32(2));
            break;
        case nage64::kOpUnionLeaveReq:
            res = g_unions.Leave(me.id);
            break;
        case nage64::kOpUnionKickReq:
            res = g_unions.Kick(me.id, read_u32(2));
            break;
        case nage64::kOpUnionRankReq:
            if (plain.size() >= 7u) res = g_unions.ChangeRank(me.id, read_u32(2), plain[6]);
            break;
        case nage64::kOpUnionNickReq:
            res = g_unions.ChangeNickname(me.id, read_u32(2), read_str(6, 7, 16u));
            break;
        case nage64::kOpUnionNoticeReq:
            res = g_unions.Notice(me.id, read_str(2, 3, 200u));
            break;
        case nage64::kOpUnionChatReq:
            res = g_unions.Chat(me.id, me.client_name, read_str(2, 3, 200u));
            break;
        default:
            return false;
        }
        if (res.db_dirty && !res.union_deleted && res.changed_union_id != 0) {
            if (const auto* u = g_unions.FindById(res.changed_union_id)) to_save = *u;
        }
        for (auto& n : res.notices) {
            for (const auto& c : clients) {
                if (c->self.id == n.to_char_id) { out.To(c).push_back(std::move(n.packet)); break; }
            }
        }
    }
    if (res.db_dirty && g_store) {
        std::string uerr;
        if (res.union_deleted) {
            if (!g_store->DeleteUnion(res.changed_union_id, uerr)) {
                std::fprintf(stderr, "[peer-hub:union] DeleteUnion failed: %s\n", uerr.c_str());
            }
        } else {
            if (res.removed_member_id != 0) (void)g_store->DeleteUnionMember(res.changed_union_id, res.removed_member_id, uerr);
            if (to_save && !g_store->SaveUnion(*to_save, uerr)) {
                std::fprintf(stderr, "[peer-hub:union] SaveUnion failed: %s\n", uerr.c_str());
            }
        }
    }
    out.Flush();
    return true;
}

// In-game GM slash commands sent through 0x0BF9 local chat (guarded by g_gms allowlist).
bool HandleGmCommand(const std::shared_ptr<ActiveClient>& ac, std::span<const uint8_t> plain) {
    if (!nage64::IsGmSlashChat(plain)) return false;
    const std::string_view line = nage64::ExtractSlashText(plain);
    const Clients clients = OnlineClients();
    Outbox out;
    uint32_t save_id = 0;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        const auto& me = ac->self;
        const auto live = g_chars.find(me.id);
        if (me.id == 0 || live == g_chars.end() || live->second.owner != ac) return true;
        if (!g_gms.IsGm(me.client_name)) {
            out.To(ac).push_back(nage64::EncodeLocalChat(me.id, "GM command not authorized"));
        } else {
            const auto cmd = nage64::ParseGmCommand(line);
            std::string reply;
            if (g_personal_shops.InShop(me.id) &&
                (cmd.kind == nage64::GmCommandKind::Item || cmd.kind == nage64::GmCommandKind::Warp)) {
                reply = "GM: blocked while Personal Shop is open";
            } else if (cmd.kind == nage64::GmCommandKind::Who) {
                reply = "GM: online=" + std::to_string(clients.size());
            } else if (cmd.kind == nage64::GmCommandKind::Notice) {
                const auto pkt = nage64::EncodeLocalChat(0u, "[NOTICE] " + cmd.text);
                for (const auto& c : clients) out.To(c).push_back(pkt);
                reply = "GM: notice sent";
            } else if (cmd.kind == nage64::GmCommandKind::Warp) {
                ClosePersonalShopIfOpen(clients, me.id, false, out);
                const uint8_t target_map = static_cast<uint8_t>(cmd.arg1);
                float tx = cmd.fx, tz = cmd.fz;
                if (!cmd.has_coords) nage64::BaseLoginPos(target_map, tx, tz);
                ac->self.map_id = target_map;
                ac->self.x = tx;
                ac->self.z = tz;
                live->second.data.map_id = target_map;
                live->second.data.x = tx;
                live->second.data.z = tz;
                if (live->second.stored) live->second.dirty = true;
                save_id = me.id;
                out.To(ac).push_back(nage64::EncodeMoveTo(ac->self.direction, tx, tz));
                reply = "GM: warped to map=" + std::to_string(target_map);
            } else if (cmd.kind == nage64::GmCommandKind::Reload) {
                reply = "GM: hot-reload runs automatically when TSV files change";
            } else {
                const auto f = FighterOf(live->second);
                bool dirty = false;
                reply = nage64::ApplyGmSelfCommand(cmd, live->second.data.progress, live->second.data.inventory,
                                                   f.MaxHp(), f.MaxSp(), f.MaxStm(), g_next_serial, g_shops, dirty);
                if (dirty) {
                    if (live->second.stored) live->second.dirty = true;
                    SyncSelf(*ac, live->second);
                    save_id = me.id;
                }
            }
            std::printf("[peer-hub:gm] %s cmd='%.*s' -> %s\n", me.client_name.c_str(),
                        static_cast<int>(line.size()), line.data(), reply.c_str());
            std::fflush(stdout);
            out.To(ac).push_back(nage64::EncodeLocalChat(me.id, reply));
        }
    }
    if (save_id) SaveChar(save_id);
    out.Flush();
    return true;
}

// Normal, party, whisper and union chat. Returns true when the packet must not go to the map server.
bool HandleChat(const std::shared_ptr<ActiveClient>& ac, std::span<const uint8_t> plain) {
    if (!nage64::IsChatOpcode(plain)) return false;
    const auto req = nage64::ParseChatRequest(plain);
    if (req.kind == nage64::ChatKind::None) return true;
    const Clients clients = OnlineClients();
    Outbox out;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        const auto& me = ac->self;
        if (me.id == 0) return true;
        const uint16_t op = static_cast<uint16_t>(plain[0] | (static_cast<uint16_t>(plain[1]) << 8u));
        std::printf("[peer-hub:chat] char_id=%u name=%s op=0x%04X len=%zu\n",
                    me.id, me.client_name.c_str(), op, req.text.size());
        std::fflush(stdout);
        if (req.kind == nage64::ChatKind::Local) {
            const auto pkt = nage64::EncodeLocalChat(me.id, req.text);
            for (const auto& other : clients) {
                if (other->self.id == 0 || other->self.map_id != me.map_id) continue;
                if (other != ac && std::hypot(other->self.x - me.x, other->self.z - me.z) > nage64::kLocalChatRange) continue;
                out.To(other).push_back(pkt);
            }
        } else if (req.kind == nage64::ChatKind::Party) {
            const auto pkt = nage64::EncodePartyChat(me.id, req.text);
            const auto members = g_parties.MembersOf(me.id);
            if (members.empty()) {
                out.To(ac).push_back(pkt);
            } else {
                for (uint32_t mid : members) {
                    for (const auto& other : clients) {
                        if (other->self.id == mid) {
                            out.To(other).push_back(pkt);
                            break;
                        }
                    }
                }
            }
        } else if (req.kind == nage64::ChatKind::Whisper) {
            if (nage64::SameChatName(req.target, me.client_name)) {
                out.To(ac).push_back(nage64::EncodeWhisperReject(nage64::kWhisperBlocked));
            } else {
                std::shared_ptr<ActiveClient> target;
                for (const auto& other : clients) {
                    if (other->self.id != 0 && nage64::SameChatName(other->self.client_name, req.target)) {
                        target = other;
                        break;
                    }
                }
                if (target) {
                    out.To(target).push_back(nage64::EncodeWhisper(me.id, me.client_name, req.text));
                    out.To(ac).push_back(nage64::EncodeWhisperOk());
                } else {
                    out.To(ac).push_back(nage64::EncodeWhisperReject(nage64::kWhisperNotFound));
                }
            }
        } else if (req.kind == nage64::ChatKind::Union) {
            out.To(ac).push_back(nage64::EncodeUnionReject(nage64::kUnionNoGuild));
        }
    }
    out.Flush();
    return true;
}

// P2P Exchange / Trade (0x276E..0x278C, 0x294E).
bool HandleTrade(const std::shared_ptr<ActiveClient>& ac, std::span<const uint8_t> plain) {
    if (!nage64::IsTradeOpcode(plain)) return false;
    const Clients clients = OnlineClients();
    auto find_cli = [&](uint32_t id) -> std::shared_ptr<ActiveClient> {
        for (const auto& c : clients) if (c->self.id == id) return c;
        return nullptr;
    };
    const uint16_t op = static_cast<uint16_t>(plain[0] | (static_cast<uint16_t>(plain[1]) << 8u));
    const auto read_u32 = [&](size_t off) -> uint32_t {
        if (plain.size() < off + 4u) return 0;
        return static_cast<uint32_t>(plain[off]) | (static_cast<uint32_t>(plain[off + 1]) << 8u) |
               (static_cast<uint32_t>(plain[off + 2]) << 16u) | (static_cast<uint32_t>(plain[off + 3]) << 24u);
    };
    Outbox out;
    uint32_t save_a = 0, save_b = 0;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        const auto& me = ac->self;
        const auto live = g_chars.find(me.id);
        if (me.id == 0 || live == g_chars.end() || live->second.owner != ac) return true;
        nage64::TradeOutcome res;
        switch (op) {
        case nage64::kOpTradeFlagReq:
            if (plain.size() >= 3u) g_trades.SetAllowTrade(me.id, plain[2] != 0);
            return true;
        case nage64::kOpTradeStartReq: {
            const uint32_t target_id = read_u32(2);
            if (g_personal_shops.InShop(me.id) || g_personal_shops.InShop(target_id)) {
                res.notices.push_back({me.id, {
                    static_cast<uint8_t>(nage64::kOpTradeStartRej & 0xFFu),
                    static_cast<uint8_t>(nage64::kOpTradeStartRej >> 8u),
                    static_cast<uint8_t>(nage64::kTradeReasonBusy & 0xFFu),
                    static_cast<uint8_t>(nage64::kTradeReasonBusy >> 8u)
                }});
                break;
            }
            const auto target_cli = find_cli(target_id);
            bool in_range = false;
            if (target_cli) {
                const auto& t = target_cli->self;
                const float dx = me.x - t.x, dz = me.z - t.z;
                in_range = (me.map_id == t.map_id) && ((dx * dx + dz * dz) <= nage64::kTradeRange * nage64::kTradeRange);
            }
            res = g_trades.Start(me.id, target_id, target_cli != nullptr, in_range);
            break;
        }
        case nage64::kOpTradeEndReq: {
            const uint32_t peer_id = g_trades.PeerOf(me.id);
            const auto pit = peer_id ? g_chars.find(peer_id) : g_chars.end();
            res = g_trades.Cancel(me.id, &live->second.data.inventory,
                                  pit != g_chars.end() ? &pit->second.data.inventory : nullptr);
            break;
        }
        case nage64::kOpTradeAddItemReq: {
            if (plain.size() < 5u) return true;
            res = g_trades.AddItem(me.id, live->second.data.inventory, plain[2], plain[3], plain[4]);
            break;
        }
        case nage64::kOpTradeAttachOk:
            res = g_trades.AttachAck(me.id, true, plain.size() >= 3u ? plain[2] : uint8_t{0xFFu});
            break;
        case nage64::kOpTradeAttachFail:
            res = g_trades.AttachAck(me.id, false, 0xFFu);
            break;
        case nage64::kOpTradeSetMoneyReq:
            res = g_trades.SetMoney(me.id, live->second.data.inventory, read_u32(2));
            break;
        case nage64::kOpTradeCheckOnReq: {
            const uint32_t peer_id = g_trades.PeerOf(me.id);
            const auto pit = peer_id ? g_chars.find(peer_id) : g_chars.end();
            if (pit == g_chars.end()) {
                res = g_trades.Cancel(me.id, &live->second.data.inventory, nullptr);
            } else {
                res = g_trades.CheckOn(me.id, live->second.data.inventory, pit->second.data.inventory);
            }
            break;
        }
        case nage64::kOpTradeCheckOffReq:
            res = g_trades.CheckOff(me.id);
            break;
        default:
            return false;
        }
        if (res.save_a) {
            auto it = g_chars.find(res.save_a);
            if (it != g_chars.end()) {
                if (it->second.stored) it->second.dirty = true;
                if (it->second.owner) SyncSelf(*it->second.owner, it->second);
            }
            save_a = res.save_a;
        }
        if (res.save_b) {
            auto it = g_chars.find(res.save_b);
            if (it != g_chars.end()) {
                if (it->second.stored) it->second.dirty = true;
                if (it->second.owner) SyncSelf(*it->second.owner, it->second);
            }
            save_b = res.save_b;
        }
        for (auto& n : res.notices) {
            if (auto dest = find_cli(n.to_char_id)) out.To(dest).push_back(std::move(n.packet));
        }
    }
    if (save_a) SaveChar(save_a);
    if (save_b) SaveChar(save_b);
    out.Flush();
    return true;
}

// Item upgrade +1..+10 (0x29B2 -> 0x29B3 / 0x29B4 / 0x29B5).
bool HandleUpgrade(const std::shared_ptr<ActiveClient>& ac, std::span<const uint8_t> plain) {
    if (!nage64::IsUpgradeOpcode(plain)) return false;
    const Clients clients = OnlineClients();
    Outbox out;
    uint32_t me_id = 0;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        const auto& me = ac->self;
        const auto live = g_chars.find(me.id);
        if (me.id == 0 || live == g_chars.end() || live->second.owner != ac) return true;
        me_id = me.id;
        if (g_personal_shops.InShop(me_id)) {
            out.To(ac).push_back({
                static_cast<uint8_t>(nage64::kOpUpgradeRej & 0xFFu),
                static_cast<uint8_t>(nage64::kOpUpgradeRej >> 8u),
                1, 0
            });
        } else {
            static std::atomic<uint32_t> s_roll_seq{0x12345678u};
            const uint32_t seed = static_cast<uint32_t>(
                (std::chrono::steady_clock::now().time_since_epoch().count() ^ (s_roll_seq.fetch_add(0x9E3779B9u) * 2654435761u)));
            auto reply = nage64::HandleUpgradePacket(live->second.data.inventory, g_upgrades, me.client_name, plain, seed);
            if (!reply) return false;
            changed = reply->changed;
            if (changed && live->second.stored) live->second.dirty = true;
            if (changed) SyncSelf(*ac, live->second);
            const uint16_t ans = reply->packet.size() >= 2 ? static_cast<uint16_t>(reply->packet[0] | (reply->packet[1] << 8)) : 0;
            std::printf("[peer-hub:upg] char_id=%u -> 0x%04X money=%u bcast=%zu\n",
                        me_id, ans, live->second.data.inventory.money, reply->broadcast.size());
            std::fflush(stdout);
            out.To(ac).push_back(std::move(reply->packet));
            if (!reply->broadcast.empty()) {
                for (const auto& c : clients) out.To(c).push_back(reply->broadcast);
            }
        }
    }
    if (changed) SaveChar(me_id);
    out.Flush();
    return true;
}

// Warehouse item slots (0x2872/0x2875) and Bank/ATM money (0x2832..0x284A).
bool HandleWarehouse(const std::shared_ptr<ActiveClient>& ac, std::span<const uint8_t> plain) {
    if (!nage64::IsWarehouseOpcode(plain)) return false;
    Outbox out;
    uint32_t me_id = 0;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        const auto& me = ac->self;
        const auto live = g_chars.find(me.id);
        if (me.id == 0 || live == g_chars.end()) return true;
        if (live->second.owner != ac) return true;
        me_id = me.id;
        const uint16_t op = static_cast<uint16_t>(plain[0] | (static_cast<uint16_t>(plain[1]) << 8u));
        if (g_personal_shops.InShop(me_id)) {
            const uint16_t rej = op == nage64::kOpWarehousePutReq ? nage64::kOpWarehousePutRej
                               : op == nage64::kOpWarehouseTakeReq ? nage64::kOpWarehouseTakeRej
                               : static_cast<uint16_t>(op + 2u);
            out.To(ac).push_back({
                static_cast<uint8_t>(rej & 0xFFu), static_cast<uint8_t>(rej >> 8u),
                static_cast<uint8_t>(nage64::kWarehouseErrInvalid & 0xFFu),
                static_cast<uint8_t>(nage64::kWarehouseErrInvalid >> 8u)
            });
        } else {
            auto& inv = live->second.data.inventory;
            const auto before = inv;
            auto reply = nage64::HandleWarehousePacket(inv, plain);
            if (!reply) return false;
            changed = !(inv == before);
            if (changed && live->second.stored) live->second.dirty = true;
            if (changed) SyncSelf(*ac, live->second);
            const uint16_t ans = reply->size() >= 2 ? static_cast<uint16_t>((*reply)[0] | (static_cast<uint16_t>((*reply)[1]) << 8u)) : uint16_t{0};
            std::printf("[peer-hub:wh] char_id=%u op=0x%04X -> 0x%04X money=%u bank=%u\n", me_id, op, ans, inv.money, inv.bank_money);
            std::fflush(stdout);
            out.To(ac).push_back(std::move(*reply));
        }
    }
    if (changed) SaveChar(me_id);
    out.Flush();
    return true;
}

// Helper to ensure enough reserved DB serials are available before creating items.
void EnsureReservedSerials(uint32_t min_needed) {
    if (!g_store) return;
    bool low = false;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        low = g_next_serial >= g_serial_end || (g_serial_end - g_next_serial) < min_needed;
    }
    if (!low) return;
    std::string error;
    const uint32_t first = g_store->ReserveSerials(kSerialBlock, error);
    if (first != 0) {
        std::lock_guard<std::mutex> lock(g_world_mu);
        g_next_serial = first;
        g_serial_end = first + kSerialBlock;
    } else {
        std::printf("[peer-hub:save] no item serials: %s\n", error.c_str());
        std::fflush(stdout);
    }
}

// Personal Shop (0x2A7C..0x2A93). Returns true when handled.
bool HandlePersonalShop(const std::shared_ptr<ActiveClient>& ac, std::span<const uint8_t> plain) {
    if (!nage64::IsPersonalShopOpcode(plain)) return false;
    const uint16_t op = static_cast<uint16_t>(plain[0] | (static_cast<uint16_t>(plain[1]) << 8u));
    if (op == nage64::kOpPersonalShopBuyReq) EnsureReservedSerials(16u);
    const Clients clients = OnlineClients();
    auto find_cli = [&](uint32_t id) -> std::shared_ptr<ActiveClient> {
        for (const auto& c : clients) if (c->self.id == id) return c;
        return nullptr;
    };
    const auto read_u32 = [&](size_t off) -> uint32_t {
        if (plain.size() < off + 4u) return 0;
        return static_cast<uint32_t>(plain[off]) | (static_cast<uint32_t>(plain[off + 1]) << 8u) |
               (static_cast<uint32_t>(plain[off + 2]) << 16u) | (static_cast<uint32_t>(plain[off + 3]) << 24u);
    };
    Outbox out;
    uint32_t save_buyer = 0, save_seller = 0;
    {
        std::lock_guard<std::mutex> lock(g_world_mu);
        const auto& me = ac->self;
        const auto live = g_chars.find(me.id);
        if (me.id == 0 || live == g_chars.end() || live->second.owner != ac) return true;
        nage64::PersonalShopOutcome res;
        switch (op) {
        case nage64::kOpPersonalShopSetupOpenReq:
            res = g_personal_shops.SetupOpen(me.id, g_trades.InTrade(me.id), live->second.data.progress.hp > 0);
            break;
        case nage64::kOpPersonalShopSetupEndReq:
            res = g_personal_shops.SetupClose(me.id);
            break;
        case nage64::kOpPersonalShopOpenReq:
            res = g_personal_shops.Open(me.id, me.map_id, live->second.data.inventory,
                                        g_trades.InTrade(me.id), live->second.data.progress.hp > 0, plain);
            break;
        case nage64::kOpPersonalShopCloseReq:
            res = g_personal_shops.Close(me.id);
            break;
        case nage64::kOpPersonalShopListReq: {
            const uint32_t seller_id = read_u32(2);
            const auto seller_cli = find_cli(seller_id);
            bool same_map = false, in_range = false;
            if (seller_cli) {
                const auto& s = seller_cli->self;
                same_map = (me.map_id == s.map_id);
                const float dx = me.x - s.x, dz = me.z - s.z;
                in_range = (dx * dx + dz * dz) <= (nage64::kPersonalShopRange * nage64::kPersonalShopRange);
            }
            res = g_personal_shops.Inspect(me.id, seller_id, same_map, in_range);
            break;
        }
        case nage64::kOpPersonalShopUnviewReq:
            res = g_personal_shops.CloseInspect(me.id, read_u32(2));
            break;
        case nage64::kOpPersonalShopBuyReq: {
            if (plain.size() < 9u) {
                res.notices.push_back({me.id, {
                    static_cast<uint8_t>(nage64::kOpPersonalShopBuyRej & 0xFFu),
                    static_cast<uint8_t>(nage64::kOpPersonalShopBuyRej >> 8u),
                    static_cast<uint8_t>(nage64::kPShopReasonInvalid & 0xFFu),
                    static_cast<uint8_t>(nage64::kPShopReasonInvalid >> 8u)
                }});
                break;
            }
            const uint32_t seller_id = read_u32(2);
            const auto seller_cli = find_cli(seller_id);
            const auto seller_it = seller_id ? g_chars.find(seller_id) : g_chars.end();
            bool same_map = false, in_range = false;
            if (seller_cli) {
                const auto& s = seller_cli->self;
                same_map = (me.map_id == s.map_id);
                const float dx = me.x - s.x, dz = me.z - s.z;
                in_range = (dx * dx + dz * dz) <= (nage64::kPersonalShopRange * nage64::kPersonalShopRange);
            }
            if (seller_it == g_chars.end()) {
                res.notices.push_back({me.id, {
                    static_cast<uint8_t>(nage64::kOpPersonalShopBuyRej & 0xFFu),
                    static_cast<uint8_t>(nage64::kOpPersonalShopBuyRej >> 8u),
                    static_cast<uint8_t>(nage64::kPShopReasonInvalid & 0xFFu),
                    static_cast<uint8_t>(nage64::kPShopReasonInvalid >> 8u)
                }});
            } else if (g_next_serial >= g_serial_end) {
                res.notices.push_back({me.id, {
                    static_cast<uint8_t>(nage64::kOpPersonalShopBuyRej & 0xFFu),
                    static_cast<uint8_t>(nage64::kOpPersonalShopBuyRej >> 8u),
                    static_cast<uint8_t>(nage64::kPShopReasonInvalid & 0xFFu),
                    static_cast<uint8_t>(nage64::kPShopReasonInvalid >> 8u)
                }});
            } else {
                res = g_personal_shops.Buy(me.id, seller_id, plain[6], plain[7], plain[8],
                                           same_map, in_range, live->second.data.inventory,
                                           seller_it->second.data.inventory, g_next_serial, &g_shops);
            }
            break;
        }
        default:
            return false;
        }

        if (res.save_buyer) {
            if (auto bit = g_chars.find(res.save_buyer); bit != g_chars.end()) {
                if (bit->second.stored) bit->second.dirty = true;
                if (bit->second.owner) SyncSelf(*bit->second.owner, bit->second);
            }
            save_buyer = res.save_buyer;
        }
        if (res.save_seller) {
            if (auto sit = g_chars.find(res.save_seller); sit != g_chars.end()) {
                if (sit->second.stored) sit->second.dirty = true;
                if (sit->second.owner) SyncSelf(*sit->second.owner, sit->second);
            }
            save_seller = res.save_seller;
        }
        EmitPersonalShopOutcome(clients, res, out);
    }
    if (save_buyer) SaveChar(save_buyer);
    if (save_seller) SaveChar(save_seller);
    out.Flush();
    return true;
}

// Shops, the bag and worn items. Returns true when the packet must not go to the map server.
bool HandleShop(const std::shared_ptr<ActiveClient>& ac, std::span<const uint8_t> plain) {
    const Clients clients = OnlineClients();
    std::optional<nage64::BagReply> r;
    Outbox out;
    uint32_t me_id = 0;
    bool changed = false;
    const uint16_t op = plain.size() < 2 ? uint16_t{0} : static_cast<uint16_t>(plain[0] | (plain[1] << 8));
    if (op == nage64::kOpBuyItem || op == nage64::kOpOpenBItem ||
        op == nage64::kOpBuyFTItm || op == nage64::kOpBuyTItm) {
        EnsureReservedSerials(16u);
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
        const bool eats = op == nage64::kOpUseBagItem && plain.size() >= 4 && plain[2] < inv.bag.size();
        const uint16_t food = eats ? static_cast<uint16_t>(inv.bag[plain[2]][0] | (inv.bag[plain[2]][1] << 8)) : uint16_t{0};
        const auto make_rej = [](uint16_t rej_op, uint16_t reason = 1u) {
            return nage64::BagReply{{
                static_cast<uint8_t>(rej_op & 0xFFu), static_cast<uint8_t>(rej_op >> 8u),
                static_cast<uint8_t>(reason & 0xFFu), static_cast<uint8_t>(reason >> 8u)
            }, false};
        };
        if (g_personal_shops.InShop(me_id)) {
            switch (op) {
            case nage64::kOpUseBagItem:
            case nage64::kOpAttachBag:
            case nage64::kOpDetachBag:
            case nage64::kOpAttachBody:
            case nage64::kOpDetachBody:
                r = make_rej(static_cast<uint16_t>(op + nage64::kBagRejectOffset), 0u);
                break;
            case nage64::kOpSwapHand:
                r = make_rej(nage64::kOpSwapHandReject, 0u);
                break;
            case nage64::kOpEnterStore:
                r = make_rej(nage64::kOpEnterStoreReject, 0u);
                break;
            case nage64::kOpStoreList:
                r = make_rej(nage64::kOpStoreListReject, 10u);
                break;
            case nage64::kOpBuyItem:
                r = make_rej(nage64::kOpBuyItemReject, 0u);
                break;
            case nage64::kOpSellItem:
                r = make_rej(nage64::kOpSellItemReject, 0u);
                break;
            case nage64::kOpOpenBItem:
                r = make_rej(nage64::kOpOpenBItemReject, 0x0Eu);
                break;
            case nage64::kOpBuyFTItm:
                r = make_rej(nage64::kOpBuyFTItmReject, 1u);
                break;
            case nage64::kOpBuyTItm:
                r = make_rej(nage64::kOpBuyTItmReject, 1u);
                break;
            case nage64::kOpSellTItm:
                r = make_rej(nage64::kOpSellTItmReject, 0x0Du);
                break;
            default:
                break;
            }
        }
        if (!r) {
            const uint32_t avail_serials = g_serial_end > g_next_serial ? (g_serial_end - g_next_serial) : 0u;
            if ((op == nage64::kOpBuyItem || op == nage64::kOpBuyTItm || op == nage64::kOpOpenBItem) && avail_serials == 0u) {
                const uint16_t rej = op == nage64::kOpBuyItem ? nage64::kOpBuyItemReject
                                   : op == nage64::kOpBuyTItm ? nage64::kOpBuyTItmReject
                                   : nage64::kOpOpenBItemReject;
                r = make_rej(rej, 0u);
            } else if (op == nage64::kOpBuyFTItm && avail_serials < 10u) {
                r = make_rej(nage64::kOpBuyFTItmReject, 0u);
            } else {
                r = nage64::HandleShopPacket(inv, g_shops, shop_near, g_next_serial, plain);
            }
        }
        if (!r) return false;
        changed = !(inv == before);
        if (changed && live->second.stored) live->second.dirty = true;
        const uint16_t answer = r->packet.size() < 2 ? uint16_t{0} : static_cast<uint16_t>(r->packet[0] | (r->packet[1] << 8));
        std::printf("[peer-hub:shop] char_id=%u op=0x%04X -> 0x%04X money=%u\n", me_id, op, answer, inv.money);
        std::fflush(stdout);
        if (const auto* stats = g_tables.FindItem(food); changed && stats != nullptr) {
            nage64::Consume(live->second.data.progress, FighterOf(live->second), *stats);
        }
        if (changed) SyncSelf(*ac, live->second);
        if (!r->packet.empty()) out.To(ac).push_back(r->packet);
        if (r->equipment_changed) Redraw(clients, me_id, out);
    }
    if (changed) SaveChar(me_id); // before the player hears about it
    out.Flush();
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
                            c.data = {char_id, snap.char_name, nage64::Progress::From(snap),
                                      {}, snap.map_id, snap.x, snap.z, nage64::PlayerInventory::From(snap), snap.ec_level, snap.license};
                            for (const auto& b : snap.buffs) { // the first byte holds the skill, the second the special
                                if (b.effect == 0 || b.remain_ms <= 0) continue;
                                const nage64::Buff kept{char_id, b.skill_no, b.skill_type, b.effect, 1, b.value, b.remain_ms, false};
                                if (kept.Timed()) c.data.buffs.push_back(kept);
                            }
                            nage64::CheckSpecialPoints(c.data.progress);
                        } else if (c.stored) {
                            if (c.owner && c.owner->self.id != 0) {
                                c.data.map_id = c.owner->self.map_id;
                                c.data.x = c.owner->self.x;
                                c.data.z = c.owner->self.z;
                            }
                            snap.map_id = c.data.map_id;
                            snap.x = c.data.x;
                            snap.z = c.data.z;
                        }
                        const int max_hp = FighterOf(c).MaxHp();
                        auto& p = c.data.progress;
                        if (p.hp <= 0) { // left the game while dead
                            nage64::Revive(p, max_hp, c.data.inventory.money);
                            nage64::BaseLoginPos(snap.map_id, snap.x, snap.z);
                            c.dirty = c.stored;
                        }
                        p.hp = std::min(p.hp, max_hp);
                        p.ApplyTo(snap);
                        c.aura = 0; // a new client knows of no aura, and is told only about timed buffs
                        nage64::TakeBuffs(c.data.buffs, [](const nage64::Buff& b) { return !b.Timed(); });
                        c.tell_buffs = true;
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
                            const Clients clients = OnlineClients();
                            Outbox ew_out;
                            {
                                std::lock_guard<std::mutex> wlock(g_world_mu);
                                auto& e = ac->self;
                                e.player = true;
                                e.map_id = snap.map_id;
                                e.appearance = snap.appearance;
                                e.weapon = nage64::EquippedWeaponId(snap);
                                e.body = snap.char_no;
                                e.client_name = snap.char_name;
                                e.hp = e.max_hp = static_cast<uint32_t>(std::max(snap.hp, 1));
                                e.x = snap.x;
                                e.z = snap.z;
                                e.direction = snap.direction;
                                e.id = char_id;
                                if (LiveChar* live = FindLive(ac)) SyncSelf(*ac, *live);
                                std::vector<const nage64::WorldEntity*> all;
                                for (const auto& we : g_world.entities()) all.push_back(&we);
                                for (const auto& c : clients) if (c->self.id != 0) all.push_back(&c->self);
                                EmitViewAndPersonalShops(ac, clients, all, ew_out);
                            }
                            ew_out.Flush();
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
            {
                const Clients clients = OnlineClients();
                Outbox take_out;
                {
                    std::lock_guard<std::mutex> wlock(g_world_mu);
                    ClosePersonalShopIfOpen(clients, char_id, false, take_out);
                }
                take_out.Flush();
            }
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
            std::unique_lock<std::mutex> slock(ac->send_mu);
            if (!SendFrame(cli, bc3)) {
                slock.unlock(); // g_cli_mu comes first in the lock order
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
                        if (TrackPlayerMove(*ac, plain)) continue;
                        if (HandleGmCommand(ac, plain) || HandleUnion(ac, plain) || HandleChat(ac, plain) || HandleParty(ac, plain) || HandleTrade(ac, plain) || HandlePersonalShop(ac, plain) || HandleUpgrade(ac, plain) || HandleTravel(ac, char_id, plain) || HandleCombat(ac, plain) || HandlePlayer(ac, plain) || HandleWarehouse(ac, plain) || HandleShop(ac, plain)) continue;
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
            const Clients clients = OnlineClients();
            Outbox leave_out;
            uint32_t trade_save_a = 0, trade_save_b = 0;
            {
                std::lock_guard<std::mutex> wlock(g_world_mu);
                const auto it = g_chars.find(char_id);
                if (it != g_chars.end() && it->second.owner == ac) {
                    ClosePersonalShopIfOpen(clients, char_id, false, leave_out);
                    const uint32_t peer_id = g_trades.PeerOf(char_id);
                    const auto pit = peer_id ? g_chars.find(peer_id) : g_chars.end();
                    auto tres = g_trades.Disconnect(char_id, &it->second.data.inventory,
                                                    pit != g_chars.end() ? &pit->second.data.inventory : nullptr);
                    trade_save_a = tres.save_a;
                    trade_save_b = tres.save_b;
                    if (trade_save_a && it->second.stored) it->second.dirty = true;
                    if (trade_save_b && pit != g_chars.end()) {
                        if (pit->second.stored) pit->second.dirty = true;
                        if (pit->second.owner) SyncSelf(*pit->second.owner, pit->second);
                    }
                    for (auto& n : tres.notices) {
                        for (const auto& c : clients) {
                            if (c->self.id == n.to_char_id) { leave_out.To(c).push_back(std::move(n.packet)); break; }
                        }
                    }
                    it->second.owner = nullptr;
                    for (auto& n : g_parties.Leave(char_id, false)) {
                        for (const auto& c : clients) {
                            if (c->self.id == n.to_char_id) { leave_out.To(c).push_back(std::move(n.packet)); break; }
                        }
                    }
                }
            }
            if (trade_save_a) SaveChar(trade_save_a);
            if (trade_save_b) SaveChar(trade_save_b);
            leave_out.Flush();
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
        else if (arg == "--gm" && i + 1 < argc) {
            std::lock_guard<std::mutex> lock(g_world_mu);
            g_gms.Add(argv[++i]);
        }
        else if (arg == "--host" && i + 1 < argc) host = argv[++i];
        else if (arg == "--sys-port" && i + 1 < argc) sys_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--agent-port" && i + 1 < argc) agt_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--client-port" && i + 1 < argc) cli_port = static_cast<uint16_t>(std::stoul(argv[++i]));
        else if (arg == "--game-connstr" && i + 1 < argc) game_connstr = argv[++i];
        else if (arg == "--duration-sec" && i + 1 < argc) run_sec = std::stoi(argv[++i]);
    }
    g_map_host = host;
    if (!g_spawn_path.empty()) {
        const auto gm_path = std::filesystem::path(g_spawn_path).replace_filename("gm_list.tsv");
        std::ifstream gf(gm_path, std::ios::binary);
        if (gf) {
            const std::string gtext((std::istreambuf_iterator<char>(gf)), std::istreambuf_iterator<char>());
            std::string gerr;
            std::lock_guard<std::mutex> lock(g_world_mu);
            if (g_gms.ParseTsv(gtext, gerr)) {
                std::printf("[peer-hub] loaded %zu GM names from gm_list.tsv\n", g_gms.size());
            } else {
                std::fprintf(stderr, "[peer-hub] warning: gm_list.tsv ignored: %s\n", gerr.c_str());
            }
        }
    }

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
        std::vector<nage64::UnionRecord> unions;
        if (g_store->LoadUnions(unions, error)) {
            std::lock_guard<std::mutex> lock(g_world_mu);
            g_unions.LoadFrom(std::move(unions));
            std::printf("[peer-hub] loaded %zu unions from NAGE_TEST\n", unions.size());
        } else {
            std::fprintf(stderr, "[peer-hub] warning: LoadUnions failed: %s\n", error.c_str());
        }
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
