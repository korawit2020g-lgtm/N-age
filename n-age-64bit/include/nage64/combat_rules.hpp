#pragma once

#include <array>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "nage64/npc_shop.hpp"

// The original server's combat numbers, recovered from map_server.exe and npc_server.exe.
// Nothing here knows about sockets or the world; peer_hub and SpawnWorld call it.
namespace nage64 {

// Index into CharInfo.cskill. One level is 1,000,000 points, 100 levels at most.
enum Skill : uint8_t {
    kSkillMartial = 0, kSkillDodge = 1, kSkillBrandish = 2, kSkillTactic = 3,
    kSkillLuck = 5, kSkillChakra = 6, kSkillPrana = 7,
};
inline constexpr int32_t  kSkillLevelExp = 1'000'000;
inline constexpr int32_t  kSkillExpCap   = 100'000'000;
inline constexpr uint16_t kMaxLevel      = 300;
inline constexpr int32_t  kMaxStat       = 2000;

struct MonsterStats {
    std::string name; // UTF-8, as in world_spawns.tsv
    uint8_t model = 0;
    uint32_t hp = 1;  // tells monsters of one name apart
    uint16_t level = 1;
    uint64_t exp = 0;
    int32_t ap = 1, max_addap = 0, dp = 0;
    uint8_t dodge = 0, martial = 0;
    uint8_t find = 0; // attacks players this close by itself, 0 = never
    uint8_t run = 0;  // gives up at twice this distance
    uint32_t attack_ms = 2000, respawn_ms = 10000;
    uint8_t flee = 0; // runs away below this percentage of its HP
    uint16_t drops = 0;
};

struct ActRule { // one attack motion
    uint8_t special = 0, skill = 0, need_level = 0;
    int32_t add_ap = 0;
    uint8_t min_ap = 100, crit_bonus = 0, crit_chance = 0;
};

struct GearStats { // of one item, or the sum of everything worn
    int32_t attack = 0, defence = 0, str = 0, dex = 0, intel = 0, esp = 0, spt = 0, hp = 0, sp = 0, stm = 0, ap = 0, dp = 0;
    std::array<int32_t, 8> skill{};
    int32_t hit_pct = 0, def_pct = 0, ap_pct = 0;
    int32_t weapon_ratio = 0; // a weapon that multiplies AP, in tenths
    int32_t use_hp = 0, use_sp = 0, use_stm = 0;
};

struct DropRow { uint16_t item = 0; uint32_t prob = 0, min_money = 0, max_money = 0; };
struct Drop { uint16_t item = 0; uint32_t money = 0; };
inline constexpr uint16_t kMoneyItem = 45001;

// Everything a fight changes about a character. CharInfo columns of the same meaning.
struct Progress {
    uint16_t level = 1;
    uint64_t exp = 0; // still missing for the next level; counts down
    int32_t hp = 1, sp = 0, stm = 0;
    int32_t str = 0, dex = 0, esp = 0, spt = 0, intel = 0;
    uint16_t lv_points = 0, sk_points = 0;
    uint8_t job = 0;  // baseskill: 0 martial, 2 weapon, 6 chakra, 7 prana
    bool hero = false;
    std::array<int32_t, 13> skill_exp{};
    bool operator==(const Progress&) const = default;

    static Progress From(const EnterWorldSnapshot& s);
    void ApplyTo(EnterWorldSnapshot& s) const;
};

using Rng = std::mt19937;

class CombatTables {
public:
    // Each replaces its table, or leaves it alone and explains itself in `error`.
    bool ParseMonsters(std::string_view text, std::string& error);
    bool ParseLevels(std::string_view text, std::string& error);
    bool ParseSkills(std::string_view text, std::string& error);
    bool ParseActs(std::string_view text, std::string& error);
    bool ParseItemStats(std::string_view text, std::string& error);
    bool ParseDrops(std::string_view text, std::string& error);

    const MonsterStats* FindMonster(std::string_view name, uint8_t model, uint32_t hp) const noexcept;
    const ActRule* FindAct(uint16_t act) const noexcept;
    const GearStats* FindItem(uint16_t item) const noexcept;
    uint64_t NextExp(uint16_t level) const noexcept; // 0 = unknown
    int32_t SkillGain(uint8_t skill, int level) const noexcept;
    int32_t SkillProb(uint8_t skill, int level) const noexcept;
    bool RollDrop(uint16_t group, Rng& rng, Drop& out) const;
    size_t monster_count() const noexcept { return monsters_.size(); }

private:
    struct SkillRow { std::array<int32_t, 8> gain{}, prob{}; };
    std::vector<MonsterStats> monsters_;
    std::vector<uint64_t> levels_;    // [level]
    std::vector<SkillRow> skills_;    // [level]
    std::unordered_map<uint16_t, ActRule> acts_;
    std::unordered_map<uint16_t, GearStats> items_;
    std::unordered_map<uint16_t, std::vector<DropRow>> drops_;
};

GearStats SumGear(const PlayerInventory& inv, const CombatTables& t, uint8_t job);

// A character as it fights right now.
struct Fighter {
    const Progress& p;
    GearStats gear;

    int SkillLevel(uint8_t skill) const noexcept;
    int Str() const noexcept { return p.str + gear.str; }
    int Dex() const noexcept { return p.dex + gear.dex; }
    int Int() const noexcept { return p.intel + gear.intel; }
    int Esp() const noexcept { return p.esp + gear.esp; }
    int Spt() const noexcept { return p.spt + gear.spt; }
    bool Mind() const noexcept { return p.job == kSkillChakra || p.job == kSkillPrana; }
    int MaxHp() const noexcept;
    int MaxSp() const noexcept;
    int MaxStm() const noexcept;
    int BaseAp() const noexcept;
    int Defence() const noexcept;
    // Lowest (after min_ap) and highest damage before the target's defence and before a critical.
    std::pair<int, int> ApRange(const ActRule& act) const noexcept;
};

int HitChance(const Fighter& f, const ActRule& act, const MonsterStats& m) noexcept;
int MonsterHitChance(const MonsterStats& m, const Fighter& f) noexcept;
struct Damage { uint32_t amount = 0; bool critical = false; };
Damage RollDamage(const Fighter& f, const ActRule& act, const MonsterStats& m, Rng& rng);
uint32_t RollMonsterDamage(const MonsterStats& m, const Fighter& f, Rng& rng);

// What one player gets for a kill after dealing `dealt` of the monster's HP.
uint64_t KillExp(const MonsterStats& m, uint32_t max_hp, uint32_t dealt, uint16_t level) noexcept;
uint64_t LastHitBonus(const MonsterStats& m, uint16_t level) noexcept;

// Each returns the skill levels that changed.
using SkillChanges = std::vector<std::pair<uint8_t, uint8_t>>;
SkillChanges GainOnHit(Progress& p, const Fighter& f, const CombatTables& t, uint8_t skill, int target_dodge, Rng& rng);
SkillChanges GainOnDodge(Progress& p, const Fighter& f, const CombatTables& t, const MonsterStats& m, Rng& rng);
SkillChanges GainOnKill(Progress& p, const CombatTables& t);
SkillChanges LoseOnDeath(Progress& p, const CombatTables& t, Rng& rng); // also takes experience

// True when that made a new level. The caller then refills the gauges.
bool GainExp(Progress& p, const CombatTables& t, uint64_t gain);

} // namespace nage64
