#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace nage64c {

struct PacketView {
    uint16_t payload_size = 0;
    const uint8_t* payload = nullptr;
};

struct FrameExtractResult {
    size_t consumed_bytes = 0;
    size_t payload_bytes = 0;
    size_t packet_count = 0;
};

FrameExtractResult ExtractFrames(
    std::span<const uint8_t> buffer,
    std::span<PacketView> out_packets,
    bool preserve_legacy_gt2_quirk = true
) noexcept;

class PacketWriter {
public:
    explicit PacketWriter(size_t reserve_bytes = 64);

    void WriteU8(uint8_t v);
    void WriteU16(uint16_t v);
    void WriteU32(uint32_t v);
    void WriteBytes(std::span<const uint8_t> bytes);
    void WriteFixedString(const std::string& text, size_t fixed_len);

    [[nodiscard]] std::span<const uint8_t> payload() const noexcept { return buf_; }
    bool BuildFrame(std::vector<uint8_t>& out_frame) const;

private:
    std::vector<uint8_t> buf_;
};

// Native x64 implementation of N-Age 9.0 LegacyClientCrypto (mode 1/3, variants 0x10/0x20/0x40/0x80,
// dword shuffle, LCG state progression, signed-tail XOR fold CRC).
class LegacyClientCrypto {
public:
    static constexpr uint16_t kHandshakeOpcode = 0x292Bu;
    static constexpr size_t   kDescriptorBytes = 64;
    static constexpr size_t   kHandshakeBytes  = 2 + kDescriptorBytes;
    static constexpr uint32_t kKeyModeExplicit = 0x1000u;
    static constexpr uint32_t kShuffleEnabled  = 0x0000u;
    static constexpr uint32_t kShuffleDisabled = 0x0100u;

    bool Init(
        uint32_t mode,
        uint32_t variant,
        uint32_t shuffle_flag,
        const std::array<uint32_t, 12>& key
    ) noexcept;

    bool InitFromDescriptor(std::span<const uint8_t> descriptor_64b) noexcept;
    bool InitServerRandom(uint32_t seed, uint32_t fixed_variant = 0, bool enable_shuffle = true) noexcept;

    [[nodiscard]] std::array<uint8_t, kDescriptorBytes> ExportDescriptor() const noexcept;
    [[nodiscard]] std::array<uint8_t, kHandshakeBytes> BuildHandshakePacket() const noexcept;

    bool Encrypt(std::span<uint8_t> buf) noexcept;
    bool Decrypt(std::span<uint8_t> buf) noexcept;
    [[nodiscard]] uint8_t LastCrc8() const noexcept;

    bool SealEnvelope(std::span<const uint8_t> plaintext, std::vector<uint8_t>& out_envelope) noexcept;
    bool OpenEnvelope(std::span<const uint8_t> envelope, std::vector<uint8_t>& out_plaintext) noexcept;

    [[nodiscard]] bool initialized() const noexcept { return initialized_; }
    [[nodiscard]] uint32_t mode() const noexcept { return mode_; }
    [[nodiscard]] uint32_t variant() const noexcept { return variant_; }
    [[nodiscard]] uint32_t shuffle_flag() const noexcept { return shuffle_flag_; }

private:
    void AdvanceLcg() noexcept;
    void UpdateChecksumFold(std::span<const uint8_t> ciphertext) noexcept;
    void ShuffleForward(std::span<uint8_t> buf) const noexcept;
    void ShuffleReverse(std::span<uint8_t> buf) const noexcept;
    void ApplyPass1Encrypt(std::span<uint8_t> buf) const noexcept;
    void ApplyPass1Decrypt(std::span<uint8_t> buf) const noexcept;
    void ApplyPass2Encrypt(std::span<uint8_t> buf) const noexcept;
    void ApplyPass2Decrypt(std::span<uint8_t> buf) const noexcept;
    void ApplyPass3Encrypt(std::span<uint8_t> buf) const noexcept;
    void ApplyPass3Decrypt(std::span<uint8_t> buf) const noexcept;

    bool initialized_ = false;
    uint32_t mode_ = 0;
    uint32_t variant_ = 0;
    uint32_t shuffle_flag_ = 0;
    std::array<uint32_t, 4> state_{};
    std::array<uint32_t, 4> mul_{};
    std::array<uint32_t, 4> add_{};
    uint32_t checksum_ = 0;
};

