#include "bot_engine.h"
#include "client_i18n.h"
#include <cmath>
#include <cstdio>
#include <cctype>
#include <set>

namespace nage {

namespace {
constexpr int UNION_BATTLE_MAP_ID = 17; // 0-indexed Map 18 (UnionBattle1.map; mapId 18 is twall4.map)

bool IsWarMap(int mapId) {
    return mapId == UNION_BATTLE_MAP_ID;
}

float Dist2D(float x1, float z1, float x2, float z2) {
    float dx = x2 - x1;
    float dz = z2 - z1;
    return std::sqrt(dx * dx + dz * dz);
}

std::string ToLowerTrim(const std::string& in) {
    size_t b = 0;
    while (b < in.size() && std::isspace(static_cast<unsigned char>(in[b]))) ++b;
    size_t e = in.size();
    while (e > b && std::isspace(static_cast<unsigned char>(in[e - 1]))) --e;
    std::string out;
    out.reserve(e - b);
    for (size_t i = b; i < e; ++i) {
        unsigned char c = static_cast<unsigned char>(in[i]);
        out.push_back(static_cast<char>(c < 128 ? std::tolower(c) : c));
    }
    return out;
}

bool MatchesCsvList(const std::string& candidate, const std::string& csvList) {
    if (csvList.empty()) return false;
    std::string needle = ToLowerTrim(candidate);
    if (needle.empty()) return false;

    for (const std::string& token : SplitNameList(csvList)) {
        if (needle.find(ToLowerTrim(token)) != std::string::npos) return true;
    }
    return false;
}
} // namespace

std::vector<std::string> SplitNameList(const std::string& list) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= list.size()) {
        size_t end = list.find_first_of(",;|\r\n", pos);
        if (end == std::string::npos) end = list.size();
        size_t b = pos, e = end;
        while (b < e && (list[b] == ' ' || list[b] == '\t')) ++b;
        while (e > b && (list[e - 1] == ' ' || list[e - 1] == '\t')) --e;
        if (e > b) out.push_back(list.substr(b, e - b));
        pos = end + 1;
    }
    return out;
}

bool IsNameInList(const std::string& list, const std::string& name) {
    const std::string want = ToLowerTrim(name);
    for (const std::string& n : SplitNameList(list)) {
        if (ToLowerTrim(n) == want) return true;
    }
    return false;
}

std::string ToggleNameInList(const std::string& list, const std::string& name) {
    const std::string want = ToLowerTrim(name);
    std::string out;
    bool removed = false;
    auto add = [&out](const std::string& n) { out += (out.empty() ? "" : ", ") + n; };
    for (const std::string& n : SplitNameList(list)) {
        if (ToLowerTrim(n) == want) removed = true;
        else add(n);
    }
    if (!removed && !want.empty()) add(name);
    return out;
}

BotEngine& GetBotEngine() {
    static BotEngine instance;
    return instance;
}

void BotEngine::ResetSessionStats() {
    PlayerState ps = ReadPlayerState();
    stats.kills = 0;
    stats.lootCount = 0;
    stats.potCount = 0;
    stats.buffCount = 0;
    stats.partyAssistCount = 0;
    stats.expGained = 0;
    stats.moneyGained = 0;
    stats.killsPerHr = 0.0;
    stats.expPerHr = 0.0;
    stats.moneyPerHr = 0.0;
    stats.sessionElapsedSec = 0;
    stats.startTick = GetTickCount();
    if (ps.inWorld) {
        trackerInit_ = true;
        prevRemExp_ = ps.remExp;
        prevLevel_ = ps.level;
        sessionStartMoney_ = ps.money;
        prevHp_ = ps.hp;
    } else {
        trackerInit_ = false;
    }
    BotLog("SESSION STATS RESET");
}

void BotEngine::ApplyPresetFullFarm() {
    config.huntEnabled = true;
    config.useAnchor = true;
    config.returnToAnchor = true;
    config.hpPotEnabled = true;
    config.spPotEnabled = true;
    config.lootEnabled = true;
    config.lootMoney = true;
    config.lootItems = true;
    config.walkToLoot = true;
    config.antiKsEnabled = true;
    config.durabilityGuardEnabled = true;
    config.pvpAlertEnabled = true;
    config.blockWarMap = true;
    BotLog("PRESET APPLIED: Full Farm");
}

void BotEngine::ApplyPresetManualAssist() {
    config.huntEnabled = false;
    config.hpPotEnabled = true;
    config.spPotEnabled = true;
    config.lootEnabled = true;
    config.lootMoney = true;
    config.lootItems = true;
    config.walkToLoot = false; // Do not override player's manual movement
    config.autoRestEnabled = false;
    config.durabilityGuardEnabled = true;
    config.pvpAlertEnabled = true;
    BotLog("PRESET APPLIED: Manual Assist (Pot/Buff/Loot only)");
}

std::string BotEngine::CaptureNearbyMonsterNames() {
    PlayerState ps = ReadPlayerState();
    if (!ps.inWorld) return "";
    auto mons = ScanMonsters(ps.x, ps.z, ps.x, ps.z, 95.0f);
    std::set<std::string> uniq;
    std::string out;
    for (const auto& m : mons) {
        if (m.name.empty()) continue;
        std::string clean;
        clean.reserve(m.name.size());
        for (unsigned char c : m.name) {
            if (c < 0x20) continue; // Strip \r, \n, and ASCII control chars
            clean.push_back(static_cast<char>(c));
        }
        if (clean.empty()) continue;
        if (uniq.insert(clean).second) {
            if (!out.empty()) out += ", ";
            out += clean;
            if (uniq.size() >= 8) break;
        }
    }
    return out;
}

void BotEngine::Start() {
    PlayerState ps = ReadPlayerState();
    if (!ps.inWorld) {
        stats.running = false;
        stats.statusText = nage::Tr(L"กรุณาเข้าสู่โลกเกมก่อน", L"Enter the game world first", L"请先进入游戏世界");
        return;
    }
    if (ps.dead) {
        stats.running = false;
        stats.statusText = nage::Tr(L"ตัวละครตายอยู่", L"Character is dead", L"角色已死亡");
        return;
    }
    if (IsWarMap(ps.mapId)) {
        config.blockWarMap = true;
        stats.running = false;
        stats.warMapLocked = true;
        stats.statusText = nage::Tr(L"ห้ามใช้บอทในแผนที่สงคราม (Union Battle)", L"Bot disabled on War Map (Union Battle)", L"战场地图禁止使用挂机 (Union Battle)");
        BotLog("WAR-MAP GUARD: Blocked BotEngine::Start() on map=%d", ps.mapId);
        return;
    }

    if (loadedCharName_ != ps.name && !ps.name.empty()) {
        loadedCharName_ = ps.name;
        config.Load(loadedCharName_);
    }

    float distOldAnchor = Dist2D(ps.x, ps.z, config.anchorX, config.anchorZ);
    if (startMapId_ != ps.mapId || (config.anchorX == 0.0f && config.anchorZ == 0.0f) ||
        distOldAnchor > config.anchorRadius) {
        config.anchorX = ps.x;
        config.anchorZ = ps.z;
    }
    startMapId_ = ps.mapId;

    stats.running = true;
    SetBotRunningForHoverBypass(true);
    stats.paused = false;
    stats.resting = false;
    stats.bagFull = false;
    stats.pvpAlertActive = false;
    stats.startTick = GetTickCount();
    stats.statusText = nage::Tr(L"กำลังทำงาน...", L"Running...", L"运行中...");
    currentTargetId_ = 0;
    targetAcquiredTick_ = 0;
    bagFullUntilTick_ = 0;
    lastPartyAssistTick_ = 0;
    monsterBlacklist_.clear();
    dropBlacklist_.clear();
    dropAttempts_.clear();
    lastLootSerial_ = 0;
    lastLootBagTotal_ = -1;
    for (int i = 0; i < 3; ++i) lastBuffTick_[i] = 0;
    buffWaitStartTick_ = 0;
    buffCastHoldUntil_ = 0;
    supportCastTargetId_ = 0;
    wandWaitStart_ = 0;
    wandApproachStart_ = 0;
    for (DWORD& t : wandSkipUntil_) t = 0;
    savedSkillPageAfterBuff_ = -1;

    if (!trackerInit_) {
        trackerInit_ = true;
        prevRemExp_ = ps.remExp;
        prevLevel_ = ps.level;
        sessionStartMoney_ = ps.money;
    }
    prevHp_ = ps.hp;

    BotLog("BOT v2 STARTED char=%s lv=%d map=%d pos=(%.1f,%.1f) anchor=(%.1f,%.1f) r=%.0f money=%u remExp=%llu",
        ps.name.c_str(), ps.level, ps.mapId, ps.x, ps.z, config.anchorX, config.anchorZ,
        config.anchorRadius, ps.money, static_cast<unsigned long long>(ps.remExp));
}

