#include "game_api.h"
#include "client_i18n.h"
#include <mmsystem.h>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>

#pragma comment(lib, "winmm.lib")

namespace nage {

namespace {

template <typename T>
bool SafeRead(uintptr_t address, T& outVal) {
    if (address < 0x10000) return false;
    __try {
        outVal = *reinterpret_cast<const volatile T*>(address);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

template <typename T>
bool SafeWrite(uintptr_t address, const T& val) {
    if (address < 0x10000) return false;
    __try {
        *reinterpret_cast<volatile T*>(address) = val;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCopyCString(uintptr_t address, char* dst, size_t maxLen) {
    if (address < 0x10000 || !dst || maxLen == 0) return false;
    __try {
        const char* p = reinterpret_cast<const char*>(address);
        size_t i = 0;
        for (; i < maxLen && p[i] != '\0'; ++i) {
            dst[i] = p[i];
        }
        dst[i] = '\0';
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        dst[0] = '\0';
        return false;
    }
}

bool SafeMatchBytes(uintptr_t address, const uint8_t* expected, size_t len) {
    if (address < 0x10000 || !expected || len == 0) return false;
    __try {
        const volatile uint8_t* p = reinterpret_cast<const volatile uint8_t*>(address);
        for (size_t i = 0; i < len; ++i) {
            if (p[i] != expected[i]) return false;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::string SafeReadCString(uintptr_t address, size_t maxLen = 64) {
    char buf[128] = {};
    if (maxLen >= sizeof(buf)) maxLen = sizeof(buf) - 1;
    if (!SafeCopyCString(address, buf, maxLen)) return "";
    return std::string(buf);
}

std::string GetItemTableName(int tblIdx) {
    if (tblIdx < 0 || tblIdx > 200000) return "";
    uintptr_t tablePtr = 0;
    if (!SafeRead<uintptr_t>(addr::ITEM_TABLE_PTR, tablePtr) || tablePtr < 0x10000) return "";
    uintptr_t namePtr = 0;
    if (!SafeRead<uintptr_t>(tablePtr + 4 + static_cast<uintptr_t>(tblIdx) * 0x160, namePtr) || namePtr < 0x10000) {
        return "";
    }
    return SafeReadCString(namePtr, 48);
}

// Compute 2D distance in XZ plane
float DistXZ(float x1, float z1, float x2, float z2) {
    float dx = x2 - x1;
    float dz = z2 - z1;
    return std::sqrt(dx * dx + dz * dz);
}

} // namespace

std::string GetGameDir() {
    char path[MAX_PATH] = {};
    DWORD len = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return "";
    char* slash = std::strrchr(path, '\\');
    if (!slash) return "";
    *(slash + 1) = '\0';
    return std::string(path);
}

std::wstring AnsiToWideCP874(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(874, 0, s.c_str(), -1, nullptr, 0);
    if (len <= 0) return L"";
    std::wstring out(len - 1, L'\0');
    MultiByteToWideChar(874, 0, s.c_str(), -1, &out[0], len);
    return out;
}

std::string WideToAnsiCP874(const std::wstring& s) {
    if (s.empty()) return "";
    int len = WideCharToMultiByte(874, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return "";
    std::string out(len - 1, '\0');
    WideCharToMultiByte(874, 0, s.c_str(), -1, &out[0], len, nullptr, nullptr);
    return out;
}

void BotLog(const char* fmt, ...) {
    static std::mutex s_logMutex;
    std::lock_guard<std::mutex> lock(s_logMutex);

    std::string dir = GetGameDir();
    if (dir.empty()) return;

    std::string logPath = dir + "NageBot.log";

    // Rotate/truncate log if it exceeds 2 MB
    WIN32_FILE_ATTRIBUTE_DATA fad = {};
    const char* openMode = "a";
    if (GetFileAttributesExA(logPath.c_str(), GetFileExInfoStandard, &fad)) {
        ULONGLONG fileSize = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        if (fileSize > (2ULL * 1024ULL * 1024ULL)) {
            std::string backupPath = logPath + ".1";
            if (!MoveFileExA(logPath.c_str(), backupPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                openMode = "w";
            }
        }
    }

    char rawBuf[1024] = {};
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(rawBuf, sizeof(rawBuf), _TRUNCATE, fmt, ap);
    va_end(ap);

    std::string sanitized;
    sanitized.reserve(std::strlen(rawBuf));
    for (const char* p = rawBuf; *p != '\0'; ++p) {
        unsigned char c = static_cast<unsigned char>(*p);
        if (c < 0x20) continue; // Strip \r, \n, and ASCII control chars
        sanitized.push_back(static_cast<char>(c));
    }

    FILE* f = nullptr;
    fopen_s(&f, logPath.c_str(), openMode);
    if (f) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(f, "[%02d:%02d:%02d.%03d] %s\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, sanitized.c_str());
        fclose(f);
    }
}

namespace {
bool IsOwnUseQSlotHookInstalled();
}

bool IsClientSupported() {
    // 1. Verify PE image header at fixed ImageBase 0x00400000 ('MZ' + 'PE\0\0')
    constexpr uintptr_t kImageBase = 0x00400000;
    uint16_t mzSig = 0;
    uint32_t peOffset = 0;
    uint32_t peSig = 0;
    if (!SafeRead<uint16_t>(kImageBase, mzSig) || mzSig != 0x5A4D) return false;
    if (!SafeRead<uint32_t>(kImageBase + 0x3C, peOffset) || peOffset < 0x40 || peOffset > 0x1000) return false;
    if (!SafeRead<uint32_t>(kImageBase + peOffset, peSig) || peSig != 0x00004550) return false;

    // 2. Verify multi-byte prologues across 5 key client functions (verified identical on N-Age-Play.exe & N-Age-Play.normal-192.exe)
    static const uint8_t kSigCanAct[]      = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x44, 0x53, 0x56, 0x57 };
    static const uint8_t kSigUseQSlot[]    = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x44, 0x53, 0x56, 0x57 };
    static const uint8_t kSigPickupItem[]  = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x54, 0x53, 0x56, 0x57 };
    static const uint8_t kSigPathfind[]    = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x4C, 0x53, 0x56, 0x57 };
    static const uint8_t kSigSetMove[]     = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x54, 0x53, 0x56, 0x57 };

    return SafeMatchBytes(addr::FN_CAN_ACT,          kSigCanAct,     sizeof(kSigCanAct))
        // InstallClientStabilityPatches() replaces this prologue with our own throttle hook.
        && (SafeMatchBytes(addr::FN_SEND_USE_QSLOT,  kSigUseQSlot,   sizeof(kSigUseQSlot))
            || IsOwnUseQSlotHookInstalled())
        && SafeMatchBytes(addr::FN_SEND_PICKUP_ITEM, kSigPickupItem, sizeof(kSigPickupItem))
        && SafeMatchBytes(addr::FN_PATHFIND,         kSigPathfind,   sizeof(kSigPathfind))
        && SafeMatchBytes(addr::FN_SET_MOVE_STATE,   kSigSetMove,    sizeof(kSigSetMove));
}

bool IsInWorld() {
    int st = 0;
    return SafeRead<int>(addr::GAME_STATE, st) && st == 7;
}

bool IsChatInputActive() {
    uint8_t ch = 0;
    return SafeRead<uint8_t>(addr::CHAT_INPUT_ACTIVE, ch) && ch != 0;
}

HWND GetGameHwnd() {
    HWND h = nullptr;
    SafeRead<HWND>(addr::MAIN_HWND, h);
    if (h && IsWindow(h)) return h;
    return nullptr;
}

bool CanActNow() {
    uint8_t lock = 1;
    if (!SafeRead<uint8_t>(addr::CHAT_OR_LOCK_FLAG, lock) || lock != 0) return false;
    __try {
        using FnCanAct = uint8_t(__cdecl*)();
        return reinterpret_cast<FnCanAct>(addr::FN_CAN_ACT)() != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

PlayerState ReadPlayerState() {
    PlayerState ps;
    int gs = 0;
    if (!SafeRead<int>(addr::GAME_STATE, gs) || gs != 7) {
        return ps;
    }
    ps.inWorld = true;

    uint8_t modal = 0;
    SafeRead<uint8_t>(addr::MODAL_DIALOG_OPEN, modal);
    ps.modalOpen = (modal != 0);
    ps.chatInputActive = IsChatInputActive();

    int dead = 0, sit = 0;
    SafeRead<int>(addr::LP_DEAD, dead);
    SafeRead<int>(addr::LP_SITTING, sit);
    ps.dead = (dead != 0);
    ps.sitting = (sit != 0);

    SafeRead<int>(addr::LP_ID, ps.playerId);
    SafeRead<int>(addr::LP_LEVEL, ps.level);
    SafeRead<int>(addr::CLASS_ID, ps.classId);
    SafeRead<int>(addr::CUR_HP, ps.hp);
    SafeRead<int>(addr::MAX_HP, ps.maxHp);
    SafeRead<int>(addr::CUR_SP, ps.sp);
    SafeRead<int>(addr::MAX_SP, ps.maxSp);
    SafeRead<int>(addr::CUR_STM, ps.stm);
    SafeRead<int>(addr::MAX_STM, ps.maxStm);
    SafeRead<uint32_t>(addr::LP_MONEY, ps.money);

    uint32_t expLo = 0, expHi = 0;
    SafeRead<uint32_t>(addr::LP_REM_EXP_LO, expLo);
    SafeRead<uint32_t>(addr::LP_REM_EXP_HI, expHi);
    ps.remExp = (static_cast<uint64_t>(expHi) << 32) | static_cast<uint64_t>(expLo);

    SafeRead<float>(addr::LP_POS_X, ps.x);
    SafeRead<float>(addr::LP_POS_Y, ps.y);
    SafeRead<float>(addr::LP_POS_Z, ps.z);
    SafeRead<int>(addr::LP_LOCKED_TARGET, ps.lockedTargetId);
    SafeRead<int>(addr::LP_AUTO_CHASE, ps.autoChaseActive);
    ps.name = SafeReadCString(addr::LP_NAME, 32);

    uintptr_t animPtr = 0;
    if (SafeRead<uintptr_t>(addr::LP_ANIM_PTR, animPtr) && animPtr >= 0x10000) {
        SafeRead<int>(animPtr, ps.animState);
    }

    uintptr_t mapMgr = 0;
    if (SafeRead<uintptr_t>(addr::MAP_MGR_PTR, mapMgr) && mapMgr >= 0x10000) {
        SafeRead<int>(mapMgr + 0x100, ps.mapId);
        int ind = 0;
        SafeRead<int>(mapMgr + 0x65E68, ind);
        ps.indoor = (ind != 0);
    }

    return ps;
}

DurabilityInfo ReadDurabilityStatus() {
    DurabilityInfo info;
    if (!IsInWorld()) return info;

    uintptr_t equipBase = 0;
    if (!SafeRead<uintptr_t>(addr::EQUIP_MGR + 0x360, equipBase) || equipBase < 0x10000) {
        return info;
    }
    uintptr_t tablePtr = 0;
    if (!SafeRead<uintptr_t>(addr::ITEM_TABLE_PTR, tablePtr) || tablePtr < 0x10000) {
        return info;
    }

    int lowest = 101;
    for (int i = 0; i < 9; ++i) {
        uintptr_t slotAddr = equipBase + static_cast<uintptr_t>(i) * 0x160;
        uint8_t active = 0;
        if (!SafeRead<uint8_t>(slotAddr + 0x100, active) || active == 0) continue;

        int tblIdx = -1;
        if (!SafeRead<int>(slotAddr + 0x108, tblIdx) || tblIdx < 0 || tblIdx > 200000) continue;

        uint16_t maxDur = 0;
        if (!SafeRead<uint16_t>(tablePtr + 0xA8 + static_cast<uintptr_t>(tblIdx) * 0x160, maxDur)) continue;
        if (maxDur == 0) continue; // Accessories/costumes without durability

        int curDur = 0;
        if (!SafeRead<int>(slotAddr + 0x12C, curDur)) continue;
        if (curDur < 0) curDur = 0;
        int pct = static_cast<int>(static_cast<int64_t>(curDur) * 100 / static_cast<int64_t>(maxDur));
        if (pct > 100) pct = 100;

        info.equippedCount++;
        if (pct < lowest) {
            lowest = pct;
            info.hasEquipped = true;
            info.lowestPct = pct;
            info.curDur = curDur;
            info.maxDur = static_cast<int>(maxDur);
            info.slotIndex = i;
            info.itemName = GetItemTableName(tblIdx);
        }
    }
    return info;
}

std::vector<PartyMemberInfo> ReadPartyMembers() {
    std::vector<PartyMemberInfo> out;
    if (!IsInWorld()) return out;

    int count = 0;
    if (!SafeRead<int>(addr::PARTY_MGR + 0x158, count) || count <= 0) return out;
    if (count > 7) count = 7;

    for (int i = 0; i < count; ++i) {
        uintptr_t base = addr::PARTY_MGR + static_cast<uintptr_t>(i) * 0x54;
        PartyMemberInfo m;
        m.name = SafeReadCString(base + 0x08, 20);
        SafeRead<int>(base + 0x1C, m.entityId);
        SafeRead<int>(base + 0x24, m.level);
        uint8_t dead = 0;
        SafeRead<uint8_t>(base + 0x28, dead);
        m.dead = (dead != 0);
        SafeRead<float>(base + 0x38, m.x);
        SafeRead<float>(base + 0x3C, m.z);
        if (!m.name.empty() || m.entityId != 0) {
            out.push_back(m);
        }
    }
    return out;
}

std::string GetQuickSlotItemName(int slot0to3) {
    if (slot0to3 < 0 || slot0to3 > 3) return "";
    uintptr_t slotBase = addr::QUICKSLOT_MGR + 0xE00 + static_cast<uintptr_t>(slot0to3) * 0x160;
    int active = 0;
    if (!SafeRead<int>(slotBase, active) || active == 0) return "";
    int tblIdx = -1;
    if (!SafeRead<int>(slotBase + 0x84, tblIdx) || tblIdx < 0 || tblIdx > 200000) return "";
    return GetItemTableName(tblIdx);
}

bool CanSendUseQSlotNow();
bool CanSendUseInvItemNow();

bool UseQuickSlot(int slot0to3) {
    if (slot0to3 < 0 || slot0to3 > 3) return false;
    if (!IsInWorld() || !CanActNow()) return false;

    uintptr_t slotBase = addr::QUICKSLOT_MGR + 0xE00 + static_cast<uintptr_t>(slot0to3) * 0x160;
    int active = 0;
    if (!SafeRead<int>(slotBase, active) || active == 0) return false;

    int tblIdx = -1;
    if (!SafeRead<int>(slotBase + 0x84, tblIdx) || tblIdx < 0 || tblIdx > 200000) return false;

    uintptr_t tablePtr = 0;
    if (!SafeRead<uintptr_t>(addr::ITEM_TABLE_PTR, tablePtr) || tablePtr < 0x10000) return false;
    int itemType = 0;
    if (!SafeRead<int>(tablePtr + 0x60 + static_cast<uintptr_t>(tblIdx) * 0x160, itemType)) return false;
    if (itemType == 1 || itemType == 2) return false;

    __try {
        using FnFindInv = int(__thiscall*)(void*, int);
        using FnInvSlotByte = uint8_t(__thiscall*)(void*, int);
        using FnUseQSlot = void(__cdecl*)(uint8_t);
        using FnUseInvItem = void(__cdecl*)(uint8_t);

        void* invMgr = reinterpret_cast<void*>(addr::INV_MGR);
        int invIdx = reinterpret_cast<FnFindInv>(addr::FN_INV_FIND_ITEM)(invMgr, tblIdx);
        if (invIdx < 0) {
            if (!CanSendUseQSlotNow()) return false;
            SafeWrite<int>(addr::QUICKSLOT_MGR + 0xB0, 7 + slot0to3);
            reinterpret_cast<FnUseQSlot>(addr::FN_SEND_USE_QSLOT)(static_cast<uint8_t>(slot0to3));
        } else {
            if (!CanSendUseInvItemNow()) return false;
            SafeWrite<int>(addr::INV_MGR + 0x164, invIdx);
            uint8_t slotByte = reinterpret_cast<FnInvSlotByte>(addr::FN_INV_SLOT_BYTE)(invMgr, invIdx);
            reinterpret_cast<FnUseInvItem>(addr::FN_SEND_USE_INVITEM)(slotByte);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        BotLog("Exception in UseQuickSlot(%d)", slot0to3);
        return false;
    }
}

int GetHotbarSkillId(int slot0to9) {
    if (slot0to9 < 0 || slot0to9 > 9) return -1;
    int classId = 0;
    if (!SafeRead<int>(addr::CLASS_ID, classId)) return -1;
    __try {
        using FnGetSkill = int(__thiscall*)(void*, int);
        void* skillMgr = reinterpret_cast<void*>(addr::SKILL_MGR);
        uintptr_t fnAddr = (classId == 6 || classId == 7) ? addr::FN_GET_SKILL_RANGE : addr::FN_GET_SKILL_MELEE;
        return reinterpret_cast<FnGetSkill>(fnAddr)(skillMgr, slot0to9);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

int GetCurrentSkillPage() {
    int p = 0;
    if (SafeRead<int>(addr::SKILL_CUR_PAGE, p) && p == 1) return 1;
    return 0;
}

int GetWeaponType() {
    int w = 0;
    if (!SafeRead<int>(addr::LP_WEAPON_TYPE, w)) return 0;
    return w;
}

bool IsLocalPlayerSkillAnimBusy() {
    uintptr_t animPtr = 0;
    if (!SafeRead<uintptr_t>(addr::LP_ANIM_PTR, animPtr) || animPtr < 0x10000) return false;
    int anim = 0;
    if (!SafeRead<int>(animPtr, anim)) return false;
    if (anim >= 0x0F && anim <= 0x16) return true;
    if (anim == 0x1F) return true;
    if (anim >= 0x24 && anim <= 0x59) return true;
    if (anim >= 0x10E && anim <= 0x1A7) return true;
    if (anim >= 0x1C1 && anim <= 0x2F5) return true;
    return false;
}

bool IsSkillCastPending() {
    int pendingShift = 0, pendingSkill = 0;
    if (SafeRead<int>(addr::LP_SHIFT_CAST, pendingShift) && pendingShift != 0) return true;
    if (SafeRead<int>(addr::LP_SKILL_CAST, pendingSkill) && pendingSkill != 0) return true;
    return false;
}

static int GetRangeSkillSlotIndex(int skillId) {
    if (skillId <= 0) return -1;
    __try {
        using FnRangeIdx = int(__thiscall*)(void*, int);
        int ret = reinterpret_cast<FnRangeIdx>(addr::FN_RANGE_SKILL_IDX)(
            reinterpret_cast<void*>(addr::LOCAL_PLAYER), skillId);
        int idx = ret - 1;
        if (idx < 0 || idx >= 30) return -1;
        return idx;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

bool IsRangeSkillOnCooldown(int skillId) {
    if (skillId <= 0) return false;
    int classId = 0;
    if (!SafeRead<int>(addr::CLASS_ID, classId)) return false;
    if (classId != 6 && classId != 7) return false;

    int idx = GetRangeSkillSlotIndex(skillId);
    if (idx < 0) return false;

    uintptr_t base = (classId == 6) ? addr::LP_COOLDOWN_ESP : addr::LP_COOLDOWN_GUN;
    int val = 0;
    return SafeRead<int>(base + static_cast<uintptr_t>(idx) * 4, val) && val != 0;
}

bool IsGunnerBuffActive(int skillId) {
    if (skillId <= 0) return false;
    int classId = 0;
    if (!SafeRead<int>(addr::CLASS_ID, classId) || classId != 7) return false;

    int idx = GetRangeSkillSlotIndex(skillId);
    if (idx < 0) return false;

    int val = 0;
    return SafeRead<int>(addr::LP_ACTIVE_GUN_BUFFS + static_cast<uintptr_t>(idx) * 4, val) && val != 0;
}

bool IsWandBuffActive(int skillId) {
    int classId = 0;
    if (skillId <= 0 || !SafeRead<int>(addr::CLASS_ID, classId) || classId != 6) return false;
    const int idx = GetRangeSkillSlotIndex(skillId);
    int val = 0;
    return idx >= 0 && SafeRead<int>(addr::LP_ACTIVE_ESP_BUFFS + static_cast<uintptr_t>(idx) * 4, val) && val != 0;
}

void SetSkillPage(int page0or1) {
    int page = (page0or1 == 1) ? 1 : 0;
    SafeWrite<int>(addr::SKILL_MGR + 0x78, page + 1);
    SafeWrite<int>(addr::SKILL_CUR_PAGE, page);
}

int ClassifySkill(int skillId) {
    if (skillId <= 0) return -1;
    int cls = -1;
    __try {
        using FnClassify = int(__thiscall*)(void*, int);
        cls = reinterpret_cast<FnClassify>(addr::FN_CLASSIFY_SKILL)(
            reinterpret_cast<void*>(addr::LOCAL_PLAYER), skillId);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    // Client 0x0053FF8E..0x0053FF9E groups wand buffs 0x137..0x13A together and FN_RANGE_SKILL_IDX
    // maps 0x13A -> slot 25 (EspPesAct_No=25), but 0x00522C20's switch omitted 0x13A (returns 0).
    // Handle it in C++ so we do not patch the Anti-Cheat-protected SkillClassify .text region.
    if (cls == 0 && skillId == 0x13A) {
        int wpn = GetWeaponType();
        if (wpn >= 0x14 && wpn < 0x19) return 8;
    }
    return cls;
}

bool TriggerSkillSlot(int slot0to9) {
    if (slot0to9 < 0 || slot0to9 > 9) return false;
    if (!IsInWorld()) return false;

    int classId = 0;
    if (!SafeRead<int>(addr::CLASS_ID, classId)) return false;

    int wpn = GetWeaponType();
    if (wpn == 0 || wpn == 0x0A) {
        // 0x00521CF3 & 0x0051D132: bare hands (0) or gap (0x0A) cannot cast skills
        return false;
    }

    int skillId = GetHotbarSkillId(slot0to9);
    if (skillId <= 0) return false;

    // Match N-Age-Play.exe cross-class skill filters:
    // 0x005213C5..0x005213F7: Martial (< 0x0A) blocks 0x3C..0x4E
    // 0x005216AA..0x005216DC: Brandish (0x0B..0x13) blocks 0x2D..0x36
    if (wpn < 0x0A) {
        if (skillId >= 0x3C && skillId <= 0x4E) return false;
    } else if (wpn >= 0x0B && wpn < 0x14) {
        if (skillId >= 0x2D && skillId <= 0x36) return false;
    }

    int hotbarIdx = -1;
    SafeRead<int>(addr::SKILL_HOTBAR_ARR + static_cast<uintptr_t>(slot0to9) * 4, hotbarIdx);
    SafeWrite<int>(addr::SKILL_CUR_HOTBAR, hotbarIdx);

    int page = (slot0to9 >= 5) ? 1 : 0;
    SetSkillPage(page);
    SafeWrite<int>(addr::SKILL_PAGE_SEL + static_cast<uintptr_t>(page) * 4, slot0to9 % 5);

    // Clear stale skill lock (+0x779C) for all classes so newly chosen skill loads cleanly.
    SafeWrite<int>(addr::LP_SKILL_LOCK, 0);
    SafeWrite<int>(addr::LP_SKILL_CAST, 0);

    if (wpn >= 0x14 && wpn < 0x19) {
        SafeWrite<int>(addr::LP_SKILL_ESP, skillId);
    } else if (wpn >= 0x19) {
        SafeWrite<int>(addr::LP_SKILL_GUN, skillId);
    } else if (wpn < 0x0A) {
        SafeWrite<int>(addr::LP_SKILL_MARTIAL, skillId);
    } else {
        SafeWrite<int>(addr::LP_SKILL_BRANDISH, skillId);
    }
    SafeWrite<int>(addr::LP_SKILL_CUR, skillId);
    SafeWrite<int>(addr::LP_SKILL_SLOT, slot0to9);

    SafeWrite<int>(addr::LP_SHIFT_CAST, 1);
    return true;
}

GunSkillTarget GetGunSkillTarget(int skillId) {
    if (skillId < 0x207 || skillId > 0x212) return GunSkillTarget::Default; // 0x213..0x21A (cls 8) always go to self
    switch (skillId) {
    case 0x207: case 0x208:
        return GunSkillTarget::OtherPlayer;
    case 0x20E: case 0x210: case 0x211: case 0x212:
        return GunSkillTarget::Unsupported;
    default:
        return GunSkillTarget::Self;
    }
}

int GetLocalPlayerId() {
    int id = 0;
    SafeRead<int>(addr::LP_ID, id);
    return id;
}

bool IsSupportCastPending() {
    int pending = 0;
    return SafeRead<int>(addr::LP_CAST_PENDING, pending) && pending != 0;
}

// The client picks the final target when the cast animation fires, not when it starts:
// auto-chase must stay off and the target id must stay put until then (0x0051A06C..0x0051A2B2).
void HoldSupportTarget(int targetId) {
    SafeWrite<int>(addr::LP_AUTO_CHASE, 0);
    SafeWrite<int>(addr::LP_LOCKED_TARGET, 0);
    SafeWrite<int>(addr::LP_TARGET_ID, targetId);
}

// Runs one of the client's cast functions now, so a basic attack cannot take the frame first.
// 0x0053FF30 refuses wand and gun buffs unless Shift is held; holdShift holds it for this one call only.
static bool StartCastNow(uintptr_t fn, int cls, bool holdShift, bool acceptAnimBusy = false) {
    double gt = GetClientGameTimeDouble();
    uint32_t t[2] = { 0, 0 };
    memcpy(t, &gt, sizeof(t));
    int shift = 0;
    if (holdShift) {
        if (!SafeRead<int>(addr::KEY_STATE_SHIFT, shift)) return false;
        SafeWrite<int>(addr::KEY_STATE_SHIFT, 1);
    }
    bool ok = true;
    __try {
        using FnStartCast = int(__thiscall*)(void*, int, uint32_t, uint32_t);
        reinterpret_cast<FnStartCast>(fn)(reinterpret_cast<void*>(addr::LOCAL_PLAYER), cls, t[0], t[1]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        BotLog("Exception in StartCastNow(0x%08X, %d)", static_cast<unsigned>(fn), cls);
        ok = false;
    }
    if (holdShift) SafeWrite<int>(addr::KEY_STATE_SHIFT, shift);
    return ok && (IsSupportCastPending() || (acceptAnimBusy && IsLocalPlayerSkillAnimBusy()));
}

bool CastSupportSkill(int slot0to9, int targetId) {
    if (targetId == 0 || IsSupportCastPending()) return false;
    ClearAttackLock();
    if (!TriggerSkillSlot(slot0to9)) return false;
    // TriggerSkillSlot loads the skill; drop its deferred cast, which would wait for a clicked target.
    SafeWrite<int>(addr::LP_SHIFT_CAST, 0);
    SafeWrite<int>(addr::LP_SKILL_CAST, 0);
    HoldSupportTarget(targetId);

    if (StartCastNow(addr::FN_START_CAST, 1, true)) return true;
    ClearAttackLock();
    return false;
}

bool CastSelfBuff(int slot0to9) {
    if (IsLocalPlayerSkillAnimBusy()) return false;
    ClearAttackLock();
    StopMoving();
    if (!TriggerSkillSlot(slot0to9)) return false;
    SafeWrite<int>(addr::LP_SHIFT_CAST, 0);
    SafeWrite<int>(addr::LP_CAST_PENDING, 0);
    const bool ok = StartCastNow(addr::FN_START_CAST, 8, true);
    if (!ok) ClearAttackLock();
    return ok;
}

int WandSkillReach(int skillId) {
    if (ClassifySkill(skillId) == 6) return 3; // hits around the caster; 0x00520105 only takes targets closer than 4
    __try {
        using FnReach = int(__thiscall*)(void*, int);
        return reinterpret_cast<FnReach>(addr::FN_SKILL_REACH)(reinterpret_cast<void*>(addr::LOCAL_PLAYER), skillId);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// Same rounding as the client's own range check (0x005EC410).
int TileDistance(float x1, float z1, float x2, float z2) {
    const int dx = static_cast<int>(x1) - static_cast<int>(x2);
    const int dz = static_cast<int>(z1) - static_cast<int>(z2);
    return static_cast<int>(std::sqrt(static_cast<double>(dx) * dx + static_cast<double>(dz) * dz));
}

void PauseAutoAttack() {
    SafeWrite<int>(addr::LP_AUTO_CHASE, 0);
    SafeWrite<int>(addr::LP_LOCKED_TARGET, 0);
    SafeWrite<int>(addr::LP_HAS_TARGET, 0);
}

bool CastWandAttack(int slot0to9, int targetId) {
    if (targetId == 0 || IsLocalPlayerSkillAnimBusy()) return false;
    const int cls = ClassifySkill(GetHotbarSkillId(slot0to9));
    const bool area = (cls == 4 || cls == 6 || cls == 9);
    if (!area && cls != 1) return false;
    PauseAutoAttack();
    StopMoving();
    if (!TriggerSkillSlot(slot0to9)) return false;
    SafeWrite<int>(addr::LP_SHIFT_CAST, 0);
    SafeWrite<int>(addr::LP_CAST_PENDING, 0);
    HoldSupportTarget(targetId);
    SafeWrite<int>(addr::LP_SKILL_TARGET, area ? 1 : 0); // marks the hit as a multi-target one (0x00519F3B)
    const bool ok = StartCastNow(area ? addr::FN_START_AREA_CAST : addr::FN_START_CAST, cls, false);
    if (!ok) ClearAttackLock();
    return ok;
}

bool CastDirectAttackSkill(int slot0to9, int targetId, int* outCls) {
    if (targetId == 0 || IsLocalPlayerSkillAnimBusy()) return false;
    const int skillId = GetHotbarSkillId(slot0to9);
    if (skillId <= 0) return false;
    const int cls = ClassifySkill(skillId);
    if (outCls) *outCls = cls;
    const bool area = (cls == 3 || cls == 4 || cls == 5 || cls == 6 || cls == 9);
    if (!area && cls != 1) return false;
    PauseAutoAttack();
    StopMoving();
    if (!TriggerSkillSlot(slot0to9)) return false;
    SafeWrite<int>(addr::LP_SHIFT_CAST, 0);
    SafeWrite<int>(addr::LP_CAST_PENDING, 0);
    HoldSupportTarget(targetId);
    SafeWrite<int>(addr::LP_SKILL_TARGET, area ? 1 : 0);
    const bool ok = StartCastNow(area ? addr::FN_START_AREA_CAST : addr::FN_START_CAST, cls, false, true);
    if (ok) return true;
    if (cls == 5) {
        PauseAutoAttack();
        HoldSupportTarget(targetId);
        if (TriggerSkillSlot(slot0to9)) return true;
    }
    PauseAutoAttack();
    return false;
}

static bool ReadMonsterAt(int i, float playerX, float playerZ, float anchorX, float anchorZ, MonsterInfo& out) {
    uintptr_t base = addr::ENTITY_BASE + static_cast<uintptr_t>(i) * addr::ENTITY_STRIDE;

    int active = 0, entityId = 0, entityType = 0, dead = 0, hidden = 0, npcRole = 0;
    if (!SafeRead<int>(base + 0x2D0, active) || active == 0) return false;
    if (!SafeRead<int>(base + 0x2D4, entityId) || entityId == 0) return false;
    uint32_t uId = static_cast<uint32_t>(entityId);
    if (uId == 0xC37B || uId == 0xC357 || uId == 0xC35C) return false;
    if (uId >= 90001u && uId <= 99999u && (uId % 5u == 3u)) return false;

    if (!SafeRead<int>(base + 0x3158, dead) || dead != 0) return false;
    if (!SafeRead<int>(base + 0x6E7C, hidden) || hidden != 0) return false;
    if (!SafeRead<int>(base + 0x7164, npcRole) || npcRole != 0) return false;
    if (!SafeRead<int>(base + 0x328, entityType)) return false;
    if (entityType <= 4 || entityType == 0x29 || entityType == 0x2A) return false;

    // Do NOT reject anim == 0x0D: N-Age-Play.exe (0x0059AE00) also sets anim=0x0D on heavy-hit/knockback
    // while dead (+0x3158) is still 0. Rely on dead != 0 at +0x3158 above.

    float ex = 0, ey = 0, ez = 0;
    if (!SafeRead<float>(base + 0x32C, ex) ||
        !SafeRead<float>(base + 0x330, ey) ||
        !SafeRead<float>(base + 0x334, ez)) return false;

    if (!std::isfinite(ex) || !std::isfinite(ez)) return false;

    out.index = i;
    out.entityId = entityId;
    out.entityType = entityType;
    out.x = ex;
    out.y = ey;
    out.z = ez;
    out.distFromPlayer = DistXZ(playerX, playerZ, ex, ez);
    out.distFromAnchor = DistXZ(anchorX, anchorZ, ex, ez);
    out.name = SafeReadCString(base + 0x2620, 32);
    return true;
}

std::vector<MonsterInfo> ScanMonsters(float playerX, float playerZ, float anchorX, float anchorZ, float maxAnchorRadius) {
    std::vector<MonsterInfo> result;
    int count = 0;
    if (!SafeRead<int>(addr::ENTITY_COUNT, count) || count <= 0) return result;
    if (count > 512) count = 512;

    for (int i = 0; i < count; ++i) {
        MonsterInfo m;
        if (!ReadMonsterAt(i, playerX, playerZ, anchorX, anchorZ, m)) continue;
        if (maxAnchorRadius > 0.0f && m.distFromAnchor > maxAnchorRadius) continue;
        result.push_back(m);
    }

    std::sort(result.begin(), result.end(), [](const MonsterInfo& a, const MonsterInfo& b) {
        return a.distFromPlayer < b.distFromPlayer;
    });
    return result;
}

std::vector<OtherPlayerInfo> ScanNearbyPlayers(float playerX, float playerZ, float maxDist) {
    std::vector<OtherPlayerInfo> result;
    int count = 0;
    if (!SafeRead<int>(addr::ENTITY_COUNT, count) || count <= 0) return result;
    if (count > 512) count = 512;

    int localId = 0;
    SafeRead<int>(addr::LP_ID, localId);

    for (int i = 0; i < count; ++i) {
        uintptr_t base = addr::ENTITY_BASE + static_cast<uintptr_t>(i) * addr::ENTITY_STRIDE;
        int active = 0, entityId = 0, entityType = 0, dead = 0, hidden = 0;
        if (!SafeRead<int>(base + 0x2D0, active) || active == 0) continue;
        if (!SafeRead<int>(base + 0x2D4, entityId) || entityId == 0 || entityId == localId) continue;
        if (!SafeRead<int>(base + 0x328, entityType) || entityType < 0 || entityType > 4) continue;
        if (!SafeRead<int>(base + 0x3158, dead) || dead != 0) continue;
        if (!SafeRead<int>(base + 0x6E7C, hidden) || hidden != 0) continue;

        float ex = 0, ez = 0;
        if (!SafeRead<float>(base + 0x32C, ex) || !SafeRead<float>(base + 0x334, ez)) continue;
        if (!std::isfinite(ex) || !std::isfinite(ez)) continue;

        float d = DistXZ(playerX, playerZ, ex, ez);
        if (maxDist > 0.0f && d > maxDist) continue;

        OtherPlayerInfo p;
        p.index = i;
        p.entityId = entityId;
        p.x = ex;
        p.z = ez;
        p.distFromPlayer = d;
        p.name = SafeReadCString(base + 0x2620, 32);
        result.push_back(p);
    }

    std::sort(result.begin(), result.end(), [](const OtherPlayerInfo& a, const OtherPlayerInfo& b) {
        return a.distFromPlayer < b.distFromPlayer;
    });
    return result;
}

bool FindEntityById(int entityId, MonsterInfo& outInfo) {
    if (entityId == 0) return false;
    int count = 0;
    if (!SafeRead<int>(addr::ENTITY_COUNT, count) || count <= 0) return false;
    if (count > 512) count = 512;

    float px = 0, pz = 0;
    SafeRead<float>(addr::LP_POS_X, px);
    SafeRead<float>(addr::LP_POS_Z, pz);

    for (int i = 0; i < count; ++i) {
        uintptr_t base = addr::ENTITY_BASE + static_cast<uintptr_t>(i) * addr::ENTITY_STRIDE;
        int id = 0;
        if (SafeRead<int>(base + 0x2D4, id) && id == entityId) {
            return ReadMonsterAt(i, px, pz, px, pz, outInfo);
        }
    }
    return false;
}

void LockAndAttackMonster(int entityId) {
    if (entityId == 0) return;
    SafeWrite<uint8_t>(addr::AUTO_ATTACK_OPT, 1);
    SafeWrite<int>(addr::LP_TARGET_ID, entityId);
    SafeWrite<int>(addr::LP_LOCKED_TARGET, entityId);
    SafeWrite<int>(addr::LP_HAS_TARGET, 1);
    SafeWrite<int>(addr::LP_CHASE_FLAGS1, 0);
    SafeWrite<int>(addr::LP_CHASE_FLAGS2, 0);
    SafeWrite<int>(addr::LP_AUTO_CHASE, 1);
}

void ClearAttackLock() {
    SafeWrite<int>(addr::LP_AUTO_CHASE, 0);
    SafeWrite<int>(addr::LP_CHASE_FLAGS1, 0);
    SafeWrite<int>(addr::LP_CHASE_FLAGS2, 0);
    SafeWrite<int>(addr::LP_SHIFT_CAST, 0);
    SafeWrite<int>(addr::LP_SKILL_CAST, 0);
    SafeWrite<int>(addr::LP_SKILL_TARGET, 0);
    SafeWrite<int>(addr::LP_HAS_TARGET, 0);
    SafeWrite<int>(addr::LP_LOCKED_TARGET, 0);
    SafeWrite<int>(addr::LP_TARGET_ID, 0);
}

// Read the EXACT client frame-clock double at 0x02EB0130 (DAT_02eb0130/DAT_02eb0134).
// functions-0014.c:5149 passes this exact double into FUN_00516760, which computes:
//   dt = *(double*)0x02EB0130 - *(double*)(LOCAL_PLAYER + 0x7358)
// Passing anything on a different epoch (e.g. 0.0 or time-since-launch) causes dt = ~uptimeSeconds (~188,000s)
// and teleports the character off-map (-265000, -265000)!
double GetClientGameTimeDouble() {
    double gt = 0.0;
    if (SafeRead<double>(addr::GAME_CLOCK_DOUBLE, gt) && std::isfinite(gt) && gt > 0.0) {
        return gt;
    }
    return static_cast<double>(static_cast<float>(timeGetTime()) * 0.001f);
}

void StopMoving() {
    SafeWrite<int>(addr::LP_MOVE_ACTIVE, 0);
    SafeWrite<int>(addr::LP_RUN_ACTIVE, 0);
    SafeWrite<int>(addr::WALK_DEST_ACTIVE, 0);
    double gt = GetClientGameTimeDouble();
    uint32_t tLo = 0, tHi = 0;
    std::memcpy(&tLo, &gt, 4);
    std::memcpy(&tHi, reinterpret_cast<const char*>(&gt) + 4, 4);
    __try {
        using FnSetMove = void(__thiscall*)(void*, int, int, uint32_t, uint32_t, uint32_t);
        reinterpret_cast<FnSetMove>(addr::FN_SET_MOVE_STATE)(
            reinterpret_cast<void*>(addr::LOCAL_PLAYER), 1, 0, 0, tLo, tHi);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool WalkStepToward(float curX, float curZ, float destX, float destZ, bool preferRun) {
    if (!IsInWorld()) return false;
    if (!std::isfinite(curX) || !std::isfinite(curZ) || !std::isfinite(destX) || !std::isfinite(destZ)) return false;
    if (std::abs(curX) > 8000.0f || std::abs(curZ) > 8000.0f) return false;

    uintptr_t pathMgr = 0;
    if (!SafeRead<uintptr_t>(addr::PATH_MGR_PTR, pathMgr) || pathMgr < 0x10000) return false;

    float dxAll = destX - curX;
    float dzAll = destZ - curZ;
    float dist = std::sqrt(dxAll * dxAll + dzAll * dzAll);
    if (dist < 1.5f) return false;

    float stepX = destX;
    float stepZ = destZ;
    if (dist > 45.0f) {
        float scale = 45.0f / dist;
        stepX = curX + dxAll * scale;
        stepZ = curZ + dzAll * scale;
    }

    __try {
        using FnPathfind = int(__thiscall*)(void*, float, float, float, float);
        using FnPathNext = void*(__fastcall*)(void*);
        using FnPathCoord = float(__fastcall*)(void*);
        using FnSetMove = void(__thiscall*)(void*, int, int, uint32_t, uint32_t, uint32_t);

        int ok = reinterpret_cast<FnPathfind>(addr::FN_PATHFIND)(
            reinterpret_cast<void*>(pathMgr), curX, curZ, stepX, stepZ);
        float chosenX = stepX, chosenZ = stepZ;
        if (ok == 0) {
            // Try shorter/angled fallback points around buildings or fences (consistent detour side to avoid ping-pong)
            static int s_altSign = 1;
            const float angles[5] = { 0.0f, 0.785398f * s_altSign, 1.570796f * s_altSign, -0.785398f * s_altSign, -1.570796f * s_altSign };
            float baseAng = std::atan2(dzAll, dxAll);
            float tryLens[2] = { std::min(dist, 20.0f), std::min(dist, 10.0f) };
            for (int l = 0; l < 2 && ok == 0; ++l) {
                for (int a = 0; a < 5 && ok == 0; ++a) {
                    float tx = curX + std::cos(baseAng + angles[a]) * tryLens[l];
                    float tz = curZ + std::sin(baseAng + angles[a]) * tryLens[l];
                    ok = reinterpret_cast<FnPathfind>(addr::FN_PATHFIND)(
                        reinterpret_cast<void*>(pathMgr), curX, curZ, tx, tz);
                    if (ok != 0) {
                        chosenX = tx;
                        chosenZ = tz;
                        if (a >= 3) s_altSign = -s_altSign; // stick with whichever side actually succeeded!
                    }
                }
            }
            if (ok == 0) s_altSign = -s_altSign;
        }
        if (ok == 0) {
            static DWORD s_lastFailLog = 0;
            DWORD now = GetTickCount();
            if (now - s_lastFailLog > 3000) {
                s_lastFailLog = now;
                BotLog("WALK pathfind failed cur=(%.1f,%.1f) dst=(%.1f,%.1f)", curX, curZ, destX, destZ);
            }
            return false;
        }

        float curY = 0.0f;
        SafeRead<float>(addr::LP_POS_Y, curY);
        SafeWrite<float>(addr::WALK_DEST_X, chosenX);
        SafeWrite<float>(addr::WALK_DEST_Y, curY);
        SafeWrite<float>(addr::WALK_DEST_Z, chosenZ);
        SafeWrite<int>(addr::WALK_DEST_ACTIVE, 1);

        void* node = reinterpret_cast<FnPathNext>(addr::FN_PATH_NEXT)(reinterpret_cast<void*>(pathMgr));
        if (!node) return false;
        float wx = reinterpret_cast<FnPathCoord>(addr::FN_PATH_GET_X)(reinterpret_cast<void*>(pathMgr));
        float wz = reinterpret_cast<FnPathCoord>(addr::FN_PATH_GET_Z)(reinterpret_cast<void*>(pathMgr));
        if (!std::isfinite(wx) || !std::isfinite(wz)) return false;
        if (DistXZ(curX, curZ, wx, wz) > 35.0f) return false;

        uintptr_t mapMgr = 0;
        if (SafeRead<uintptr_t>(addr::MAP_MGR_PTR, mapMgr) && mapMgr >= 0x10000) {
            int gridW = 0, gridH = 0;
            if (SafeRead<int>(mapMgr + 0x8F7D8, gridW) && SafeRead<int>(mapMgr + 0x8F7DC, gridH) &&
                gridW > 0 && gridW <= 4096 && gridH > 0 && gridH <= 4096) {
                int iwx = static_cast<int>(wx);
                int iwz = static_cast<int>(wz);
                if (iwx >= 0 && iwx < gridW && iwz >= 0 && iwz < gridH) {
                    int tileIdx = iwz * gridW + iwx;
                    SafeWrite<int>(addr::LOCAL_PLAYER + 0x76BC, tileIdx);
                }
            }
        }

        float dx = curX - wx;
        float dz = curZ - wz;
        float rad = std::atan2(dx, dz);
        float deg = rad * (180.0f / 3.14159265f);
        int degInt = (static_cast<int>(deg) % 360 + 360) % 360;
        int dirIdx = static_cast<int>(degInt / 11.25f) & 31;

        SafeWrite<float>(addr::LOCAL_PLAYER + 0x30BC, static_cast<float>(degInt));
        SafeWrite<float>(addr::LOCAL_PLAYER + 0x30B8, static_cast<float>(degInt));
        SafeWrite<float>(addr::LOCAL_PLAYER + 0x30C0, 0.0f);
        SafeWrite<int>(addr::LOCAL_PLAYER + 0x324, dirIdx);
        SafeWrite<int>(addr::LOCAL_PLAYER + 0x30B4, 0);
        SafeWrite<float>(addr::LOCAL_PLAYER + 0x76C4, wx);
        SafeWrite<float>(addr::LOCAL_PLAYER + 0x76C8, curY);
        SafeWrite<float>(addr::LOCAL_PLAYER + 0x76CC, wz);
        SafeWrite<float>(addr::LOCAL_PLAYER + 0x76D0, curX);
        SafeWrite<float>(addr::LOCAL_PLAYER + 0x76D4, curY);
        SafeWrite<float>(addr::LOCAL_PLAYER + 0x76D8, curZ);
        SafeWrite<float>(addr::LOCAL_PLAYER + 0x76DC, wx);
        SafeWrite<float>(addr::LOCAL_PLAYER + 0x76E0, curY);
        SafeWrite<float>(addr::LOCAL_PLAYER + 0x76E4, wz);

        using FnUpdateHeading = void(__fastcall*)(void*);
        reinterpret_cast<FnUpdateHeading>(addr::FN_UPDATE_HEADING)(
            reinterpret_cast<void*>(addr::LOCAL_PLAYER));

        int stm = 0;
        uint8_t runOpt = 0;
        SafeRead<int>(addr::CUR_STM, stm);
        SafeRead<uint8_t>(addr::RUN_MODE_OPT, runOpt);
        bool doRun = preferRun && (stm > 0) && (runOpt != 0);

        SafeWrite<int>(addr::LP_MOVE_ACTIVE, 1);
        SafeWrite<int>(addr::LP_RUN_ACTIVE, doRun ? 1 : 0);
        SafeWrite<int>(addr::LOCAL_PLAYER + 0x76B8, doRun ? 1 : 0);

        // CRITICAL: Always compute the live game-loop clock double (timeGetTime() - pauseOffset) * 0.001f
        // Never read LOCAL_PLAYER + 0x7298 directly, because it is 0.0 before the player's first manual walk
        // and passing 0.0 causes dt = uptimeSeconds (~180,000s), flinging the character off-map!
        double gt = GetClientGameTimeDouble();
        uint32_t tLo = 0, tHi = 0;
        std::memcpy(&tLo, &gt, 4);
        std::memcpy(&tHi, reinterpret_cast<const char*>(&gt) + 4, 4);
        SafeWrite<uint32_t>(addr::LOCAL_PLAYER + 0x7298, tLo);
        SafeWrite<uint32_t>(addr::LOCAL_PLAYER + 0x729C, tHi);
        SafeWrite<uint32_t>(addr::LOCAL_PLAYER + 0x7260, tLo);
        SafeWrite<uint32_t>(addr::LOCAL_PLAYER + 0x7264, tHi);

        float speed = doRun ? 2.0f : 1.0f;
        uint32_t speedBits = 0;
        std::memcpy(&speedBits, &speed, sizeof(speedBits));

        reinterpret_cast<FnSetMove>(addr::FN_SET_MOVE_STATE)(
            reinterpret_cast<void*>(addr::LOCAL_PLAYER),
            doRun ? 0x17 : 0x16, 0, speedBits, tLo, tHi);

        static DWORD s_lastOkLog = 0;
        DWORD now = GetTickCount();
        if (now - s_lastOkLog > 2500) {
            s_lastOkLog = now;
            float fx = 0, fz = 0;
            SafeRead<float>(addr::LOCAL_PLAYER + 0x318, fx);
            SafeRead<float>(addr::LOCAL_PLAYER + 0x320, fz);
            BotLog("WALK ok cur=(%.1f,%.1f) wp=(%.1f,%.1f) deg=%d fwd=(%.2f,%.2f) gt=%.2f run=%d",
                   curX, curZ, wx, wz, degInt, fx, fz, gt, doRun ? 1 : 0);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        BotLog("Exception in WalkStepToward");
        return false;
    }
}

std::vector<GroundDropInfo> ScanGroundDrops(float playerX, float playerZ, float maxDist) {
    std::vector<GroundDropInfo> result;
    int count = 0;
    if (!SafeRead<int>(addr::DROP_COUNT, count) || count <= 0) return result;
    if (count > 2000) count = 2000;

    uintptr_t tablePtr = 0;
    if (!SafeRead<uintptr_t>(addr::ITEM_TABLE_PTR, tablePtr) || tablePtr < 0x10000) return result;

    for (int i = 0; i < count; ++i) {
        uintptr_t itemPtr = addr::DROP_BASE + static_cast<uintptr_t>(i) * addr::DROP_STRIDE;
        int active = 0;
        uint8_t hidden = 1;
        if (!SafeRead<int>(itemPtr + 0x00, active) || active == 0) continue;
        if (!SafeRead<uint8_t>(itemPtr + 0xB4, hidden) || hidden != 0) continue;

        float ix = 0, iy = 0, iz = 0;
        if (!SafeRead<float>(itemPtr + 0x5C, ix) ||
            !SafeRead<float>(itemPtr + 0x60, iy) ||
            !SafeRead<float>(itemPtr + 0x64, iz)) continue;

        float dist = DistXZ(playerX, playerZ, ix, iz);
        if (maxDist > 0.0f && dist > maxDist) continue;

        int tblIdx = -1;
        if (!SafeRead<int>(itemPtr + 0x78, tblIdx) || tblIdx < 0 || tblIdx > 200000) continue;

        uintptr_t rowPtr = tablePtr + static_cast<uintptr_t>(tblIdx) * 0x160;
        uint16_t itemId = 0;
        if (!SafeRead<uint16_t>(rowPtr, itemId)) continue;

        if ((itemId >= 0xA029 && itemId <= 0xA03A) || itemId == 0xA223) continue;

        GroundDropInfo d;
        d.index = i;
        d.rawPtr = itemPtr;
        d.tblIdx = tblIdx;
        d.itemId = itemId;
        SafeRead<int>(rowPtr + 0x60, d.itemType);
        SafeRead<int>(rowPtr + 0xA0, d.itemPrice);
        SafeRead<uint16_t>(rowPtr + 0xA8, d.maxDur);
        SafeRead<uint32_t>(itemPtr + 0xBC, d.serial);
        SafeRead<uint32_t>(itemPtr + 0xC0, d.moneyAmt);
        SafeRead<uint32_t>(itemPtr + 0xC4, d.extraParam);
        d.isMoney = (itemId == 0xAFC9);
        d.x = ix;
        d.y = iy;
        d.z = iz;
        d.distFromPlayer = dist;
        if (d.isMoney) {
            char buf[48];
            sprintf_s(buf, "%u Money", d.moneyAmt);
            d.name = buf;
        } else {
            d.name = GetItemTableName(tblIdx);
            if (d.name.empty()) {
                char buf[32];
                sprintf_s(buf, "Item #%u", itemId);
                d.name = buf;
            }
        }
        result.push_back(d);
    }

    std::sort(result.begin(), result.end(), [](const GroundDropInfo& a, const GroundDropInfo& b) {
        return a.distFromPlayer < b.distFromPlayer;
    });
    return result;
}

PickupResult PickupGroundDropEx(const GroundDropInfo& drop) {
    if (!IsInWorld() || !CanActNow()) return PickupResult::Failed;
    if (drop.rawPtr < 0x10000) return PickupResult::Failed;

    int active = 0;
    uint8_t hidden = 1;
    if (!SafeRead<int>(drop.rawPtr + 0x00, active) || active == 0) return PickupResult::Failed;
    if (!SafeRead<uint8_t>(drop.rawPtr + 0xB4, hidden) || hidden != 0) return PickupResult::Failed;

    __try {
        SafeWrite<uintptr_t>(addr::PICKUP_ITEM_PTR, drop.rawPtr);

        if (drop.isMoney) {
            using FnSendMoney = void(__cdecl*)(uint32_t, uint32_t);
            reinterpret_cast<FnSendMoney>(addr::FN_SEND_PICKUP_MONEY)(drop.serial, drop.moneyAmt);
            return PickupResult::Ok;
        } else {
            using FnFindFree = int(__thiscall*)(void*, int, int);
            using FnSendPickup = void(__cdecl*)(uint16_t, uint32_t, uint8_t, uint32_t);

            void* invMgr = reinterpret_cast<void*>(addr::INV_MGR);
            int freeSlot = reinterpret_cast<FnFindFree>(addr::FN_INV_FIND_FREE)(invMgr, drop.tblIdx, 1);
            if (freeSlot == -999 || freeSlot < 0) {
                return PickupResult::InventoryFull;
            }
            SafeWrite<int>(addr::INV_MGR + 0x180, drop.tblIdx);
            reinterpret_cast<FnSendPickup>(addr::FN_SEND_PICKUP_ITEM)(
                drop.itemId, drop.extraParam, static_cast<uint8_t>(freeSlot), drop.serial);
            return PickupResult::Ok;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        BotLog("Exception in PickupGroundDropEx(serial=%u)", drop.serial);
        return PickupResult::Failed;
    }
}

bool PickupGroundDrop(const GroundDropInfo& drop) {
    return PickupGroundDropEx(drop) == PickupResult::Ok;
}

void StabilizeServerPingChallenge() {
    // map_server (0x0047663F) verifies: (challengeSentTick + D) > serverNow -> instant disconnect!
    // Because it has 0ms tolerance, on LAN (<1ms RTT) + 15.625ms Windows tick granularity / VM clock drift,
    // replying at client's D+1ms frequently arrives 1..20ms "early" on the server's clock and kicks the player.
    // Adding +250ms padding to the client's reply wait eliminates false disconnects on all 31 maps
    // while remaining >26 seconds under the 30,000ms TIME OUT limit.
    static uint32_t s_lastPaddedStart = 0;
    static bool s_paddedCurrent = false;

    uint32_t active = 0;
    if (!SafeRead<uint32_t>(addr::PING_CHALLENGE_ACTIVE, active) || active == 0) {
        s_paddedCurrent = false;
        return;
    }

    uint32_t startTick = 0, delay = 0;
    if (!SafeRead<uint32_t>(addr::PING_CHALLENGE_START, startTick) ||
        !SafeRead<uint32_t>(addr::PING_CHALLENGE_DELAY, delay)) {
        return;
    }

    if (!s_paddedCurrent || startTick != s_lastPaddedStart) {
        if (delay >= 500 && delay <= 10000) {
            SafeWrite<uint32_t>(addr::PING_CHALLENGE_DELAY, delay + 250);
        }
        s_lastPaddedStart = startTick;
        s_paddedCurrent = true;
    }
}

namespace {

bool g_findItemPatched = false;
uint8_t g_origFindItemBytes[6] = {};

bool g_boxTooltipPatched = false;
uint8_t g_origBoxTooltipBytes[24] = {};

// Anti-flood throttle for rapid potion/food usage (agent_server.exe @ 0x00410B09 disconnects
// on >=30 consecutive identical packets averaging <100ms/packet -> "Warning same msg over cnt!!").
// Throttling SendUseQSlot (0x00603810) and SendUseInvItem (0x00603850) to >=150ms prevents
// rapid potion spamming from ever tripping agent_server's flood kick while keeping 6.67 uses/sec.
bool g_useQSlotPatched = false;
uint8_t g_origUseQSlotBytes[6] = {};
uint8_t* g_useQSlotTrampoline = nullptr;
DWORD g_lastUseQSlotTick = 0;

bool g_useInvItemPatched = false;
uint8_t g_origUseInvItemBytes[6] = {};
uint8_t* g_useInvItemTrampoline = nullptr;
DWORD g_lastUseInvItemTick = 0;

constexpr DWORD MIN_USE_ITEM_INTERVAL_MS = 150;

std::atomic<bool> g_botRunningHoverBypass{ false };

bool g_hover515167Patched = false;
uint8_t g_origHover515167Bytes[5] = {};
bool g_hover51D01EPatched = false;
uint8_t g_origHover51D01EBytes[5] = {};

bool g_petIndoorPatched = false;
uint8_t g_origPetIndoorBytes[6] = {};

bool g_upgFeeGrade0Patched = false;
uint8_t g_origUpgFeeGrade0Bytes[10] = {};
bool g_upgGrade6Patched = false;
uint8_t g_origUpgGrade6Bytes[10] = {};
bool g_upgClearFeePatched = false;
uint8_t g_origUpgClearFeeBytes[6] = {};
bool g_upgFeeGrade1Patched = false;
uint8_t g_origUpgFeeGrade1Bytes[10] = {};
bool g_upgFeeGrade2Patched = false;
uint8_t g_origUpgFeeGrade2Bytes[10] = {};

bool g_setWinRectPatched = false;
uint8_t g_origSetWinRectBytes[6] = {};

std::atomic<bool> g_nageIniVsync{ true };
bool g_presentHookPatched = false;
uint8_t g_origPresentCallBytes[5] = {};
bool g_timerPeriodActive = false;

HMODULE g_dwmMod = nullptr;
bool g_dwmInitAttempted = false;
using FnDwmFlush = HRESULT(WINAPI*)();
using FnDwmIsCompositionEnabled = HRESULT(WINAPI*)(BOOL*);
FnDwmFlush g_pfnDwmFlush = nullptr;
FnDwmIsCompositionEnabled g_pfnDwmIsCompositionEnabled = nullptr;

void EnsureDwmLoaded() {
    if (g_dwmInitAttempted) return;
    g_dwmInitAttempted = true;
    g_dwmMod = LoadLibraryA("dwmapi.dll");
    if (g_dwmMod) {
        g_pfnDwmFlush = reinterpret_cast<FnDwmFlush>(GetProcAddress(g_dwmMod, "DwmFlush"));
        g_pfnDwmIsCompositionEnabled = reinterpret_cast<FnDwmIsCompositionEnabled>(
            GetProcAddress(g_dwmMod, "DwmIsCompositionEnabled"));
    }
}

int GetMonitorRefreshHz(HWND hwnd) {
    static int s_cachedHz = 60;
    static DWORD s_lastQueryTick = 0;
    DWORD now = GetTickCount();
    if (s_lastQueryTick != 0 && (now - s_lastQueryTick) < 2000) {
        return s_cachedHz;
    }
    s_lastQueryTick = now;

    int hz = 60;
    if (hwnd && IsWindow(hwnd)) {
        HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFOEXW mi = {};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hMon, &mi)) {
            DEVMODEW dm = {};
            dm.dmSize = sizeof(dm);
            if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) &&
                dm.dmDisplayFrequency >= 30 && dm.dmDisplayFrequency <= 500) {
                hz = static_cast<int>(dm.dmDisplayFrequency);
            }
        }
    }
    s_cachedHz = std::clamp(hz, 60, 144);
    return s_cachedHz;
}

void UpdateSmoothGameClock() {
    static LARGE_INTEGER s_qpcFreq = {};
    static LARGE_INTEGER s_anchorQpc = {};
    static double s_anchorClockSec = 0.0;
    static double s_lastWrittenClock = 0.0;
    static bool s_anchored = false;

    double rawClock = 0.0;
    if (!SafeRead<double>(addr::GAME_CLOCK_DOUBLE, rawClock) ||
        !std::isfinite(rawClock) || rawClock <= 0.0) {
        return;
    }

    if (s_qpcFreq.QuadPart <= 0) {
        QueryPerformanceFrequency(&s_qpcFreq);
        if (s_qpcFreq.QuadPart <= 0) return;
    }

    LARGE_INTEGER nowQpc = {};
    QueryPerformanceCounter(&nowQpc);

    if (!s_anchored) {
        s_anchorClockSec = rawClock;
        s_anchorQpc = nowQpc;
        s_lastWrittenClock = rawClock;
        s_anchored = true;
        SafeWrite<double>(addr::GAME_CLOCK_DOUBLE, rawClock);
        return;
    }

    double elapsedSec = static_cast<double>(nowQpc.QuadPart - s_anchorQpc.QuadPart) /
                        static_cast<double>(s_qpcFreq.QuadPart);
    double smoothClock = s_anchorClockSec + elapsedSec;

    // Re-anchor on sleep/hibernation, timer wrap, or major external jump (> 0.5s)
    if (elapsedSec < -0.5 || std::fabs(smoothClock - rawClock) > 0.5) {
        s_anchorClockSec = rawClock;
        s_anchorQpc = nowQpc;
        s_lastWrittenClock = rawClock;
        SafeWrite<double>(addr::GAME_CLOCK_DOUBLE, rawClock);
        return;
    }

    if (smoothClock < s_lastWrittenClock) {
        smoothClock = s_lastWrittenClock;
    }
    s_lastWrittenClock = smoothClock;
    SafeWrite<double>(addr::GAME_CLOCK_DOUBLE, smoothClock);
}

HRESULT __fastcall HookedCDisplayPresent(void* pDisplay, void* /*edx*/) {
    using FnPresent = HRESULT(__thiscall*)(void*);
    HRESULT hr = reinterpret_cast<FnPresent>(addr::FN_CDISPLAY_PRESENT)(pDisplay);

    static LARGE_INTEGER s_qpcFreq = {};
    static LARGE_INTEGER s_lastFrameEndQpc = {};
    if (s_qpcFreq.QuadPart <= 0) {
        QueryPerformanceFrequency(&s_qpcFreq);
    }

    LARGE_INTEGER tNow = {};
    QueryPerformanceCounter(&tNow);

    if (s_qpcFreq.QuadPart > 0 && g_nageIniVsync.load(std::memory_order_relaxed)) {
        bool pacedByDwm = false;
        EnsureDwmLoaded();
        if (g_pfnDwmFlush && g_pfnDwmIsCompositionEnabled) {
            BOOL dwmOn = FALSE;
            if (SUCCEEDED(g_pfnDwmIsCompositionEnabled(&dwmOn)) && dwmOn) {
                if (SUCCEEDED(g_pfnDwmFlush())) {
                    LARGE_INTEGER tAfter = {};
                    QueryPerformanceCounter(&tAfter);
                    double elapsedMs = (s_lastFrameEndQpc.QuadPart > 0)
                        ? (static_cast<double>(tAfter.QuadPart - s_lastFrameEndQpc.QuadPart) * 1000.0 /
                           static_cast<double>(s_qpcFreq.QuadPart))
                        : 16.666;
                    if (elapsedMs >= 3.0) {
                        s_lastFrameEndQpc = tAfter;
                        pacedByDwm = true;
                    }
                    tNow = tAfter;
                }
            }
        }

        if (!pacedByDwm) {
            int hz = GetMonitorRefreshHz(GetGameHwnd());
            LONGLONG targetTicks = static_cast<LONGLONG>(
                static_cast<double>(s_qpcFreq.QuadPart) / static_cast<double>(hz));
            if (s_lastFrameEndQpc.QuadPart > 0 && targetTicks > 0) {
                LONGLONG deadline = s_lastFrameEndQpc.QuadPart + targetTicks;
                double remainingMs = static_cast<double>(deadline - tNow.QuadPart) * 1000.0 /
                                     static_cast<double>(s_qpcFreq.QuadPart);
                if (remainingMs > 0.0 && remainingMs < 50.0) {
                    if (remainingMs > 2.5) {
                        Sleep(static_cast<DWORD>(remainingMs - 2.0));
                    }
                    do {
                        Sleep(0);
                        QueryPerformanceCounter(&tNow);
                    } while (tNow.QuadPart < deadline);
                }
                if (tNow.QuadPart - s_lastFrameEndQpc.QuadPart > targetTicks * 2) {
                    s_lastFrameEndQpc = tNow;
                } else {
                    s_lastFrameEndQpc.QuadPart = (tNow.QuadPart >= deadline) ? tNow.QuadPart : deadline;
                }
            } else {
                s_lastFrameEndQpc = tNow;
            }
        }
    } else {
        s_lastFrameEndQpc = tNow;
    }

    UpdateSmoothGameClock();
    return hr;
}

void UpdateDisplayWindowRectFromHwnd(uintptr_t pDisp, HWND hwnd) {
    if (pDisp < 0x10000) return;
    uint32_t bFull = 1;
    if (!SafeRead<uint32_t>(pDisp + 4, bFull) || bFull != 0) return;
    if (!hwnd || !IsWindow(hwnd)) {
        HWND dispHwnd = nullptr;
        SafeRead<HWND>(pDisp + 0, dispHwnd);
        hwnd = (dispHwnd && IsWindow(dispHwnd)) ? dispHwnd : GetGameHwnd();
    }
    if (!hwnd || !IsWindow(hwnd)) return;
    RECT rc = {};
    if (!GetClientRect(hwnd, &rc)) return;
    if (rc.right <= rc.left || rc.bottom <= rc.top) return;
    ClientToScreen(hwnd, reinterpret_cast<LPPOINT>(&rc.left));
    ClientToScreen(hwnd, reinterpret_cast<LPPOINT>(&rc.right));
    SafeWrite<LONG>(pDisp + 0x14, rc.left);
    SafeWrite<LONG>(pDisp + 0x18, rc.top);
    SafeWrite<LONG>(pDisp + 0x1C, rc.right);
    SafeWrite<LONG>(pDisp + 0x20, rc.bottom);
}

void __fastcall HookedCDisplaySetWindowRect(void* pThis, void* /*edx*/, int /*x*/, int /*y*/) {
    uintptr_t pDisp = reinterpret_cast<uintptr_t>(pThis);
    if (pDisp < 0x10000) return;
    HWND dispHwnd = nullptr;
    SafeRead<HWND>(pDisp + 0, dispHwnd);
    UpdateDisplayWindowRectFromHwnd(pDisp, dispHwnd);
}

int __fastcall HookedUiHoverCheckForCombat(void* thisPtr, void* /*edx*/, void* arg) {
    int autoChase = 0, hasTarget = 0, shiftCast = 0, skillCast = 0;
    SafeRead<int>(addr::LP_AUTO_CHASE, autoChase);
    SafeRead<int>(addr::LP_HAS_TARGET, hasTarget);
    SafeRead<int>(addr::LP_SHIFT_CAST, shiftCast);
    SafeRead<int>(addr::LP_SKILL_CAST, skillCast);
    if ((autoChase != 0 && hasTarget != 0) || shiftCast != 0 || skillCast != 0 ||
        g_botRunningHoverBypass.load(std::memory_order_relaxed)) {
        return 0;
    }
    using FnOrigHover = int(__thiscall*)(void*, void*);
    return reinterpret_cast<FnOrigHover>(0x00461500)(thisPtr, arg);
}

bool PatchCodeBytes(uintptr_t targetVa, const uint8_t* newBytes, size_t len);

// ---- Auto-chase must not depend on the mouse ----
// 0x0053AE00 (start walking) first asks where the cursor points: no ground under it, the cursor over a window, or the
// same ground tile as last time all mean "do not walk", even though auto-chase then replaces the destination with the
// locked monster. While the bot is chasing, answer with the monster's position instead.
bool GetBotChaseTarget(float out[3]) {
    if (!g_botRunningHoverBypass.load(std::memory_order_relaxed)) return false;
    int chase = 0, locked = 0, count = 0;
    if (!SafeRead<int>(addr::LP_AUTO_CHASE, chase) || chase == 0) return false;
    if (!SafeRead<int>(addr::LP_LOCKED_TARGET, locked) || locked == 0) return false;
    if (!SafeRead<int>(addr::ENTITY_COUNT, count)) return false;
    count = std::min(count, 512);
    for (int i = 0; i < count; ++i) {
        const uintptr_t base = addr::ENTITY_BASE + static_cast<uintptr_t>(i) * addr::ENTITY_STRIDE;
        int id = 0;
        if (!SafeRead<int>(base + 0x2D4, id) || id != locked) continue;
        return SafeRead<float>(base + 0x32C, out[0]) && SafeRead<float>(base + 0x330, out[1]) &&
               SafeRead<float>(base + 0x334, out[2]);
    }
    return false;
}

int CallMouseOnWorld() { // 1 when the cursor is over the game world, 0 when it is over a window
    using FnMouseOnWorld = int(__fastcall*)(void*);
    return reinterpret_cast<FnMouseOnWorld>(0x0046DC50)(reinterpret_cast<void*>(0x023B9AD0));
}

int __fastcall HookedPickGround(void* mapMgr, void* /*edx*/, void* camera, int x, int y, float* out) {
    using FnPickGround = int(__thiscall*)(void*, void*, int, int, float*);
    const int hit = reinterpret_cast<FnPickGround>(0x005EDD80)(mapMgr, camera, x, y, out);
    return (hit == 0 && GetBotChaseTarget(out)) ? 1 : hit;
}

// frame is the EBP of 0x0053AE00: -0x10 picked ground (float[3]), -0x78 "picked ground is on screen" (byte)
int __cdecl WalkMouseGate(uint8_t* frame, int recheck) {
    float pos[3];
    if (!GetBotChaseTarget(pos)) return CallMouseOnWorld();
    std::memcpy(frame - 0x10, pos, sizeof(pos));
    frame[-0x78] = 1;
    if (recheck) SafeWrite<float>(addr::LP_LAST_WALK_PICK_X, -1.0f); // forget the tile, or the same one is refused
    return 1;
}

__declspec(naked) void WalkMouseGateStub() {
    __asm {
        push 0
        push ebp
        call WalkMouseGate
        add esp, 8
        ret
    }
}

__declspec(naked) void WalkMouseRecheckStub() {
    __asm {
        push 1
        push ebp
        call WalkMouseGate
        add esp, 8
        ret
    }
}

int __fastcall HookedAreaCastMouseGate(void* /*thisPtr*/) {
    return g_botRunningHoverBypass.load(std::memory_order_relaxed) ? 1 : CallMouseOnWorld();
}

struct CallPatch {
    uintptr_t site;
    uintptr_t original;
    void* hook;
    bool installed;
};
CallPatch g_mouseGatePatches[] = {
    { 0x0053AFD2, 0x005EDD80, reinterpret_cast<void*>(&HookedPickGround), false },
    { 0x0053B157, 0x0046DC50, reinterpret_cast<void*>(&WalkMouseGateStub), false },
    { 0x0053B917, 0x0046DC50, reinterpret_cast<void*>(&WalkMouseRecheckStub), false },
    { 0x0051EF49, 0x0046DC50, reinterpret_cast<void*>(&HookedAreaCastMouseGate), false },
};

void MakeCall(uintptr_t site, uintptr_t target, uint8_t out[5]) {
    const int32_t rel = static_cast<int32_t>(target - (site + 5));
    out[0] = 0xE8;
    std::memcpy(out + 1, &rel, sizeof(rel));
}

void InstallMouseGatePatches() {
    int installed = 0;
    for (auto& p : g_mouseGatePatches) {
        uint8_t expected[5], patch[5];
        MakeCall(p.site, p.original, expected);
        MakeCall(p.site, reinterpret_cast<uintptr_t>(p.hook), patch);
        if (!p.installed && SafeMatchBytes(p.site, expected, 5)) p.installed = PatchCodeBytes(p.site, patch, 5);
        if (p.installed) ++installed;
        else BotLog("WARN: Mouse gate bytes mismatch @ 0x%08X; skipping patch", static_cast<unsigned>(p.site));
    }
    BotLog("Installed auto-chase mouse bypass (%d/4)", installed);
}

void RemoveMouseGatePatches() {
    for (auto& p : g_mouseGatePatches) {
        if (!p.installed) continue;
        uint8_t original[5];
        MakeCall(p.site, p.original, original);
        PatchCodeBytes(p.site, original, 5);
        p.installed = false;
    }
}

__declspec(naked) void PetIndoorEquipBypassStub() {
    __asm {
        push eax
        mov eax, dword ptr [ebp-0x30]
        cmp eax, 13402
        jl  not_pet_id
        cmp eax, 13410
        jle allow_indoor_equip
    not_pet_id:
        cmp eax, 43525
        je  allow_indoor_equip
        cmp eax, 43529
        je  allow_indoor_equip
        pop eax
        mov ecx, dword ptr ds:[0x030CDAF8]
        push 0x004B4107
        ret
    allow_indoor_equip:
        pop eax
        push 0x004B419A
        ret
    }
}

__declspec(naked) void UpgradeFeeGrade0Stub() {
    __asm {
        cmp dword ptr [ebp-0x30], 0
        jg  grade_gt0
        mov dword ptr ds:[0x023B8DB8], 0
        push 0x00449A53
        ret
    grade_gt0:
        push 0x00449999
        ret
    }
}

// The window stopped at +6 although the servers can make +7 (the top step). Items without a +7 are not
// flagged as upgradable and never get here. The fee is UpgradeProb.cost of grade 6; the game adds the shop's share.
__declspec(naked) void UpgradeGrade6Stub() {
    __asm {
        cmp dword ptr [ebp-0x30], 6
        jl  below_six
        jg  too_high
        mov dword ptr ds:[0x023B8DB8], 2000000
        push 0x00449A01
        ret
    below_six:
        push 0x0044998F
        ret
    too_high:
        push 0x00449A5F
        ret
    }
}

__declspec(naked) void UpgradeClearFeeStub() {
    __asm {
        mov dword ptr ds:[0x023B8DB8], 0
        mov edx, dword ptr [ebp-0x04]
        mov byte ptr [edx], 0
        push 0x0044AE71
        ret
    }
}

bool g_dropReplyBulkPatched = false;
uint8_t g_origDropReplyBytes[6] = {};
std::atomic<bool> g_bulkReplyReady{ false };
std::atomic<uint8_t> g_bulkReplySeq{ 0 };
std::atomic<int> g_bulkReplyMoved{ 0 };
uintptr_t g_dropReplyBack = 0x00466E0E;
uintptr_t g_dropReplySkip = 0x00466E49;

int __cdecl OnDropReplyErrorCode(uint32_t code) {
    if ((code & 0xF000u) == 0xE000u) {
        g_bulkReplySeq.store(static_cast<uint8_t>((code >> 8) & 0xFu), std::memory_order_relaxed);
        g_bulkReplyMoved.store(static_cast<int>(code & 0xFFu), std::memory_order_relaxed);
        g_bulkReplyReady.store(true, std::memory_order_release);
        return 1;
    }
    return 0;
}

__declspec(naked) void DropReplyBulkHookStub() {
    __asm {
        pushfd
        pushad
        cld
        push dword ptr [ebp + 0Ch]
        call OnDropReplyErrorCode
        add esp, 4
        test eax, eax
        popad
        jz normal_drop_reply
        popfd
        jmp dword ptr [g_dropReplySkip]
    normal_drop_reply:
        popfd
        mov eax, dword ptr [ebp + 0Ch]
        mov dword ptr [ebp - 24h], eax
        jmp dword ptr [g_dropReplyBack]
    }
}

std::atomic<bool> g_continuousSkillMode{ true };
std::atomic<bool> g_botManagesSkillRotation{ false };
bool g_monsterAtkSkillPatched = false;
uint8_t g_origMonsterAtkSkillBytes[10] = {};
bool g_pvpAtkSkillPatched = false;
uint8_t g_origPvpAtkSkillBytes[10] = {};
uintptr_t g_monsterAtkSkillBack = 0x005156D8;
uintptr_t g_pvpAtkSkillBack = 0x005161BB;
uintptr_t g_combatLoopExit = 0x00516640;

bool FindTargetPosById(int targetId, float& outX, float& outZ) {
    if (targetId == 0) return false;
    int count = 0;
    if (!SafeRead<int>(addr::ENTITY_COUNT, count) || count <= 0) return false;
    if (count > 512) count = 512;
    for (int i = 0; i < count; ++i) {
        uintptr_t base = addr::ENTITY_BASE + static_cast<uintptr_t>(i) * addr::ENTITY_STRIDE;
        int active = 0, id = 0;
        if (!SafeRead<int>(base + 0x2D0, active) || active == 0) continue;
        if (!SafeRead<int>(base + 0x2D4, id) || id != targetId) continue;
        float tx = 0.0f, tz = 0.0f;
        if (!SafeRead<float>(base + 0x32C, tx) || !SafeRead<float>(base + 0x334, tz)) return false;
        if (!std::isfinite(tx) || !std::isfinite(tz)) return false;
        outX = tx;
        outZ = tz;
        return true;
    }
    return false;
}

int QueryCurrentSkillSpCost() {
    int curIdx = -1;
    if (!SafeRead<int>(addr::SKILL_CUR_HOTBAR, curIdx) || curIdx < 0) return 0;
    __try {
        using FnSpCost = int(__thiscall*)(void*, int);
        int cost = reinterpret_cast<FnSpCost>(addr::FN_GET_SKILL_SP_COST)(
            reinterpret_cast<void*>(addr::SKILL_MGR), curIdx);
        return (cost > 0) ? cost : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

int __cdecl OnAttackDispatch(void* player, int isPvp) {
    (void)isPvp;
    __try {
        if (!player) return 0;
        uint8_t* p = static_cast<uint8_t*>(player);
        int lpSkillCast = *reinterpret_cast<int*>(p + 0x7760);
        int lpAutoChase = *reinterpret_cast<int*>(p + 0x7784);
        int lpTargetId = *reinterpret_cast<int*>(p + 0x7444);
        uint8_t autoAtkOpt = 0;
        SafeRead<uint8_t>(addr::AUTO_ATTACK_OPT, autoAtkOpt);

        if (lpSkillCast != 0) {
            if (lpAutoChase == 0 && autoAtkOpt != 0 && lpTargetId != 0) {
                *reinterpret_cast<int*>(p + 0x7794) = lpTargetId;
                *reinterpret_cast<int*>(p + 0x7784) = 1;
            }
            return 0;
        }

        const bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool contOn = g_continuousSkillMode.load(std::memory_order_relaxed);
        if (!contOn && !shiftHeld) return 0;

        if (g_botManagesSkillRotation.load(std::memory_order_relaxed)) {
            return 1; // Bot's own F1..F5 skill rotation owns casting; suppress basic attacks
        }

        if (!IsInWorld() || IsChatInputActive()) return 0;
        int dead = 0, hp = 0, sit = 0;
        uint8_t modal = 0;
        SafeRead<int>(addr::LP_DEAD, dead);
        SafeRead<int>(addr::CUR_HP, hp);
        SafeRead<int>(addr::LP_SITTING, sit);
        SafeRead<uint8_t>(addr::MODAL_DIALOG_OPEN, modal);
        if (dead != 0 || hp <= 0 || sit != 0 || modal != 0) return 0;

        int wpn = *reinterpret_cast<int*>(p + 0x2660);
        if (wpn == 0 || wpn == 0x0A) return 0;

        int skillId = *reinterpret_cast<int*>(p + 0x7218);
        if (skillId <= 0) return 0;

        if (wpn < 0x0A) {
            if (skillId >= 0x3C && skillId <= 0x4E) return 0;
        } else if (wpn >= 0x0B && wpn < 0x14) {
            if (skillId >= 0x2D && skillId <= 0x36) return 0;
        }

        int cls = ClassifySkill(skillId);
        if (cls != 1 && cls != 3 && cls != 4 && cls != 5 && cls != 6 && cls != 7 && cls != 9) {
            return 0; // Never force self-buff (8) or unknown/passive
        }

        int classId = 0;
        SafeRead<int>(addr::CLASS_ID, classId);
        if (classId == 7 && GetGunSkillTarget(skillId) != GunSkillTarget::Default) {
            return 0; // Never force-cast gunner support/heal onto combat targets
        }

        if (autoAtkOpt != 0 && lpTargetId != 0 && lpAutoChase == 0) {
            *reinterpret_cast<int*>(p + 0x7794) = lpTargetId;
            *reinterpret_cast<int*>(p + 0x7784) = 1;
            lpAutoChase = 1;
        }

        int spCost = QueryCurrentSkillSpCost();
        int curSp = *reinterpret_cast<int*>(p + 0x710C);
        if (spCost > 0 && curSp < spCost) {
            return 0; // Out of SP: fall back cleanly to basic attack
        }

        if ((classId == 6 || classId == 7) && IsRangeSkillOnCooldown(skillId)) {
            return 1; // Wait cleanly for ranged cooldown without mixing basic attacks
        }

        if (cls == 5 || cls == 6 || cls == 7) {
            int targetId = (lpAutoChase != 0) ? *reinterpret_cast<int*>(p + 0x7794) : lpTargetId;
            float tx = 0.0f, tz = 0.0f;
            if (FindTargetPosById(targetId, tx, tz)) {
                float px = *reinterpret_cast<float*>(p + 0x32C);
                float pz = *reinterpret_cast<float*>(p + 0x334);
                bool inReach = false;
                if (classId == 6 && cls == 6) {
                    inReach = (TileDistance(px, pz, tx, tz) <= 3);
                } else if (classId == 7) {
                    inReach = (DistXZ(px, pz, tx, tz) <= 12.0f);
                } else {
                    inReach = (DistXZ(px, pz, tx, tz) <= 4.5f);
                }
                if (!inReach) {
                    static DWORD s_lastAoEWalk = 0;
                    DWORD now = GetTickCount();
                    if (now - s_lastAoEWalk >= 350) {
                        WalkStepToward(px, pz, tx, tz, true);
                        s_lastAoEWalk = now;
                    }
                    return 1; // Walk into AoE range without firing a basic attack
                }
            }
            if (cls == 6) {
                *reinterpret_cast<int*>(p + 0x779C) = 0;
                *reinterpret_cast<int*>(p + 0x775C) = 1;
                *reinterpret_cast<int*>(p + 0x7760) = 1;
                *reinterpret_cast<int*>(p + 0x7790) = 1;
                return 0;
            }
            *reinterpret_cast<int*>(p + 0x779C) = 0;
            *reinterpret_cast<int*>(p + 0x775C) = 1;
            *reinterpret_cast<int*>(p + 0x7790) = 1;
            StartCastNow(addr::FN_START_AREA_CAST, cls, false, true);
            return 1;
        }

        // Targeted attack skills (cls 1, 3, 4, 9)
        *reinterpret_cast<int*>(p + 0x779C) = 0;
        *reinterpret_cast<int*>(p + 0x775C) = (cls == 1) ? 0 : 1;
        *reinterpret_cast<int*>(p + 0x7760) = 1;
        *reinterpret_cast<int*>(p + 0x7790) = 1;
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

__declspec(naked) void MonsterAtkSkillStub() {
    __asm {
        pushfd
        pushad
        cld
        push 0
        push dword ptr [ebp - 4]
        call OnAttackDispatch
        add esp, 8
        test eax, eax
        popad
        jnz skip_mon_atk
        popfd
        mov ecx, dword ptr [ebp - 4]
        cmp dword ptr [ecx + 7760h], 0
        jmp dword ptr [g_monsterAtkSkillBack]
    skip_mon_atk:
        popfd
        jmp dword ptr [g_combatLoopExit]
    }
}

__declspec(naked) void PvpAtkSkillStub() {
    __asm {
        pushfd
        pushad
        cld
        push 1
        push dword ptr [ebp - 4]
        call OnAttackDispatch
        add esp, 8
        test eax, eax
        popad
        jnz skip_pvp_atk
        popfd
        mov edx, dword ptr [ebp - 4]
        cmp dword ptr [edx + 7760h], 0
        jmp dword ptr [g_pvpAtkSkillBack]
    skip_pvp_atk:
        popfd
        jmp dword ptr [g_combatLoopExit]
    }
}

std::atomic<int> g_stackPreviewTblIdx{ -1 };
bool g_cursorIconPreviewPatched = false;
uint8_t g_origCursorIconPreviewBytes[6] = {};
alignas(16) uint8_t g_stackPreviewIconObj[0x160] = {};
bool g_stackPreviewIconInited = false;

void __cdecl OnRenderStackCursorPreview(void* display) {
    __try {
        int tblIdx = g_stackPreviewTblIdx.load(std::memory_order_acquire);
        if (tblIdx < 0 || tblIdx >= 200000 || !display || !IsInWorld() || IsCursorHoldingItem()) return;

        uintptr_t tablePtr = 0;
        if (!SafeRead<uintptr_t>(addr::ITEM_TABLE_PTR, tablePtr) || tablePtr < 0x10000) return;

        uint32_t texPtr = 0;
        if (!SafeRead<uint32_t>(tablePtr + static_cast<uintptr_t>(tblIdx) * 0x160 + 0x3C, texPtr) || texPtr < 0x10000) {
            return;
        }

        int cellW = 0, cellH = 0, srcW = 0, srcH = 0;
        if (!SafeRead<int>(addr::INV_CELL_W, cellW) || !SafeRead<int>(addr::INV_CELL_H, cellH) ||
            !SafeRead<int>(addr::INV_ICON_SRC_W, srcW) || !SafeRead<int>(addr::INV_ICON_SRC_H, srcH)) {
            return;
        }
        if (cellW < 12 || cellW > 128 || cellH < 12 || cellH > 128) return;

        HWND hw = GetGameHwnd();
        if (!hw) return;
        POINT pt = {};
        if (!GetCursorPos(&pt)) return;
        if (!ScreenToClient(hw, &pt)) return;
        int gx = 0, gy = 0;
        if (!ScaleClientPointToGame(hw, pt.x, pt.y, gx, gy)) {
            gx = pt.x;
            gy = pt.y;
        }

        if (!g_stackPreviewIconInited) {
            using FnCtor = void(__thiscall*)(void*);
            reinterpret_cast<FnCtor>(addr::FN_CURSOR_ICON_CTOR)(g_stackPreviewIconObj);
            g_stackPreviewIconInited = true;
        }

        *reinterpret_cast<uint32_t*>(g_stackPreviewIconObj + 0x84) = texPtr;
        *reinterpret_cast<int32_t*>(g_stackPreviewIconObj + 0xC0) = gx - (cellW / 2);
        *reinterpret_cast<int32_t*>(g_stackPreviewIconObj + 0xC4) = gy - (cellH / 2);
        *reinterpret_cast<int32_t*>(g_stackPreviewIconObj + 0xC8) = srcW;
        *reinterpret_cast<int32_t*>(g_stackPreviewIconObj + 0xCC) = srcH;
        *reinterpret_cast<int32_t*>(g_stackPreviewIconObj + 0xD8) = cellW;
        *reinterpret_cast<int32_t*>(g_stackPreviewIconObj + 0xDC) = cellH;
        g_stackPreviewIconObj[0x100] = 1;

        using FnDraw = void(__thiscall*)(void*, void*, float);
        reinterpret_cast<FnDraw>(addr::FN_CURSOR_ICON_DRAW)(g_stackPreviewIconObj, display, 1.0f);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

__declspec(naked) void CursorItemRenderHookStub() {
    __asm {
        pushfd
        pushad
        cld
        push dword ptr [ebp + 8]
        call OnRenderStackCursorPreview
        add esp, 4
        popad
        popfd
        pop edi
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        ret 4
    }
}

using FnSendUseByte = void(__cdecl*)(uint8_t);

uint8_t* CreateSixByteTrampoline(uintptr_t targetVa, const uint8_t orig6[6]) {
    uint8_t* stub = static_cast<uint8_t*>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!stub) return nullptr;
    std::memcpy(stub, orig6, 6);
    stub[6] = 0xE9; // JMP back to targetVa + 6
    int32_t relBack = static_cast<int32_t>((targetVa + 6) - (reinterpret_cast<uintptr_t>(stub) + 11));
    std::memcpy(stub + 7, &relBack, sizeof(relBack));
    DWORD oldProt = 0;
    if (!VirtualProtect(stub, 16, PAGE_EXECUTE_READ, &oldProt)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        return nullptr;
    }
    FlushInstructionCache(GetCurrentProcess(), stub, 16);
    return stub;
}

void __cdecl ThrottledSendUseQSlot(uint8_t slot) {
    DWORD now = timeGetTime();
    if (g_lastUseQSlotTick != 0 && (now - g_lastUseQSlotTick) < MIN_USE_ITEM_INTERVAL_MS) {
        return;
    }
    g_lastUseQSlotTick = now;
    if (g_useQSlotTrampoline) {
        reinterpret_cast<FnSendUseByte>(g_useQSlotTrampoline)(slot);
    }
}

void __cdecl ThrottledSendUseInvItem(uint8_t invSlotByte) {
    DWORD now = timeGetTime();
    if (g_lastUseInvItemTick != 0 && (now - g_lastUseInvItemTick) < MIN_USE_ITEM_INTERVAL_MS) {
        return;
    }
    g_lastUseInvItemTick = now;
    if (g_useInvItemTrampoline) {
        reinterpret_cast<FnSendUseByte>(g_useInvItemTrampoline)(invSlotByte);
    }
}

void MakeUseQSlotHook(uint8_t out[6]) {
    const int32_t rel = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(&ThrottledSendUseQSlot) - (addr::FN_SEND_USE_QSLOT + 5));
    out[0] = 0xE9;
    std::memcpy(out + 1, &rel, sizeof(rel));
    out[5] = 0x90;
}

// True only for the exact jump written by this DLL, so any other change still fails the check.
bool IsOwnUseQSlotHookInstalled() {
    if (!g_useQSlotPatched) return false;
    uint8_t hook[6];
    MakeUseQSlotHook(hook);
    return SafeMatchBytes(addr::FN_SEND_USE_QSLOT, hook, sizeof(hook));
}

uintptr_t g_itemIdMapTablePtr = 0;
uint32_t g_itemIdMapCount = 0;
std::unordered_map<uint16_t, int> g_itemIdToIndexMap;
std::mutex g_itemMapMutex;

uintptr_t g_syncedMaxCountTablePtr = 0;

bool PatchCodeBytes(uintptr_t targetVa, const uint8_t* newBytes, size_t len) {
    DWORD oldProt = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(targetVa), len, PAGE_EXECUTE_READWRITE, &oldProt)) {
        return false;
    }
    std::memcpy(reinterpret_cast<void*>(targetVa), newBytes, len);
    DWORD dummy = 0;
    VirtualProtect(reinterpret_cast<void*>(targetVa), len, oldProt, &dummy);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(targetVa), len);
    return true;
}

int LookupExactItemIndex(uint32_t itemId) {
    if (itemId == 0 || itemId > 65535) return -1;
    uintptr_t tablePtr = 0;
    uint32_t totalCount = 0;
    if (!SafeRead<uintptr_t>(addr::ITEM_TABLE_PTR, tablePtr) || tablePtr < 0x10000) return -1;
    if (!SafeRead<uint32_t>(addr::ITEM_TABLE_COUNT, totalCount) || totalCount == 0 || totalCount > 65535) return -1;

    // Fast path: replicate client page table lookup with strict bounds + ID verification
    uint32_t page = itemId / 500;
    uint32_t rem = itemId % 500;
    if (page < 200) {
        uint16_t base = 0xFFFF;
        if (SafeRead<uint16_t>(addr::ITEM_PAGE_TABLE + page * 2, base) && base != 0xFFFF) {
            int idx = static_cast<int>(base) + static_cast<int>(rem) - 1;
            if (idx >= 0 && static_cast<uint32_t>(idx) < totalCount) {
                uint16_t foundId = 0;
                if (SafeRead<uint16_t>(tablePtr + static_cast<uintptr_t>(idx) * 0x160, foundId) &&
                    foundId == static_cast<uint16_t>(itemId)) {
                    return idx;
                }
            }
        }
    }

    // Slow path: cached exact lookup table built lazily from g_ItemTable
    std::lock_guard<std::mutex> lock(g_itemMapMutex);
    if (g_itemIdMapTablePtr != tablePtr || g_itemIdMapCount != totalCount) {
        g_itemIdToIndexMap.clear();
        g_itemIdToIndexMap.reserve(totalCount);
        for (uint32_t i = 0; i < totalCount; ++i) {
            uint16_t entryId = 0;
            if (SafeRead<uint16_t>(tablePtr + static_cast<uintptr_t>(i) * 0x160, entryId) && entryId != 0) {
                g_itemIdToIndexMap.emplace(entryId, static_cast<int>(i));
            }
        }
        g_itemIdMapTablePtr = tablePtr;
        g_itemIdMapCount = totalCount;
    }

    auto it = g_itemIdToIndexMap.find(static_cast<uint16_t>(itemId));
    return (it != g_itemIdToIndexMap.end()) ? it->second : -1;
}

int __cdecl SafeFindItemTableIndex(uint32_t itemId) {
    int idx = LookupExactItemIndex(itemId);
    // All 112 native callers index g_ItemTable[eax] without bounds checking.
    // Returning 0 for missing IDs (e.g. server items 19913 / 20xxx absent from EXE table)
    // prevents 0xC0000005 out-of-bounds access across the entire client.
    return (idx >= 0) ? idx : 0;
}

const char* __cdecl SafeResolveBoxInnerName(uint32_t innerItemId) {
    int idx = LookupExactItemIndex(innerItemId);
    if (idx >= 0) {
        uintptr_t tablePtr = 0;
        uintptr_t namePtr = 0;
        if (SafeRead<uintptr_t>(addr::ITEM_TABLE_PTR, tablePtr) && tablePtr >= 0x10000 &&
            SafeRead<uintptr_t>(tablePtr + static_cast<uintptr_t>(idx) * 0x160 + 4, namePtr) &&
            namePtr >= 0x10000) {
            char probe = 0;
            if (SafeRead<char>(namePtr, probe)) {
                return reinterpret_cast<const char*>(namePtr);
            }
        }
    }

    static char s_fallbackRing[8][48] = {};
    static volatile LONG s_ringIdx = 0;
    LONG slot = (InterlockedIncrement(&s_ringIdx) & 7);
    if (innerItemId > 0) {
        std::snprintf(s_fallbackRing[slot], sizeof(s_fallbackRing[slot]), "Item #%u", innerItemId);
    } else {
        std::snprintf(s_fallbackRing[slot], sizeof(s_fallbackRing[slot]), "Empty");
    }
    return s_fallbackRing[slot];
}

} // namespace

bool CanSendUseQSlotNow() {
    DWORD now = timeGetTime();
    return (g_lastUseQSlotTick == 0 || (now - g_lastUseQSlotTick) >= MIN_USE_ITEM_INTERVAL_MS);
}

bool CanSendUseInvItemNow() {
    DWORD now = timeGetTime();
    return (g_lastUseInvItemTick == 0 || (now - g_lastUseInvItemTick) >= MIN_USE_ITEM_INTERVAL_MS);
}

void SetBotRunningForHoverBypass(bool running) {
    g_botRunningHoverBypass.store(running, std::memory_order_relaxed);
}

void SetContinuousSkillMode(bool enabled) {
    g_continuousSkillMode.store(enabled, std::memory_order_relaxed);
}

bool IsContinuousSkillMode() {
    return g_continuousSkillMode.load(std::memory_order_relaxed);
}

void SetBotManagesSkillRotation(bool managed) {
    g_botManagesSkillRotation.store(managed, std::memory_order_relaxed);
}

int GetCurrentSkillSpCost() {
    return QueryCurrentSkillSpCost();
}

void SetStackCursorPreview(int tblIdx) {
    if (tblIdx >= 0 && tblIdx < 200000) {
        g_stackPreviewTblIdx.store(tblIdx, std::memory_order_release);
    } else {
        g_stackPreviewTblIdx.store(-1, std::memory_order_release);
    }
}

void ClearStackCursorPreview() {
    g_stackPreviewTblIdx.store(-1, std::memory_order_release);
}

void InstallClientStabilityPatches() {
    if (!IsClientSupported()) return;

    // 1. Guard FindItemTableIndex (0x00454DD0) against OOB 0xFFFF page-table returns
    if (!g_findItemPatched) {
        static const uint8_t kExpectedFind[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x4C };
        if (SafeMatchBytes(addr::FN_FIND_ITEM_TBL_IDX, kExpectedFind, sizeof(kExpectedFind))) {
            std::memcpy(g_origFindItemBytes, kExpectedFind, sizeof(kExpectedFind));
            uint8_t patch[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
            int32_t rel = static_cast<int32_t>(
                reinterpret_cast<uintptr_t>(&SafeFindItemTableIndex) - (addr::FN_FIND_ITEM_TBL_IDX + 5));
            std::memcpy(patch + 1, &rel, sizeof(rel));
            if (PatchCodeBytes(addr::FN_FIND_ITEM_TBL_IDX, patch, sizeof(patch))) {
                g_findItemPatched = true;
                BotLog("Installed SafeFindItemTableIndex guard @ 0x%08X", addr::FN_FIND_ITEM_TBL_IDX);
            }
        } else {
            BotLog("WARN: FindItemTableIndex prologue mismatch; skipping patch");
        }
    }

    // 2. Guard Inventory Box Tooltip inner item name lookup (0x004CC0DE..0x004CC0F5)
    // Prevents 0xC0000005 crash at 0x004CC0F2 & 0x00636403 when hovering boxes containing
    // server-side item IDs (e.g. 19913, 20xxx) absent from the EXE's 18,710-item table.
    if (!g_boxTooltipPatched) {
        static const uint8_t kExpectedBox[24] = {
            0xE8, 0xED, 0x8C, 0xF8, 0xFF,       // call 0x00454DD0
            0x83, 0xC4, 0x04,                   // add esp, 4
            0x69, 0xC0, 0x60, 0x01, 0x00, 0x00, // imul eax, eax, 0x160
            0x8B, 0x0D, 0x6C, 0x37, 0x7A, 0x02, // mov ecx, [0x027A376C]
            0x8B, 0x54, 0x01, 0x04              // mov edx, [ecx+eax+4]
        };
        if (SafeMatchBytes(addr::BOX_TOOLTIP_INNER_LOC, kExpectedBox, sizeof(kExpectedBox))) {
            std::memcpy(g_origBoxTooltipBytes, kExpectedBox, sizeof(kExpectedBox));
            uint8_t patch[24];
            std::memset(patch, 0x90, sizeof(patch));
            patch[0] = 0xE8; // call SafeResolveBoxInnerName
            int32_t rel = static_cast<int32_t>(
                reinterpret_cast<uintptr_t>(&SafeResolveBoxInnerName) - (addr::BOX_TOOLTIP_INNER_LOC + 5));
            std::memcpy(patch + 1, &rel, sizeof(rel));
            patch[5] = 0x83; patch[6] = 0xC4; patch[7] = 0x04; // add esp, 4
            patch[8] = 0x89; patch[9] = 0xC2;                  // mov edx, eax
            if (PatchCodeBytes(addr::BOX_TOOLTIP_INNER_LOC, patch, sizeof(patch))) {
                g_boxTooltipPatched = true;
                BotLog("Installed SafeResolveBoxInnerName guard @ 0x%08X", addr::BOX_TOOLTIP_INNER_LOC);
            }
        } else {
            BotLog("WARN: BoxTooltip bytes mismatch; skipping patch");
        }
    }

    SyncStackableItemMaxCount();

    // 3. Throttle rapid potion/food usage packets (0x00603810 & 0x00603850) to >=150ms
    // Prevents agent_server.exe (0x00410B09: >=30 identical msgs at <100ms/msg) from kicking players.
    static const uint8_t kExpectedUsePrologue[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x44 };
    if (!g_useQSlotPatched && SafeMatchBytes(addr::FN_SEND_USE_QSLOT, kExpectedUsePrologue, 6)) {
        std::memcpy(g_origUseQSlotBytes, kExpectedUsePrologue, 6);
        g_useQSlotTrampoline = CreateSixByteTrampoline(addr::FN_SEND_USE_QSLOT, g_origUseQSlotBytes);
        if (g_useQSlotTrampoline) {
            uint8_t patch[6];
            MakeUseQSlotHook(patch);
            if (PatchCodeBytes(addr::FN_SEND_USE_QSLOT, patch, sizeof(patch))) {
                g_useQSlotPatched = true;
                BotLog("Installed anti-flood potion throttle @ 0x%08X (%ums)", addr::FN_SEND_USE_QSLOT, MIN_USE_ITEM_INTERVAL_MS);
            }
        }
    }
    if (!g_useInvItemPatched && SafeMatchBytes(addr::FN_SEND_USE_INVITEM, kExpectedUsePrologue, 6)) {
        std::memcpy(g_origUseInvItemBytes, kExpectedUsePrologue, 6);
        g_useInvItemTrampoline = CreateSixByteTrampoline(addr::FN_SEND_USE_INVITEM, g_origUseInvItemBytes);
        if (g_useInvItemTrampoline) {
            uint8_t patch[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
            int32_t rel = static_cast<int32_t>(
                reinterpret_cast<uintptr_t>(&ThrottledSendUseInvItem) - (addr::FN_SEND_USE_INVITEM + 5));
            std::memcpy(patch + 1, &rel, sizeof(rel));
            if (PatchCodeBytes(addr::FN_SEND_USE_INVITEM, patch, sizeof(patch))) {
                g_useInvItemPatched = true;
                BotLog("Installed anti-flood inv-item throttle @ 0x%08X (%ums)", addr::FN_SEND_USE_INVITEM, MIN_USE_ITEM_INTERVAL_MS);
            }
        }
    }

    // 4. Bypass UI hover block (0x00461500) ONLY at combat callers (0x00515167 & 0x0051D01E)
    // when auto-chasing/attacking/casting/botting so hovering over Item/Skill bar never stops attacking.
    // Leaves mouse-click caller 0x00464930 untouched.
    static const uint8_t kExpectedHover515167[5] = { 0xE8, 0x94, 0xC3, 0xF4, 0xFF };
    if (!g_hover515167Patched && SafeMatchBytes(0x00515167, kExpectedHover515167, 5)) {
        std::memcpy(g_origHover515167Bytes, kExpectedHover515167, 5);
        uint8_t patch[5] = { 0xE8, 0, 0, 0, 0 };
        int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&HookedUiHoverCheckForCombat) - (0x00515167 + 5));
        std::memcpy(patch + 1, &rel, sizeof(rel));
        if (PatchCodeBytes(0x00515167, patch, 5)) {
            g_hover515167Patched = true;
            BotLog("Installed hover-over-UI combat bypass @ 0x00515167");
        }
    } else if (!g_hover515167Patched) {
        BotLog("WARN: Hover check bytes mismatch @ 0x00515167; skipping patch");
    }

    static const uint8_t kExpectedHover51D01E[5] = { 0xE8, 0xDD, 0x44, 0xF4, 0xFF };
    if (!g_hover51D01EPatched && SafeMatchBytes(0x0051D01E, kExpectedHover51D01E, 5)) {
        std::memcpy(g_origHover51D01EBytes, kExpectedHover51D01E, 5);
        uint8_t patch[5] = { 0xE8, 0, 0, 0, 0 };
        int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&HookedUiHoverCheckForCombat) - (0x0051D01E + 5));
        std::memcpy(patch + 1, &rel, sizeof(rel));
        if (PatchCodeBytes(0x0051D01E, patch, 5)) {
            g_hover51D01EPatched = true;
            BotLog("Installed hover-over-UI combat bypass @ 0x0051D01E");
        }
    } else if (!g_hover51D01EPatched) {
        BotLog("WARN: Hover check bytes mismatch @ 0x0051D01E; skipping patch");
    }

    InstallMouseGatePatches();

    // 5. Allow pets (13402..13410) & speaker/ring (43525, 43529) to be equipped indoors/dungeons
    // while keeping vehicle/wing/skateboard indoor restrictions intact.
    static const uint8_t kExpectedPetIndoor[6] = { 0x8B, 0x0D, 0xF8, 0xDA, 0x0C, 0x03 };
    if (!g_petIndoorPatched && SafeMatchBytes(0x004B4101, kExpectedPetIndoor, 6)) {
        std::memcpy(g_origPetIndoorBytes, kExpectedPetIndoor, 6);
        uint8_t patch[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
        int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&PetIndoorEquipBypassStub) - (0x004B4101 + 5));
        std::memcpy(patch + 1, &rel, sizeof(rel));
        if (PatchCodeBytes(0x004B4101, patch, 6)) {
            g_petIndoorPatched = true;
            BotLog("Installed pet indoor equip whitelist @ 0x004B4101");
        }
    } else if (!g_petIndoorPatched) {
        BotLog("WARN: Pet indoor bytes mismatch @ 0x004B4101; skipping patch");
    }

    // 6. Reset stale NPC upgrade fee global DAT_023B8DB8 when grade <= 0 or window clears.
    static const uint8_t kExpectedUpgGrade0[10] = { 0x83, 0x7D, 0xD0, 0x00, 0x0F, 0x8E, 0xBA, 0x00, 0x00, 0x00 };
    if (!g_upgFeeGrade0Patched && SafeMatchBytes(0x0044998F, kExpectedUpgGrade0, 10)) {
        std::memcpy(g_origUpgFeeGrade0Bytes, kExpectedUpgGrade0, 10);
        uint8_t patch[10] = { 0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90 };
        int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&UpgradeFeeGrade0Stub) - (0x0044998F + 5));
        std::memcpy(patch + 1, &rel, sizeof(rel));
        if (PatchCodeBytes(0x0044998F, patch, 10)) {
            g_upgFeeGrade0Patched = true;
            BotLog("Installed upgrade fee grade<=0 reset @ 0x0044998F");
        }
    } else if (!g_upgFeeGrade0Patched) {
        BotLog("WARN: Upgrade fee grade0 bytes mismatch @ 0x0044998F; skipping patch");
    }

    static const uint8_t kExpectedUpgGrade6[10] = { 0x83, 0x7D, 0xD0, 0x06, 0x0F, 0x8D, 0xD0, 0x00, 0x00, 0x00 };
    if (!g_upgGrade6Patched && SafeMatchBytes(0x00449985, kExpectedUpgGrade6, 10)) {
        std::memcpy(g_origUpgGrade6Bytes, kExpectedUpgGrade6, 10);
        uint8_t patch[10] = { 0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90 };
        int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&UpgradeGrade6Stub) - (0x00449985 + 5));
        std::memcpy(patch + 1, &rel, sizeof(rel));
        if (PatchCodeBytes(0x00449985, patch, 10)) {
            g_upgGrade6Patched = true;
            BotLog("Installed upgrade window +6 to +7 @ 0x00449985");
        }
    } else if (!g_upgGrade6Patched) {
        BotLog("WARN: Upgrade grade6 bytes mismatch @ 0x00449985; skipping patch");
    }

    static const uint8_t kExpectedUpgClearFee[6] = { 0x8B, 0x55, 0xFC, 0xC6, 0x02, 0x00 };
    if (!g_upgClearFeePatched && SafeMatchBytes(0x0044AE6B, kExpectedUpgClearFee, 6)) {
        std::memcpy(g_origUpgClearFeeBytes, kExpectedUpgClearFee, 6);
        uint8_t patch[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
        int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&UpgradeClearFeeStub) - (0x0044AE6B + 5));
        std::memcpy(patch + 1, &rel, sizeof(rel));
        if (PatchCodeBytes(0x0044AE6B, patch, 6)) {
            g_upgClearFeePatched = true;
            BotLog("Installed upgrade window clear fee reset @ 0x0044AE6B");
        }
    } else if (!g_upgClearFeePatched) {
        BotLog("WARN: Upgrade clear fee bytes mismatch @ 0x0044AE6B; skipping patch");
    }

    // Match NPC upgrade fee display for +1/+2 to dbo.UpgradeProb (50,000 / 150,000)
    static const uint8_t kExpectedUpgFeeGrade1[10] = { 0xC7, 0x05, 0xB8, 0x8D, 0x3B, 0x02, 0x10, 0x27, 0x00, 0x00 };
    if (!g_upgFeeGrade1Patched && SafeMatchBytes(0x004499C7, kExpectedUpgFeeGrade1, 10)) {
        std::memcpy(g_origUpgFeeGrade1Bytes, kExpectedUpgFeeGrade1, 10);
        static const uint8_t kPatchedUpgFeeGrade1[10] = { 0xC7, 0x05, 0xB8, 0x8D, 0x3B, 0x02, 0x50, 0xC3, 0x00, 0x00 };
        if (PatchCodeBytes(0x004499C7, kPatchedUpgFeeGrade1, 10)) {
            g_upgFeeGrade1Patched = true;
            BotLog("Installed upgrade fee grade 1 (50,000) @ 0x004499C7");
        }
    } else if (!g_upgFeeGrade1Patched) {
        BotLog("WARN: Upgrade fee grade 1 bytes mismatch @ 0x004499C7; skipping patch");
    }

    static const uint8_t kExpectedUpgFeeGrade2[10] = { 0xC7, 0x05, 0xB8, 0x8D, 0x3B, 0x02, 0x20, 0x4E, 0x00, 0x00 };
    if (!g_upgFeeGrade2Patched && SafeMatchBytes(0x004499D3, kExpectedUpgFeeGrade2, 10)) {
        std::memcpy(g_origUpgFeeGrade2Bytes, kExpectedUpgFeeGrade2, 10);
        static const uint8_t kPatchedUpgFeeGrade2[10] = { 0xC7, 0x05, 0xB8, 0x8D, 0x3B, 0x02, 0xF0, 0x49, 0x02, 0x00 };
        if (PatchCodeBytes(0x004499D3, kPatchedUpgFeeGrade2, 10)) {
            g_upgFeeGrade2Patched = true;
            BotLog("Installed upgrade fee grade 2 (150,000) @ 0x004499D3");
        }
    } else if (!g_upgFeeGrade2Patched) {
        BotLog("WARN: Upgrade fee grade 2 bytes mismatch @ 0x004499D3; skipping patch");
    }

    // 7. Stretch DirectDraw7 windowed blits to actual GetClientRect + ClientToScreen
    static const uint8_t kExpectedSetWinRect[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x44 };
    if (!g_setWinRectPatched && SafeMatchBytes(addr::FN_CDISPLAY_SET_WINRECT, kExpectedSetWinRect, 6)) {
        std::memcpy(g_origSetWinRectBytes, kExpectedSetWinRect, 6);
        uint8_t patch[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
        int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&HookedCDisplaySetWindowRect) - (addr::FN_CDISPLAY_SET_WINRECT + 5));
        std::memcpy(patch + 1, &rel, sizeof(rel));
        if (PatchCodeBytes(addr::FN_CDISPLAY_SET_WINRECT, patch, 6)) {
            g_setWinRectPatched = true;
            BotLog("Installed CDisplay::SetWindowRect stretch hook @ 0x%08X", addr::FN_CDISPLAY_SET_WINRECT);
        }
    } else if (!g_setWinRectPatched) {
        BotLog("WARN: CDisplay::SetWindowRect prologue mismatch @ 0x%08X; skipping patch", addr::FN_CDISPLAY_SET_WINRECT);
    }

    // 8. Smooth QPC game clock + real VSync (DwmFlush + QPC refresh pacer) on CDisplay::Present
    if (!g_timerPeriodActive) {
        timeBeginPeriod(1);
        g_timerPeriodActive = true;
    }
    static const uint8_t kExpectedPresentCall[5] = { 0xE8, 0x62, 0x3B, 0x00, 0x00 };
    if (!g_presentHookPatched && SafeMatchBytes(addr::CDISPLAY_PRESENT_CALLSITE, kExpectedPresentCall, 5)) {
        std::memcpy(g_origPresentCallBytes, kExpectedPresentCall, 5);
        uint8_t patch[5] = { 0xE8, 0, 0, 0, 0 };
        int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&HookedCDisplayPresent) - (addr::CDISPLAY_PRESENT_CALLSITE + 5));
        std::memcpy(patch + 1, &rel, sizeof(rel));
        if (PatchCodeBytes(addr::CDISPLAY_PRESENT_CALLSITE, patch, 5)) {
            g_presentHookPatched = true;
            BotLog("Installed CDisplay::Present VSync + smooth game clock hook @ 0x%08X", addr::CDISPLAY_PRESENT_CALLSITE);
        }
    } else if (!g_presentHookPatched) {
        BotLog("WARN: CDisplay::Present callsite mismatch @ 0x%08X; skipping patch", addr::CDISPLAY_PRESENT_CALLSITE);
    }

    // 9. Intercept 0x272F bulk stack reply codes (0xE000..0xEFFF) in OnDropReply error branch
    static const uint8_t kExpectedDropReply[6] = { 0x8B, 0x45, 0x0C, 0x89, 0x45, 0xDC };
    if (!g_dropReplyBulkPatched && SafeMatchBytes(addr::DROP_REPLY_ERR_HOOK, kExpectedDropReply, sizeof(kExpectedDropReply))) {
        std::memcpy(g_origDropReplyBytes, kExpectedDropReply, sizeof(kExpectedDropReply));
        uint8_t patch[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
        int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&DropReplyBulkHookStub) - (addr::DROP_REPLY_ERR_HOOK + 5));
        std::memcpy(patch + 1, &rel, sizeof(rel));
        if (PatchCodeBytes(addr::DROP_REPLY_ERR_HOOK, patch, sizeof(patch))) {
            g_dropReplyBulkPatched = true;
            BotLog("Installed DropReplyBulkHook @ 0x%08X", addr::DROP_REPLY_ERR_HOOK);
        }
    } else if (!g_dropReplyBulkPatched) {
        BotLog("WARN: DropReply error branch bytes mismatch @ 0x%08X; skipping patch", addr::DROP_REPLY_ERR_HOOK);
    }

    // 10. Continuous skill chaining on monster & PvP attack dispatch (manual + bot)
    static const uint8_t kExpectedMonAtk[10] = { 0x8B, 0x4D, 0xFC, 0x83, 0xB9, 0x60, 0x77, 0x00, 0x00, 0x00 };
    if (!g_monsterAtkSkillPatched && SafeMatchBytes(addr::MONSTER_ATK_SKILL_HOOK, kExpectedMonAtk, sizeof(kExpectedMonAtk))) {
        std::memcpy(g_origMonsterAtkSkillBytes, kExpectedMonAtk, sizeof(kExpectedMonAtk));
        uint8_t patch[10] = { 0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90 };
        int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&MonsterAtkSkillStub) - (addr::MONSTER_ATK_SKILL_HOOK + 5));
        std::memcpy(patch + 1, &rel, sizeof(rel));
        if (PatchCodeBytes(addr::MONSTER_ATK_SKILL_HOOK, patch, sizeof(patch))) {
            g_monsterAtkSkillPatched = true;
            BotLog("Installed MonsterAtkSkillHook @ 0x%08X", addr::MONSTER_ATK_SKILL_HOOK);
        }
    } else if (!g_monsterAtkSkillPatched) {
        BotLog("WARN: MonsterAtkSkill bytes mismatch @ 0x%08X; skipping patch", addr::MONSTER_ATK_SKILL_HOOK);
    }

    static const uint8_t kExpectedPvpAtk[10] = { 0x8B, 0x55, 0xFC, 0x83, 0xBA, 0x60, 0x77, 0x00, 0x00, 0x00 };
    if (!g_pvpAtkSkillPatched && SafeMatchBytes(addr::PVP_ATK_SKILL_HOOK, kExpectedPvpAtk, sizeof(kExpectedPvpAtk))) {
        std::memcpy(g_origPvpAtkSkillBytes, kExpectedPvpAtk, sizeof(kExpectedPvpAtk));
        uint8_t patch[10] = { 0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90 };
        int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&PvpAtkSkillStub) - (addr::PVP_ATK_SKILL_HOOK + 5));
        std::memcpy(patch + 1, &rel, sizeof(rel));
        if (PatchCodeBytes(addr::PVP_ATK_SKILL_HOOK, patch, sizeof(patch))) {
            g_pvpAtkSkillPatched = true;
            BotLog("Installed PvpAtkSkillHook @ 0x%08X", addr::PVP_ATK_SKILL_HOOK);
        }
    } else if (!g_pvpAtkSkillPatched) {
        BotLog("WARN: PvpAtkSkill bytes mismatch @ 0x%08X; skipping patch", addr::PVP_ATK_SKILL_HOOK);
    }

