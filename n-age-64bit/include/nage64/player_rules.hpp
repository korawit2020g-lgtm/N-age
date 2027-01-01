#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "nage64/combat_rules.hpp"

namespace nage64 {

// Packets about one character's fate. Layouts come from map_server.exe's builders and the client's handlers.
inline constexpr uint16_t kOpPlayerHit      = 0x291Fu; // 17B, to the player a monster hit
inline constexpr uint16_t kOpWornBroken     = 0x2920u; // 7B
inline constexpr uint16_t kOpPlayerDied     = 0x0C04u; // 14B, to the one who died
inline constexpr uint16_t kOpSomeoneDied    = 0x0C03u; // 10B, to everyone else
inline constexpr uint16_t kOpReviveInTown   = 0x2740u; // client -> server, 2B
inline constexpr uint16_t kOpRevived        = 0x0BE1u; // 14B
inline constexpr uint16_t kOpMoveTo         = 0x0003u; // 7B
inline constexpr uint16_t kOpSomeoneRevived = 0x0BE3u; // 6B
inline constexpr uint16_t kOpExpGained      = 0x28A3u; // 10B
inline constexpr uint16_t kOpExpBonus       = 0x2A09u; // 10B, for the last hit on a stronger monster
inline constexpr uint16_t kOpLevelUp        = 0x0BFDu; // 10B, experience for the next level
inline constexpr uint16_t kOpSomeoneLevelUp = 0x0BFEu; // 6B
inline constexpr uint16_t kOpSkillLevel     = 0x28EAu; // 4B
inline constexpr uint16_t kOpAddStr         = 0x2790u; // client -> server, 2B each
inline constexpr uint16_t kOpAddDex         = 0x2793u;
inline constexpr uint16_t kOpAddEsp         = 0x2A24u;
inline constexpr uint16_t kOpAddSpt         = 0x2A2Au;
inline constexpr uint16_t kNoStatPoints     = 0x17A4u;
inline constexpr uint16_t kOpHospitalHeal   = 0x292Cu; // client -> server, 2B; answers 0x292D or 0x292E + reason
inline constexpr uint16_t kOpPickUp         = 0x2724u; // client -> server, 12B: item, serial, handle; to the cursor
inline constexpr uint16_t kOpPickUpToBag    = 0x2753u; // 13B: item, serial, bag slot, handle; slot must be empty
inline constexpr uint16_t kOpPickUpToStack  = 0x2756u; // same, slot holds the same item
inline constexpr uint16_t kOpPickUpMoney    = 0x2747u; // 10B: handle, amount
inline constexpr uint16_t kOpMoneyTaken     = 0x0C38u; // 10B
inline constexpr uint16_t kOpItemAppear     = 0x0C05u; // 17B
inline constexpr uint16_t kOpItemTaken      = 0x0C07u; // 12B
inline constexpr uint16_t kOpMoneyAppear    = 0x0C37u; // 14B
inline constexpr uint16_t kPickUpFailed     = 4001u;
inline constexpr uint16_t kPickUpNotYours   = 4009u;
inline constexpr int64_t  kDropOwnedMs      = 5'000;
inline constexpr int64_t  kDropLastsMs      = 600'000;
inline constexpr int64_t  kFoodLastsMs      = 300'000;
inline constexpr size_t   kMaxGroundItems   = 5'000;

using Packet = std::vector<uint8_t>;

Packet EncodePlayerHit(uint32_t attacker, uint16_t act, int32_t hp_left, uint8_t part, uint16_t durability);
Packet EncodeWornBroken(uint32_t player, uint8_t slot);
Packet EncodePlayerDied(uint32_t killer, uint64_t exp_missing);
Packet EncodeSomeoneDied(uint32_t who, uint32_t killer);
Packet EncodeRevived(float x, float z, int32_t hp, uint32_t money_lost);
Packet EncodeMoveTo(uint8_t direction, float x, float z);
Packet EncodeId(uint16_t op, uint32_t id);       // 6B
Packet EncodeAmount(uint16_t op, uint64_t amount); // 10B
Packet EncodeSkillLevel(uint8_t skill, uint8_t level);

// The dead come back in town with a tenth of their HP and lose 5% of their money. Returns the loss.
uint32_t Revive(Progress& p, int max_hp, uint32_t& money);
// nullopt = no heal request.
std::optional<Packet> HandleHospitalHeal(Progress& p, int max_hp, uint32_t& money, std::span<const uint8_t> packet);
// Food and medicine. The client adds the same amounts by itself.
void Consume(Progress& p, const Fighter& f, const GearStats& item);

// nullopt = not a stat request. Changes `p` when the answer accepts it.
std::optional<Packet> HandleAddStat(Progress& p, std::span<const uint8_t> packet);

// Wear of one worn item (slot 1..9). Returns what is left; an item at 0 is gone. 0 when nothing wears there.
struct Wear { uint16_t left = 0; bool broken = false; };
Wear WearItem(PlayerInventory& inv, uint8_t slot, int amount);
int WeaponWear(const ActRule& act, Rng& rng);
uint8_t StruckPart(Rng& rng); // 1, 2, 4, 5, 8 or 9

struct GroundItem {
    PlayerInventory::Slot slot{}; // empty for money
    uint16_t item = 0;
    uint32_t money = 0;
    uint32_t serial = 0; // of the item, 0 for money
    uint32_t handle = 0; // unique on the ground
    uint8_t map_id = 1;
    float x = 0.0f, z = 0.0f;
    std::vector<uint32_t> owners;
    int64_t dropped_ms = 0;
};
Packet EncodeItemAppear(const GroundItem& g);
Packet EncodeItemTaken(const GroundItem& g);

// Items lying around. Not thread safe; the owner holds a lock.
class GroundItems {
public:
    void DropFrom(const Drop& drop, uint16_t durability, uint32_t serial, uint8_t map_id, float x, float z,
                  std::vector<uint32_t> owners, int64_t now_ms, Rng& rng);
    void Tick(int64_t now_ms);
    // Answers the four pick up requests; nullopt = some other packet.
    std::optional<Packet> PickUp(PlayerInventory& inv, const ShopTable& items, uint32_t player, uint8_t map_id,
                                 float x, float z, int64_t now_ms, std::span<const uint8_t> packet);
    // Packets that bring the handles one client knows up to date.
    std::vector<Packet> Refresh(std::unordered_map<uint32_t, Packet>& known, uint8_t map_id, float x, float z) const;
    const std::vector<GroundItem>& items() const noexcept { return items_; }

private:
    std::vector<GroundItem> items_;
    uint32_t next_handle_ = 1;
};

} // namespace nage64