void BotEngine::Stop(const std::wstring& reason) {
    bool wasRunning = stats.running;
    stats.running = false;
    SetBotRunningForHoverBypass(false);
    SetBotManagesSkillRotation(false);
    stats.paused = false;
    stats.resting = false;
    stats.statusText = reason;
    stats.targetText = L"-";
    currentTargetId_ = 0;
    lastLootSerial_ = 0;
    lastLootBagTotal_ = -1;
    buffWaitStartTick_ = 0;
    buffCastHoldUntil_ = 0;
    supportCastTargetId_ = 0;
    wandWaitStart_ = 0;
    wandApproachStart_ = 0;
    for (DWORD& t : wandSkipUntil_) t = 0;
    savedSkillPageAfterBuff_ = -1;
    if (wasRunning && IsInWorld()) {
        ClearAttackLock();
        StopMoving();
        BotLog("BOT STOPPED (kills=%d loot=%d pots=%d buffs=%d expGain=%llu moneyGain=%lld)",
            stats.kills, stats.lootCount, stats.potCount, stats.buffCount,
            static_cast<unsigned long long>(stats.expGained),
            static_cast<long long>(stats.moneyGained));
    }
}

void BotEngine::Toggle() {
    if (stats.running) {
        Stop(nage::Tr(L"หยุดทำงาน", L"Stopped", L"已停止"));
    } else {
        Start();
    }
}

void BotEngine::SetAnchorHere() {
    PlayerState ps = ReadPlayerState();
    if (!ps.inWorld) return;
    config.anchorX = ps.x;
    config.anchorZ = ps.z;
    startMapId_ = ps.mapId;
    BotLog("ANCHOR SET map=%d pos=(%.1f,%.1f)", ps.mapId, ps.x, ps.z);
}

void BotEngine::ForceCastBuffsNow() {
    for (int i = 0; i < 3; ++i) lastBuffTick_[i] = 0;
    lastSkillTick_ = 0;
    buffWaitStartTick_ = 0;
    buffCastHoldUntil_ = 0;
    supportCastTargetId_ = 0;
    wandWaitStart_ = 0;
    wandApproachStart_ = 0;
    for (DWORD& t : wandSkipUntil_) t = 0;
    savedSkillPageAfterBuff_ = -1;
    PlayerState ps = ReadPlayerState();
    if (ps.inWorld && !ps.dead) {
        TryAutoBuff(ps, GetTickCount());
    }
}

void BotEngine::SaveConfig() {
    PlayerState ps = ReadPlayerState();
    std::string name = ps.name.empty() ? loadedCharName_ : ps.name;
    config.Save(name);
    BotLog("CONFIG SAVED for '%s'", name.c_str());
}

bool BotEngine::PassesMonsterFilter(const std::string& name) const {
    if (config.monsterFilterMode == 0 || config.monsterFilterList.empty()) return true;
    bool matched = MatchesCsvList(name, config.monsterFilterList);
    if (config.monsterFilterMode == 1) return matched;  // Whitelist
    if (config.monsterFilterMode == 2) return !matched; // Blacklist
    return true;
}

bool BotEngine::PassesLootFilter(const GroundDropInfo& drop) const {
    if (drop.isMoney) return config.lootMoney;
    if (!config.lootItems) return false;

    switch (config.lootFilterMode) {
    case 0: // All items
        return true;
    case 1: // Gear / Valuables (equippable armor/weapon or high-value shop price)
        return (drop.itemType == 1 || drop.itemType == 2 || drop.maxDur > 0 || drop.itemPrice >= 5000);
    case 2: // Whitelist
        return config.lootFilterList.empty() ? true : MatchesCsvList(drop.name, config.lootFilterList);
    case 3: // Blacklist
        return config.lootFilterList.empty() ? true : !MatchesCsvList(drop.name, config.lootFilterList);
    default:
        return true;
    }
}

bool BotEngine::IsMonsterBlacklisted(int entityId, DWORD now) const {
    auto it = monsterBlacklist_.find(entityId);
    if (it == monsterBlacklist_.end()) return false;
    return static_cast<int>(it->second - now) > 0;
}

bool BotEngine::IsDropBlacklisted(uint32_t serial, DWORD now) const {
    auto it = dropBlacklist_.find(serial);
    if (it == dropBlacklist_.end()) return false;
    return static_cast<int>(it->second - now) > 0;
}

void BotEngine::PruneBlacklists(DWORD now) {
    for (auto it = monsterBlacklist_.begin(); it != monsterBlacklist_.end();) {
        if (static_cast<int>(it->second - now) <= 0) it = monsterBlacklist_.erase(it);
        else ++it;
    }
    for (auto it = dropBlacklist_.begin(); it != dropBlacklist_.end();) {
        if (static_cast<int>(it->second - now) <= 0) it = dropBlacklist_.erase(it);
        else ++it;
    }
}

void BotEngine::UpdateSessionTracker(const PlayerState& ps, DWORD now) {
    if (!trackerInit_) {
        trackerInit_ = true;
        prevRemExp_ = ps.remExp;
        prevLevel_ = ps.level;
        sessionStartMoney_ = ps.money;
        prevHp_ = ps.hp;
        return;
    }

    // Track EXP delta (DAT_027AA8C0 counts DOWN to 0 as player earns EXP)
    if (ps.level == prevLevel_) {
        if (prevRemExp_ > ps.remExp) {
            uint64_t delta = prevRemExp_ - ps.remExp;
            if (delta < 500000000ULL) {
                stats.expGained += delta;
            }
        }
    } else if (ps.level > prevLevel_) {
        // Player leveled up! Remaining EXP from previous level was completed.
        if (prevRemExp_ < 500000000ULL) {
            stats.expGained += prevRemExp_;
        }
    }
    prevRemExp_ = ps.remExp;
    prevLevel_ = ps.level;

    // Net money gained since session start
    stats.moneyGained = static_cast<int64_t>(ps.money) - static_cast<int64_t>(sessionStartMoney_);

    if (stats.running && stats.startTick != 0) {
        stats.sessionElapsedSec = (now - stats.startTick) / 1000;
        double hrs = static_cast<double>(stats.sessionElapsedSec) / 3600.0;
        if (hrs >= (5.0 / 3600.0)) {
            stats.killsPerHr = static_cast<double>(stats.kills) / hrs;
            stats.expPerHr   = static_cast<double>(stats.expGained) / hrs;
            stats.moneyPerHr = static_cast<double>(stats.moneyGained) / hrs;
        }
    }
}

