#pragma once
#include "game_api.h"
#include "bot_config.h"
#include <unordered_map>
#include <string>

namespace nage {

struct BotTelemetry {
    bool running = false;
    bool paused = false;
    bool resting = false;
    bool bagFull = false;
    bool warMapLocked = false;
    bool pvpAlertActive = false;

    std::wstring statusText = L"พร้อมทำงาน";
    std::wstring targetText = L"-";

    int kills = 0;
    int lootCount = 0;
    int potCount = 0;
    int buffCount = 0;
    int partyAssistCount = 0;
    int nearbyMonsters = 0;
    int nearbyDrops = 0;
    int nearbyPlayers = 0;
    int partyCount = 0;

    DWORD startTick = 0;
    DWORD sessionElapsedSec = 0;
    uint64_t expGained = 0;
    int64_t moneyGained = 0;
    double killsPerHr = 0.0;
    double expPerHr = 0.0;
    double moneyPerHr = 0.0;

    DurabilityInfo durability;
    PlayerState lastPlayer;
};

// Names typed or picked in a filter box; "," ";" "|" and line breaks separate them.
std::vector<std::string> SplitNameList(const std::string& list);
// Adds the name to the list, or removes it if it is already there (case-insensitive).
std::string ToggleNameInList(const std::string& list, const std::string& name);
bool IsNameInList(const std::string& list, const std::string& name);

class BotEngine {
public:
    BotConfig config;
    BotTelemetry stats;

    void Start();
    void Stop(const std::wstring& reason = L"หยุดทำงาน");
    void Toggle();
    void SetAnchorHere();
    void ForceCastBuffsNow();
    void ResetSessionStats();
    void ApplyPresetFullFarm();
    void ApplyPresetManualAssist();
    std::string CaptureNearbyMonsterNames();
    void SaveConfig();
    void TickOnMainThread();

    bool IsRunning() const { return stats.running; }
    const std::string& LoadedCharName() const { return loadedCharName_; }

private:
    bool TryAutoPotion(const PlayerState& ps, DWORD now);
    bool TryAutoBuff(const PlayerState& ps, DWORD now);
    bool HoldSupportCast(const PlayerState& ps, DWORD now);
    int PickSupportTarget(const PlayerState& ps, int skillId) const;
    bool TryPartyAssist(const PlayerState& ps, DWORD now);
    bool TryAutoRest(const PlayerState& ps, DWORD now);
    bool TryAutoLoot(const PlayerState& ps, DWORD now);
    bool TryReturnToAnchor(const PlayerState& ps, DWORD now);
    bool TryWandSkill(const PlayerState& ps, const MonsterInfo& target, DWORD now);
    bool HasUsableAttackSkill(const PlayerState& ps) const;
    bool TrySkillOnlyAttack(const PlayerState& ps, const MonsterInfo& target, DWORD now);
    void TickAutoHunt(const PlayerState& ps, const std::vector<OtherPlayerInfo>& players, DWORD now);
    void UpdateSessionTracker(const PlayerState& ps, DWORD now);

    bool PassesMonsterFilter(const std::string& name) const;
    bool PassesLootFilter(const GroundDropInfo& drop) const;
    bool IsMonsterBlacklisted(int entityId, DWORD now) const;
    bool IsDropBlacklisted(uint32_t serial, DWORD now) const;
    void PruneBlacklists(DWORD now);

    std::string loadedCharName_;
    int startMapId_ = -1;
    int currentTargetId_ = 0;
    bool targetEngaged_ = false;
    DWORD targetAcquiredTick_ = 0;
    float targetAcquirePlayerX_ = 0.0f;
    float targetAcquirePlayerZ_ = 0.0f;
    DWORD lastHpPotTick_ = 0;
    DWORD lastSpPotTick_ = 0;
    DWORD lastStmPotTick_ = 0;
    DWORD lastSkillTick_ = 0;
    DWORD lastLootTick_ = 0;
    DWORD lastWalkTick_ = 0;
    DWORD idleSinceTick_ = 0;          // last time the character moved or was attacking
    float idleX_ = 0.0f;
    float idleZ_ = 0.0f;
    DWORD lastPartyAssistTick_ = 0;
    DWORD bagFullUntilTick_ = 0;
    DWORD lastPvpAlertTick_ = 0;
    DWORD lastBuffTick_[3] = { 0, 0, 0 };
    DWORD buffWaitStartTick_ = 0;
    DWORD buffCastHoldUntil_ = 0;
    int supportCastTargetId_ = 0;      // non-zero while a support skill is being cast on a player
    DWORD supportCastStartTick_ = 0;
    DWORD wandWaitStart_ = 0;          // waiting for the current shot to end before a wand skill
    DWORD wandApproachStart_ = 0;      // walking up to the target for a skill that hits around the caster
    DWORD wandSkipUntil_[5] = { 0, 0, 0, 0, 0 };
    int savedSkillPageAfterBuff_ = -1;
    int nextSkillCursor_ = 0;

    // Session tracker baselines
    bool trackerInit_ = false;
    uint64_t prevRemExp_ = 0;
    int prevLevel_ = 0;
    uint32_t sessionStartMoney_ = 0;
    int prevHp_ = 0;

    std::unordered_map<int, DWORD> monsterBlacklist_;
    std::unordered_map<uint32_t, DWORD> dropBlacklist_;
    std::unordered_map<uint32_t, int> dropAttempts_;
    uint32_t lastLootSerial_ = 0;
    int lastLootBagTotal_ = -1;
};

BotEngine& GetBotEngine();

} // namespace nage