struct ConnectConfig {
    std::string host = "127.0.0.1";
    uint16_t login_port = 16300;
    uint16_t agent_port = 17200;
    std::string user;
    std::string password; // Zeroed immediately inside RunConnectTest via SecureZeroMemory
    uint8_t slot = 1;
    int timeout_ms = 5000;
};

struct ConnectResult {
    bool ok = false;
    uint32_t login_variant = 0;
    uint32_t agent_variant = 0;
    uint32_t prop_id = 0;
    uint8_t char_count = 0;
    uint32_t server_version = 0;
    uint8_t selected_map = 0;
    uint32_t char_id = 0;
    std::string agent_ip;
    std::string char_name;
    uint16_t char_level = 0;
    uint8_t enter_map = 0;
    float enter_x = 0.0f;
    float enter_z = 0.0f;
    uint32_t enter_hp = 0;
    uint32_t enter_money = 0;
    bool ping_acked = false;
    size_t world_frames_seen = 0;
    std::string error;
};

struct CharSlotSummary {
    uint8_t slot = 0;    // 1..4
    uint8_t char_no = 0; // 0..4 (0=Male, 1=Female)
    uint16_t level = 0;
    uint8_t map_id = 1;
    std::string name;
};

struct ClientIniConfig {
    std::string host = "127.0.0.10";
    uint16_t login_port = 300;
    uint16_t agent_port = 100;
    std::string asset_dir = "C:\\Nage9-Test64";
    std::string last_user;
    bool save_id = true;
    bool bgm_on = true;
    std::string lang = "en"; // en | th
    float cam_dist = 20.0f;
    int time_mode = 0;       // 0=Auto, 1=Day, 2=Dusk, 3=Night
    bool shadows_on = true;
    bool bloom_on = true;
    bool sfx_on = true;
    int bgm_volume = 350;    // 0..1000 MCI volume
    int weather_mode = 0;    // 0=Clear, 1=Rain, 2=Storm
    std::array<uint16_t, 5> quick_items{};
};

bool LoadClientIni(const std::string& path, ClientIniConfig& out);
bool SaveClientIni(const std::string& path, const ClientIniConfig& cfg);

// Login server character management helpers (never persist passwords).
bool LoginFetchChars(const ConnectConfig& cfg, std::vector<CharSlotSummary>& out_chars, std::string& out_error);
bool LoginCreateChar(const ConnectConfig& cfg, uint8_t slot, const std::string& name,
                     uint8_t char_no, uint8_t base_skill, std::string& out_error);
bool LoginDeleteChar(const ConnectConfig& cfg, uint8_t slot, std::string& out_error);

// Connects to login_server (0x292B -> 0x2711 -> 0x2712/0x0009 -> 0x000A -> 0x2717 -> 0x271A ->
// 0x0BBC -> 0x0BBD) and agent_server/peer_hub (0x0BC2 -> 0x0BC3 -> 0x0C32 -> 0x0C20 ping),
// wiping cfg.password with SecureZeroMemory immediately after building 0x2711.
bool RunConnectTest(ConnectConfig& cfg, ConnectResult& out);

enum class LiveEntityKind : uint8_t {
    Player = 0,
    Npc = 1,
    Monster = 2,
};

struct LiveEntity {
    uint32_t id = 0;
    LiveEntityKind kind = LiveEntityKind::Monster;
    uint8_t model = 0;
    uint8_t dir = 0;
    bool moving = false;
    float speed = 2.0f;
    uint32_t hp = 0;
    uint32_t max_hp = 0;
    std::string name;
    float x = 0.0f;
    float z = 0.0f;
    float tx = 0.0f;
    float tz = 0.0f;
};

struct ItemSlotView {
    uint16_t id = 0;
    uint32_t serial = 0;
    uint16_t count = 0;
};

struct FloatingText {
    float x = 0.0f;
    float z = 0.0f;
    std::string text;
    uint32_t rgb = 0xFFD840u;
    float age = 0.0f;
    float duration = 1.4f;
};

struct ShopItemView {
    uint16_t id = 0;
    uint8_t sell_pct = 50;
    uint8_t buy_pct = 100;
    uint16_t stock = 0;
    uint16_t full_stock = 0;
};