bool BotEngine::TryAutoPotion(const PlayerState& ps, DWORD now) {
    if (!CanActNow()) return false;
    const DWORD cd = static_cast<DWORD>(config.potCooldownMs > 0 ? config.potCooldownMs : 150);

    int hpPct = (ps.maxHp > 0) ? static_cast<int>(static_cast<int64_t>(ps.hp) * 100 / ps.maxHp) : 100;
    int spPct = (ps.maxSp > 0) ? static_cast<int>(static_cast<int64_t>(ps.sp) * 100 / ps.maxSp) : 100;
    int stmPct = (ps.maxStm > 0) ? static_cast<int>(static_cast<int64_t>(ps.stm) * 100 / ps.maxStm) : 100;

    if (config.hpPotEnabled && hpPct <= config.hpPotPercent && (lastHpPotTick_ == 0 || now - lastHpPotTick_ >= cd)) {
        if (UseQuickSlot(config.hpPotSlot)) {
            lastHpPotTick_ = now;
            stats.potCount++;
            stats.statusText = std::wstring(nage::Tr(L"ปั๊มยา HP (ช่อง ", L"HP Pot (Slot ", L"喝红药 (栏位 ")) + std::to_wstring(config.hpPotSlot + 1) + L")";
            BotLog("AUTO-POT HP (%d/%d = %d%%) slot=%d", ps.hp, ps.maxHp, hpPct, config.hpPotSlot + 1);
            return true;
        }
    }
    if (config.spPotEnabled && spPct <= config.spPotPercent && (lastSpPotTick_ == 0 || now - lastSpPotTick_ >= cd)) {
        if (UseQuickSlot(config.spPotSlot)) {
            lastSpPotTick_ = now;
            stats.potCount++;
            stats.statusText = std::wstring(nage::Tr(L"ปั๊มยา SP (ช่อง ", L"SP Pot (Slot ", L"喝蓝药 (栏位 ")) + std::to_wstring(config.spPotSlot + 1) + L")";
            BotLog("AUTO-POT SP (%d/%d = %d%%) slot=%d", ps.sp, ps.maxSp, spPct, config.spPotSlot + 1);
            return true;
        }
    }
    if (config.stmPotEnabled && stmPct <= config.stmPotPercent && (lastStmPotTick_ == 0 || now - lastStmPotTick_ >= cd)) {
        if (UseQuickSlot(config.stmPotSlot)) {
            lastStmPotTick_ = now;
            stats.potCount++;
            stats.statusText = std::wstring(nage::Tr(L"ปั๊มยา STM (ช่อง ", L"STM Pot (Slot ", L"喝体力药 (栏位 ")) + std::to_wstring(config.stmPotSlot + 1) + L")";
            BotLog("AUTO-POT STM (%d/%d = %d%%) slot=%d", ps.stm, ps.maxStm, stmPct, config.stmPotSlot + 1);
            return true;
        }
    }
    return false;
}

// Keeps the player target while a support skill is being cast; hunting resumes when this returns false.
bool BotEngine::HoldSupportCast(const PlayerState& ps, DWORD now) {
    if (supportCastTargetId_ == 0) return false;
    const DWORD elapsed = now - supportCastStartTick_;
    const bool casting = IsSupportCastPending() && (elapsed < 400 || IsLocalPlayerSkillAnimBusy());
    if (ps.dead || elapsed >= 8000 || !casting) {
        supportCastTargetId_ = 0;
        ClearAttackLock();
        return false;
    }
    HoldSupportTarget(supportCastTargetId_);
    return true;
}

// Player to cast a gunner support skill on, or 0 if there is none.
int BotEngine::PickSupportTarget(const PlayerState& ps, int skillId) const {
    const GunSkillTarget kind = GetGunSkillTarget(skillId);
    if (kind == GunSkillTarget::Self) return GetLocalPlayerId();
    if (kind != GunSkillTarget::OtherPlayer) return 0;
    const auto party = ReadPartyMembers();
    for (const auto& p : ScanNearbyPlayers(ps.x, ps.z, 10.0f)) { // nearest first, living only
        for (const auto& m : party) {
            if (!m.name.empty() && m.name == p.name) return p.entityId;
        }
    }
    return 0;
}

bool BotEngine::TryAutoBuff(const PlayerState& ps, DWORD now) {
    if (HoldSupportCast(ps, now)) return true;
    if (ps.dead || ps.modalOpen || ps.chatInputActive) return false;

    // Hold briefly after triggering a buff so TickAutoHunt does not overwrite LP_SKILL_GUN/CUR
    // before the game loop executes the pending LP_SHIFT_CAST.
    if (buffCastHoldUntil_ != 0 && static_cast<int>(buffCastHoldUntil_ - now) > 0) {
        return true;
    }
    buffCastHoldUntil_ = 0;

    if (savedSkillPageAfterBuff_ >= 0) {
        SetSkillPage(savedSkillPageAfterBuff_);
        savedSkillPageAfterBuff_ = -1;
    }

    if (now - lastSkillTick_ < 1100) return false;

    const bool isRanged = (ps.classId == 6 || ps.classId == 7);
    static DWORD lastEmptyBuffLogTick[3] = { 0, 0, 0 };

    for (int i = 0; i < 3; ++i) {
        const auto& b = config.buffs[i];
        if (!b.enabled) continue;
        uint64_t intervalMs = static_cast<uint64_t>(b.intervalSec > 0 ? b.intervalSec : 1) * 1000ULL;
        if (lastBuffTick_[i] != 0 && static_cast<uint64_t>(now - lastBuffTick_[i]) < intervalMs) continue;

        int skillId = GetHotbarSkillId(b.slot);
        if (skillId <= 0) {
            if (isRanged && (now - lastEmptyBuffLogTick[i] >= 15000)) {
                lastEmptyBuffLogTick[i] = now;
                BotLog("AUTO-BUFF SKIP idx=%d slot=%d class=%d wpn=%d reason=empty_or_invalid_weapon",
                    i + 1, b.slot, ps.classId, GetWeaponType());
            }
            continue;
        }

        if (IsGunnerBuffActive(skillId) || IsWandBuffActive(skillId)) {
            lastBuffTick_[i] = (intervalMs > 5000ULL)
                ? static_cast<DWORD>(now - static_cast<DWORD>(intervalMs) + 5000)
                : now;
            continue;
        }

        if (isRanged && IsRangeSkillOnCooldown(skillId)) {
            continue;
        }

        int cls = ClassifySkill(skillId);

        // Wand and gun self buffs: the client refuses them unless Shift is held and the character is idle.
        if (isRanged && cls == 8) {
            const DWORD retryTick = (intervalMs > 5000ULL)
                ? static_cast<DWORD>(now - static_cast<DWORD>(intervalMs) + 5000)
                : now;
            if (IsLocalPlayerSkillAnimBusy()) {
                if (buffWaitStartTick_ == 0) buffWaitStartTick_ = now;
                if (now - buffWaitStartTick_ < 4000) {
                    PauseAutoAttack();
                    return true;
                }
                buffWaitStartTick_ = 0;
                lastBuffTick_[i] = retryTick;
                continue;
            }
            buffWaitStartTick_ = 0;

            const int page = GetCurrentSkillPage();
            const bool cast = CastSelfBuff(b.slot);
            BotLog("AUTO-BUFF %s idx=%d slot=%d class=%d wpn=%d skillId=%d target=self", cast ? "CAST" : "REFUSED",
                i + 1, b.slot, ps.classId, GetWeaponType(), skillId);
            if ((b.slot / 5) != page) SetSkillPage(page);
            if (!cast) {
                lastBuffTick_[i] = retryTick;
                continue;
            }
            supportCastTargetId_ = GetLocalPlayerId();
            supportCastStartTick_ = now;
            lastBuffTick_[i] = now;
            lastSkillTick_ = now;
            stats.buffCount++;
            stats.statusText = std::wstring(nage::Tr(L"กำลังบัพ (ช่อง F", L"Casting Buff (F", L"施放增益 (F")) + std::to_wstring((b.slot % 5) + 1) + L")";
            return true;
        }

        // Gunner support skills: the client would send them to the locked monster, so cast them on a player instead.
        if (ps.classId == 7 && GetGunSkillTarget(skillId) != GunSkillTarget::Default) {
            const DWORD retryTick = (intervalMs > 5000ULL)
                ? static_cast<DWORD>(now - static_cast<DWORD>(intervalMs) + 5000)
                : now;
            const int targetId = PickSupportTarget(ps, skillId);
            if (targetId == 0) {
                lastBuffTick_[i] = retryTick;
                if (now - lastEmptyBuffLogTick[i] >= 15000) {
                    lastEmptyBuffLogTick[i] = now;
                    BotLog("AUTO-BUFF SKIP idx=%d slot=%d skillId=%d reason=no_player_target", i + 1, b.slot, skillId);
                }
                continue;
            }
            if (IsLocalPlayerSkillAnimBusy()) {
                // Release the monster so auto-attack stops and the current shot can finish.
                if (buffWaitStartTick_ == 0) buffWaitStartTick_ = now;
                if (now - buffWaitStartTick_ < 4000) {
                    ClearAttackLock();
                    return true;
                }
                buffWaitStartTick_ = 0;
                lastBuffTick_[i] = retryTick;
                continue;
            }
            buffWaitStartTick_ = 0;

            const int page = GetCurrentSkillPage();
            const bool cast = CastSupportSkill(b.slot, targetId);
            BotLog("AUTO-BUFF %s idx=%d slot=%d wpn=%d skillId=%d target=%s", cast ? "CAST" : "REFUSED",
                i + 1, b.slot, GetWeaponType(), skillId, targetId == GetLocalPlayerId() ? "self" : "party");
            if ((b.slot / 5) != page) SetSkillPage(page);
            if (!cast) {
                lastBuffTick_[i] = retryTick;
                continue;
            }
            supportCastTargetId_ = targetId;
            supportCastStartTick_ = now;
            lastBuffTick_[i] = now;
            lastSkillTick_ = now;
            stats.buffCount++;
            stats.statusText = std::wstring(nage::Tr(L"กำลังบัพ (ช่อง F", L"Casting Buff (F", L"施放增益 (F")) + std::to_wstring((b.slot % 5) + 1) + L")";
            return true;
        }

        // Gunner Group 2 skills (0x1DF..0x1ED, cls==1) require a target in client 0x005156CE;
        // defer without advancing lastBuffTick_ until a target is locked.
        if (cls == 1 && ps.classId == 7 && currentTargetId_ == 0 && ps.lockedTargetId == 0) {
            continue;
        }

        // Wait briefly for current shooting/attack/casting animation to finish so 0x0051EEF0/0x0051CFC0 accepts the buff/skill.
        if (IsLocalPlayerSkillAnimBusy()) {
            if (buffWaitStartTick_ == 0) buffWaitStartTick_ = now;
            if (now - buffWaitStartTick_ < 1600) {
                return true;
            }
            buffWaitStartTick_ = 0;
        } else {
            buffWaitStartTick_ = 0;
        }

        int prevPage = GetCurrentSkillPage();
        if (TriggerSkillSlot(b.slot)) {
            buffWaitStartTick_ = 0;
            buffCastHoldUntil_ = now + 700;
            if ((b.slot / 5) != prevPage) {
                savedSkillPageAfterBuff_ = prevPage;
            }
            lastBuffTick_[i] = now;
            lastSkillTick_ = now;
            stats.buffCount++;
            stats.statusText = std::wstring(nage::Tr(L"กำลังบัพ (ช่อง F", L"Casting Buff (F", L"施放增益 (F")) + std::to_wstring((b.slot % 5) + 1) + L")";
            BotLog("AUTO-BUFF idx=%d slot=%d class=%d wpn=%d skillId=%d cls=%d anim=%d",
                i + 1, b.slot, ps.classId, GetWeaponType(), skillId, cls, ps.animState);
            return true;
        }
    }
    return false;
}

