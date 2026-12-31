#include "bot_config.h"
#include "game_api.h"
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cctype>

namespace nage {

namespace {

std::string StripControlChars(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in) {
        if (c < 0x20) continue;
        out.push_back(static_cast<char>(c));
    }
    return out;
}

uint64_t Fnv1a64(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

std::string SanitizeFilePart(const std::string& name) {
    if (name.empty()) return "";
    std::string ascii;
    bool hasOther = false;
    for (unsigned char c : name) {
        if ((c < 0x80) && (std::isalnum(c) || c == '_' || c == '-')) {
            if (ascii.size() < 24) {
                ascii.push_back(static_cast<char>(c));
            } else {
                hasOther = true;
            }
        } else {
            hasOther = true;
        }
    }
    if (!hasOther) {
        return ascii;
    }
    char hashHex[20] = {};
    _snprintf_s(hashHex, sizeof(hashHex), _TRUNCATE, "%016llx",
        static_cast<unsigned long long>(Fnv1a64(name)));
    if (ascii.empty()) {
        return std::string("u_") + hashHex;
    }
    return ascii + "_" + hashHex;
}

int ClampInt(int v, int lo, int hi) {
    return std::max(lo, std::min(hi, v));
}

int ReadIniInt(const std::string& path, const char* sec, const char* key, int defVal) {
    return GetPrivateProfileIntA(sec, key, defVal, path.c_str());
}

void WriteIniInt(const std::string& path, const char* sec, const char* key, int val) {
    char buf[32];
    _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%d", val);
    WritePrivateProfileStringA(sec, key, buf, path.c_str());
}

std::string ReadIniStr(const std::string& path, const char* sec, const char* key, const char* defVal) {
    char buf[512] = {};
    GetPrivateProfileStringA(sec, key, defVal, buf, sizeof(buf) - 1, path.c_str());
    return StripControlChars(std::string(buf));
}

void WriteIniStr(const std::string& path, const char* sec, const char* key, const std::string& val) {
    std::string clean = StripControlChars(val);
    WritePrivateProfileStringA(sec, key, clean.c_str(), path.c_str());
}

} // namespace

std::string BotConfig::GetIniPath(const std::string& charName) const {
    std::string dir = GetGameDir();
    if (dir.empty()) return "";
    std::string clean = SanitizeFilePart(charName);
    if (clean.empty()) {
        return dir + "NageBot.ini";
    }
    return dir + "NageBot_" + clean + ".ini";
}

void BotConfig::Load(const std::string& charName) {
    std::string dir = GetGameDir();
    if (dir.empty()) return;

    std::string path = GetIniPath(charName);
    if (path.empty()) return;
    if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::string fallback = dir + "NageBot.ini";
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
    monsterFilterMode     = ReadIniInt(path, "Hunt", "MonsterFilterMode", 0);
    monsterFilterList     = ReadIniStr(path, "Hunt", "MonsterFilterList", "");
    attackSkillIntervalMs = ReadIniInt(path, "Hunt", "SkillIntervalMs", 2200);
    skillOnlyMode         = ReadIniInt(path, "Hunt", "ContinuousSkill", 1) != 0;
    for (int i = 0; i < 5; ++i) {
        char key[32];
        _snprintf_s(key, sizeof(key), _TRUNCATE, "AttackSkillF%d", i + 1);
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

    autoRestEnabled   = ReadIniInt(path, "Rest", "Enabled", 0) != 0;
    restBelowHpPct    = ReadIniInt(path, "Rest", "BelowHpPct", 35);
    restBelowSpPct    = ReadIniInt(path, "Rest", "BelowSpPct", 20);
    restResumePct     = ReadIniInt(path, "Rest", "ResumePct", 85);

    for (int i = 0; i < 3; ++i) {
        char sec[16];
        _snprintf_s(sec, sizeof(sec), _TRUNCATE, "Buff%d", i + 1);
        buffs[i].enabled     = ReadIniInt(path, sec, "Enabled", 0) != 0;
        buffs[i].slot        = ReadIniInt(path, sec, "Slot", i);
        buffs[i].intervalSec = ReadIniInt(path, sec, "IntervalSec", 120);
        if (buffs[i].slot < 0 || buffs[i].slot > 9) buffs[i].slot = 0;
        buffs[i].intervalSec = ClampInt(buffs[i].intervalSec, 5, 3600);
    }

    partyAssistEnabled     = ReadIniInt(path, "Party", "AssistEnabled", 0) != 0;
    partyAssistSlot        = ReadIniInt(path, "Party", "AssistSlot", 0);
    partyAssistIntervalSec = ReadIniInt(path, "Party", "AssistIntervalSec", 15);

    lootEnabled    = ReadIniInt(path, "Loot", "Enabled", 1) != 0;
    lootMoney      = ReadIniInt(path, "Loot", "Money", 1) != 0;
    lootItems      = ReadIniInt(path, "Loot", "Items", 1) != 0;
    walkToLoot     = ReadIniInt(path, "Loot", "WalkToLoot", 1) != 0;
    lootRange      = static_cast<float>(ReadIniInt(path, "Loot", "Range", 28));
    lootFilterMode = ReadIniInt(path, "Loot", "FilterMode", 0);
    lootFilterList = ReadIniStr(path, "Loot", "FilterList", "");

    durabilityGuardEnabled = ReadIniInt(path, "Safety", "DurabilityGuard", 1) != 0;
    durabilityMinPercent   = ReadIniInt(path, "Safety", "DurabilityMinPct", 15);
    antiKsEnabled          = ReadIniInt(path, "Safety", "AntiKs", 1) != 0;
    pvpAlertEnabled        = ReadIniInt(path, "Safety", "PvpAlert", 1) != 0;
    pvpStopOnSuddenDmg     = ReadIniInt(path, "Safety", "PvpStopOnDmg", 0) != 0;
    // Hard-enforced server policy: Union Battle war-map block cannot be disabled via .ini tampering
    blockWarMap            = true;

    hudOffsetX       = ReadIniInt(path, "UI", "HudOffsetX", -1);
    hudOffsetY       = ReadIniInt(path, "UI", "HudOffsetY", -1);
    infoHudOffsetX   = ReadIniInt(path, "UI", "InfoHudOffsetX", -1);
    infoHudOffsetY   = ReadIniInt(path, "UI", "InfoHudOffsetY", -1);
    nativeMainHudDx  = ClampInt(ReadIniInt(path, "UI", "NativeMainHudDx", 0), -2400, 2400);
    nativeMainHudDy  = ClampInt(ReadIniInt(path, "UI", "NativeMainHudDy", 0), -2400, 2400);
    nativeSkillHudDx = ClampInt(ReadIniInt(path, "UI", "NativeSkillHudDx", 0), -2400, 2400);
    nativeSkillHudDy = ClampInt(ReadIniInt(path, "UI", "NativeSkillHudDy", 0), -2400, 2400);
    panelPosSaved    = ReadIniInt(path, "UI", "PanelPosSaved", 0) != 0;
    panelOffsetX     = ReadIniInt(path, "UI", "PanelOffsetX", 0);
    panelOffsetY     = ReadIniInt(path, "UI", "PanelOffsetY", 0);
    shopPosSaved     = ReadIniInt(path, "UI", "ShopPosSaved", 0) != 0;
    shopOffsetX      = ReadIniInt(path, "UI", "ShopOffsetX", 0);
    shopOffsetY      = ReadIniInt(path, "UI", "ShopOffsetY", 0);
    sidebarPosSaved  = ReadIniInt(path, "UI", "SidebarPosSaved", 0) != 0;
    sidebarOffsetX   = ReadIniInt(path, "UI", "SidebarOffsetX", -1);
    sidebarOffsetY   = ReadIniInt(path, "UI", "SidebarOffsetY", -1);
    sidebarCollapsed = ReadIniInt(path, "UI", "SidebarCollapsed", 0) != 0;

    reduceEffects    = ReadIniInt(path, "Perf", "ReduceEffects", 0) != 0;
    lockCamera       = ReadIniInt(path, "Perf", "LockCamera", 0) != 0;
    showInfoHud      = ReadIniInt(path, "Perf", "ShowInfoHud", 1) != 0;
    hudMoveMode      = false;

    // Clamp all numeric bounds (both lower and upper)
    if (anchorRadius < 5.0f) anchorRadius = 5.0f;
    if (anchorRadius > 120.0f) anchorRadius = 120.0f;
    if (monsterFilterMode < 0 || monsterFilterMode > 2) monsterFilterMode = 0;
    if (lootFilterMode < 0 || lootFilterMode > 3) lootFilterMode = 0;
    if (hpPotSlot < 0 || hpPotSlot > 3) hpPotSlot = 0;
    if (spPotSlot < 0 || spPotSlot > 3) spPotSlot = 1;
    if (stmPotSlot < 0 || stmPotSlot > 3) stmPotSlot = 2;

    hpPotPercent          = ClampInt(hpPotPercent, 5, 99);
    spPotPercent          = ClampInt(spPotPercent, 5, 99);
    stmPotPercent         = ClampInt(stmPotPercent, 5, 99);
    safeStopHpPercent     = ClampInt(safeStopHpPercent, 5, 99);
    restBelowHpPct        = ClampInt(restBelowHpPct, 5, 99);
    restBelowSpPct        = ClampInt(restBelowSpPct, 5, 99);
    restResumePct         = ClampInt(restResumePct, 5, 99);
    durabilityMinPercent  = ClampInt(durabilityMinPercent, 5, 99);

    potCooldownMs          = ClampInt(potCooldownMs, 400, 10000);
    attackSkillIntervalMs  = ClampInt(attackSkillIntervalMs, 100, 15000);
    if (partyAssistSlot < 0 || partyAssistSlot > 9) partyAssistSlot = 0;
    partyAssistIntervalSec = ClampInt(partyAssistIntervalSec, 3, 600);

    if (lootRange < 5.0f) lootRange = 5.0f;
    if (lootRange > 60.0f) lootRange = 60.0f;
}

void BotConfig::Save(const std::string& charName) const {
    std::string path = GetIniPath(charName);
    if (path.empty()) return;

    WriteIniInt(path, "Hunt", "Enabled", huntEnabled ? 1 : 0);
    WriteIniInt(path, "Hunt", "UseAnchor", useAnchor ? 1 : 0);
    WriteIniInt(path, "Hunt", "AnchorRadius", static_cast<int>(anchorRadius));
    WriteIniInt(path, "Hunt", "ReturnToAnchor", returnToAnchor ? 1 : 0);
    WriteIniInt(path, "Hunt", "MonsterFilterMode", monsterFilterMode);
    WriteIniStr(path, "Hunt", "MonsterFilterList", monsterFilterList);
    WriteIniInt(path, "Hunt", "SkillIntervalMs", attackSkillIntervalMs);
    WriteIniInt(path, "Hunt", "ContinuousSkill", skillOnlyMode ? 1 : 0);
    WriteIniInt(path, "Hunt", "SkillOnlyMode", skillOnlyMode ? 1 : 0);
    for (int i = 0; i < 5; ++i) {
        char key[32];
        _snprintf_s(key, sizeof(key), _TRUNCATE, "AttackSkillF%d", i + 1);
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

    WriteIniInt(path, "Rest", "Enabled", autoRestEnabled ? 1 : 0);
    WriteIniInt(path, "Rest", "BelowHpPct", restBelowHpPct);
    WriteIniInt(path, "Rest", "BelowSpPct", restBelowSpPct);
    WriteIniInt(path, "Rest", "ResumePct", restResumePct);

    for (int i = 0; i < 3; ++i) {
        char sec[16];
        _snprintf_s(sec, sizeof(sec), _TRUNCATE, "Buff%d", i + 1);
        WriteIniInt(path, sec, "Enabled", buffs[i].enabled ? 1 : 0);
        WriteIniInt(path, sec, "Slot", buffs[i].slot);
        WriteIniInt(path, sec, "IntervalSec", buffs[i].intervalSec);
    }

    WriteIniInt(path, "Party", "AssistEnabled", partyAssistEnabled ? 1 : 0);
    WriteIniInt(path, "Party", "AssistSlot", partyAssistSlot);
    WriteIniInt(path, "Party", "AssistIntervalSec", partyAssistIntervalSec);

    WriteIniInt(path, "Loot", "Enabled", lootEnabled ? 1 : 0);
    WriteIniInt(path, "Loot", "Money", lootMoney ? 1 : 0);
    WriteIniInt(path, "Loot", "Items", lootItems ? 1 : 0);
    WriteIniInt(path, "Loot", "WalkToLoot", walkToLoot ? 1 : 0);
    WriteIniInt(path, "Loot", "Range", static_cast<int>(lootRange));
    WriteIniInt(path, "Loot", "FilterMode", lootFilterMode);
    WriteIniStr(path, "Loot", "FilterList", lootFilterList);

    WriteIniInt(path, "Safety", "DurabilityGuard", durabilityGuardEnabled ? 1 : 0);
    WriteIniInt(path, "Safety", "DurabilityMinPct", durabilityMinPercent);
    WriteIniInt(path, "Safety", "AntiKs", antiKsEnabled ? 1 : 0);
    WriteIniInt(path, "Safety", "PvpAlert", pvpAlertEnabled ? 1 : 0);
    WriteIniInt(path, "Safety", "PvpStopOnDmg", pvpStopOnSuddenDmg ? 1 : 0);
    WriteIniInt(path, "Safety", "BlockWarMap", 1);

    WriteIniInt(path, "UI", "HudOffsetX", hudOffsetX);
    WriteIniInt(path, "UI", "HudOffsetY", hudOffsetY);
    WriteIniInt(path, "UI", "InfoHudOffsetX", infoHudOffsetX);
    WriteIniInt(path, "UI", "InfoHudOffsetY", infoHudOffsetY);
    WriteIniInt(path, "UI", "NativeMainHudDx", ClampInt(nativeMainHudDx, -2400, 2400));
    WriteIniInt(path, "UI", "NativeMainHudDy", ClampInt(nativeMainHudDy, -2400, 2400));
    WriteIniInt(path, "UI", "NativeSkillHudDx", ClampInt(nativeSkillHudDx, -2400, 2400));
    WriteIniInt(path, "UI", "NativeSkillHudDy", ClampInt(nativeSkillHudDy, -2400, 2400));
    WriteIniInt(path, "UI", "PanelPosSaved", panelPosSaved ? 1 : 0);
    WriteIniInt(path, "UI", "PanelOffsetX", panelOffsetX);
    WriteIniInt(path, "UI", "PanelOffsetY", panelOffsetY);
    WriteIniInt(path, "UI", "ShopPosSaved", shopPosSaved ? 1 : 0);
    WriteIniInt(path, "UI", "ShopOffsetX", shopOffsetX);
    WriteIniInt(path, "UI", "ShopOffsetY", shopOffsetY);
    WriteIniInt(path, "UI", "SidebarPosSaved", sidebarPosSaved ? 1 : 0);
    WriteIniInt(path, "UI", "SidebarOffsetX", sidebarOffsetX);
    WriteIniInt(path, "UI", "SidebarOffsetY", sidebarOffsetY);
    WriteIniInt(path, "UI", "SidebarCollapsed", sidebarCollapsed ? 1 : 0);

    WriteIniInt(path, "Perf", "ReduceEffects", reduceEffects ? 1 : 0);
    WriteIniInt(path, "Perf", "LockCamera", lockCamera ? 1 : 0);
    WriteIniInt(path, "Perf", "ShowInfoHud", showInfoHud ? 1 : 0);
}

} // namespace nage