    // 11. Draw the actual item sprite icon attached to the mouse cursor while holding a stack/potion from Bag (I)
    static const uint8_t kExpectedCursorRender[7] = { 0x5F, 0x5E, 0x5B, 0x8B, 0xE5, 0x5D, 0xC2 };
    if (!g_cursorIconPreviewPatched && SafeMatchBytes(addr::CURSOR_ITEM_RENDER_HOOK, kExpectedCursorRender, sizeof(kExpectedCursorRender))) {
        std::memcpy(g_origCursorIconPreviewBytes, kExpectedCursorRender, 6);
        uint8_t patch[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
        int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&CursorItemRenderHookStub) - (addr::CURSOR_ITEM_RENDER_HOOK + 5));
        std::memcpy(patch + 1, &rel, sizeof(rel));
        if (PatchCodeBytes(addr::CURSOR_ITEM_RENDER_HOOK, patch, sizeof(patch))) {
            g_cursorIconPreviewPatched = true;
            BotLog("Installed CursorItemRenderHook @ 0x%08X", addr::CURSOR_ITEM_RENDER_HOOK);
        }
    } else if (!g_cursorIconPreviewPatched) {
        BotLog("WARN: CursorItemRender bytes mismatch @ 0x%08X; skipping patch", addr::CURSOR_ITEM_RENDER_HOOK);
    }
}

