#include "bot_config.h"
#include "game_api.h"
#include <windows.h>
#include <cstdio>
#include <cctype>

namespace nage {

namespace {
std::string SanitizeFilePart(const std::string& name) {
    std::string out;
    for (unsigned char c : name) {
        if (std::isalnum(c) || c == '_' || c == '-') {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

int ReadIniInt(const std::string& path, const char* sec, const char* key, int defVal) {
    return GetPrivateProfileIntA(sec, key, defVal, path.c_str());
}

void WriteIniInt(const std::string& path, const char* sec, const char* key, int val) {
    char buf[32];
    sprintf_s(buf, "%d", val);
    WritePrivateProfileStringA(sec, key, buf, path.c_str());
}
} // namespace

std::string BotConfig::GetIniPath(const std::string& charName) const {
    std::string clean = SanitizeFilePart(charName);
    if (clean.empty()) {
        return GetGameDir() + "NageBot.ini";
    }
    return GetGameDir() + "NageBot_" + clean + ".ini";
}

void BotConfig::Load(const std::string& charName) {
    std::string path = GetIniPath(charName);
    if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::string fallback = GetGameDir() + "NageBot.ini";
        if (GetFileAttributesA(fallback.c_str()) != INVALID_FILE_ATTRIBUTES) {
            path = fallback;
        } else {
            return;
        }
    }

    huntEnabled           = ReadIniInt(path, "Hunt", "Enabled", 1) != 0;
    useAnchor             = ReadIniInt(path, "Hunt", "UseAnchor", 1) != 0;
    anchorRadius          = static_cast<float>(ReadIniInt(path, "Hunt", "AnchorRadius", 45));
    returnToAnchor        = ReadIniInt(path, "Hunt", "ReturnToAnchor", 1) != 0;
    attackSkillIntervalMs = ReadIniInt(path, "Hunt", "SkillIntervalMs", 2200);
    for (int i = 0; i < 5; ++i) {
        char key[32];
        sprintf_s(key, "AttackSkillF%d", i + 1);
        attackSkillEnabled[i] = ReadIniInt(path, "Hunt", key, 0) != 0;
    }

    hpPotEnabled      = ReadIniInt(path, "Potion", "HpEnabled", 1) != 0;
    hpPotPercent      = ReadIniInt(path, "Potion", "HpPercent", 65);
    hpPotSlot         = ReadIniInt(path, "Potion", "HpSlot", 0);
    spPotEnabled      = ReadIniInt(path, "Potion", "SpEnabled", 1) != 0;
    spPotPercent      = ReadIniInt(path, "Potion", "SpPercent", 40);
    spPotSlot         = ReadIniInt(path, "Potion", "SpSlot", 1);
    stmPotEnabled     = ReadIniInt(path, "Potion", "StmEnabled", 0) != 0;
    stmPotPercent     = ReadIniInt(path, "Potion", "StmPercent", 30);
    stmPotSlot        = ReadIniInt(path, "Potion", "StmSlot", 2);
    potCooldownMs     = ReadIniInt(path, "Potion", "CooldownMs", 950);
    safeStopLowHp     = ReadIniInt(path, "Potion", "SafeStopLowHp", 0) != 0;
    safeStopHpPercent = ReadIniInt(path, "Potion", "SafeStopHpPercent", 18);

    for (int i = 0; i < 3; ++i) {
        char sec[16];
        sprintf_s(sec, "Buff%d", i + 1);
        buffs[i].enabled     = ReadIniInt(path, sec, "Enabled", 0) != 0;
        buffs[i].slot        = ReadIniInt(path, sec, "Slot", i);
        buffs[i].intervalSec = ReadIniInt(path, sec, "IntervalSec", 120);
        if (buffs[i].slot < 0 || buffs[i].slot > 9) buffs[i].slot = 0;
        if (buffs[i].intervalSec < 5) buffs[i].intervalSec = 5;
    }

    lootEnabled = ReadIniInt(path, "Loot", "Enabled", 1) != 0;
    lootMoney   = ReadIniInt(path, "Loot", "Money", 1) != 0;
    lootItems   = ReadIniInt(path, "Loot", "Items", 1) != 0;
    walkToLoot  = ReadIniInt(path, "Loot", "WalkToLoot", 1) != 0;
    lootRange   = static_cast<float>(ReadIniInt(path, "Loot", "Range", 28));

    hudOffsetX  = ReadIniInt(path, "UI", "HudOffsetX", -1);
    hudOffsetY  = ReadIniInt(path, "UI", "HudOffsetY", -1);

    // Clamp sensible bounds
    if (anchorRadius < 15.0f) anchorRadius = 15.0f;
    if (anchorRadius > 150.0f) anchorRadius = 150.0f;
    if (hpPotSlot < 0 || hpPotSlot > 3) hpPotSlot = 0;
    if (spPotSlot < 0 || spPotSlot > 3) spPotSlot = 1;
    if (stmPotSlot < 0 || stmPotSlot > 3) stmPotSlot = 2;
    if (potCooldownMs < 400) potCooldownMs = 400;
    if (attackSkillIntervalMs < 500) attackSkillIntervalMs = 500;
    if (lootRange < 8.0f) lootRange = 8.0f;
    if (lootRange > 60.0f) lootRange = 60.0f;
}

void BotConfig::Save(const std::string& charName) const {
    std::string path = GetIniPath(charName);

    WriteIniInt(path, "Hunt", "Enabled", huntEnabled ? 1 : 0);
    WriteIniInt(path, "Hunt", "UseAnchor", useAnchor ? 1 : 0);
    WriteIniInt(path, "Hunt", "AnchorRadius", static_cast<int>(anchorRadius));
    WriteIniInt(path, "Hunt", "ReturnToAnchor", returnToAnchor ? 1 : 0);
    WriteIniInt(path, "Hunt", "SkillIntervalMs", attackSkillIntervalMs);
    for (int i = 0; i < 5; ++i) {
        char key[32];
        sprintf_s(key, "AttackSkillF%d", i + 1);
        WriteIniInt(path, "Hunt", key, attackSkillEnabled[i] ? 1 : 0);
    }

    WriteIniInt(path, "Potion", "HpEnabled", hpPotEnabled ? 1 : 0);
    WriteIniInt(path, "Potion", "HpPercent", hpPotPercent);
    WriteIniInt(path, "Potion", "HpSlot", hpPotSlot);
    WriteIniInt(path, "Potion", "SpEnabled", spPotEnabled ? 1 : 0);
    WriteIniInt(path, "Potion", "SpPercent", spPotPercent);
    WriteIniInt(path, "Potion", "SpSlot", spPotSlot);
    WriteIniInt(path, "Potion", "StmEnabled", stmPotEnabled ? 1 : 0);
    WriteIniInt(path, "Potion", "StmPercent", stmPotPercent);
    WriteIniInt(path, "Potion", "StmSlot", stmPotSlot);
    WriteIniInt(path, "Potion", "CooldownMs", potCooldownMs);
    WriteIniInt(path, "Potion", "SafeStopLowHp", safeStopLowHp ? 1 : 0);
    WriteIniInt(path, "Potion", "SafeStopHpPercent", safeStopHpPercent);

    for (int i = 0; i < 3; ++i) {
        char sec[16];
        sprintf_s(sec, "Buff%d", i + 1);
        WriteIniInt(path, sec, "Enabled", buffs[i].enabled ? 1 : 0);
        WriteIniInt(path, sec, "Slot", buffs[i].slot);
        WriteIniInt(path, sec, "IntervalSec", buffs[i].intervalSec);
    }

    WriteIniInt(path, "Loot", "Enabled", lootEnabled ? 1 : 0);
    WriteIniInt(path, "Loot", "Money", lootMoney ? 1 : 0);
    WriteIniInt(path, "Loot", "Items", lootItems ? 1 : 0);
    WriteIniInt(path, "Loot", "WalkToLoot", walkToLoot ? 1 : 0);
    WriteIniInt(path, "Loot", "Range", static_cast<int>(lootRange));

    WriteIniInt(path, "UI", "HudOffsetX", hudOffsetX);
    WriteIniInt(path, "UI", "HudOffsetY", hudOffsetY);
}

} // namespace nage
