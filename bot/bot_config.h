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

    // Monster Filter: 0=All, 1=Whitelist only, 2=Blacklist skip
    int monsterFilterMode = 0;
    std::string monsterFilterList;

    // Attack Skills (F1..F5 on current page)
    bool attackSkillEnabled[5] = { false, false, false, false, false };
    int attackSkillIntervalMs = 2200;
    bool skillOnlyMode = false;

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

    // Auto-Rest Recovery (pause hunting until HP/SP recovered)
    bool autoRestEnabled = false;
    int restBelowHpPct = 35;
    int restBelowSpPct = 20;
    int restResumePct = 85;

    // Auto-Buff (3 independent timers)
    BuffSlotConfig buffs[3];

    // Auto-Party Assist (ESP / Support periodic heal or buff when in party)
    bool partyAssistEnabled = false;
    int partyAssistSlot = 0; // 0..9
    int partyAssistIntervalSec = 15;

    // Auto-Loot & Filter: 0=All, 1=Gear/Valuables, 2=Whitelist, 3=Blacklist
    bool lootEnabled = true;
    bool lootMoney = true;
    bool lootItems = true;
    bool walkToLoot = true;
    float lootRange = 28.0f;
    int lootFilterMode = 0;
    std::string lootFilterList;

    // Protection & Safety Guards
    bool durabilityGuardEnabled = true;
    int durabilityMinPercent = 15;
    bool antiKsEnabled = true;
    bool pvpAlertEnabled = true;
    bool pvpStopOnSuddenDmg = false;
    bool blockWarMap = true;

    // UI Position (relative to game client area; -1 = auto dock for HUD/Sidebar)
    int hudOffsetX = -1;
    int hudOffsetY = -1;
    int infoHudOffsetX = -1;
    int infoHudOffsetY = -1;
    int nativeMainHudDx = 0;
    int nativeMainHudDy = 0;
    int nativeSkillHudDx = 0;
    int nativeSkillHudDy = 0;
    bool panelPosSaved = false;
    int panelOffsetX = 0;
    int panelOffsetY = 0;
    bool shopPosSaved = false;
    int shopOffsetX = 0;
    int shopOffsetY = 0;
    bool sidebarPosSaved = false;
    int sidebarOffsetX = -1;
    int sidebarOffsetY = -1;
    bool sidebarCollapsed = false;

    // Performance & View Helpers ([Perf])
    bool reduceEffects = false;
    bool lockCamera = false;
    bool showInfoHud = true;
    bool hudMoveMode = false; // Runtime-only toggle (not persisted as ON)

    std::string GetIniPath(const std::string& charName) const;
    void Load(const std::string& charName);
    void Save(const std::string& charName) const;
};

} // namespace nage