void RemoveClientStabilityPatches() {
    ClearStackCursorPreview();
    if (g_cursorIconPreviewPatched) {
        PatchCodeBytes(addr::CURSOR_ITEM_RENDER_HOOK, g_origCursorIconPreviewBytes, sizeof(g_origCursorIconPreviewBytes));
        g_cursorIconPreviewPatched = false;
    }
    if (g_pvpAtkSkillPatched) {
        PatchCodeBytes(addr::PVP_ATK_SKILL_HOOK, g_origPvpAtkSkillBytes, sizeof(g_origPvpAtkSkillBytes));
        g_pvpAtkSkillPatched = false;
    }
    if (g_monsterAtkSkillPatched) {
        PatchCodeBytes(addr::MONSTER_ATK_SKILL_HOOK, g_origMonsterAtkSkillBytes, sizeof(g_origMonsterAtkSkillBytes));
        g_monsterAtkSkillPatched = false;
    }
    if (g_dropReplyBulkPatched) {
        PatchCodeBytes(addr::DROP_REPLY_ERR_HOOK, g_origDropReplyBytes, sizeof(g_origDropReplyBytes));
        g_dropReplyBulkPatched = false;
    }
    if (g_presentHookPatched) {
        PatchCodeBytes(addr::CDISPLAY_PRESENT_CALLSITE, g_origPresentCallBytes, sizeof(g_origPresentCallBytes));
        g_presentHookPatched = false;
    }
    if (g_timerPeriodActive) {
        timeEndPeriod(1);
        g_timerPeriodActive = false;
    }
    if (g_setWinRectPatched) {
        PatchCodeBytes(addr::FN_CDISPLAY_SET_WINRECT, g_origSetWinRectBytes, sizeof(g_origSetWinRectBytes));
        g_setWinRectPatched = false;
    }
    if (g_upgFeeGrade2Patched) {
        PatchCodeBytes(0x004499D3, g_origUpgFeeGrade2Bytes, sizeof(g_origUpgFeeGrade2Bytes));
        g_upgFeeGrade2Patched = false;
    }
    if (g_upgFeeGrade1Patched) {
        PatchCodeBytes(0x004499C7, g_origUpgFeeGrade1Bytes, sizeof(g_origUpgFeeGrade1Bytes));
        g_upgFeeGrade1Patched = false;
    }
    if (g_upgClearFeePatched) {
        PatchCodeBytes(0x0044AE6B, g_origUpgClearFeeBytes, sizeof(g_origUpgClearFeeBytes));
        g_upgClearFeePatched = false;
    }
    if (g_upgGrade6Patched) {
        PatchCodeBytes(0x00449985, g_origUpgGrade6Bytes, sizeof(g_origUpgGrade6Bytes));
        g_upgGrade6Patched = false;
    }
    if (g_upgFeeGrade0Patched) {
        PatchCodeBytes(0x0044998F, g_origUpgFeeGrade0Bytes, sizeof(g_origUpgFeeGrade0Bytes));
        g_upgFeeGrade0Patched = false;
    }
    if (g_petIndoorPatched) {
        PatchCodeBytes(0x004B4101, g_origPetIndoorBytes, sizeof(g_origPetIndoorBytes));
        g_petIndoorPatched = false;
    }
    RemoveMouseGatePatches();
    if (g_hover51D01EPatched) {
        PatchCodeBytes(0x0051D01E, g_origHover51D01EBytes, sizeof(g_origHover51D01EBytes));
        g_hover51D01EPatched = false;
    }
    if (g_hover515167Patched) {
        PatchCodeBytes(0x00515167, g_origHover515167Bytes, sizeof(g_origHover515167Bytes));
        g_hover515167Patched = false;
    }
    if (g_useInvItemPatched) {
        PatchCodeBytes(addr::FN_SEND_USE_INVITEM, g_origUseInvItemBytes, sizeof(g_origUseInvItemBytes));
        g_useInvItemPatched = false;
    }
    if (g_useInvItemTrampoline) {
        VirtualFree(g_useInvItemTrampoline, 0, MEM_RELEASE);
        g_useInvItemTrampoline = nullptr;
    }
    if (g_useQSlotPatched) {
        PatchCodeBytes(addr::FN_SEND_USE_QSLOT, g_origUseQSlotBytes, sizeof(g_origUseQSlotBytes));
        g_useQSlotPatched = false;
    }
    if (g_useQSlotTrampoline) {
        VirtualFree(g_useQSlotTrampoline, 0, MEM_RELEASE);
        g_useQSlotTrampoline = nullptr;
    }
    if (g_boxTooltipPatched) {
        PatchCodeBytes(addr::BOX_TOOLTIP_INNER_LOC, g_origBoxTooltipBytes, sizeof(g_origBoxTooltipBytes));
        g_boxTooltipPatched = false;
    }
    if (g_findItemPatched) {
        PatchCodeBytes(addr::FN_FIND_ITEM_TBL_IDX, g_origFindItemBytes, sizeof(g_origFindItemBytes));
        g_findItemPatched = false;
    }
}