struct GroundDropView {
    uint32_t handle = 0;
    uint16_t item_id = 0; // 0 for money
    uint32_t serial = 0;
    uint32_t money = 0;
    float x = 0.0f;
    float z = 0.0f;
};

struct StationDestView {
    uint8_t target_map = 0;
    float x = 0.0f;
    float z = 0.0f;
    uint32_t cost = 0;
    uint8_t need_trade = 0;
    uint16_t need_level = 0;
};

struct BuffView {
    uint8_t kind = 0;
    uint8_t skill = 0;
    uint8_t no = 0;
    uint8_t level = 0;
    float value = 0.0f;
    int32_t left_ms = 0;
};

struct PartyMemberView {
    uint32_t char_id = 0;
    uint16_t level = 0;
    std::string name;
    uint8_t map_id = 1;
    uint32_t hp = 0;
    bool dead = false;
};

struct TradeItemView {
    uint16_t id = 0;
    uint16_t count = 0;
};

struct PShopItemView {
    uint16_t id = 0;
    uint16_t count = 0;
    uint32_t price = 0;
    bool sold = false;
};

struct PShopBannerView {
    uint32_t seller_id = 0;
    std::string title;
};

struct UnionMemberView {
    uint32_t char_id = 0;
    uint8_t grade = 0;
    uint16_t level = 0;
    bool online = false;
    std::string name;
};

struct LiveSnapshot {
    bool connected = false;
    bool is_dead = false;
    uint64_t death_exp_lost = 0;
    uint32_t self_id = 0;
    std::string self_name;
    uint16_t self_lv = 0;
    uint8_t self_char_no = 0; // 0=Male, 1=Female (from 0x0C32 +0x0F)
    uint8_t self_map = 0;
    uint8_t self_dir = 0;
    uint8_t ec_level = 1;
    uint8_t license = 0;
    uint8_t base_skill = 0;
    uint16_t stat_str = 0;
    uint16_t stat_dex = 0;
    uint16_t stat_int = 0;
    uint16_t stat_esp = 0;
    uint16_t stat_spt = 0;
    uint16_t lv_points = 0;
    uint16_t sk_points = 0;
    uint32_t self_hp = 0;
    uint32_t self_max_hp = 0;
    uint16_t self_sp = 0;
    uint16_t self_stm = 0;
    uint64_t self_exp = 0;
    uint32_t self_money = 0;
    uint32_t bank_money = 0;
    std::array<uint8_t, 11> skill_keys{};
    std::array<ItemSlotView, 9> equip{};
    std::array<ItemSlotView, 18> bag{};
    std::array<ItemSlotView, 12> storage{};
    std::vector<BuffView> active_buffs;
    uint32_t party_leader_id = 0;
    uint32_t party_invite_from = 0;
    std::vector<PartyMemberView> party_members;
    uint32_t trade_peer_id = 0;
    bool trade_my_ready = false;
    bool trade_peer_ready = false;
    uint32_t trade_peer_money = 0;
    std::vector<TradeItemView> trade_peer_items;
    bool pshop_self_open = false;
    uint32_t pshop_view_seller = 0;
    std::vector<PShopItemView> pshop_view_items;
    std::vector<PShopBannerView> pshop_banners;
    std::string union_name;
    std::string union_leader;
    std::string union_vice;
    std::vector<UnionMemberView> union_members;
    float self_x = 0.0f;
    float self_z = 0.0f;
    float self_tx = 0.0f;
    float self_tz = 0.0f;
    bool self_moving = false;
    bool self_run_mode = true; // true = Run (1.0x, 0x0BEB), false = Walk (0.5x, 0x0BEA), toggled with R
    uint32_t target_id = 0;
    uint32_t shop_npc_id = 0;
    std::string shop_npc_name;
    std::vector<ShopItemView> shop_items;
    int shop_selected = 0;
    uint32_t station_npc_id = 0;
    std::string station_npc_name;
    std::vector<StationDestView> station_dests;
    int station_selected = 0;
    uint8_t pending_travel_ready_op = 0; // 0=none, 1=portal(0x2828), 2=station(0x2938), 3=revive(0x29C0)
    int bag_selected = 0;
    int storage_selected = 0;
    int skill_selected = 0;
    std::vector<GroundDropView> ground_drops;
    std::vector<FloatingText> floats;
    std::vector<LiveEntity> entities;
    std::vector<std::string> recent_chat;
    std::string last_combat;
    uint32_t walk_sent = 0;
    uint32_t chat_sent = 0;
    uint32_t hit_sent = 0;
    uint32_t hit_events = 0;
    std::string status;
};

