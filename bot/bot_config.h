#pragma once
#include <string>

namespace nage {

struct BuffSlotConfig {
    bool enabled = false;
    int slot = 0;          // 0..9 (0..4 = Page1 F1..F5, 5..9 = Page2 F1..F5)
    int intervalSec = 120; // recast interval in seconds
};

struct BotConfig {
    // Auto-Hunt
    bool huntEnabled = true;
    bool useAnchor = true;
    float anchorX = 0.0f;
    float anchorZ = 0.0f;
    float anchorRadius = 45.0f;
    bool returnToAnchor = true;

    // Attack Skills (F1..F5 on current page)
    bool attackSkillEnabled[5] = { false, false, false, false, false };
    int attackSkillIntervalMs = 2200;

    // Auto-Potion (QuickSlots 0..3 -> keys 1..4)
    bool hpPotEnabled = true;
    int hpPotPercent = 65;
    int hpPotSlot = 0; // key 1

    bool spPotEnabled = true;
    int spPotPercent = 40;
    int spPotSlot = 1; // key 2

    bool stmPotEnabled = false;
    int stmPotPercent = 30;
    int stmPotSlot = 2; // key 3

    int potCooldownMs = 950;
    bool safeStopLowHp = false;
    int safeStopHpPercent = 18;

    // Auto-Buff (3 independent timers)
    BuffSlotConfig buffs[3];

    // Auto-Loot
    bool lootEnabled = true;
    bool lootMoney = true;
    bool lootItems = true;
    bool walkToLoot = true;
    float lootRange = 28.0f;

    // UI Position (relative to game client area; -1 = auto dock)
    int hudOffsetX = -1;
    int hudOffsetY = -1;

    std::string GetIniPath(const std::string& charName) const;
    void Load(const std::string& charName);
    void Save(const std::string& charName) const;
};

} // namespace nage