bool ReadInventoryBoxAnchor(int& outBox0Left, int& outBox0Top, int& outBox0Height) {
    outBox0Left = 0;
    outBox0Top = 0;
    outBox0Height = 0;
    if (!IsInWorld()) return false;
    uint8_t isOpen = 0;
    if (!SafeRead<uint8_t>(addr::INV_WINDOW_OPEN, isOpen) || isOpen == 0) return false;
    uintptr_t boxArr = 0;
    if (!SafeRead<uintptr_t>(addr::INV_BOX_MGR + 0x910, boxArr) || boxArr < 0x10000) return false;
    int left = 0, top = 0, h = 0;
    if (!SafeRead<int>(boxArr + 0xC0, left) ||
        !SafeRead<int>(boxArr + 0xC4, top) ||
        !SafeRead<int>(boxArr + 0xDC, h)) {
        return false;
    }
    if (h < 16 || h > 120 || left < -100 || top < -100 || left > 4000 || top > 3000) return false;
    outBox0Left = left;
    outBox0Top = top;
    outBox0Height = h;
    return true;
}

void SyncStackableItemMaxCount() {
    uintptr_t tablePtr = 0;
    uint32_t totalCount = 0;
    if (!SafeRead<uintptr_t>(addr::ITEM_TABLE_PTR, tablePtr) || tablePtr < 0x10000) return;
    if (g_syncedMaxCountTablePtr == tablePtr) return;
    if (!SafeRead<uint32_t>(addr::ITEM_TABLE_COUNT, totalCount) || totalCount == 0 || totalCount > 65535) return;

    int upgraded = 0;
    for (uint32_t i = 0; i < totalCount; ++i) {
        uintptr_t entry = tablePtr + static_cast<uintptr_t>(i) * 0x160;
        uint16_t itemId = 0;
        uint8_t curMax = 0;
        SafeRead<uint16_t>(entry + 0x00, itemId);
        const bool isGem = (itemId >= 45501 && itemId <= 45516);
        if (SafeRead<uint8_t>(entry + 0xB0, curMax) &&
            ((curMax >= 2 && curMax < 255) || (isGem && curMax < 255))) {
            if (SafeWrite<uint8_t>(entry + 0xB0, static_cast<uint8_t>(255))) {
                ++upgraded;
            }
        }
    }
    g_syncedMaxCountTablePtr = tablePtr;
    if (upgraded > 0) {
        BotLog("Synced client stackable item maxCount -> 255 (%d items)", upgraded);
    }
}

