#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "nage64/combat_rules.hpp"
#include "nage64/spawn_world.hpp"

// Bosses that come on a schedule, are announced, and drop from their own table (BossQuest, BossDrop).
namespace nage64 {

inline constexpr uint16_t kOpAnnounce    = 0x2A05u; // u8 kind, u16 length, text
inline constexpr size_t   kMaxAnnounce   = 600u;

// The five texts of a boss, in the order of the table.
enum BossText : uint8_t { kBossNear = 0, kBossSoon, kBossLastCall, kBossHere, kBossFallen };

struct BossNotice {
    bool all_maps = false;
    uint16_t repeat_s = 0;
    std::string text; // UTF-8; <T> = minutes left, <UN> = who killed it
};

struct BossQuest {
    std::string name; // these three find the monster
    uint8_t model = 0;
    uint32_t hp = 1;
    uint8_t map_id = 1;
    uint32_t restart_s = 3600; // from its death, or the start of the server, to the first announcement
    uint32_t soon_s = 1500, last_call_s = 300;
    std::array<BossNotice, 5> notices{};
};

bool ParseBossQuests(std::string_view text, std::vector<BossQuest>& out, std::string& error);

struct BossDropRow { uint16_t item = 0; uint8_t term = 1; uint32_t min_money = 0, max_money = 0; }; // falls once in `term` kills

class BossDrops {
public:
    bool Parse(std::string_view text, std::string& error);
    // Everything one kill leaves behind. Each row counts the kills of its group.
    std::vector<Drop> Roll(uint8_t group, Rng& rng);
    size_t group_count() const noexcept { return groups_.size(); }

private:
    struct Row { BossDropRow rule; uint32_t kills = 0, falls_at = 0; };
    std::unordered_map<uint8_t, std::vector<Row>> groups_;
};

struct Announcement {
    bool all_maps = false;
    uint8_t map_id = 0;
    std::vector<uint8_t> packet;
};
std::vector<uint8_t> EncodeAnnounce(uint8_t kind, std::string_view text); // cp874

// Not thread safe; the owner holds a lock.
class BossSchedule {
public:
    void Reset(std::vector<BossQuest> quests, int64_t now_ms);
    // Hands the bosses of a freshly loaded world over to the schedule. The ones that are due stay alive.
    void Attach(SpawnWorld& world) const;
    void Tick(SpawnWorld& world, int64_t now_ms, std::vector<Announcement>& out);
    // True when this was a boss of the schedule.
    bool Killed(const WorldEntity& e, std::string_view killer, // cp874
                int64_t now_ms, std::vector<Announcement>& out);
    size_t size() const noexcept { return bosses_.size(); }

private:
    enum class Phase : uint8_t { Waiting, Soon, LastCall, Here };
    struct Boss {
        BossQuest quest;
        Phase phase = Phase::Waiting;
        int64_t until_ms = 0; // end of the phase
        int64_t near_ms = 0, notice_ms = 0; // next repeat
    };
    std::vector<Boss> bosses_;
};

} // namespace nage64
