#pragma once
#include "game_api.h"
#include "bot_config.h"
#include <unordered_map>
#include <string>

namespace nage {

struct BotTelemetry {
    bool running = false;
    bool paused = false;
    std::wstring statusText = L"พร้อมทำงาน";
    std::wstring targetText = L"-";
    int kills = 0;
    int lootCount = 0;
    int potCount = 0;
    int buffCount = 0;
    int nearbyMonsters = 0;
    int nearbyDrops = 0;
    DWORD startTick = 0;
    PlayerState lastPlayer;
};

class BotEngine {
public:
    BotConfig config;
    BotTelemetry stats;

    void Start();
    void Stop(const std::wstring& reason = L"หยุดทำงาน");
    void Toggle();
    void SetAnchorHere();
    void ForceCastBuffsNow();
    void SaveConfig();
    void TickOnMainThread();

    bool IsRunning() const { return stats.running; }
    const std::string& LoadedCharName() const { return loadedCharName_; }

private:
    bool TryAutoPotion(const PlayerState& ps, DWORD now);
    bool TryAutoBuff(const PlayerState& ps, DWORD now);
    bool TryAutoLoot(const PlayerState& ps, DWORD now);
    bool TryReturnToAnchor(const PlayerState& ps, DWORD now);
    void TickAutoHunt(const PlayerState& ps, DWORD now);

    bool IsMonsterBlacklisted(int entityId, DWORD now) const;
    bool IsDropBlacklisted(uint32_t serial, DWORD now) const;
    void PruneBlacklists(DWORD now);

    std::string loadedCharName_;
    int startMapId_ = -1;
    int currentTargetId_ = 0;
    DWORD targetAcquiredTick_ = 0;
    float targetAcquirePlayerX_ = 0.0f;
    float targetAcquirePlayerZ_ = 0.0f;
    DWORD lastPotTick_ = 0;
    DWORD lastSkillTick_ = 0;
    DWORD lastLootTick_ = 0;
    DWORD lastWalkTick_ = 0;
    DWORD lastBuffTick_[3] = { 0, 0, 0 };
    int nextSkillCursor_ = 0;

    std::unordered_map<int, DWORD> monsterBlacklist_;
    std::unordered_map<uint32_t, DWORD> dropBlacklist_;
    std::unordered_map<uint32_t, int> dropAttempts_;
};

BotEngine& GetBotEngine();

} // namespace nage
