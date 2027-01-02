#pragma once

#include <array>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "nage64/combat_rules.hpp"
#include "nage64/npc_shop.hpp"
#include "nage64/special_rules.hpp"

namespace nage64 {

class MapTable;

// Presence packets, server -> client. Layouts checked against a live Borbon capture
// and the client's 0x0BE5 handler.
inline constexpr uint16_t kOpEntityAppear  = 0x0BE5u; // 135B
inline constexpr uint16_t kOpEntityRemove  = 0x0BE6u; // 6B
inline constexpr uint16_t kOpEntityWalk    = 0x0D7Eu; // 18B
inline constexpr uint16_t kOpEntityStop    = 0x0BF5u; // 11B
inline constexpr uint16_t kOpClientWalk    = 0x28C2u; // client -> server, 14B
inline constexpr uint16_t kOpEntityAnim    = 0x0BF7u; // 13B; client -> server 9B
inline constexpr uint16_t kOpClientHit     = 0x291Bu; // client -> server, 19B
inline constexpr uint16_t kOpHitResult     = 0x291Cu; // 26B, to the attacker
inline constexpr uint16_t kOpMissResult    = 0x291Du; // 11B, to the attacker
inline constexpr uint16_t kOpHitSeen       = 0x291Eu; // 18B, to everyone else
inline constexpr uint16_t kOpClientAreaHit = 0x288Cu; // client -> server, 16B + 4 per target
inline constexpr uint16_t kOpAreaResult    = 0x288Du; // 17B + 12 per target, to the attacker
inline constexpr uint16_t kOpAreaSeen      = 0x288Fu; // 10B + 12 per target, to everyone else
inline constexpr size_t   kMaxAreaTargets  = 30u;
inline constexpr float    kMaxHitRange     = 45.0f;
inline constexpr int64_t  kCorpseMs        = 4000;
inline constexpr int64_t  kRespawnMs       = 10000;
inline constexpr size_t   kEntityAppearSize = 135u;
inline constexpr uint32_t kTownNpcIdBase   = 0x77359401u;
inline constexpr uint32_t kRoamerIdBase    = 0x80000001u;
inline constexpr size_t   kMaxSpawnEntities = 20000u;
inline constexpr size_t   kMaxVisibleEntities = 48u;
inline constexpr float    kViewRange = 60.0f;

// The client preloads models per map (CharacterInfobyMap.tbl). Any other model row is a null
// pointer in the client, so rows outside this list are rejected.
std::span<const uint8_t> AllowedNpcModels(uint8_t map_id) noexcept;

// UTF-8 -> cp874, at most 16 bytes. Characters cp874 cannot hold become '?'.
std::string ToClientName(std::string_view utf8);
std::string ToClientText(std::string_view utf8); // the same, any length

struct SpawnDef {
    bool monster = false;
    uint8_t map_id = 1;
    uint8_t model = 0;
    std::string name; // UTF-8
    uint32_t hp = 100;
    float x = 0.0f;
    float z = 0.0f;
    uint8_t direction = 0;  // 0..31 (0 = +z, 8 = +x)
    uint8_t count = 1;
    float radius = 0.0f;    // 0 = stands still
    float speed = 2.0f;     // units per second
};

// Tab separated UTF-8 with a header line:
// kind map model name hp x z dir count radius speed
// All or nothing: one bad line leaves `out` untouched and explains itself in `error`.
bool ParseSpawnTable(std::string_view text, std::vector<SpawnDef>& out, std::string& error);

struct WorldEntity {
    uint32_t id = 0;
    bool player = false;
    uint8_t map_id = 1;
    uint16_t type = 0;      // 0x1Fxx NPC, 0x12xx monster, 0 player; low byte = model row
    uint8_t role = 0;
    std::string shop;       // npc name in the shop table, empty = no shop
    std::array<uint8_t, 4> appearance{}; // players only
    uint16_t weapon = 0;                 // item id, players only
    uint8_t body = 0;                    // players only
    std::string client_name; // cp874
    uint32_t hp = 1, max_hp = 1;
    float x = 0.0f, z = 0.0f;
    float tx = 0.0f, tz = 0.0f;
    float speed = 0.0f;
    uint8_t direction = 0;
    bool moving = false;
    // roaming
    float home_x = 0.0f, home_z = 0.0f, radius = 0.0f;
    int64_t next_move_ms = 0;
    // combat
    bool monster = false;
    bool gone = false; // dead and already taken off the screen
    bool scheduled = false; // comes back only when called
    int64_t died_ms = 0;
    MonsterStats stats{};
    uint32_t target = 0; // player it is after
    bool returning = false;
    int64_t next_attack_ms = 0, next_think_ms = 0, chase_since_ms = 0;
    std::vector<int64_t> skill_ready_ms; // one for each of stats.skills
    bool casting = false;                // stands still until its next attack
    std::vector<Buff> buffs;
    std::vector<std::pair<uint32_t, uint32_t>> dealt; // player id, damage since it appeared
};

uint8_t DirectionTo(float dx, float dz) noexcept;
std::vector<uint8_t> EncodeEntityAppear(const WorldEntity& e);
std::vector<uint8_t> EncodeEntityRemove(uint32_t id);
std::vector<uint8_t> EncodeEntityWalk(const WorldEntity& e);
std::vector<uint8_t> EncodeEntityStop(const WorldEntity& e);

// Moves e toward its target. Returns true when it arrives.
bool AdvanceEntity(WorldEntity& e, float dt_sec) noexcept;

// Entities one client currently has on screen.
struct EntityView {
    std::unordered_set<uint32_t> known;
};

struct HitTarget {
    uint32_t id = 0;
    uint32_t hp = 0; // left after the hit
    bool critical = false;
};

std::vector<uint8_t> EncodeEntityAnim(uint32_t id, uint16_t anim, uint8_t direction);
std::vector<uint8_t> EncodeHitResult(const HitTarget& t, uint16_t skill, uint16_t sp, uint16_t durability);
std::vector<uint8_t> EncodeMissResult(uint32_t target, uint16_t skill, uint16_t sp);
std::vector<uint8_t> EncodeHitSeen(uint32_t attacker, const HitTarget& t, uint16_t skill);
std::vector<uint8_t> EncodeAreaResult(std::span<const HitTarget> targets, uint16_t skill, uint16_t sp,
                                      uint16_t durability);
std::vector<uint8_t> EncodeAreaSeen(uint32_t attacker, std::span<const HitTarget> targets, uint16_t skill);

// A living player, as monsters see it.
struct PlayerPos {
    uint32_t id = 0;
    uint8_t map_id = 1;
    uint16_t level = 1;
    float x = 0.0f, z = 0.0f;
};

inline constexpr float   kMonsterReach   = 1.5f;     // along each axis
inline constexpr int64_t kChaseLimitMs   = 300'000;  // then it goes home
inline constexpr float   kDefaultLeash   = 20.0f;

// Not thread safe; the owner holds a lock.
class SpawnWorld {
public:
    explicit SpawnWorld(uint32_t seed = 1) : rng_(seed) {}
    void Reset(const std::vector<SpawnDef>& defs, int64_t now_ms, const ShopTable* shops = nullptr,
               const CombatTables* tables = nullptr, const MapTable* maps = nullptr);
    // Appends the walk/stop packets caused by this step.
    struct Update { uint32_t id; std::vector<uint8_t> packet; };
    // A monster attacks; the caller rolls for it. skill: one of monster->stats.skills, nullptr = a plain blow.
    struct Swing { uint32_t monster; uint32_t player; const MonsterSkill* skill; };
    struct Faded { uint32_t id; Buff buff; }; // a buff on a monster ran out
    std::vector<Faded> TickBuffs(int64_t passed_ms);
    std::vector<Update> Tick(int64_t now_ms, std::span<const PlayerPos> players = {}, std::vector<Swing>* swings = nullptr);
    // The monster a player at (x, z) may hit. Ignored: NPCs, unknown ids and the dead.
    enum class HitOutcome { Ignored, OutOfRange, Hit };
    HitOutcome Aim(uint32_t target, uint8_t map_id, float x, float z, WorldEntity*& monster, float reach = kMaxHitRange);
    // Takes HP and makes the monster go after its attacker, also when it was missed (damage 0).
    void Damage(WorldEntity& monster, uint32_t player, uint32_t damage, int64_t now_ms);
    WorldEntity* Find(uint32_t id) noexcept;
    // Takes a monster out of the normal coming back. Unless `here`, it is away until Call.
    void Schedule(std::string_view name, uint8_t model, uint32_t hp, uint8_t map_id, bool here);
    void Call(std::string_view name, uint8_t model, uint32_t hp, uint8_t map_id, int64_t now_ms);
    const std::vector<WorldEntity>& entities() const noexcept { return entities_; }

private:
    bool Fight(WorldEntity& e, int64_t now_ms, std::span<const PlayerPos> players, std::vector<Update>& out,
               std::vector<Swing>* swings);
    void Revive(WorldEntity& e, int64_t now_ms);
    const MonsterSkill* PickSkill(WorldEntity& e, float dx, float dz, int64_t now_ms);
    std::vector<WorldEntity> entities_;
    std::mt19937 rng_;
    int64_t last_ms_ = 0;
};

// Appear/remove packets that bring `view` up to date for a viewer standing at (x, z).
std::vector<std::vector<uint8_t>> RefreshView(EntityView& view, uint32_t self_id, uint8_t map_id, float x, float z,
                                              std::span<const WorldEntity* const> all);

} // namespace nage64