namespace {

std::mutex g_mileageMtx;
bool g_openMileageBoxPending = false;
DWORD g_lastMileageOpenTick = 0;

bool CallSendMileageList() {
    using FnList = void(__cdecl*)();
    auto fn = reinterpret_cast<FnList>(addr::FN_SEND_MILEAGE_LIST);
    __try {
        fn();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

void QueueOpenNativeMileageBox() {
    std::lock_guard<std::mutex> lk(g_mileageMtx);
    g_openMileageBoxPending = true;
}

bool ProcessPendingMileageBoxOpen() {
    if (!IsClientSupported() || !IsInWorld()) return false;
    {
        std::lock_guard<std::mutex> lk(g_mileageMtx);
        if (!g_openMileageBoxPending) return false;
        DWORD now = GetTickCount();
        if (g_lastMileageOpenTick != 0 && (now - g_lastMileageOpenTick) < 400) return false;
        g_openMileageBoxPending = false;
        g_lastMileageOpenTick = now;
    }
    bool ok = CallSendMileageList();
    BotLog("Native Mileage Box open request (0x2A3B @ 0x%08X): %s",
        addr::FN_SEND_MILEAGE_LIST, ok ? "SENT" : "FAILED");
    return ok;
}

void RequestNativeMileageList() {
    QueueOpenNativeMileageBox();
}

namespace {

bool g_lagSaved = false;
bool g_lagApplied = false;
uint8_t g_origEffectOpt = 1;
uint32_t g_origFogOpt = 1;
uint32_t g_origWeatherOpt = 1;
std::mutex g_lagMtx;

bool g_nageIniLoaded = false;
bool g_nageIniMuteMusic = false;
bool g_nageIniMuteSound = false;
std::mutex g_nageIniMtx;

std::mutex g_mapNameMtx;
std::unordered_map<int, std::wstring> g_mapNameCache;

bool ParseResolutionWxH(const char* raw, int& outW, int& outH) {
    outW = 0;
    outH = 0;
    if (!raw || !*raw) return false;
    int w = 0, h = 0;
    if (sscanf_s(raw, "%dx%d", &w, &h) != 2 && sscanf_s(raw, "%dX%d", &w, &h) != 2) {
        return false;
    }
    if (w < 640 || w > 7680 || h < 480 || h > 4320) return false;
    outW = w;
    outH = h;
    return true;
}

} // namespace

void ApplyLagReduction(bool enable) {
    std::lock_guard<std::mutex> lk(g_lagMtx);
    if (!IsClientSupported()) return;

    if (enable) {
        if (!g_lagSaved) {
            uint8_t eff = 1;
            uint32_t fog = 1, wth = 1;
            bool ok1 = SafeRead<uint8_t>(addr::EFFECT_OPT, eff);
            bool ok2 = SafeRead<uint32_t>(addr::FOG_OPT, fog);
            bool ok3 = SafeRead<uint32_t>(addr::WEATHER_OPT, wth);
            if (ok1) g_origEffectOpt = eff;
            if (ok2) g_origFogOpt = fog;
            if (ok3) g_origWeatherOpt = wth;
            g_lagSaved = ok1 || ok2 || ok3;
        }
        SafeWrite<uint8_t>(addr::EFFECT_OPT, 0);
        SafeWrite<uint32_t>(addr::FOG_OPT, 0);
        SafeWrite<uint32_t>(addr::WEATHER_OPT, 0);
        g_lagApplied = true;
    } else if (g_lagApplied) {
        if (g_lagSaved) {
            SafeWrite<uint8_t>(addr::EFFECT_OPT, g_origEffectOpt);
            SafeWrite<uint32_t>(addr::FOG_OPT, g_origFogOpt);
            SafeWrite<uint32_t>(addr::WEATHER_OPT, g_origWeatherOpt);
        }
        g_lagApplied = false;
    }
}

void RestoreLagReduction() {
    std::lock_guard<std::mutex> lk(g_lagMtx);
    if (!g_lagApplied || !g_lagSaved) return;
    if (IsClientSupported()) {
        SafeWrite<uint8_t>(addr::EFFECT_OPT, g_origEffectOpt);
        SafeWrite<uint32_t>(addr::FOG_OPT, g_origFogOpt);
        SafeWrite<uint32_t>(addr::WEATHER_OPT, g_origWeatherOpt);
    }
    g_lagApplied = false;
}

void SyncDisplayWindowRect(HWND hwnd) {
    if (!IsClientSupported()) return;
    if (!hwnd || !IsWindow(hwnd)) {
        hwnd = GetGameHwnd();
    }
    if (!hwnd || !IsWindow(hwnd)) return;
    uintptr_t pApp = 0;
    if (!SafeRead<uintptr_t>(addr::APP_PTR, pApp) || pApp < 0x10000) return;
    uintptr_t pDisp = 0;
    if (!SafeRead<uintptr_t>(pApp + 4, pDisp) || pDisp < 0x10000) return;
    UpdateDisplayWindowRectFromHwnd(pDisp, hwnd);
}

bool ScaleClientPointToGame(HWND hwnd, int mx, int my, int& outX, int& outY) {
    outX = mx;
    outY = my;
    if (!hwnd || !IsWindow(hwnd)) return false;
    RECT cli = {};
    if (!GetClientRect(hwnd, &cli)) return false;
    int cliW = cli.right - cli.left;
    int cliH = cli.bottom - cli.top;
    if (cliW <= 0 || cliH <= 0) return false;
    int scrW = 1280, scrH = 720;
    GetNativeHudRenderSize(scrW, scrH);
    if (scrW <= 0 || scrH <= 0) return false;
    if (cliW == scrW && cliH == scrH) return false;
    outX = std::clamp((mx * scrW) / cliW, 0, scrW - 1);
    outY = std::clamp((my * scrH) / cliH, 0, scrH - 1);
    return true;
}

void ApplyClientNageIni(HWND gameHwnd, bool applyWindowLayout) {
    std::string dir = GetGameDir();
    if (dir.empty()) {
        if (applyWindowLayout) SyncDisplayWindowRect(gameHwnd);
        return;
    }
    std::string iniPath = dir + "nage.ini";
    if (GetFileAttributesA(iniPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (applyWindowLayout) SyncDisplayWindowRect(gameHwnd);
        return;
    }

    int winMode = GetPrivateProfileIntA("nage", "window_mode", -1, iniPath.c_str());
    int music = GetPrivateProfileIntA("nage", "music", 1, iniPath.c_str());
    int sound = GetPrivateProfileIntA("nage", "sound", 1, iniPath.c_str());
    int vsync = GetPrivateProfileIntA("nage", "vsync", 1, iniPath.c_str());
    g_nageIniVsync.store(vsync != 0, std::memory_order_relaxed);
    char resBuf[64] = {};
    GetPrivateProfileStringA("nage", "resolution", "", resBuf, sizeof(resBuf) - 1, iniPath.c_str());
    int resW = 0, resH = 0;
    bool hasRes = ParseResolutionWxH(resBuf, resW, resH);

    {
        std::lock_guard<std::mutex> lk(g_nageIniMtx);
        g_nageIniLoaded = true;
        g_nageIniMuteMusic = (music == 0);
        g_nageIniMuteSound = (sound == 0);
    }
    BotLog("Applied nage.ini audio/vsync: music=%d sound=%d vsync=%d", music, sound, vsync != 0 ? 1 : 0);

    EnforceClientNageIniAudio();

    if (!applyWindowLayout || !gameHwnd || !IsWindow(gameHwnd)) return;

    HMONITOR hMon = MonitorFromWindow(gameHwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(hMon, &mi);
    int monW = mi.rcMonitor.right - mi.rcMonitor.left;
    int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
    int workW = mi.rcWork.right - mi.rcWork.left;
    int workH = mi.rcWork.bottom - mi.rcWork.top;

    if (winMode == 0) {
        // Fullscreen mode: borderless full-monitor stretch (zero exclusive-mode 1280x720 clipping)
        LONG_PTR style = GetWindowLongPtrW(gameHwnd, GWL_STYLE);
        style &= ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_BORDER);
        style |= (WS_POPUP | WS_VISIBLE);
        SetWindowLongPtrW(gameHwnd, GWL_STYLE, style);

        LONG_PTR exStyle = GetWindowLongPtrW(gameHwnd, GWL_EXSTYLE);
        exStyle &= ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);
        SetWindowLongPtrW(gameHwnd, GWL_EXSTYLE, exStyle);

        SetWindowPos(gameHwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, monW, monH,
            SWP_NOACTIVATE | SWP_FRAMECHANGED);
        SyncDisplayWindowRect(gameHwnd);
        InvalidateRect(gameHwnd, nullptr, TRUE);
        RECT cli = {};
        GetClientRect(gameHwnd, &cli);
        BotLog("Applied nage.ini fullscreen borderless req=%dx%d finalCli=%dx%d mon=%dx%d",
            resW, resH, cli.right - cli.left, cli.bottom - cli.top, monW, monH);
    } else if (winMode == 2) {
        // Borderless mode
        LONG_PTR style = GetWindowLongPtrW(gameHwnd, GWL_STYLE);
        style &= ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_BORDER);
        style |= (WS_POPUP | WS_VISIBLE);
        SetWindowLongPtrW(gameHwnd, GWL_STYLE, style);

        LONG_PTR exStyle = GetWindowLongPtrW(gameHwnd, GWL_EXSTYLE);
        exStyle &= ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);
        SetWindowLongPtrW(gameHwnd, GWL_EXSTYLE, exStyle);

        int targetW = hasRes ? std::min(resW, monW) : monW;
        int targetH = hasRes ? std::min(resH, monH) : monH;
        int x, y;
        if (targetW >= workW || targetH >= workH) {
            x = mi.rcMonitor.left + std::max(0, (monW - targetW) / 2);
            y = mi.rcMonitor.top + std::max(0, (monH - targetH) / 2);
        } else {
            x = mi.rcWork.left + std::max(0, (workW - targetW) / 2);
            y = mi.rcWork.top + std::max(0, (workH - targetH) / 2);
        }
        SetWindowPos(gameHwnd, nullptr, x, y, targetW, targetH,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        SyncDisplayWindowRect(gameHwnd);
        InvalidateRect(gameHwnd, nullptr, TRUE);
        RECT cli = {};
        GetClientRect(gameHwnd, &cli);
        BotLog("Applied nage.ini borderless req=%dx%d finalCli=%dx%d mon=%dx%d",
            resW, resH, cli.right - cli.left, cli.bottom - cli.top, monW, monH);
    } else if (winMode == 1) {
        // Windowed mode: keep normal frame, fit proportionally inside work area so edges never clip
        DWORD style = static_cast<DWORD>(GetWindowLongPtrW(gameHwnd, GWL_STYLE));
        style &= ~WS_POPUP;
        style |= (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE);
        SetWindowLongPtrW(gameHwnd, GWL_STYLE, static_cast<LONG_PTR>(style));
        DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(gameHwnd, GWL_EXSTYLE));

        int targetCliW = hasRes ? resW : 1280;
        int targetCliH = hasRes ? resH : 720;
        RECT rc = { 0, 0, targetCliW, targetCliH };
        AdjustWindowRectEx(&rc, style, FALSE, exStyle);
        int frameW = (rc.right - rc.left) - targetCliW;
        int frameH = (rc.bottom - rc.top) - targetCliH;

        int maxCliW = std::max(640, workW - frameW);
        int maxCliH = std::max(480, workH - frameH);
        if (targetCliW > maxCliW || targetCliH > maxCliH) {
            double sx = static_cast<double>(maxCliW) / static_cast<double>(targetCliW);
            double sy = static_cast<double>(maxCliH) / static_cast<double>(targetCliH);
            double scale = std::min(sx, sy);
            targetCliW = std::max(640, static_cast<int>(targetCliW * scale + 0.5));
            targetCliH = std::max(480, static_cast<int>(targetCliH * scale + 0.5));
        }
        int winW = targetCliW + frameW;
        int winH = targetCliH + frameH;
        int x = mi.rcWork.left + std::max(0, (workW - winW) / 2);
        int y = mi.rcWork.top + std::max(0, (workH - winH) / 2);
        SetWindowPos(gameHwnd, nullptr, x, y, winW, winH,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        SyncDisplayWindowRect(gameHwnd);
        InvalidateRect(gameHwnd, nullptr, TRUE);
        RECT cli = {};
        GetClientRect(gameHwnd, &cli);
        BotLog("Applied nage.ini windowed req=%dx%d finalCli=%dx%d work=%dx%d mon=%dx%d",
            resW, resH, cli.right - cli.left, cli.bottom - cli.top, workW, workH, monW, monH);
    } else {
        SyncDisplayWindowRect(gameHwnd);
    }
}

void EnforceClientNageIniAudio() {
    bool muteMusic = false;
    bool muteSound = false;
    {
        std::lock_guard<std::mutex> lk(g_nageIniMtx);
        if (!g_nageIniLoaded) return;
        muteMusic = g_nageIniMuteMusic;
        muteSound = g_nageIniMuteSound;
    }
    if (muteMusic && IsClientSupported()) {
        SafeWrite<uint8_t>(addr::BGM_OPT, 0);
    }
    if (muteSound) {
        waveOutSetVolume(nullptr, 0);
    }
}

int ReadNativeFps() {
    uint32_t raw = 0;
    if (SafeRead<uint32_t>(addr::FPS_COUNTER, raw)) {
        if (raw >= 1 && raw <= 500) {
            return static_cast<int>(raw);
        }
        float f = 0.0f;
        std::memcpy(&f, &raw, sizeof(f));
        if (std::isfinite(f) && f >= 1.0f && f <= 500.0f) {
            return static_cast<int>(f + 0.5f);
        }
    }

    // Fallback frame/clock delta estimator if native FPS address is 0
    static double s_lastClock = 0.0;
    static ULONGLONG s_lastTick = 0;
    static int s_fallbackFps = 0;
    ULONGLONG now = GetTickCount64();
    double curClock = 0.0;
    if (SafeRead<double>(addr::GAME_CLOCK_DOUBLE, curClock) && std::isfinite(curClock) && curClock > 0.0) {
        if (s_lastClock > 0.0 && now > s_lastTick && (now - s_lastTick) >= 500ULL) {
            double wallSec = static_cast<double>(now - s_lastTick) / 1000.0;
            double gameSec = curClock - s_lastClock;
            if (wallSec > 0.0 && gameSec > 0.0) {
                int est = static_cast<int>((gameSec / wallSec) * 60.0 + 0.5);
                if (est < 1) est = 1;
                if (est > 144) est = 144;
                s_fallbackFps = est;
            }
            s_lastClock = curClock;
            s_lastTick = now;
        } else if (s_lastClock <= 0.0) {
            s_lastClock = curClock;
            s_lastTick = now;
        }
    }
    return s_fallbackFps;
}

void UpdateMapNameCache(int mapId, const std::wstring& name) {
    if (mapId > 8000) mapId -= 8000;
    if (mapId < 0 || name.empty()) return;
    for (wchar_t ch : name) {
        if (ch < 0x20 || ch > 0x7E || ch == L'?') return;
    }
    std::lock_guard<std::mutex> lk(g_mapNameMtx);
    g_mapNameCache[mapId] = name;
}

std::wstring GetMapDisplayName(int mapId) {
    if (mapId > 8000) mapId -= 8000;
    if (mapId < 0) return L"Lobby";
    switch (mapId) {
    case 0:  return L"Central City";
    case 1:  return L"Borbon";
    case 2:  return L"Prison";
    case 3:  return L"Liberty Land";
    case 4:  return L"Field 1";
    case 5:  return L"Lost City 1";
    case 6:  return L"Lost City 2";
    case 7:  return L"Crime City";
    case 8:  return L"Airbonne";
    case 9:  return L"Fantasy Forest";
    case 10: return L"Crystal Cave 1-1";
    case 11: return L"Crystal Cave 1-2";
    case 12: return L"Crystal Cave 2-1";
    case 13: return L"Crystal Cave 3-1";
    case 14: return L"Crystal Cave 3-2";
    case 15: return L"Twall 1";
    case 16: return L"Twall 2";
    case 17: return L"Twall 3";
    case 18: return L"Union Battle";
    case 19: return L"Twall 4";
    case 20: return L"Twall Boss";
    case 21: return L"Twall B1";
    case 22: return L"Twall B2";
    case 23: return L"Server Map";
    case 24: return L"Island K1";
    case 25: return L"Island K2";
    case 26: return L"Island K3";
    case 27: return L"Island K4";
    case 28: return L"Island K5";
    case 29: return L"Central City";
    case 30: return L"Central Field 1";
    case 31: return L"Central Field 2";
    default: break;
    }
    {
        std::lock_guard<std::mutex> lk(g_mapNameMtx);
        auto it = g_mapNameCache.find(mapId);
        if (it != g_mapNameCache.end() && !it->second.empty()) {
            return it->second;
        }
    }
    return L"Map #" + std::to_wstring(mapId);
}

namespace {

bool g_mainHudTracked = false;
int g_mainBaseX = 0;
int g_mainBaseY = 0;
int g_mainAppliedDx = 0;
int g_mainAppliedDy = 0;

bool g_skillHudTracked = false;
int g_skillBaseX = 0;
int g_skillBaseY = 0;
int g_skillAppliedDx = 0;
int g_skillAppliedDy = 0;

bool ShiftCUIImage(uintptr_t imgAddr, int ddx, int ddy) {
    int x = 0, y = 0;
    if (!SafeRead(imgAddr + 0xC0, x) || !SafeRead(imgAddr + 0xC4, y)) return false;
    SafeWrite(imgAddr + 0xC0, x + ddx);
    SafeWrite(imgAddr + 0xC4, y + ddy);
    return true;
}

bool ShiftCUIButton(uintptr_t btnAddr, int ddx, int ddy) {
    int tx = 0, ty = 0;
    if (SafeRead(btnAddr + 0x324, tx) && SafeRead(btnAddr + 0x328, ty)) {
        SafeWrite(btnAddr + 0x324, tx + ddx);
        SafeWrite(btnAddr + 0x328, ty + ddy);
    }
    int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    if (SafeRead(btnAddr + 0x388, x1) && SafeRead(btnAddr + 0x390, x2) && x2 > x1) {
        SafeWrite(btnAddr + 0x388, x1 + ddx);
        SafeWrite(btnAddr + 0x390, x2 + ddx);
    }
    if (SafeRead(btnAddr + 0x38C, y1) && SafeRead(btnAddr + 0x394, y2) && y2 > y1) {
        SafeWrite(btnAddr + 0x38C, y1 + ddy);
        SafeWrite(btnAddr + 0x394, y2 + ddy);
    }
    return true;
}

void SafeCallQuickSlotRecalc() {
    using FnRecalc = void(__thiscall*)(void*);
    FnRecalc fn = reinterpret_cast<FnRecalc>(addr::FN_QSLOT_RECALC);
    __try {
        fn(reinterpret_cast<void*>(addr::QUICKSLOT_MGR));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool ReadCUIImageRect(uintptr_t imgAddr, RECT& outRc, int fallbackW, int fallbackH) {
    int x = 0, y = 0, w = 0, h = 0;
    if (!SafeRead(imgAddr + 0xC0, x) || !SafeRead(imgAddr + 0xC4, y)) return false;
    SafeRead(imgAddr + 0xD8, w);
    SafeRead(imgAddr + 0xDC, h);
    if (w <= 0 || w > 2048) w = fallbackW;
    if (h <= 0 || h > 2048) h = fallbackH;
    outRc.left = x;
    outRc.top = y;
    outRc.right = x + w;
    outRc.bottom = y + h;
    return true;
}

} // namespace

bool GetNativeHudRenderSize(int& outW, int& outH) {
    int w = 0, h = 0;
    if (!SafeRead(addr::SCREEN_WIDTH, w) || !SafeRead(addr::SCREEN_HEIGHT, h)) return false;
    if (w < 320 || h < 200 || w > 7680 || h > 4320) return false;
    outW = w;
    outH = h;
    return true;
}

bool GetNativeHudRect(NativeHudGroup group, RECT& outRect) {
    SetRectEmpty(&outRect);
    if (!IsInWorld()) return false;

    if (group == NativeHudGroup::MainHpQuick) {
        RECT rLeft = {}, rBar = {};
        bool okL = ReadCUIImageRect(addr::MAIN_HUD + 0x270C, rLeft, 54, 128);
        bool okB = ReadCUIImageRect(addr::MAIN_HUD + 0x2808, rBar, 179, 51);
        if (!okL && !okB) return false;
        if (okL) {
            // Vertical HP/SP bars extend ~29px above the housing frame (screenH - 0xC7 vs -0xAA)
            rLeft.top -= 29;
        }
        if (okL && okB) {
            UnionRect(&outRect, &rLeft, &rBar);
        } else {
            outRect = okL ? rLeft : rBar;
        }
        // Slight padding so grabbing edges is effortless
        InflateRect(&outRect, 4, 4);
        return true;
    }

    if (group == NativeHudGroup::SkillHotbar) {
        if (!ReadCUIImageRect(addr::SKILL_MGR + 0x1B608, outRect, 136, 38)) return false;
        // Include tiny bottom extension for active page bar/gear rim
        outRect.bottom += 4;
        InflateRect(&outRect, 4, 4);
        return true;
    }

    return false;
}

void ResetNativeHudTracking() {
    g_mainHudTracked = false;
    g_mainAppliedDx = 0;
    g_mainAppliedDy = 0;
    g_skillHudTracked = false;
    g_skillAppliedDx = 0;
    g_skillAppliedDy = 0;
}

bool ApplyNativeHudOffsets(int mainDx, int mainDy, int skillDx, int skillDy) {
    if (!IsInWorld()) {
        ResetNativeHudTracking();
        return false;
    }

    int scrW = 1280, scrH = 720;
    GetNativeHudRenderSize(scrW, scrH);

    bool changed = false;

    // ===== Group 1: Bottom-left HP/SP + 1-4 + STM =====
    {
        int curX = 0, curY = 0, drawW = 0;
        const uintptr_t witness = addr::MAIN_HUD + 0x270C;
        if (SafeRead(witness + 0xC0, curX) &&
            SafeRead(witness + 0xC4, curY) &&
            SafeRead(witness + 0xD8, drawW) &&
            drawW > 0 && drawW < 512) {
            if (!g_mainHudTracked ||
                curX != g_mainBaseX + g_mainAppliedDx ||
                curY != g_mainBaseY + g_mainAppliedDy) {
                g_mainBaseX = curX;
                g_mainBaseY = curY;
                g_mainAppliedDx = 0;
                g_mainAppliedDy = 0;
                g_mainHudTracked = true;
            }

            // Clamp so the main HUD housing stays on-screen
            int minDx = -g_mainBaseX;
            int maxDx = std::max(minDx, scrW - 233 - g_mainBaseX);
            int minDy = -(g_mainBaseY - 29);
            int maxDy = std::max(minDy, scrH - 128 - g_mainBaseY);
            int targetDx = std::max(minDx, std::min(maxDx, mainDx));
            int targetDy = std::max(minDy, std::min(maxDy, mainDy));

            int ddx = targetDx - g_mainAppliedDx;
            int ddy = targetDy - g_mainAppliedDy;
            if (ddx != 0 || ddy != 0) {
                static const uintptr_t kMainImgOffsets[] = {
                    0x270C, 0x2808, 0x0320, 0x041C, 0x23B4, 0x24D0, 0x25EC
                };
                for (uintptr_t off : kMainImgOffsets) {
                    ShiftCUIImage(addr::MAIN_HUD + off, ddx, ddy);
                }
                static const uintptr_t kMainBtnOffsets[] = {
                    0x57BC, 0x5B54, 0x5EEC, 0x6284
                };
                for (uintptr_t off : kMainBtnOffsets) {
                    ShiftCUIButton(addr::MAIN_HUD + off, ddx, ddy);
                }
                ShiftCUIImage(addr::QUICKSLOT_MGR + 0x00DC, ddx, ddy);
                SafeCallQuickSlotRecalc();

                g_mainAppliedDx = targetDx;
                g_mainAppliedDy = targetDy;
                changed = true;
            }
        }
    }

    // ===== Group 2: Top-right F1-F5 Skill Hotbar =====
    {
        int curX = 0, curY = 0, drawW = 0;
        const uintptr_t witness = addr::SKILL_MGR + 0x1B608;
        if (SafeRead(witness + 0xC0, curX) &&
            SafeRead(witness + 0xC4, curY) &&
            SafeRead(witness + 0xD8, drawW) &&
            drawW > 0 && drawW < 512) {
            if (!g_skillHudTracked ||
                curX != g_skillBaseX + g_skillAppliedDx ||
                curY != g_skillBaseY + g_skillAppliedDy) {
                g_skillBaseX = curX;
                g_skillBaseY = curY;
                g_skillAppliedDx = 0;
                g_skillAppliedDy = 0;
                g_skillHudTracked = true;
            }

            int minDx = -g_skillBaseX;
            int maxDx = std::max(minDx, scrW - 136 - g_skillBaseX);
            int minDy = -g_skillBaseY;
            int maxDy = std::max(minDy, scrH - 40 - g_skillBaseY);
            int targetDx = std::max(minDx, std::min(maxDx, skillDx));
            int targetDy = std::max(minDy, std::min(maxDy, skillDy));

            int ddx = targetDx - g_skillAppliedDx;
            int ddy = targetDy - g_skillAppliedDy;
            if (ddx != 0 || ddy != 0) {
                int bx = 0, by = 0;
                if (SafeRead(addr::SKILL_MGR + 0x43B0, bx)) {
                    SafeWrite(addr::SKILL_MGR + 0x43B0, bx + ddx);
                }
                if (SafeRead(addr::SKILL_MGR + 0x43B4, by)) {
                    SafeWrite(addr::SKILL_MGR + 0x43B4, by + ddy);
                }

                static const uintptr_t kSkillImgOffsets[] = {
                    0x1B50C, 0x1B608, 0x20AB0, 0x20CA8, 0x20DC4, 0x20EE0, 0x20FFC
                };
                for (uintptr_t off : kSkillImgOffsets) {
                    ShiftCUIImage(addr::SKILL_MGR + off, ddx, ddy);
                }

                struct ImgArray { uintptr_t base; int count; };
                static const ImgArray kSkillArrays[] = {
                    { 0x1B704, 7  },
                    { 0x1BDE8, 10 },
                    { 0x1C7C0, 27 },
                    { 0x1E44C, 29 },
                };
                for (const auto& arr : kSkillArrays) {
                    for (int i = 0; i < arr.count; ++i) {
                        ShiftCUIImage(addr::SKILL_MGR + arr.base + static_cast<uintptr_t>(i) * 0xFC, ddx, ddy);
                    }
                }

                static const uintptr_t kSkillBtnOffsets[] = {
                    0x21118, 0x214B0, 0x21848
                };
                for (uintptr_t off : kSkillBtnOffsets) {
                    ShiftCUIButton(addr::SKILL_MGR + off, ddx, ddy);
                }

                g_skillAppliedDx = targetDx;
                g_skillAppliedDy = targetDy;
                changed = true;
            }
        }
    }

    return changed;
}

namespace {

constexpr int kValidInvGridIndices[18] = {
    9,  10, 11, 12, 13, 14,
    17, 18, 19, 20, 21, 22,
    25, 26, 27, 28, 29, 30
};

constexpr int kValidQSlotGridIndices[4] = { 7, 8, 9, 10 };

bool CallQSlotCanAttachRaw(int tblIdx) {
    using FnCanAttach = uint8_t(__thiscall*)(void*, int);
    auto fn = reinterpret_cast<FnCanAttach>(addr::FN_QSLOT_CAN_ATTACH);
    __try {
        return fn(reinterpret_cast<void*>(addr::QUICKSLOT_MGR), tblIdx) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool CallSendQSlotAttachRaw(uint8_t slot0to3) {
    using FnSend = void(__cdecl*)(uint8_t);
    auto fn = reinterpret_cast<FnSend>(addr::FN_SEND_QSLOT_ATTACH);
    __try {
        fn(slot0to3);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool CallSendQSlotDetachRaw(uint8_t slot0to3) {
    using FnSend = void(__cdecl*)(uint8_t);
    auto fn = reinterpret_cast<FnSend>(addr::FN_SEND_QSLOT_DETACH);
    __try {
        fn(slot0to3);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool CallSendOffiAttachRaw(uint8_t slotIdx) {
    using FnSend = void(__cdecl*)(uint8_t);
    auto fn = reinterpret_cast<FnSend>(addr::FN_SEND_OFFI_ATTACH);
    __try {
        fn(slotIdx);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool CallSendOffiDetachRaw(uint8_t slotIdx) {
    using FnSend = void(__cdecl*)(uint8_t);
    auto fn = reinterpret_cast<FnSend>(addr::FN_SEND_OFFI_DETACH);
    __try {
        fn(slotIdx);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool CallSendGroundDropRaw(float x, float z) {
    using FnDrop = void(__cdecl*)(float, float);
    auto fn = reinterpret_cast<FnDrop>(addr::FN_SEND_GROUND_DROP);
    __try {
        fn(x, z);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void FillItemTableMeta(int tblIdx, InvSlotInfo& outInfo) {
    outInfo.maxCount = 1;
    outInfo.itemId = 0;
    outInfo.name.clear();
    if (outInfo.count <= 0 || tblIdx < 0 || tblIdx >= 200000) return;

    uintptr_t tablePtr = 0;
    if (SafeRead<uintptr_t>(addr::ITEM_TABLE_PTR, tablePtr) && tablePtr >= 0x10000) {
        uintptr_t entry = tablePtr + static_cast<uintptr_t>(tblIdx) * 0x160;
        uint16_t itemId = 0;
        uint8_t maxCnt = 1;
        SafeRead<uint16_t>(entry + 0x00, itemId);
        if (SafeRead<uint8_t>(entry + 0xB0, maxCnt) && maxCnt >= 1) {
            outInfo.maxCount = static_cast<int>(maxCnt);
        }
        outInfo.itemId = itemId;
    }
    outInfo.name = GetItemTableName(tblIdx);
}

int GetOfficetelSlotCount() {
    int pages = 0;
    if (!SafeRead<int>(addr::OFFICETEL_MGR + 0x0EF4, pages) || pages <= 0) return 0;
    int total = pages * 20;
    if (total > 100) total = 100;
    return total;
}

} // namespace

bool IsInventoryOpen() {
    if (!IsInWorld()) return false;
    uint8_t isOpen = 0;
    return SafeRead<uint8_t>(addr::INV_WINDOW_OPEN, isOpen) && isOpen != 0;
}

bool IsOfficetelOpen() {
    if (!IsInWorld()) return false;
    uint8_t isOpen = 0;
    return SafeRead<uint8_t>(addr::OFFICETEL_OPEN_FLAG, isOpen) && isOpen != 0;
}

int GridIdxToInvServerSlot(int gridIdx) {
    if (gridIdx >= 9 && gridIdx <= 14) return gridIdx - 9;
    if (gridIdx >= 17 && gridIdx <= 22) return (gridIdx - 17) + 6;
    if (gridIdx >= 25 && gridIdx <= 30) return (gridIdx - 25) + 12;
    return -1;
}

bool IsInventoryTransferSafe(bool requireInvOpen, std::string* outReason) {
    auto fail = [outReason](const char* r) {
        if (outReason) *outReason = r;
        return false;
    };
    if (!IsClientSupported() || !IsInWorld()) return fail("not_in_world");
    if (requireInvOpen && !IsInventoryOpen() && !IsOfficetelOpen()) return fail("window_closed");

    int hp = 0;
    int dead = 0;
    if (!SafeRead<int>(addr::CUR_HP, hp) || hp <= 0) return fail("hp_zero");
    if (!SafeRead<int>(addr::LP_DEAD, dead) || dead != 0) return fail("dead");

    int tradeActive = 0;
    uint8_t modalFlag = 0;
    uint8_t globalLock = 0;
    uint8_t stallFlag = 0;
    if (!SafeRead<int>(addr::INV_CURSOR_MGR + 0x40, tradeActive) || tradeActive != 0) return fail("trade_active");
    if (!SafeRead<uint8_t>(addr::INV_MODAL_MGR + 0x04, modalFlag) || modalFlag != 0) return fail("modal_open");
    if (!SafeRead<uint8_t>(addr::INV_GLOBAL_LOCK, globalLock) || globalLock != 0) return fail("global_lock");
    if (!SafeRead<uint8_t>(addr::INV_STALL_MGR + 0x15C, stallFlag) || stallFlag != 0) return fail("stall_open");
    uint8_t modalDlg = 0;
    uint8_t upg1 = 0;
    uint8_t upg2 = 0;
    if (!SafeRead<uint8_t>(addr::MODAL_DIALOG_OPEN, modalDlg) || modalDlg != 0) return fail("modal_dialog");
    if (!SafeRead<uint8_t>(addr::UPGRADE_WND1_OPEN, upg1) || upg1 != 0) return fail("upgrade_open");
    if (!SafeRead<uint8_t>(addr::UPGRADE_WND2_OPEN, upg2) || upg2 != 0) return fail("upgrade2_open");
    return true;
}

bool IsCursorHoldingItem(int* outHeldTblIdx) {
    uint8_t holdFlag = 0;
    int heldTbl = -999;
    SafeRead<uint8_t>(addr::INV_CURSOR_MGR + 0x3720C, holdFlag);
    SafeRead<int>(addr::INV_CURSOR_MGR + 0x37214, heldTbl);
    if (outHeldTblIdx) *outHeldTblIdx = heldTbl;
    return (holdFlag != 0) || (heldTbl >= 0 && heldTbl < 200000);
}

bool IsInvPacketPending() {
    static constexpr uintptr_t kAckFlags[6] = {
        addr::INV_ATTACH_ACK_FLAG,
        addr::INV_DETACH_ACK_FLAG,
        addr::DROP_ACK_FLAG,
        addr::QSLOT_ATTACH_ACK_FLAG,
        addr::QSLOT_DETACH_ACK_FLAG,
        addr::OFFICETEL_ACK_FLAG
    };
    for (uintptr_t va : kAckFlags) {
        int v = -1;
        if (!SafeRead<int>(va, v)) return true; // Fail safe if unreadable
        if (v == 0) return true;
    }
    return false;
}

bool CanDropItemTableIdx(int tblIdx, std::string* outReason) {
    auto fail = [outReason](const char* r) {
        if (outReason) *outReason = r;
        return false;
    };
    if (!IsClientSupported() || !IsInWorld()) return fail("not_in_world");
    if (tblIdx < 0 || tblIdx >= 200000) return fail("invalid_item");

    PlayerState ps = ReadPlayerState();
    if (!ps.inWorld || ps.dead || ps.hp <= 0) return fail("dead");
    if (ps.indoor && !IsOfficetelOpen()) return fail("indoor_no_drop");

    int checkDropBan = 0;
    SafeRead<int>(addr::INV_CURSOR_MGR + 0x37234, checkDropBan);
    if (checkDropBan != 0) {
        uintptr_t tablePtr = 0;
        if (SafeRead<uintptr_t>(addr::ITEM_TABLE_PTR, tablePtr) && tablePtr >= 0x10000) {
            uint8_t banFlag = 0;
            SafeRead<uint8_t>(tablePtr + static_cast<uintptr_t>(tblIdx) * 0x160 + 0x9C, banFlag);
            if (banFlag != 0) return fail("item_drop_banned");
        }
    }
    return true;
}

bool CanAttachToQuickSlot(int tblIdx) {
    if (!IsClientSupported() || !IsInWorld()) return false;
    if (tblIdx < 0 || tblIdx >= 200000) return false;
    return CallQSlotCanAttachRaw(tblIdx);
}

bool ReadInventorySlot(int gridIdx, InvSlotInfo& outInfo) {
    outInfo = {};
    int serverSlot = GridIdxToInvServerSlot(gridIdx);
    if (serverSlot < 0) return false;
    if (!IsClientSupported() || !IsInWorld()) return false;

    SyncStackableItemMaxCount();

    uintptr_t gridBase = 0;
    if (!SafeRead<uintptr_t>(addr::INV_MGR + 0x4A8, gridBase) || gridBase < 0x10000) return false;

    uintptr_t cell = gridBase + static_cast<uintptr_t>(gridIdx) * 0x160;
    int occupied = 0;
    int count = 0;
    int tblIdx = -999;
    if (!SafeRead<int>(cell + 0x84, occupied) || !SafeRead<int>(cell + 0xFC, count) || !SafeRead<int>(cell + 0x108, tblIdx)) return false;

    outInfo.container = SlotContainer::Inventory;
    outInfo.gridIdx = gridIdx;
    outInfo.serverSlot = serverSlot;
    outInfo.count = (occupied != 0 && count > 0) ? count : 0;
    outInfo.tblIdx = (outInfo.count > 0) ? tblIdx : -999;
    FillItemTableMeta(outInfo.tblIdx, outInfo);
    return true;
}

int CountInventoryItemByTblIdx(int tblIdx) {
    if (!IsClientSupported() || !IsInWorld()) return -1;
    if (tblIdx < 0 || tblIdx >= 200000) return -1;

    uintptr_t gridBase = 0;
    if (!SafeRead<uintptr_t>(addr::INV_MGR + 0x4A8, gridBase) || gridBase < 0x10000) return -1;

    int total = 0;
    for (int gridIdx : kValidInvGridIndices) {
        uintptr_t cell = gridBase + static_cast<uintptr_t>(gridIdx) * 0x160;
        int occupied = 0, count = 0, slotTbl = -999;
        if (!SafeRead<int>(cell + 0x84, occupied) ||
            !SafeRead<int>(cell + 0xFC, count) ||
            !SafeRead<int>(cell + 0x108, slotTbl)) {
            continue;
        }
        if (occupied != 0 && count > 0 && slotTbl == tblIdx) {
            total += count;
        }
    }
    return total;
}

bool ReadContainerSlot(SlotContainer container, int slotIndex, InvSlotInfo& outInfo) {
    outInfo = {};
    if (!IsClientSupported() || !IsInWorld()) return false;

    if (container == SlotContainer::Inventory) {
        return ReadInventorySlot(slotIndex, outInfo);
    }

    SyncStackableItemMaxCount();

    if (container == SlotContainer::QuickSlot) {
        if (slotIndex < 7 || slotIndex > 10) return false;
        uintptr_t cell = addr::QUICKSLOT_MGR + static_cast<uintptr_t>(slotIndex) * 0x160;
        int occupied = 0;
        int tblIdx = -999;
        if (!SafeRead<int>(cell + 0x460, occupied) || !SafeRead<int>(cell + 0x4E4, tblIdx)) return false;
        outInfo.container = SlotContainer::QuickSlot;
        outInfo.gridIdx = slotIndex;
        outInfo.serverSlot = slotIndex - 7;
        // A quick slot holds one item (CharInfo.qitem keeps only its id); the number drawn on it is the
        // bag total and cell+0x4D8 stays 0, so a filled slot must not look like an empty stack.
        outInfo.count = (occupied != 0 && tblIdx >= 0) ? 1 : 0;
        outInfo.tblIdx = (outInfo.count > 0) ? tblIdx : -999;
        FillItemTableMeta(outInfo.tblIdx, outInfo);
        outInfo.maxCount = 1;
        return true;
    }

    if (container == SlotContainer::Officetel) {
        int totalSlots = GetOfficetelSlotCount();
        if (slotIndex < 0 || slotIndex >= totalSlots) return false;
        uintptr_t gridBase = 0;
        if (!SafeRead<uintptr_t>(addr::OFFICETEL_MGR + 0x18A0, gridBase) || gridBase < 0x10000) return false;
        uintptr_t cell = gridBase + static_cast<uintptr_t>(slotIndex) * 0x160;
        int occupied = 0;
        int count = 0;
        int tblIdx = -999;
        if (!SafeRead<int>(cell + 0x84, occupied) || !SafeRead<int>(cell + 0xFC, count) || !SafeRead<int>(cell + 0x108, tblIdx)) return false;
        outInfo.container = SlotContainer::Officetel;
        outInfo.gridIdx = slotIndex;
        outInfo.serverSlot = slotIndex;
        outInfo.count = (occupied != 0 && count > 0) ? count : 0;
        outInfo.tblIdx = (outInfo.count > 0) ? tblIdx : -999;
        FillItemTableMeta(outInfo.tblIdx, outInfo);
        return true;
    }

    return false;
}

bool HitTestInventorySlot(int gameX, int gameY, InvSlotInfo& outInfo) {
    outInfo = {};
    if (!IsInventoryOpen()) return false;

    uintptr_t gridBase = 0;
    if (!SafeRead<uintptr_t>(addr::INV_MGR + 0x4A8, gridBase) || gridBase < 0x10000) return false;

    int w = 0, h = 0;
    if (!SafeRead<int>(addr::INV_CELL_W, w) || !SafeRead<int>(addr::INV_CELL_H, h)) return false;
    if (w < 12 || w > 128 || h < 12 || h > 128) return false;

    for (int gridIdx : kValidInvGridIndices) {
        uintptr_t cell = gridBase + static_cast<uintptr_t>(gridIdx) * 0x160;
        int left = 0, top = 0;
        if (!SafeRead<int>(cell + 0xC0, left) || !SafeRead<int>(cell + 0xC4, top)) continue;
        if (gameX >= left && gameX < left + w && gameY >= top && gameY < top + h) {
            return ReadInventorySlot(gridIdx, outInfo);
        }
    }
    return false;
}

bool HitTestAnyStackSlot(int gameX, int gameY, InvSlotInfo& outInfo) {
    outInfo = {};
    if (!IsInWorld()) return false;

    // 1. Inventory (18 slots)
    if (HitTestInventorySlot(gameX, gameY, outInfo)) {
        return true;
    }

    // 2. Officetel Storage (when open)
    if (IsOfficetelOpen()) {
        int totalSlots = GetOfficetelSlotCount();
        for (int s = 0; s < totalSlots; ++s) {
            uintptr_t rcAddr = addr::OFFICETEL_MGR + 0x0F28 + static_cast<uintptr_t>(s) * 0x14;
            int left = 0, top = 0, w = 0, h = 0;
            if (!SafeRead<int>(rcAddr + 0x00, left) || !SafeRead<int>(rcAddr + 0x04, top) ||
                !SafeRead<int>(rcAddr + 0x08, w) || !SafeRead<int>(rcAddr + 0x0C, h)) {
                continue;
            }
            if (w >= 8 && h >= 8 && gameX >= left && gameX <= left + w && gameY >= top && gameY <= top + h) {
                return ReadContainerSlot(SlotContainer::Officetel, s, outInfo);
            }
        }
    }

    // 3. QuickSlots 1-4 (qGridIdx 7..10)
    int qw = 0, qh = 0;
    if (SafeRead<int>(addr::INV_CELL_W, qw) && SafeRead<int>(addr::INV_CELL_H, qh) &&
        qw >= 12 && qw <= 128 && qh >= 12 && qh <= 128) {
        for (int qIdx : kValidQSlotGridIndices) {
            uintptr_t cell = addr::QUICKSLOT_MGR + static_cast<uintptr_t>(qIdx) * 0x160;
            int left = 0, top = 0;
            if (!SafeRead<int>(cell + 0x49C, left) || !SafeRead<int>(cell + 0x4A0, top)) continue;
            if (gameX >= left && gameX < left + qw && gameY >= top && gameY < top + qh) {
                return ReadContainerSlot(SlotContainer::QuickSlot, qIdx, outInfo);
            }
        }
    }

    return false;
}

bool IsPointInsideAnyStackContainerBounds(int gameX, int gameY) {
    if (!IsInWorld()) return false;

    // 1. Inventory window bounds (derived from grid cells)
    if (IsInventoryOpen()) {
        uintptr_t gridBase = 0;
        int w = 0, h = 0;
        if (SafeRead<uintptr_t>(addr::INV_MGR + 0x4A8, gridBase) && gridBase >= 0x10000 &&
            SafeRead<int>(addr::INV_CELL_W, w) && SafeRead<int>(addr::INV_CELL_H, h) &&
            w >= 12 && w <= 128 && h >= 12 && h <= 128) {
            bool any = false;
            int minX = 0, minY = 0, maxX = 0, maxY = 0;
            for (int gridIdx : kValidInvGridIndices) {
                uintptr_t cell = gridBase + static_cast<uintptr_t>(gridIdx) * 0x160;
                int left = 0, top = 0;
                if (!SafeRead<int>(cell + 0xC0, left) || !SafeRead<int>(cell + 0xC4, top)) continue;
                int right = left + w;
                int bottom = top + h;
                if (!any) {
                    minX = left; minY = top; maxX = right; maxY = bottom;
                    any = true;
                } else {
                    if (left < minX) minX = left;
                    if (top < minY) minY = top;
                    if (right > maxX) maxX = right;
                    if (bottom > maxY) maxY = bottom;
                }
            }
            if (any && gameX >= minX - 24 && gameX <= maxX + 24 &&
                gameY >= minY - 48 && gameY <= maxY + 42) {
                return true;
            }
        }
    }

    // 2. Officetel Storage window bounds (when open)
    if (IsOfficetelOpen()) {
        int totalSlots = GetOfficetelSlotCount();
        bool any = false;
        int minX = 0, minY = 0, maxX = 0, maxY = 0;
        for (int s = 0; s < totalSlots; ++s) {
            uintptr_t rcAddr = addr::OFFICETEL_MGR + 0x0F28 + static_cast<uintptr_t>(s) * 0x14;
            int left = 0, top = 0, w = 0, h = 0;
            if (!SafeRead<int>(rcAddr + 0x00, left) || !SafeRead<int>(rcAddr + 0x04, top) ||
                !SafeRead<int>(rcAddr + 0x08, w) || !SafeRead<int>(rcAddr + 0x0C, h)) {
                continue;
            }
            if (w < 8 || h < 8) continue;
            int right = left + w;
            int bottom = top + h;
            if (!any) {
                minX = left; minY = top; maxX = right; maxY = bottom;
                any = true;
            } else {
                if (left < minX) minX = left;
                if (top < minY) minY = top;
                if (right > maxX) maxX = right;
                if (bottom > maxY) maxY = bottom;
            }
        }
        if (any && gameX >= minX - 28 && gameX <= maxX + 28 &&
            gameY >= minY - 52 && gameY <= maxY + 56) {
            return true;
        }
    }

    // 3. QuickSlots 1-4 bounds
    int qw = 0, qh = 0;
    if (SafeRead<int>(addr::INV_CELL_W, qw) && SafeRead<int>(addr::INV_CELL_H, qh) &&
        qw >= 12 && qw <= 128 && qh >= 12 && qh <= 128) {
        bool any = false;
        int minX = 0, minY = 0, maxX = 0, maxY = 0;
        for (int qIdx : kValidQSlotGridIndices) {
            uintptr_t cell = addr::QUICKSLOT_MGR + static_cast<uintptr_t>(qIdx) * 0x160;
            int left = 0, top = 0;
            if (!SafeRead<int>(cell + 0x49C, left) || !SafeRead<int>(cell + 0x4A0, top)) continue;
            int right = left + qw;
            int bottom = top + qh;
            if (!any) {
                minX = left; minY = top; maxX = right; maxY = bottom;
                any = true;
            } else {
                if (left < minX) minX = left;
                if (top < minY) minY = top;
                if (right > maxX) maxX = right;
                if (bottom > maxY) maxY = bottom;
            }
        }
        if (any && gameX >= minX - 16 && gameX <= maxX + 16 &&
            gameY >= minY - 16 && gameY <= maxY + 16) {
            return true;
        }
    }

    return false;
}

bool FindBestStackTransferTarget(SlotContainer dstContainer, int srcTblIdx, InvSlotInfo& outDst) {
    outDst = {};
    if (!IsInWorld()) return false;

    auto scanRange = [&](auto&& getSlotAt, int count) -> bool {
        // Pass 1: matching partial stack
        for (int i = 0; i < count; ++i) {
            InvSlotInfo slot;
            if (!ReadContainerSlot(dstContainer, getSlotAt(i), slot)) continue;
            if (slot.count > 0 && slot.tblIdx == srcTblIdx && slot.count < slot.maxCount) {
                outDst = slot;
                return true;
            }
        }
        // Pass 2: first empty slot
        for (int i = 0; i < count; ++i) {
            InvSlotInfo slot;
            if (!ReadContainerSlot(dstContainer, getSlotAt(i), slot)) continue;
            if (slot.count == 0) {
                outDst = slot;
                return true;
            }
        }
        return false;
    };

    if (dstContainer == SlotContainer::Inventory) {
        if (!IsInventoryOpen()) return false;
        return scanRange([](int i) { return kValidInvGridIndices[i]; },
            static_cast<int>(sizeof(kValidInvGridIndices) / sizeof(kValidInvGridIndices[0])));
    }

    if (dstContainer == SlotContainer::Officetel) {
        if (!IsOfficetelOpen()) return false;
        int totalSlots = GetOfficetelSlotCount();
        if (totalSlots <= 0) return false;
        return scanRange([](int i) { return i; }, totalSlots);
    }

    return false;
}

bool SendInventoryDetach(int gridIdx) {
    return SendContainerDetach(SlotContainer::Inventory, gridIdx);
}

bool SendInventoryAttach(int gridIdx, bool requireInvOpen) {
    return SendContainerAttach(SlotContainer::Inventory, gridIdx, requireInvOpen);
}

bool SendContainerDetach(SlotContainer container, int slotIndex) {
    if (!IsInventoryTransferSafe(container == SlotContainer::Inventory)) return false;
    if (IsInvPacketPending()) return false;
    if (IsCursorHoldingItem()) return false;

    if (container == SlotContainer::Inventory) {
        int serverSlot = GridIdxToInvServerSlot(slotIndex);
        if (serverSlot < 0) return false;
        if (!SafeWrite<int>(addr::INV_MGR + 0x170, slotIndex)) return false;
        using FnSendDetach = void(__cdecl*)(uint8_t);
        auto fn = reinterpret_cast<FnSendDetach>(addr::FN_SEND_INV_DETACH);
        __try {
            fn(static_cast<uint8_t>(serverSlot));
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            BotLog("Exception in SendInventoryDetach(grid=%d, slot=%d)", slotIndex, serverSlot);
            return false;
        }
    }

    if (container == SlotContainer::QuickSlot) {
        if (slotIndex < 7 || slotIndex > 10) return false;
        if (!SafeWrite<int>(addr::QUICKSLOT_MGR + 0xBC, slotIndex)) return false;
        return CallSendQSlotDetachRaw(static_cast<uint8_t>(slotIndex - 7));
    }

    if (container == SlotContainer::Officetel) {
        int totalSlots = GetOfficetelSlotCount();
        if (!IsOfficetelOpen() || slotIndex < 0 || slotIndex >= totalSlots) return false;
        if (!SafeWrite<int>(addr::OFFICETEL_MGR + 0x0EEC, slotIndex)) return false;
        return CallSendOffiDetachRaw(static_cast<uint8_t>(slotIndex));
    }

    return false;
}

bool SendContainerAttach(SlotContainer container, int slotIndex, bool requireOpen) {
    if (!IsInventoryTransferSafe(requireOpen && container == SlotContainer::Inventory)) return false;
    if (IsInvPacketPending()) return false;
    if (!IsCursorHoldingItem()) return false;

    if (container == SlotContainer::Inventory) {
        int serverSlot = GridIdxToInvServerSlot(slotIndex);
        if (serverSlot < 0) return false;
        if (!SafeWrite<int>(addr::INV_MGR + 0x16C, slotIndex)) return false;
        using FnSendAttach = void(__cdecl*)(uint8_t);
        auto fn = reinterpret_cast<FnSendAttach>(addr::FN_SEND_INV_ATTACH);
        __try {
            fn(static_cast<uint8_t>(serverSlot));
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            BotLog("Exception in SendInventoryAttach(grid=%d, slot=%d)", slotIndex, serverSlot);
            return false;
        }
    }

    if (container == SlotContainer::QuickSlot) {
        if (slotIndex < 7 || slotIndex > 10) return false;
        if (!SafeWrite<int>(addr::QUICKSLOT_MGR + 0xB8, slotIndex)) return false;
        return CallSendQSlotAttachRaw(static_cast<uint8_t>(slotIndex - 7));
    }

    if (container == SlotContainer::Officetel) {
        int totalSlots = GetOfficetelSlotCount();
        if ((requireOpen && !IsOfficetelOpen()) || slotIndex < 0 || slotIndex >= totalSlots) return false;
        if (!SafeWrite<int>(addr::OFFICETEL_MGR + 0x0EEC, slotIndex)) return false;
        return CallSendOffiAttachRaw(static_cast<uint8_t>(slotIndex));
    }

    return false;
}

bool SendGroundDropAtPlayer() {
    if (!IsInventoryTransferSafe(false)) return false;
    if (IsInvPacketPending()) return false;
    if (!IsCursorHoldingItem()) return false;

    PlayerState ps = ReadPlayerState();
    if (!ps.inWorld || ps.dead || ps.hp <= 0) return false;
    if (ps.indoor && !IsOfficetelOpen()) return false;

    if (!SafeWrite<uint8_t>(addr::DROP_PENDING_UI_FLAG, 1)) return false;
    if (!SafeWrite<float>(addr::INV_CURSOR_MGR + 0x37228, ps.x)) return false;
    if (!SafeWrite<float>(addr::INV_CURSOR_MGR + 0x3722C, ps.y)) return false;
    if (!SafeWrite<float>(addr::INV_CURSOR_MGR + 0x37230, ps.z)) return false;

    if (!CallSendGroundDropRaw(ps.x, ps.z)) {
        BotLog("Exception in SendGroundDropAtPlayer(%.2f, %.2f)", ps.x, ps.z);
        return false;
    }
    return true;
}

namespace {

bool CallNetSendRaw(const void* pkt, int len) {
    using FnNetSend = void(__cdecl*)(const void*, int);
    auto fn = reinterpret_cast<FnNetSend>(addr::FN_NET_SEND);
    __try {
        fn(pkt, len);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

bool ConsumeBulkStackReply(uint8_t expectedSeq, int& outMoved) {
    outMoved = 0;
    if (!g_bulkReplyReady.load(std::memory_order_acquire)) return false;
    uint8_t seq = g_bulkReplySeq.load(std::memory_order_relaxed);
    if (seq != (expectedSeq & 0xFu)) return false;
    outMoved = g_bulkReplyMoved.load(std::memory_order_relaxed);
    g_bulkReplyReady.store(false, std::memory_order_release);
    return true;
}

bool SendBulkStackMove(uint8_t seq, SlotContainer srcC, int srcSlot, SlotContainer dstC, int dstSlot, int want) {
    if (!g_dropReplyBulkPatched) return false;
    if (!IsInventoryTransferSafe(false) || IsInvPacketPending() || IsCursorHoldingItem()) return false;
    if (want < 1 || want > 255) return false;
    if ((srcC != SlotContainer::Inventory && srcC != SlotContainer::Officetel) ||
        (dstC != SlotContainer::Inventory && dstC != SlotContainer::Officetel)) return false;
    const int sc = (srcC == SlotContainer::Officetel) ? 1 : 0;
    const int dc = (dstC == SlotContainer::Officetel) ? 1 : 0;
    if (srcSlot < 0 || srcSlot >= (sc ? 100 : 18)) return false;
    if (dstSlot < 0 || dstSlot >= (dc ? 100 : 18)) return false;

    #pragma pack(push, 1)
    struct BulkReq { uint16_t op; uint16_t w1; uint16_t w2; };
    #pragma pack(pop)
    static_assert(sizeof(BulkReq) == 6, "BulkReq size");
    BulkReq pkt;
    pkt.op = 0x2725;
    pkt.w1 = static_cast<uint16_t>((0xEu << 12) | ((seq & 0xFu) << 8) | (sc << 7) | (srcSlot & 0x7F));
    pkt.w2 = static_cast<uint16_t>((dc << 15) | ((dstSlot & 0x7F) << 8) | (want & 0xFF));
    g_bulkReplyReady.store(false, std::memory_order_release);
    return CallNetSendRaw(&pkt, sizeof(pkt));
}

bool SendBulkStackDrop(uint8_t seq, SlotContainer srcC, int srcSlot, int want) {
    if (!g_dropReplyBulkPatched) return false;
    if (!IsInventoryTransferSafe(false) || IsInvPacketPending() || IsCursorHoldingItem()) return false;
    if (want < 1 || want > 255) return false;
    if (srcC != SlotContainer::Inventory && srcC != SlotContainer::Officetel) return false;
    PlayerState ps = ReadPlayerState();
    if (!ps.inWorld || ps.dead || ps.hp <= 0) return false;
    if (ps.indoor && !IsOfficetelOpen()) return false;
    const int sc = (srcC == SlotContainer::Officetel) ? 1 : 0;
    if (srcSlot < 0 || srcSlot >= (sc ? 100 : 18)) return false;

    #pragma pack(push, 1)
    struct BulkReq { uint16_t op; uint16_t w1; uint16_t w2; };
    #pragma pack(pop)
    static_assert(sizeof(BulkReq) == 6, "BulkReq size");
    BulkReq pkt;
    pkt.op = 0x2725;
    pkt.w1 = static_cast<uint16_t>((0xFu << 12) | ((seq & 0xFu) << 8) | (sc << 7) | (srcSlot & 0x7F));
    pkt.w2 = static_cast<uint16_t>(want & 0xFF);
    g_bulkReplyReady.store(false, std::memory_order_release);
    return CallNetSendRaw(&pkt, sizeof(pkt));
}

bool AdjustContainerSlotCount(SlotContainer container, int gridIdx, int delta) {
    if (!IsClientSupported() || !IsInWorld() || delta == 0) return false;
    uintptr_t gridBase = 0;
    if (container == SlotContainer::Inventory) {
        if (GridIdxToInvServerSlot(gridIdx) < 0) return false;
        if (!SafeRead<uintptr_t>(addr::INV_MGR + 0x4A8, gridBase) || gridBase < 0x10000) return false;
    } else if (container == SlotContainer::Officetel) {
        int totalSlots = GetOfficetelSlotCount();
        if (gridIdx < 0 || gridIdx >= totalSlots) return false;
        if (!SafeRead<uintptr_t>(addr::OFFICETEL_MGR + 0x18A0, gridBase) || gridBase < 0x10000) return false;
    } else {
        return false;
    }
    uintptr_t cell = gridBase + static_cast<uintptr_t>(gridIdx) * 0x160;
    int occupied = 0, curCnt = 0;
    if (!SafeRead<int>(cell + 0x84, occupied) || occupied == 0) return false;
    if (!SafeRead<int>(cell + 0xFC, curCnt)) return false;
    int newCnt = curCnt + delta;
    if (newCnt < 1 || newCnt > 255) return false;
    if (!SafeWrite<int>(cell + 0xFC, newCnt)) return false;
    if (container == SlotContainer::Inventory) {
        SafeCallQuickSlotRecalc();
    }
    return true;
}

namespace {

bool CallAddChatMsgRaw(const char* cp874, int colorType) {
    using FnAddChat = void(__thiscall*)(void*, const char*, int, int);
    auto fn = reinterpret_cast<FnAddChat>(addr::FN_ADD_CHAT_MSG);
    __try {
        fn(reinterpret_cast<void*>(addr::CHAT_BOX_MGR), cp874, colorType, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

void PushClientChatMessage(const std::wstring& wideMsg, int colorType) {
    if (!IsClientSupported() || !IsInWorld() || wideMsg.empty()) return;
    std::string ansi = WideToClientAnsi(wideMsg);
    if (ansi.empty()) return;
    if (!CallAddChatMsgRaw(ansi.c_str(), colorType)) {
        BotLog("Exception in PushClientChatMessage");
    }
}

} // namespace nage
