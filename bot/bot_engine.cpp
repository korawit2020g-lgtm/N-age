#include "bot_engine.h"
#include <cmath>
#include <cstdio>

namespace nage {

namespace {
float Dist2D(float x1, float z1, float x2, float z2) {
    float dx = x2 - x1;
    float dz = z2 - z1;
    return std::sqrt(dx * dx + dz * dz);
}
} // namespace

BotEngine& GetBotEngine() {
    static BotEngine instance;
    return instance;
}

void BotEngine::Start() {
    PlayerState ps = ReadPlayerState();
    if (!ps.inWorld) {
        stats.running = false;
        stats.statusText = L"กรุณาเข้าสู่โลกเกมก่อน";
        return;
    }
    if (ps.dead) {
        stats.running = false;
        stats.statusText = L"ตัวละครตายอยู่";
        return;
    }

    if (loadedCharName_ != ps.name && !ps.name.empty()) {
        loadedCharName_ = ps.name;
        config.Load(loadedCharName_);
    }

    // Set anchor automatically if uninitialized, map changed, or player started outside old anchor
    float distOldAnchor = Dist2D(ps.x, ps.z, config.anchorX, config.anchorZ);
    if (startMapId_ != ps.mapId || (config.anchorX == 0.0f && config.anchorZ == 0.0f) ||
        distOldAnchor > config.anchorRadius) {
        config.anchorX = ps.x;
        config.anchorZ = ps.z;
    }
    startMapId_ = ps.mapId;

    stats.running = true;
    stats.paused = false;
    stats.startTick = GetTickCount();
    stats.statusText = L"กำลังทำงาน...";
    currentTargetId_ = 0;
    targetAcquiredTick_ = 0;
    monsterBlacklist_.clear();
    dropBlacklist_.clear();
    dropAttempts_.clear();
    for (int i = 0; i < 3; ++i) lastBuffTick_[i] = 0;

    BotLog("BOT STARTED char=%s map=%d pos=(%.1f,%.1f) anchor=(%.1f,%.1f) r=%.0f",
        ps.name.c_str(), ps.mapId, ps.x, ps.z, config.anchorX, config.anchorZ, config.anchorRadius);
}

void BotEngine::Stop(const std::wstring& reason) {
    bool wasRunning = stats.running;
    stats.running = false;
    stats.paused = false;
    stats.statusText = reason;
    stats.targetText = L"-";
    currentTargetId_ = 0;
    if (wasRunning && IsInWorld()) {
        ClearAttackLock();
        StopMoving();
        BotLog("BOT STOPPED (kills=%d loot=%d pots=%d buffs=%d)",
            stats.kills, stats.lootCount, stats.potCount, stats.buffCount);
    }
}

void BotEngine::Toggle() {
    if (stats.running) {
        Stop(L"หยุดทำงาน");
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

bool BotEngine::TryAutoPotion(const PlayerState& ps, DWORD now) {
    if (now - lastPotTick_ < static_cast<DWORD>(config.potCooldownMs)) return false;
    if (!CanActNow()) return false;

    int hpPct = (ps.maxHp > 0) ? (ps.hp * 100 / ps.maxHp) : 100;
    int spPct = (ps.maxSp > 0) ? (ps.sp * 100 / ps.maxSp) : 100;
    int stmPct = (ps.maxStm > 0) ? (ps.stm * 100 / ps.maxStm) : 100;

    if (config.hpPotEnabled && hpPct <= config.hpPotPercent) {
        if (UseQuickSlot(config.hpPotSlot)) {
            lastPotTick_ = now;
            stats.potCount++;
            stats.statusText = L"ปั๊มยา HP (ช่อง " + std::to_wstring(config.hpPotSlot + 1) + L")";
            BotLog("AUTO-POT HP (%d/%d = %d%%) slot=%d", ps.hp, ps.maxHp, hpPct, config.hpPotSlot + 1);
            return true;
        }
    }
    if (config.spPotEnabled && spPct <= config.spPotPercent) {
        if (UseQuickSlot(config.spPotSlot)) {
            lastPotTick_ = now;
            stats.potCount++;
            stats.statusText = L"ปั๊มยา SP (ช่อง " + std::to_wstring(config.spPotSlot + 1) + L")";
            BotLog("AUTO-POT SP (%d/%d = %d%%) slot=%d", ps.sp, ps.maxSp, spPct, config.spPotSlot + 1);
            return true;
        }
    }
    if (config.stmPotEnabled && stmPct <= config.stmPotPercent) {
        if (UseQuickSlot(config.stmPotSlot)) {
            lastPotTick_ = now;
            stats.potCount++;
            stats.statusText = L"ปั๊มยา STM (ช่อง " + std::to_wstring(config.stmPotSlot + 1) + L")";
            BotLog("AUTO-POT STM (%d/%d = %d%%) slot=%d", ps.stm, ps.maxStm, stmPct, config.stmPotSlot + 1);
            return true;
        }
    }
    return false;
}

bool BotEngine::TryAutoBuff(const PlayerState& ps, DWORD now) {
    if (ps.dead || ps.modalOpen) return false;
    if (now - lastSkillTick_ < 1100) return false;

    for (int i = 0; i < 3; ++i) {
        const auto& b = config.buffs[i];
        if (!b.enabled) continue;
        DWORD intervalMs = static_cast<DWORD>(b.intervalSec) * 1000;
        if (lastBuffTick_[i] != 0 && (now - lastBuffTick_[i] < intervalMs)) continue;

        int skillId = GetHotbarSkillId(b.slot);
        if (skillId <= 0) continue;

        if (TriggerSkillSlot(b.slot)) {
            lastBuffTick_[i] = now;
            lastSkillTick_ = now;
            stats.buffCount++;
            stats.statusText = L"กำลังบัพ (ช่อง F" + std::to_wstring((b.slot % 5) + 1) + L")";
            BotLog("AUTO-BUFF idx=%d slot=%d skillId=%d", i + 1, b.slot, skillId);
            return true;
        }
    }
    return false;
}

bool BotEngine::TryAutoLoot(const PlayerState& ps, DWORD now) {
    if (!config.lootEnabled) return false;
    if (now - lastLootTick_ < 420) return false;

    auto drops = ScanGroundDrops(ps.x, ps.z, config.lootRange);
    stats.nearbyDrops = static_cast<int>(drops.size());
    if (drops.empty()) return false;

    for (const auto& d : drops) {
        if (d.isMoney && !config.lootMoney) continue;
        if (!d.isMoney && !config.lootItems) continue;
        if (IsDropBlacklisted(d.serial, now)) continue;

        // Pickup range in client is ~14 units (DAT_006c7550 / DAT_006c7954)
        if (d.distFromPlayer <= 13.5f) {
            if (!CanActNow()) return true; // wait briefly for previous packet
            int& tries = dropAttempts_[d.serial];
            tries++;
            if (tries > 4) {
                dropBlacklist_[d.serial] = now + 20000;
                dropAttempts_.erase(d.serial);
                continue;
            }
            if (PickupGroundDrop(d)) {
                lastLootTick_ = now;
                stats.lootCount++;
                stats.statusText = L"เก็บของ: " + AnsiToWideCP874(d.name);
                BotLog("AUTO-LOOT serial=%u item='%s' dist=%.1f", d.serial, d.name.c_str(), d.distFromPlayer);
                return true;
            }
        } else if (config.walkToLoot && currentTargetId_ == 0) {
            // Walk closer to loot when not currently fighting a monster
            if (now - lastWalkTick_ >= 700) {
                ClearAttackLock();
                if (WalkStepToward(ps.x, ps.z, d.x, d.z, true)) {
                    lastWalkTick_ = now;
                    stats.statusText = L"เดินไปเก็บ: " + AnsiToWideCP874(d.name);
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
    if (dist <= config.anchorRadius + 10.0f) return false;

    ClearAttackLock();
    currentTargetId_ = 0;
    if (now - lastWalkTick_ >= 750) {
        WalkStepToward(ps.x, ps.z, config.anchorX, config.anchorZ, true);
        lastWalkTick_ = now;
    }
    stats.statusText = L"กำลังกลับจุดศูนย์กลาง";
    stats.targetText = L"-";
    return true;
}

void BotEngine::TickAutoHunt(const PlayerState& ps, DWORD now) {
    if (!config.huntEnabled) {
        stats.targetText = L"-";
        stats.statusText = L"เฝ้าระวัง (ปิดล่ามอน)";
        return;
    }

    // 1. Check current target status
    MonsterInfo curTarget;
    bool curAlive = (currentTargetId_ != 0) && FindEntityById(currentTargetId_, curTarget);

    if (currentTargetId_ != 0 && !curAlive) {
        // Previous monster died or disappeared!
        stats.kills++;
        BotLog("MONSTER KILLED/CLEARED id=%d (0x%08X) totalKills=%d",
            currentTargetId_, static_cast<uint32_t>(currentTargetId_), stats.kills);
        currentTargetId_ = 0;
        ClearAttackLock();
        // Give loot a chance on next tick right away
        return;
    }

    if (curAlive) {
        // Stuck detection: if locked on same target for > 18s and still far away (> 14m), blacklist briefly
        DWORD elapsed = now - targetAcquiredTick_;
        if (elapsed > 14000 && curTarget.distFromPlayer > 14.0f) {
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

    // 2. Acquire nearest monster if no target
    float radius = config.useAnchor ? config.anchorRadius : 95.0f;
    auto monsters = ScanMonsters(ps.x, ps.z, config.anchorX, config.anchorZ, radius);
    stats.nearbyMonsters = static_cast<int>(monsters.size());

    if (!curAlive) {
        for (const auto& m : monsters) {
            if (IsMonsterBlacklisted(m.entityId, now)) continue;
            currentTargetId_ = m.entityId;
            curTarget = m;
            curAlive = true;
            targetAcquiredTick_ = now;
            targetAcquirePlayerX_ = ps.x;
            targetAcquirePlayerZ_ = ps.z;
            LockAndAttackMonster(m.entityId);
            BotLog("TARGET ACQUIRED id=%d name='%s' dist=%.1f pos=(%.1f,%.1f)",
                m.entityId, m.name.c_str(), m.distFromPlayer, m.x, m.z);
            break;
        }
    }

    if (!curAlive) {
        stats.targetText = L"ไม่พบมอนสเตอร์ในระยะ";
        stats.statusText = L"กำลังค้นหามอนสเตอร์...";
        // If drifted moderately far from anchor while idle, walk gently back toward center
        if (config.useAnchor && config.returnToAnchor) {
            float distAnchor = Dist2D(ps.x, ps.z, config.anchorX, config.anchorZ);
            if (distAnchor > 10.0f && (now - lastWalkTick_ >= 1200)) {
                WalkStepToward(ps.x, ps.z, config.anchorX, config.anchorZ, false);
                lastWalkTick_ = now;
                stats.statusText = L"เดินกลับจุดเฝ้า...";
            }
        }
        return;
    }

    // Update target readout
    wchar_t tbuf[96];
    std::wstring mname = AnsiToWideCP874(curTarget.name);
    if (mname.empty()) mname = L"Monster #" + std::to_wstring(curTarget.entityId);
    swprintf_s(tbuf, L"%s (%.0fm)", mname.c_str(), curTarget.distFromPlayer);
    stats.targetText = tbuf;

    // Keep native auto-chase lock engaged
    if (ps.autoChaseActive == 0 || ps.lockedTargetId != currentTargetId_) {
        LockAndAttackMonster(currentTargetId_);
    }

    // If out of melee/cast range, actively walk toward monster (works even when cursor is off-window!)
    if (curTarget.distFromPlayer > 14.0f) {
        stats.statusText = L"กำลังวิ่งเข้าหามอนสเตอร์";
        if (now - lastWalkTick_ >= 750) {
            WalkStepToward(ps.x, ps.z, curTarget.x, curTarget.z, true);
            lastWalkTick_ = now;
        }
        return;
    }

    // In combat range: trigger enabled attack skills (F1..F5) in rotation
    stats.statusText = L"กำลังโจมตีมอนสเตอร์";
    if (now - lastSkillTick_ >= static_cast<DWORD>(config.attackSkillIntervalMs)) {
        int curPage = GetCurrentSkillPage();

        for (int tries = 0; tries < 5; ++tries) {
            int s = (nextSkillCursor_ + tries) % 5;
            if (!config.attackSkillEnabled[s]) continue;
            int absSlot = curPage * 5 + s;
            int skillId = GetHotbarSkillId(absSlot);
            if (skillId <= 0) continue;
            if (TriggerSkillSlot(absSlot)) {
                lastSkillTick_ = now;
                nextSkillCursor_ = (s + 1) % 5;
                stats.statusText = L"ใช้สกิลโจมตี (F" + std::to_wstring(s + 1) + L")";
                BotLog("AUTO-SKILL F%d skillId=%d target=%d", s + 1, skillId, currentTargetId_);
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
            Stop(L"ออกจากโลกเกมแล้ว");
        }
        return;
    }

    // Auto-load per-character config upon entering world
    if (!ps.name.empty() && loadedCharName_ != ps.name) {
        loadedCharName_ = ps.name;
        config.Load(loadedCharName_);
        config.anchorX = ps.x;
        config.anchorZ = ps.z;
        startMapId_ = ps.mapId;
        BotLog("CHAR ENTERED WORLD name=%s lv=%d map=%d pos=(%.1f,%.1f) HP=%d/%d SP=%d/%d",
            ps.name.c_str(), ps.level, ps.mapId, ps.x, ps.z, ps.hp, ps.maxHp, ps.sp, ps.maxSp);
    }

    // Update nearby counters even when stopped so UI shows live radar info
    if (!stats.running) {
        auto drops = ScanGroundDrops(ps.x, ps.z, config.lootRange);
        stats.nearbyDrops = static_cast<int>(drops.size());
        auto mons = ScanMonsters(ps.x, ps.z, ps.x, ps.z, config.anchorRadius);
        stats.nearbyMonsters = static_cast<int>(mons.size());
        return;
    }

    // Safety stops
    if (ps.dead) {
        Stop(L"หยุดอัตโนมัติ (ตัวละครตาย)");
        return;
    }
    if (startMapId_ != -1 && ps.mapId != startMapId_) {
        Stop(L"หยุดอัตโนมัติ (เปลี่ยนแผนที่)");
        return;
    }
    if (ps.modalOpen) {
        stats.paused = true;
        stats.statusText = L"พักชั่วคราว (มีหน้าต่างโต้ตอบเปิดอยู่)";
        return;
    }
    stats.paused = false;

    if (config.safeStopLowHp && ps.maxHp > 0) {
        int hpPct = ps.hp * 100 / ps.maxHp;
        if (hpPct <= config.safeStopHpPercent) {
            Stop(L"หยุดอัตโนมัติ (HP ต่ำกว่าเกณฑ์ปลอดภัย)");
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

    // Priority 3: Auto-Loot (nearby drops immediately, or walk to drop between kills)
    if (TryAutoLoot(ps, now)) {
        return;
    }

    // Priority 4: Return to Anchor if drifted too far
    if (TryReturnToAnchor(ps, now)) {
        return;
    }

    // Priority 5: Auto-Hunt & Attack Skill Rotation
    TickAutoHunt(ps, now);
}

} // namespace nage