// Wand attack rotation. A skill only starts when the character is idle and the target is inside its reach,
// so stop shooting first, and step in for the skills that hit around the caster (Meteor, Nova...).
bool BotEngine::TryWandSkill(const PlayerState& ps, const MonsterInfo& target, DWORD now) {
    if (ps.chatInputActive || now - lastSkillTick_ < static_cast<DWORD>(config.attackSkillIntervalMs)) return false;

    const int page = GetCurrentSkillPage();
    const int tiles = TileDistance(ps.x, ps.z, target.x, target.z);
    for (int tries = 0; tries < 5; ++tries) {
        const int s = (nextSkillCursor_ + tries) % 5;
        if (!config.attackSkillEnabled[s]) continue;
        if (wandSkipUntil_[s] != 0 && static_cast<int>(wandSkipUntil_[s] - now) > 0) continue;
        const int slot = page * 5 + s;
        bool isBuffSlot = false;
        for (const auto& b : config.buffs) isBuffSlot = isBuffSlot || (b.enabled && b.slot == slot);
        if (isBuffSlot) continue;

        const int skillId = GetHotbarSkillId(slot);
        if (skillId <= 0 || IsRangeSkillOnCooldown(skillId) || IsWandBuffActive(skillId)) continue;
        const int cls = ClassifySkill(skillId);
        if (cls != 1 && cls != 4 && cls != 6 && cls != 8 && cls != 9) continue;

        if (cls != 8 && tiles > WandSkillReach(skillId)) {
            if (cls != 6 || tiles > 8) continue; // auto-chase brings the character closer first
            if (wandApproachStart_ == 0) wandApproachStart_ = now;
            if (now - wandApproachStart_ > 3500) {
                wandApproachStart_ = 0;
                wandSkipUntil_[s] = now + 10000;
                continue;
            }
            PauseAutoAttack();
            if (!IsLocalPlayerSkillAnimBusy() && now - lastWalkTick_ >= 400) {
                WalkStepToward(ps.x, ps.z, target.x, target.z, true);
                lastWalkTick_ = now;
            }
            stats.statusText = nage::Tr(L"กำลังวิ่งเข้าหามอนสเตอร์", L"Moving to target", L"正在接近怪物");
            return true;
        }
        wandApproachStart_ = 0;

        if (IsLocalPlayerSkillAnimBusy()) {
            if (wandWaitStart_ == 0) wandWaitStart_ = now;
            if (now - wandWaitStart_ < 3000) {
                PauseAutoAttack();
                return true;
            }
            wandWaitStart_ = 0;
            wandSkipUntil_[s] = now + 3000;
            continue;
        }
        wandWaitStart_ = 0;

        const bool cast = (cls == 8) ? CastSelfBuff(slot) : CastWandAttack(slot, target.entityId);
        BotLog("WAND-SKILL %s F%d page=%d skillId=%d cls=%d tiles=%d target=%d", cast ? "CAST" : "REFUSED",
            s + 1, page + 1, skillId, cls, tiles, target.entityId);
        if (!cast) {
            wandSkipUntil_[s] = now + 3000;
            continue;
        }
        supportCastTargetId_ = (cls == 8) ? GetLocalPlayerId() : target.entityId;
        supportCastStartTick_ = now;
        lastSkillTick_ = now;
        nextSkillCursor_ = (s + 1) % 5;
        stats.statusText = std::wstring(nage::Tr(L"ใช้สกิลโจมตี (F", L"Casting Skill (F", L"施放技能 (F")) + std::to_wstring(s + 1) + L")";
        return true;
    }
    return false;
}

bool BotEngine::HasUsableAttackSkill(const PlayerState& ps) const {
    if (!config.skillOnlyMode) return false;
    const int curPage = GetCurrentSkillPage();
    for (int s = 0; s < 5; ++s) {
        if (!config.attackSkillEnabled[s]) continue;
        const int absSlot = curPage * 5 + s;
        bool isBuffSlot = false;
        for (int bi = 0; bi < 3; ++bi) {
            if (config.buffs[bi].enabled && config.buffs[bi].slot == absSlot) {
                isBuffSlot = true;
                break;
            }
        }
        if (isBuffSlot) continue;
        const int skillId = GetHotbarSkillId(absSlot);
        if (skillId <= 0) continue;
        if (ps.classId == 7 && GetGunSkillTarget(skillId) != GunSkillTarget::Default) continue;
        return true;
    }
    return false;
}