// Connects asynchronously to n-age-64bit (login -> agent -> 0x0C32 enter-world) and implements
// PC-client parity across AOI, ground loot, combat, death/revive, portals, stations, skills/buffs,
// party, multi-channel chat, equip/unequip, NPC shop buy/sell, warehouse/bank, and upgrade.
class LiveWorldClient {
public:
    LiveWorldClient() = default;
    ~LiveWorldClient();
    LiveWorldClient(const LiveWorldClient&) = delete;
    LiveWorldClient& operator=(const LiveWorldClient&) = delete;

    bool Start(ConnectConfig cfg, std::string& error);
    void Stop();
    void SendWalk(float tx, float tz);
    void ToggleRunMode();
    void SendStop(uint8_t dir = 0);
    void SendChat(const std::string& text); // Supports /p party, /w name msg whisper, /g union
    void SendAttack(uint32_t target_id, uint16_t act_no = 0);
    void SendAddStat(uint8_t which); // 0=STR, 1=DEX, 2=ESP, 3=SPT
    void SendOpenShop(uint32_t npc_id);
    void SendBuyItem(size_t shop_idx, uint8_t count = 1);
    void SendSellBagSlot(uint8_t bag_slot, uint8_t count = 1);
    void SendUseBagSlot(uint8_t bag_slot);
    void SendEquipBagSlot(uint8_t bag_slot, uint8_t body_slot_1to9);
    void SendUnequipBodySlot(uint8_t body_slot_1to9);
    void SendPickUpNearest();
    void SendRevive();
    void SendUsePortal(uint8_t box_no);
    void SendMapReady(); // Sends 0x2828 / 0x2938 / 0x29C0 after loading new map
    void SendOpenStation(uint32_t npc_id);
    void SendStationTravel(uint8_t row);
    void CloseStation();
    void SendLearnSpecial(uint8_t special_no);
    void SendSetSkillKey(uint8_t special_no, uint8_t key_1to5);
    void SendStopAura();
    void SendPartyInvite(uint32_t target_id);
    void SendPartyAccept();
    void SendPartyReject();
    void SendPartyLeave();
    void SendBankRefresh();
    void SendBankDeposit(uint32_t amount);
    void SendBankWithdraw(uint32_t amount);
    void SendWarehousePut(uint8_t bag_slot, uint8_t storage_slot);
    void SendWarehouseTake(uint8_t storage_slot, uint8_t bag_slot);
    void SendUpgradeItem(uint32_t npc_id, uint8_t target_bag_slot, uint8_t stone_bag_slot);
    void SendTradeStart(uint32_t target_id);
    void SendTradeAddItem(uint8_t bag_slot);
    void SendTradeSetMoney(uint32_t amount);
    void SendTradeReady(bool on);
    void SendTradeCancel();
    void SendPShopOpen(const std::string& title, uint8_t bag_slot, uint32_t price);
    void SendPShopClose();
    void SendPShopInspect(uint32_t seller_id);
    void SendPShopBuy(uint8_t shop_slot);
    void ClosePShopView();
    void SendUnionRefresh();
    void SendUnionCreate(const std::string& name);
    void SendUnionApply(const std::string& name);
    void SendUnionLeave();
    void SendUnionKick(uint32_t target_id);
    void SendUnionNotice(const std::string& msg);
    void SelectShopIndex(int delta, bool absolute = false);
    void SelectStationIndex(int delta, bool absolute = false);
    void SelectBagIndex(int delta, bool absolute = false);
    void SelectStorageIndex(int delta, bool absolute = false);
    void SelectSkillIndex(int delta, bool absolute = false);
    void SendHospitalHeal();
    void CloseShop();
    void SelectTarget(uint32_t target_id);
    void CastSkillSlot(int slot_1to5);
    void TickMovement(float dt_sec);
    [[nodiscard]] LiveSnapshot Snapshot() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace nage64c
