#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nage64/combat_rules.hpp"

// The special acts of the four classes and the buffs they leave behind, as map_server.exe computes them.
namespace nage64 {

inline constexpr uint16_t kOpLearnSpecial     = 0x295Eu; // client -> server, 3B: number
inline constexpr uint16_t kOpSpecialLearned   = 0x295Fu; // 4B: number, level; the client takes the point away itself
inline constexpr uint16_t kOpLearnReject      = 0x2960u; // 4B: reason
inline constexpr uint16_t kOpSpecialPoints    = 0x295Du; // 4B
inline constexpr uint16_t kOpSetKey           = 0x2976u; // client -> server, 4B: special (0 = empty), key 1..10
inline constexpr uint16_t kOpKeySet           = 0x2977u; // 2B
inline constexpr uint16_t kOpSetKeyReject     = 0x2978u; // 4B: reason
inline constexpr uint16_t kOpMoveKey          = 0x2979u; // client -> server, 5B: special, old key, new key
inline constexpr uint16_t kOpKeyMoved         = 0x297Au; // 2B
inline constexpr uint16_t kOpMoveKeyReject    = 0x297Bu; // 4B: reason
inline constexpr uint16_t kOpBuffOn           = 0x2898u; // 26B
inline constexpr uint16_t kOpBuffOff          = 0x2888u; // 13B
inline constexpr uint16_t kOpAreaReject       = 0x288Eu; // 4B
inline constexpr uint16_t kOpGauges           = 0x2985u; // 8B: HP, SP
inline constexpr uint16_t kOpStopAura         = 0x2A1Eu; // client -> server, 2B
inline constexpr uint16_t kOpAuraStopped      = 0x2A1Fu; // 2B
inline constexpr uint16_t kOpAuraEnded        = 0x2A30u; // 6B, to everyone
inline constexpr int64_t  kAuraPayMs          = 5'000;
inline constexpr int      kMaxSpecialPoints   = 232;
inline constexpr size_t   kMaxBuffs           = 10;
inline constexpr size_t   kMaxTimedBuffs      = 5; // of a martial or weapon fighter

// What a special is for (EspCesAct.Attribute).
enum SpecialKind : uint8_t { kSpecialAttack = 0, kSpecialAura = 4 }; // 1..3 help or hinder without damage

enum BuffKind : uint8_t {
    kBuffApUp = 1, kBuffApDown, kBuffDpUp, kBuffDpDown, kBuffSpeedUp, kBuffSpeedDown, kBuffFaster, kBuffSlower,
    kBuffResistUp, kBuffResistDown, kBuffEvadeUp, kBuffEvadeDown, kBuffStmUp = 17, kBuffStmDown, kBuffSpUp, kBuffSpDown,
    kBuffRevive = 21, kBuffHitUp = 23, kBuffHitDown, kBuffSpecialHitUp, kBuffSpecialHitDown, kBuffSpecialUp, kBuffSpecialDown,
    kBuffTeleport = 32, kBuffDrainSp = 34, kBuffDrainHp = 35, kBuffStrUp = 36, kBuffStrDown, kBuffDexUp, kBuffDexDown,
    kBuffEspUp, kBuffEspDown, kBuffSptUp, kBuffSptDown, kBuffHeld = 44, kBuffPushed = 45, kBuffCleared = 46,
};
// The martial and weapon specials number their effects differently.
enum TimedEffect : uint8_t { kTimedCritical = 1, kTimedHeld = 7, kTimedDp = 10, kTimedAp = 11, kTimedSpeed = 14, kTimedCounter = 15, kTimedStunned = 16 };

struct Buff {
    uint32_t caster = 0;
    uint8_t skill = 0, no = 0, kind = 0, level = 0;
    float value = 0.0f;
    int64_t left_ms = 0;
    bool aura = false; // lasts until its caster stops paying for it
    bool Timed() const noexcept { return skill == kSkillMartial || skill == kSkillBrandish; }
    bool operator==(const Buff&) const = default;
};

std::vector<uint8_t> EncodeBuffOn(uint32_t target, const Buff& b, float x, float z);
std::vector<uint8_t> EncodeBuffOff(uint32_t target, const Buff& b);
std::vector<uint8_t> EncodeWord(uint16_t op, uint16_t value); // 4B
std::vector<uint8_t> EncodeGauges(int32_t hp, int32_t sp);

BuffSums SumBuffs(std::span<const Buff> buffs) noexcept;
bool IsHeld(std::span<const Buff> buffs) noexcept; // can neither walk nor act
// Takes time off and returns the buffs that ran out.
std::vector<Buff> TickBuffs(std::vector<Buff>& buffs, int64_t passed_ms);
// Removes the buffs `match` picks and returns them.
template <class Match>
std::vector<Buff> TakeBuffs(std::vector<Buff>& buffs, Match match) {
    std::vector<Buff> out;
    for (size_t i = 0; i < buffs.size();) {
        if (!match(buffs[i])) {
            ++i;
            continue;
        }
        out.push_back(buffs[i]);
        buffs.erase(buffs.begin() + static_cast<std::ptrdiff_t>(i));
    }
    return out;
}

// Points a character of this level should have, spent or not.
int SpecialPointTotal(const Progress& p) noexcept;
// Hands out points a new level brought. True when there are new ones.
bool GrantSpecialPoints(Progress& p) noexcept;
// Points that do not add up are all given back, as the original does when a character enters.
void CheckSpecialPoints(Progress& p) noexcept;
// nullopt = some other packet.
std::optional<std::vector<uint8_t>> HandleLearnSpecial(Progress& p, const CombatTables& t, std::span<const uint8_t> packet);
// Puts a special on a function key, moves it to another or empties the key.
std::optional<std::vector<uint8_t>> HandleSpecialKey(Progress& p, std::span<const uint8_t> packet);

int SpecialLevel(const Fighter& f, uint8_t no) noexcept; // 0 = not learned
int SpecialCost(const Special& s, int level) noexcept;
int64_t SpecialCooldown(const Special& s, int level, const BuffSums& own) noexcept;
float SpecialReach(const Special& s, int level) noexcept;
int SpecialHitChance(const Fighter& f, const Special& s, int level, const BuffSums& target, int target_level) noexcept;
// Before the target's defence, highest value. `target_bulk` is its HP plus defence.
int SpecialAp(const Fighter& f, const CombatTables& t, const Special& s, int level, const ActRule& act, int target_bulk) noexcept;

// A normal hit, before the target's defence: what the act and the passives of prana allow at most.
int NormalAp(const Fighter& f, const CombatTables& t, const ActRule& act) noexcept;

// What a hit with a martial or weapon special leaves on its target. Kind 0 = nothing.
Buff TimedBuff(const Special& s, int level, uint32_t caster, uint16_t caster_level) noexcept;
// Adds it or makes a running one longer. False when it does not take.
bool AddTimedBuff(std::vector<Buff>& buffs, Buff& b, const Special& s);

// One effect of a mind special with its numbers worked out.
Buff EffectBuff(const Special& s, const SpecialEffect& e, int level, uint32_t caster) noexcept;
bool EffectTakes(const SpecialEffect& e, int level, const BuffSums& target, Rng& rng);

} // namespace nage64