bool BotEngine::TrySkillOnlyAttack(const PlayerState& ps, const MonsterInfo& target, DWORD now) {
    PauseAutoAttack();
    HoldSupportTarget(target.entityId);
    if (ps.chatInputActive) return true;

    if (IsLocalPlayerSkillAnimBusy() || IsSkillCastPending() || IsSupportCastPending()) {
        if (wandWaitStart_ == 0) wandWaitStart_ = now;
        if (now - wandWaitStart_ < 3000) {
            stats.statusText = nage::Tr(L"ร่ายสกิลต่อเนื่อง...", L"Skill-Only casting...", L"纯技能施放中...");
            return true;
        }
        wandWaitStart_ = 0;
    } else {
        wandWaitStart_ = 0;
    }

    const DWORD cadence = 50;
    if (now - lastSkillTick_ < cadence) {
        return true;
    }

    int enabledSkillCount = 0;
    for (int k = 0; k < 5; ++k) {
        if (config.attackSkillEnabled[k]) ++enabledSkillCount;
    }

    const bool isRanged = (ps.classId == 6 || ps.classId == 7);
    const int page = GetCurrentSkillPage();
    const int tiles = TileDistance(ps.x, ps.z, target.x, target.z);
    bool anyReadyOutOfRange = false;
    bool anyRefused = false;

    for (int tries = 0; tries < 5; ++tries) {
        const int s = (nextSkillCursor_ + tries) % 5;
        if (!config.attackSkillEnabled[s]) continue;
        if (wandSkipUntil_[s] != 0 && static_cast<int>(wandSkipUntil_[s] - now) > 0) continue;
        const int absSlot = page * 5 + s;
        bool isBuffSlot = false;
        for (const auto& b : config.buffs) {
            if (b.enabled && b.slot == absSlot) {
                isBuffSlot = true;
                break;
            }
        }
        if (isBuffSlot) continue;

        const int skillId = GetHotbarSkillId(absSlot);
        if (skillId <= 0) continue;
        if (isRanged && IsRangeSkillOnCooldown(skillId)) continue;
        if (ps.classId == 6 && IsWandBuffActive(skillId)) continue;
        if (ps.classId == 7 && (IsGunnerBuffActive(skillId) || GetGunSkillTarget(skillId) != GunSkillTarget::Default)) continue;

        const int cls = ClassifySkill(skillId);
        bool outOfReach = false;
        if (cls != 8) {
            if (ps.classId == 6) {
                const int reach = WandSkillReach(skillId);
                outOfReach = (tiles > reach);
            } else if (ps.classId == 7) {
                const int skillReach = WandSkillReach(skillId);
                const float maxDist = (cls == 6) ? 3.5f : (skillReach > 0 ? static_cast<float>(skillReach) : 11.5f);
                outOfReach = (target.distFromPlayer > maxDist);
            } else {
                float maxDist = 4.5f;
                if (cls == 5 || cls == 6) {
                    maxDist = 4.0f;
                } else if (cls == 3) {
                    maxDist = 4.5f;
                } else if (cls == 1) {
                    maxDist = (ps.classId == 0) ? 4.5f : ((skillId == 0x4D) ? 6.5f : 8.5f);
                }
                outOfReach = (target.distFromPlayer > maxDist);
            }
        }
        if (outOfReach) {
            anyReadyOutOfRange = true;
            continue;
        }

        bool cast = false;
        if (cls == 8) {
            cast = CastSelfBuff(absSlot);
        } else if (ps.classId == 6) {
            cast = CastWandAttack(absSlot, target.entityId);
        } else {
            cast = CastDirectAttackSkill(absSlot, target.entityId);
        }
        BotLog("SKILL-ONLY %s F%d page=%d class=%d skillId=%d cls=%d dist=%.1f target=%d",
            cast ? "CAST" : "REFUSED", s + 1, page + 1, ps.classId, skillId, cls,
            target.distFromPlayer, target.entityId);
        if (!cast) {
            anyRefused = true;
            wandSkipUntil_[s] = now + (enabledSkillCount > 1 ? 300 : 120);
            continue;
        }

        if (IsSupportCastPending()) {
            supportCastTargetId_ = (cls == 8) ? GetLocalPlayerId() : target.entityId;
            supportCastStartTick_ = now;
        }
        lastSkillTick_ = now;
        nextSkillCursor_ = (s + 1) % 5;
        stats.statusText = std::wstring(nage::Tr(L"ใช้สกิลล้วน (F", L"Skill Only (F", L"纯技能 (F")) + std::to_wstring(s + 1) + L")";
        return true;
    }

    if (anyReadyOutOfRange || (anyRefused && target.distFromPlayer > 3.0f)) {
        if (now - lastWalkTick_ >= 350) {
            WalkStepToward(ps.x, ps.z, target.x, target.z, true);
            lastWalkTick_ = now;
        }
        stats.statusText = nage::Tr(L"กำลังวิ่งเข้าหามอนสเตอร์", L"Moving to target", L"正在接近怪物");
        return true;
    }

    PauseAutoAttack();
    HoldSupportTarget(target.entityId);
    stats.statusText = nage::Tr(L"รอคูลดาวน์สกิล...", L"Waiting skill cooldown...", L"等待技能冷却...");
    return true;
}

bool BotEngine::TryPartyAssist(const PlayerState& ps, DWORD now) {
    if (!config.partyAssistEnabled || stats.partyCount <= 0) return false;
    if (ps.dead || ps.modalOpen || ps.chatInputActive) return false;
    if (now - lastSkillTick_ < 1100) return false;
    if (IsLocalPlayerSkillAnimBusy()) return false;

    uint64_t intervalMs = static_cast<uint64_t>(config.partyAssistIntervalSec > 0 ? config.partyAssistIntervalSec : 1) * 1000ULL;
    if (lastPartyAssistTick_ != 0 && static_cast<uint64_t>(now - lastPartyAssistTick_) < intervalMs) return false;

    int skillId = GetHotbarSkillId(config.partyAssistSlot);
    if (skillId <= 0) return false;
    if ((ps.classId == 6 || ps.classId == 7) && IsRangeSkillOnCooldown(skillId)) return false;

    if (ps.classId == 7 && GetGunSkillTarget(skillId) != GunSkillTarget::Default) {
        lastPartyAssistTick_ = now;
        const int targetId = PickSupportTarget(ps, skillId);
        if (targetId == 0) return false;
        const int page = GetCurrentSkillPage();
        const bool cast = CastSupportSkill(config.partyAssistSlot, targetId);
        if ((config.partyAssistSlot / 5) != page) SetSkillPage(page);
        BotLog("PARTY-ASSIST %s slot=%d skillId=%d target=%s", cast ? "CAST" : "REFUSED",
            config.partyAssistSlot, skillId, targetId == GetLocalPlayerId() ? "self" : "party");
        if (!cast) return false;
        supportCastTargetId_ = targetId;
        supportCastStartTick_ = now;
        lastSkillTick_ = now;
        stats.partyAssistCount++;
        return true;
    }

    if ((ps.classId == 6 || ps.classId == 7) && ClassifySkill(skillId) == 8) {
        lastPartyAssistTick_ = now;
        if (IsGunnerBuffActive(skillId) || IsWandBuffActive(skillId)) return false;
        const int page = GetCurrentSkillPage();
        const bool cast = CastSelfBuff(config.partyAssistSlot);
        if ((config.partyAssistSlot / 5) != page) SetSkillPage(page);
        if (!cast) return false;
        supportCastTargetId_ = GetLocalPlayerId();
        supportCastStartTick_ = now;
        lastSkillTick_ = now;
        stats.partyAssistCount++;
        return true;
    }

    int prevPage = GetCurrentSkillPage();
    if (TriggerSkillSlot(config.partyAssistSlot)) {
        if ((config.partyAssistSlot / 5) != prevPage) {
            savedSkillPageAfterBuff_ = prevPage;
            buffCastHoldUntil_ = now + 700;
        }
        lastPartyAssistTick_ = now;
        lastSkillTick_ = now;
        stats.partyAssistCount++;
        stats.statusText = std::wstring(nage::Tr(L"ช่วยปาร์ตี้ (ช่อง F", L"Party Assist (F", L"组队辅助 (F")) + std::to_wstring((config.partyAssistSlot % 5) + 1) + L")";
        BotLog("PARTY-ASSIST slot=%d skillId=%d members=%d", config.partyAssistSlot, skillId, stats.partyCount);
        return true;
    }
    return false;
}

bool BotEngine::TryAutoRest(const PlayerState& ps, DWORD now) {
    (void)now;
    if (!config.autoRestEnabled) {
        stats.resting = false;
        return false;
    }

    int hpPct = (ps.maxHp > 0) ? static_cast<int>(static_cast<int64_t>(ps.hp) * 100 / ps.maxHp) : 100;
    int spPct = (ps.maxSp > 0) ? static_cast<int>(static_cast<int64_t>(ps.sp) * 100 / ps.maxSp) : 100;

    if (!stats.resting) {
        bool needRest = (hpPct <= config.restBelowHpPct) || (ps.maxSp > 0 && spPct <= config.restBelowSpPct);
        if (needRest && currentTargetId_ == 0) {
            stats.resting = true;
            ClearAttackLock();
            StopMoving();
            BotLog("AUTO-REST ENTER hp=%d%% sp=%d%% resume=%d%%", hpPct, spPct, config.restResumePct);
        }
    } else {
        bool recovered = (hpPct >= config.restResumePct) && (ps.maxSp == 0 || spPct >= config.restResumePct);
        if (recovered) {
            stats.resting = false;
            BotLog("AUTO-REST RESUME hp=%d%% sp=%d%%", hpPct, spPct);
        }
    }

    if (stats.resting) {
        ClearAttackLock();
        stats.targetText = L"-";
        stats.statusText = std::wstring(nage::Tr(L"พักฟื้น HP/SP (รอถึง ", L"Resting HP/SP (to ", L"恢复 HP/SP (等待至 ")) + std::to_wstring(config.restResumePct) + L"%)";
        return true;
    }
    return false;
}

bool BotEngine::TryAutoLoot(const PlayerState& ps, DWORD now) {
    if (!config.lootEnabled) return false;
    if (now - lastLootTick_ < 420) return false;

    // Update smart bag-full timer
    if (bagFullUntilTick_ != 0 && static_cast<int>(bagFullUntilTick_ - now) <= 0) {
        bagFullUntilTick_ = 0;
        stats.bagFull = false;
    }

    auto drops = ScanGroundDrops(ps.x, ps.z, config.lootRange);
    stats.nearbyDrops = static_cast<int>(drops.size());
    if (drops.empty()) return false;

    for (const auto& d : drops) {
        if (!PassesLootFilter(d)) continue;
        if (!d.isMoney && stats.bagFull) continue; // Smart Bag-Full: skip items, still loot Money!
        if (IsDropBlacklisted(d.serial, now)) continue;

        if (d.distFromPlayer <= 13.5f) {
            if (!CanActNow()) return true;
            if (!d.isMoney && d.serial == lastLootSerial_ && lastLootBagTotal_ >= 0) {
                int curBagTotal = CountInventoryItemByTblIdx(d.tblIdx);
                if (curBagTotal > lastLootBagTotal_) {
                    dropAttempts_[d.serial] = 0;
                    lastLootBagTotal_ = curBagTotal;
                }
            }
            int& tries = dropAttempts_[d.serial];
            tries++;
            if (tries > 4) {
                dropBlacklist_[d.serial] = now + 20000;
                dropAttempts_.erase(d.serial);
                if (lastLootSerial_ == d.serial) {
                    lastLootSerial_ = 0;
                    lastLootBagTotal_ = -1;
                }
                continue;
            }
            int bagBefore = d.isMoney ? -1 : CountInventoryItemByTblIdx(d.tblIdx);
            PickupResult res = PickupGroundDropEx(d);
            if (res == PickupResult::Ok) {
                if (!d.isMoney && bagBefore >= 0) {
                    lastLootSerial_ = d.serial;
                    lastLootBagTotal_ = bagBefore;
                }
                lastLootTick_ = now;
                stats.lootCount++;
                stats.statusText = stats.bagFull
                    ? (std::wstring(nage::Tr(L"เก็บเงิน (กระเป๋าเต็ม): ", L"Loot Money (Bag Full): ", L"拾取金币 (背包已满): ")) + AnsiToWideCP874(d.name))
                    : (std::wstring(nage::Tr(L"เก็บของ: ", L"Looted: ", L"拾取: ")) + AnsiToWideCP874(d.name));
                BotLog("AUTO-LOOT serial=%u item='%s' dist=%.1f", d.serial, d.name.c_str(), d.distFromPlayer);
                return true;
            } else if (res == PickupResult::InventoryFull) {
                stats.bagFull = true;
                bagFullUntilTick_ = now + 12000;
                stats.statusText = nage::Tr(L"กระเป๋าเต็ม! สลับเก็บเฉพาะเงินอัตโนมัติ", L"Bag full! Money-only mode", L"背包已满! 自动切换仅拾取金币");
                BotLog("BAG FULL detected -> Money-only fallback for 12s");
                continue;
            }
        } else if (config.walkToLoot && currentTargetId_ == 0) {
            if (now - lastWalkTick_ >= 700) {
                ClearAttackLock();
                if (WalkStepToward(ps.x, ps.z, d.x, d.z, true)) {
                    lastWalkTick_ = now;
                    stats.statusText = std::wstring(nage::Tr(L"เดินไปเก็บ: ", L"Walking to loot: ", L"前往拾取: ")) + AnsiToWideCP874(d.name);
                    return true;
                } else {
                    dropBlacklist_[d.serial] = now + 15000;
                }
            }
            return true;
        }
    }
    return false;
}

bool BotEngine::TryReturnToAnchor(const PlayerState& ps, DWORD now) {
    if (!config.useAnchor || !config.returnToAnchor) return false;
    float dist = Dist2D(ps.x, ps.z, config.anchorX, config.anchorZ);
    // Allow extra leash margin while actively finishing a locked target near the edge of the anchor radius.
    float leash = config.anchorRadius + (currentTargetId_ != 0 ? 20.0f : 10.0f);
    if (dist <= leash) return false;

    ClearAttackLock();
    currentTargetId_ = 0;
    targetEngaged_ = false;
    if (now - lastWalkTick_ >= 750) {
        WalkStepToward(ps.x, ps.z, config.anchorX, config.anchorZ, true);
        lastWalkTick_ = now;
    }
    stats.statusText = nage::Tr(L"กำลังกลับจุดศูนย์กลาง", L"Returning to anchor", L"正在返回挂机点");
    stats.targetText = L"-";
    return true;
}

void BotEngine::TickAutoHunt(const PlayerState& ps, const std::vector<OtherPlayerInfo>& players, DWORD now) {
    if (stats.warMapLocked) {
        ClearAttackLock();
        currentTargetId_ = 0;
        stats.targetText = L"-";
        stats.statusText = nage::Tr(L"ล็อกล่ามอน (แผนที่สงคราม Union Battle)", L"Hunt locked (Union Battle map)", L"打怪已锁定 (战场地图)");
        return;
    }

    if (!config.huntEnabled) {
        stats.targetText = L"-";
        stats.statusText = stats.bagFull
            ? nage::Tr(L"ช่วยเล่นมือ (กระเป๋าเต็ม: เก็บเฉพาะเงิน)", L"Manual Assist (Bag Full: Money)", L"手动辅助 (背包满: 仅拾金币)")
            : nage::Tr(L"ช่วยเล่นมือ (ปิดล่ามอน)", L"Manual Assist (Hunt OFF)", L"手动辅助 (打怪已关闭)");
        return;
    }

    // 1. Check current target status
    MonsterInfo curTarget;
    bool curAlive = (currentTargetId_ != 0) && FindEntityById(currentTargetId_, curTarget);

    if (currentTargetId_ != 0 && !curAlive) {
        if (targetEngaged_) {
            stats.kills++;
            BotLog("MONSTER KILLED id=%d (0x%08X) totalKills=%d",
                currentTargetId_, static_cast<uint32_t>(currentTargetId_), stats.kills);
        } else {
            BotLog("TARGET LOST OUT-OF-RANGE id=%d (not counted as kill)", currentTargetId_);
        }
        currentTargetId_ = 0;
        targetEngaged_ = false;
        ClearAttackLock();
        return;
    }

    const bool isRanged = (ps.classId == 6 || ps.classId == 7);
    const float engageRange = isRanged ? 26.0f : 16.0f;
    const float stuckDist = isRanged ? 11.0f : 8.0f;   // out of basic attack reach
    const float walkNudgeDist = isRanged ? 30.0f : 24.0f;
    const float skillRange = isRanged ? 26.0f : ((ps.classId == 0) ? 4.5f : 6.5f);

    if (curAlive) {
        if (curTarget.distFromPlayer <= engageRange) {
            targetEngaged_ = true;
        }
        DWORD elapsed = now - targetAcquiredTick_;
        if (elapsed > 14000 && curTarget.distFromPlayer > stuckDist) {
            float moved = Dist2D(ps.x, ps.z, targetAcquirePlayerX_, targetAcquirePlayerZ_);
            if (moved < 2.0f) {
                BotLog("STUCK ON TARGET id=%d dist=%.1f -> blacklist 15s", currentTargetId_, curTarget.distFromPlayer);
                monsterBlacklist_[currentTargetId_] = now + 15000;
                currentTargetId_ = 0;
                ClearAttackLock();
                curAlive = false;
            }
        }
    }

    // 2. Acquire nearest matching (and non-KS) monster if no target
    const bool skillOnlyActive = HasUsableAttackSkill(ps);
    float radius = config.useAnchor ? config.anchorRadius : 95.0f;
    auto monsters = ScanMonsters(ps.x, ps.z, config.anchorX, config.anchorZ, radius);
    stats.nearbyMonsters = static_cast<int>(monsters.size());

    auto isContestedByOtherPlayer = [&](const MonsterInfo& m) -> bool {
        if (!config.antiKsEnabled || players.empty()) return false;
        for (const auto& p : players) {
            if (Dist2D(p.x, p.z, m.x, m.z) < 5.0f) {
                return true;
            }
        }
        return false;
    };

    if (!curAlive) {
        for (const auto& m : monsters) {
            if (m.distFromPlayer > 36.0f) continue; // Ignore mobs flickering at ~48m render-distance edge
            if (IsMonsterBlacklisted(m.entityId, now)) continue;
            if (!PassesMonsterFilter(m.name)) continue;
            if (isContestedByOtherPlayer(m)) continue;

            currentTargetId_ = m.entityId;
            targetEngaged_ = (m.distFromPlayer <= engageRange);
            curTarget = m;
            curAlive = true;
            targetAcquiredTick_ = now;
            targetAcquirePlayerX_ = ps.x;
            targetAcquirePlayerZ_ = ps.z;
            idleSinceTick_ = now;
            if (skillOnlyActive) {
                PauseAutoAttack();
                HoldSupportTarget(m.entityId);
            } else {
                LockAndAttackMonster(m.entityId);
            }
            BotLog("TARGET ACQUIRED id=%d name='%s' dist=%.1f pos=(%.1f,%.1f)",
                m.entityId, m.name.c_str(), m.distFromPlayer, m.x, m.z);
            break;
        }
    }

    if (!curAlive) {
        stats.targetText = nage::Tr(L"ไม่พบมอนสเตอร์ที่ตรงเงื่อนไข", L"No matching monster", L"未找到符合条件的怪物");
        stats.statusText = stats.bagFull
            ? nage::Tr(L"ค้นหามอน... (กระเป๋าเต็ม)", L"Searching... (Bag Full)", L"搜索怪物... (背包已满)")
            : nage::Tr(L"กำลังค้นหามอนสเตอร์...", L"Searching for monster...", L"正在搜索怪物...");
        if (config.useAnchor && config.returnToAnchor) {
            float distAnchor = Dist2D(ps.x, ps.z, config.anchorX, config.anchorZ);
            if (distAnchor > 5.0f && (now - lastWalkTick_ >= 1200)) {
                WalkStepToward(ps.x, ps.z, config.anchorX, config.anchorZ, distAnchor > 12.0f);
                lastWalkTick_ = now;
                stats.statusText = nage::Tr(L"เดินกลับจุดเฝ้า...", L"Returning to spot...", L"返回挂机点...");
            }
        }
        return;
    }

    wchar_t tbuf[96];
    std::wstring mname = AnsiToWideCP874(curTarget.name);
    if (mname.empty()) mname = L"Monster #" + std::to_wstring(curTarget.entityId);
    _snwprintf_s(tbuf, _countof(tbuf), _TRUNCATE, L"%s (%.0fm)", mname.c_str(), curTarget.distFromPlayer);
    stats.targetText = tbuf;

    if (skillOnlyActive && TrySkillOnlyAttack(ps, curTarget, now)) return;
    if (ps.classId == 6 && TryWandSkill(ps, curTarget, now)) return;

    if (ps.autoChaseActive == 0 || ps.lockedTargetId != currentTargetId_) {
        LockAndAttackMonster(currentTargetId_);
    }

    // Let N-Age's native auto-chase walk to monsters within walkNudgeDist smoothly; only nudge with WalkStepToward
    // if genuinely far away so we never interfere with native pathing/chase!
    if (curTarget.distFromPlayer > walkNudgeDist) {
        stats.statusText = nage::Tr(L"กำลังวิ่งเข้าหามอนสเตอร์", L"Moving to target", L"正在接近怪物");
        if (now - lastWalkTick_ >= 900) {
            WalkStepToward(ps.x, ps.z, curTarget.x, curTarget.z, true);
            lastWalkTick_ = now;
        }
        return;
    }
    // The chase can still stall on a target that is out of reach; walk there ourselves instead of standing still.
    if (Dist2D(ps.x, ps.z, idleX_, idleZ_) >= 0.5f || IsLocalPlayerSkillAnimBusy()) {
        idleX_ = ps.x;
        idleZ_ = ps.z;
        idleSinceTick_ = now;
    } else if (curTarget.distFromPlayer > (isRanged ? 10.0f : 5.0f) &&
               now - idleSinceTick_ >= 1500 && now - lastWalkTick_ >= 1500) {
        const bool walked = WalkStepToward(ps.x, ps.z, curTarget.x, curTarget.z, true);
        BotLog("CHASE STALLED id=%d dist=%.1f -> walk %s", currentTargetId_, curTarget.distFromPlayer, walked ? "ok" : "failed");
        lastWalkTick_ = now;
        return;
    }
    if (curTarget.distFromPlayer > skillRange) {
        stats.statusText = nage::Tr(L"กำลังวิ่งเข้าหามอนสเตอร์", L"Moving to target", L"正在接近怪物");
        return;
    }

    stats.statusText = stats.bagFull
        ? nage::Tr(L"โจมตีมอน (กระเป๋าเต็ม)", L"Attacking (Bag Full)", L"攻击怪物 (背包已满)")
        : nage::Tr(L"กำลังโจมตีมอนสเตอร์", L"Attacking monster", L"正在攻击怪物");
    if (ps.classId != 6 && !ps.chatInputActive && (now - lastSkillTick_ >= static_cast<DWORD>(config.attackSkillIntervalMs))) {
        if (!isRanged) {
            if (IsLocalPlayerSkillAnimBusy() || IsSkillCastPending()) {
                return;
            }
        }

        if (savedSkillPageAfterBuff_ >= 0 &&
            (buffCastHoldUntil_ == 0 || static_cast<int>(buffCastHoldUntil_ - now) <= 0)) {
            SetSkillPage(savedSkillPageAfterBuff_);
            savedSkillPageAfterBuff_ = -1;
            buffCastHoldUntil_ = 0;
        }

        int curPage = GetCurrentSkillPage();

        for (int tries = 0; tries < 5; ++tries) {
            int s = (nextSkillCursor_ + tries) % 5;
            if (!config.attackSkillEnabled[s]) continue;
            int absSlot = curPage * 5 + s;

            // Avoid double-firing a slot that is already configured as an enabled buff
            bool isBuffSlot = false;
            for (int bi = 0; bi < 3; ++bi) {
                if (config.buffs[bi].enabled && config.buffs[bi].slot == absSlot) {
                    isBuffSlot = true;
                    break;
                }
            }
            if (isBuffSlot) continue;

            int skillId = GetHotbarSkillId(absSlot);
            if (skillId <= 0) continue;
            if (isRanged && IsRangeSkillOnCooldown(skillId)) continue;
            if (ps.classId == 7 && IsGunnerBuffActive(skillId)) continue;
            // Support skills in the attack rotation would land on the monster.
            if (ps.classId == 7 && GetGunSkillTarget(skillId) != GunSkillTarget::Default) continue;

            if (!isRanged) {
                int cls = ClassifySkill(skillId);
                float maxDist = 4.5f;
                if (cls == 5 || cls == 6 || cls == 8) {
                    maxDist = 4.0f;
                } else if (cls == 1) {
                    if (ps.classId == 0) maxDist = 4.5f;
                    else maxDist = (skillId == 0x4D) ? 6.5f : 9.0f;
                }
                if (curTarget.distFromPlayer > maxDist) continue;
            }

            if (TriggerSkillSlot(absSlot)) {
                lastSkillTick_ = now;
                nextSkillCursor_ = (s + 1) % 5;
                stats.statusText = std::wstring(nage::Tr(L"ใช้สกิลโจมตี (F", L"Casting Skill (F", L"施放技能 (F")) + std::to_wstring(s + 1) + L")";
                BotLog("AUTO-SKILL F%d page=%d class=%d wpn=%d skillId=%d cls=%d dist=%.1f target=%d",
                    s + 1, curPage + 1, ps.classId, GetWeaponType(), skillId,
                    ClassifySkill(skillId), curTarget.distFromPlayer, currentTargetId_);
                break;
            }
        }
    }
}

void BotEngine::TickOnMainThread() {
    DWORD now = GetTickCount();
    PlayerState ps = ReadPlayerState();
    stats.lastPlayer = ps;

    if (!ps.inWorld) {
        if (stats.running) {
            Stop(nage::Tr(L"ออกจากโลกเกมแล้ว", L"Left game world", L"已退出游戏世界"));
        }
        SetBotManagesSkillRotation(false);
        trackerInit_ = false;
        return;
    }

    // Always stabilize server 0x292F ping challenge (even when Auto-Bot is OFF)
    // to prevent false zero-tolerance VM/LAN clock-skew disconnects.
    StabilizeServerPingChallenge();
    SyncStackableItemMaxCount();

    // Auto-load per-character config upon entering world
    if (!ps.name.empty() && loadedCharName_ != ps.name) {
        loadedCharName_ = ps.name;
        config.Load(loadedCharName_);
        config.anchorX = ps.x;
        config.anchorZ = ps.z;
        startMapId_ = ps.mapId;
        ResetSessionStats();
        BotLog("CHAR ENTERED WORLD name=%s lv=%d map=%d pos=(%.1f,%.1f) HP=%d/%d SP=%d/%d money=%u",
            ps.name.c_str(), ps.level, ps.mapId, ps.x, ps.z, ps.hp, ps.maxHp, ps.sp, ps.maxSp, ps.money);
    }

    SetContinuousSkillMode(config.skillOnlyMode);
    SetBotManagesSkillRotation(stats.running && config.huntEnabled && !stats.paused && !stats.resting && HasUsableAttackSkill(ps));

    // Live telemetry always updated (even while stopped)
    stats.durability = ReadDurabilityStatus();
    auto party = ReadPartyMembers();
    stats.partyCount = static_cast<int>(party.size());
    // Hard-enforce War Map block regardless of .ini tampering
    config.blockWarMap = true;
    stats.warMapLocked = IsWarMap(ps.mapId);
    auto nearbyPlayers = ScanNearbyPlayers(ps.x, ps.z, 90.0f);
    stats.nearbyPlayers = static_cast<int>(nearbyPlayers.size());

    if (stats.pvpAlertActive && (now - lastPvpAlertTick_ > 8000)) {
        stats.pvpAlertActive = false;
    }

    if (!stats.running) {
        auto drops = ScanGroundDrops(ps.x, ps.z, config.lootRange);
        stats.nearbyDrops = static_cast<int>(drops.size());
        auto mons = ScanMonsters(ps.x, ps.z, ps.x, ps.z, config.anchorRadius);
        stats.nearbyMonsters = static_cast<int>(mons.size());
        prevHp_ = ps.hp;
        return;
    }

    // Hard-enforce stopping all bot actions on Union Battle / War Map
    if (stats.warMapLocked) {
        BotLog("WAR-MAP GUARD: Stopping active bot on map=%d", ps.mapId);
        Stop(nage::Tr(L"หยุดอัตโนมัติ (ห้ามใช้บอทในแผนที่สงคราม Union Battle)", L"Auto-stopped (War Map blocked)", L"自动停止 (战场地图禁止挂机)"));
        return;
    }

    // Update Session Farm Tracker
    UpdateSessionTracker(ps, now);

    // Safety Stop 0: Out-of-bounds / invalid coordinates guard
    if (!std::isfinite(ps.x) || !std::isfinite(ps.z) || std::abs(ps.x) > 8000.0f || std::abs(ps.z) > 8000.0f) {
        BotLog("OUT-OF-BOUNDS GUARD pos=(%.1f,%.1f) -> stopping bot", ps.x, ps.z);
        Stop(nage::Tr(L"หยุดอัตโนมัติ (พิกัดตัวละครผิดปกติ)", L"Auto-stopped (Invalid coords)", L"自动停止 (角色坐标异常)"));
        return;
    }

    // Safety Stop 1: Death
    if (ps.dead) {
        Stop(nage::Tr(L"หยุดอัตโนมัติ (ตัวละครตาย)", L"Auto-stopped (Character dead)", L"自动停止 (角色死亡)"));
        return;
    }

    // Safety Stop 2: Map changed
    if (startMapId_ != -1 && ps.mapId != startMapId_) {
        Stop(nage::Tr(L"หยุดอัตโนมัติ (เปลี่ยนแผนที่)", L"Auto-stopped (Map changed)", L"自动停止 (切换地图)"));
        return;
    }

    // Safety Stop 3: Durability Guard
    if (config.durabilityGuardEnabled && stats.durability.hasEquipped &&
        stats.durability.lowestPct <= config.durabilityMinPercent) {
        MessageBeep(MB_ICONEXCLAMATION);
        std::wstring msg = std::wstring(nage::Tr(L"หยุดอัตโนมัติ (ของใกล้พัง ", L"Auto-stopped (Low durability ", L"自动停止 (装备耐久过低 ")) + std::to_wstring(stats.durability.lowestPct) + L"%)";
        BotLog("DURABILITY GUARD TRIGGERED item='%s' dur=%d/%d (%d%% <= %d%%)",
            stats.durability.itemName.c_str(), stats.durability.curDur,
            stats.durability.maxDur, stats.durability.lowestPct, config.durabilityMinPercent);
        Stop(msg);
        return;
    }

    // Safety Guard 4: PvP / Sudden Heavy Damage Detection
    if (ps.maxHp > 0 && prevHp_ > ps.hp) {
        int dropPct = static_cast<int>((static_cast<int64_t>(prevHp_) - static_cast<int64_t>(ps.hp)) * 100 / ps.maxHp);
        bool playerClose = (!nearbyPlayers.empty() && nearbyPlayers[0].distFromPlayer <= 22.0f);
        if (dropPct >= 25 && playerClose) {
            stats.pvpAlertActive = true;
            lastPvpAlertTick_ = now;
            if (config.pvpAlertEnabled) {
                MessageBeep(MB_ICONHAND);
                BotLog("PVP/SUDDEN-DMG ALERT drop=%d%% nearPlayer='%s' dist=%.1f",
                    dropPct, nearbyPlayers[0].name.c_str(), nearbyPlayers[0].distFromPlayer);
            }
            if (config.pvpStopOnSuddenDmg) {
                prevHp_ = ps.hp;
                Stop(nage::Tr(L"หยุดฉุกเฉิน (โดนโจมตีรุนแรง/PvP)", L"Emergency stop (Heavy dmg/PvP)", L"紧急停止 (受到重击/PvP)"));
                return;
            }
        }
    }
    prevHp_ = ps.hp;

    // Modal Dialog pause
    if (ps.modalOpen) {
        stats.paused = true;
        stats.statusText = nage::Tr(L"พักชั่วคราว (มีหน้าต่างโต้ตอบเปิดอยู่)", L"Paused (Dialog open)", L"已暂停 (对话框打开中)");
        return;
    }
    stats.paused = false;

    // Low HP Emergency Stop
    if (config.safeStopLowHp && ps.maxHp > 0) {
        int hpPct = static_cast<int>(static_cast<int64_t>(ps.hp) * 100 / ps.maxHp);
        if (hpPct <= config.safeStopHpPercent) {
            MessageBeep(MB_ICONEXCLAMATION);
            Stop(nage::Tr(L"หยุดอัตโนมัติ (HP ต่ำกว่าเกณฑ์ปลอดภัย)", L"Auto-stopped (Low HP)", L"自动停止 (HP 低于安全阈值)"));
            return;
        }
    }

    PruneBlacklists(now);

    // Priority 1: Auto-Potion (HP/SP/STM)
    TryAutoPotion(ps, now);

    // Priority 2: Auto-Buff
    if (TryAutoBuff(ps, now)) {
        return;
    }

    // Priority 3: Auto-Party Assist (ESP / Support)
    if (TryPartyAssist(ps, now)) {
        return;
    }

    // Priority 4: Auto-Rest Recovery
    if (TryAutoRest(ps, now)) {
        return;
    }

    // Priority 5: Auto-Loot (with Loot Filter & Smart Bag-Full fallback)
    if (TryAutoLoot(ps, now)) {
        return;
    }

    // Priority 6: Return to Anchor if drifted too far
    if (TryReturnToAnchor(ps, now)) {
        return;
    }

    // Priority 7: Auto-Hunt (with Monster Filter, Anti-KS, War Map Lock, & Skill Rotation)
    TickAutoHunt(ps, nearbyPlayers, now);
}

} // namespace nage
