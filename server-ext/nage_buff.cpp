// NageBuff.dll - loaded by the N-Age 9.0 map servers through an extra import (see ops/Patch-MapServerBuff.py).
//  1. Helpful gunner buffs last as long as the caster's best equipped gun allows.
//  2. Gun and wand buffs follow a player to the next map: all map servers run on one machine, so the
//     buffs of every online player are mirrored in shared memory and put back after the map change.
// Every hooked address is checked first; if one byte differs, nothing is hooked and the server runs as before.
#include "nage_buff.h"
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace {
constexpr DWORD MOB_ID_BASE = 0x77359400;      // ids above this are monsters and NPCs
constexpr uintptr_t VA_KEEPTIME = 0x45DA57;    // mov ecx,[ebp-38h] / mov dx,[ecx], after the buff time was computed
constexpr uintptr_t VA_TICK_CALL = 0x437D27;   // call to the per-character buff timer
constexpr uintptr_t VA_TICK = 0x44B450;
constexpr uintptr_t VA_FIND_ACT = 0x407970;    // this=0x56E178 (skill type, skill no) -> skill data
constexpr uintptr_t VA_ADD_BUFF = 0x4D1590;    // this=state (slot data, skill data)
constexpr uintptr_t VA_SEND_AREA = 0x43B880;   // this=world (char id, data, size, skip)
constexpr uintptr_t VA_SEND_ONE = 0x43BDF0;    // this=world (char id, data, size)
constexpr uintptr_t VA_WORLD_PTR = 0x005C61F4;
constexpr uintptr_t VA_SYSMGR_PTR = 0x00648624;
constexpr uintptr_t VA_NETMGR_PTR = 0x00575190;
constexpr uintptr_t VA_DROP_SCALE_DBL = 0x00553510;
constexpr uintptr_t VA_FIND_CHAR = 0x0043CB70;
constexpr uintptr_t VA_FIND_SYSSRV = 0x004CC860;
constexpr uintptr_t VA_GET_INV = 0x0040CEA0;
constexpr uintptr_t VA_HAS_HAND = 0x0040CB70;
constexpr uintptr_t VA_INV_ATTACH = 0x00419C20;
constexpr uintptr_t VA_INV_DETACH = 0x00419E30;
constexpr uintptr_t VA_OFFI_ATTACH = 0x0042B8D0;
constexpr uintptr_t VA_OFFI_DETACH = 0x0042BAC0;
constexpr uintptr_t VA_GET_CHAR_POS = 0x0040CCC0;
constexpr uintptr_t VA_GET_INDOOR = 0x0040F6B0;
constexpr uintptr_t VA_WORLD_ADD_DROP = 0x0043E600;
constexpr uintptr_t VA_CASE_0C12 = 0x004993C7;
constexpr uintptr_t VA_SWITCH_END = 0x0049DA54;
constexpr uintptr_t VA_CAN_ENTER_J1 = 0x00462075;
constexpr uintptr_t VA_CAN_ENTER_J2 = 0x0046208A;
constexpr uintptr_t VA_CAN_ENTER_J3 = 0x00462105;
constexpr uintptr_t VA_CAN_ENTER_J4 = 0x0046211A;

constexpr int SLOTS = 10;
#pragma pack(push, 1)
struct Slot {                 // 21 bytes, the server's own layout
    DWORD casterId; BYTE skillNo; BYTE effect; BYTE level; BYTE skillType; BYTE pad;
    float value; int remainMs; int lastSyncMs;
};
struct BuffPacket {           // 0x2898, 26 bytes
    WORD id; DWORD casterId, targetId; BYTE effect, skillType, skillNo; float value; int ms; WORD x, z; BYTE level;
};
struct BulkReplyPkt {
    WORD op;
    WORD code;
};
struct DbSlotPkt {
    WORD op;
    DWORD charId;
    BYTE slot;
};
struct DbDropPkt {
    WORD op;
    DWORD charId;
    DWORD serial;
};
struct AreaDropPkt {
    WORD op;
    WORD itemId;
    DWORD extra;
    DWORD serial;
    BYTE floor;
    WORD tileX;
    WORD tileZ;
};
#pragma pack(pop)
static_assert(sizeof(Slot) == 21 && sizeof(BuffPacket) == 26, "layout");
static_assert(sizeof(BulkReplyPkt) == 4 && sizeof(DbSlotPkt) == 7 && sizeof(DbDropPkt) == 10 && sizeof(AreaDropPkt) == 17, "bulk layout");

template <class T> T& At(void* p, size_t off) { return *reinterpret_cast<T*>(static_cast<char*>(p) + off); }
void* State(void* ch) { return At<void*>(ch, 0x174); }
DWORD CharId(void* ch) { return At<DWORD>(ch, 0xA0); }
bool IsPlayer(void* ch) { return ch && CharId(ch) != 0 && CharId(ch) <= MOB_ID_BASE && State(ch) && At<void*>(ch, 0xE8); }

struct Config { int sec[11]; int webSec; int graceSec; int restoreDelayMs; bool duration, keep, unlockMaxMapLv, bulkStack, log; } g_cfg;
wchar_t g_ini[MAX_PATH], g_log[MAX_PATH];

void Log(const char* fmt, ...) {
    if (!g_cfg.log) return;
    HANDLE f = CreateFileW(g_log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size = {};
    if (GetFileSizeEx(f, &size) && size.QuadPart < 2 * 1024 * 1024) {
        char buf[400];
        SYSTEMTIME t; GetLocalTime(&t);
        int n = _snprintf_s(buf, sizeof buf, _TRUNCATE, "%04d-%02d-%02d %02d:%02d:%02d ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        va_list ap; va_start(ap, fmt);
        const int m = _vsnprintf_s(buf + n, sizeof buf - n - 2, _TRUNCATE, fmt, ap);
        va_end(ap);
        n = m < 0 ? static_cast<int>(strlen(buf)) : n + m;
        buf[n++] = '\r'; buf[n++] = '\n';
        DWORD w; WriteFile(f, buf, n, &w, nullptr);
    }
    CloseHandle(f);
}

int ReadInt(const wchar_t* key, int def, int lo, int hi) {
    const int v = static_cast<int>(GetPrivateProfileIntW(L"NageBuff", key, def, g_ini));
    return v < lo || v > hi ? def : v;
}
void LoadConfig() {
    static const int def[11] = { 3000, 4000, 5000, 6000, 7000, 8000, 9000, 10000, 11000, 12000, 13000 };
    for (int i = 0; i < 11; ++i) {
        wchar_t key[16]; swprintf_s(key, L"Plus%dSec", i);
        g_cfg.sec[i] = ReadInt(key, def[i], 1, 86400);
    }
    g_cfg.webSec = ReadInt(L"WebGunSec", 20000, 1, 86400);
    g_cfg.graceSec = ReadInt(L"MapChangeGraceSec", 180, 5, 3600);
    g_cfg.restoreDelayMs = ReadInt(L"RestoreDelayMs", 3000, 0, 30000);
    g_cfg.duration = ReadInt(L"GunDuration", 1, 0, 1) != 0;
    g_cfg.keep = ReadInt(L"KeepOnMapChange", 1, 0, 1) != 0;
    g_cfg.unlockMaxMapLv = ReadInt(L"UnlockMaxMapLevel", 1, 0, 1) != 0;
    g_cfg.bulkStack = ReadInt(L"BulkStack", 1, 0, 1) != 0;
    g_cfg.log = ReadInt(L"Log", 1, 0, 1) != 0;
}

// ---- 1. duration by gun ------------------------------------------------------------------------
int EquippedGunSeconds(void* caster) {
    const char* items = static_cast<char*>(At<void*>(caster, 0xE8)) + 0x10CC;
    int best = 0;
    for (int i = 0; i < 9; ++i) {
        const int s = NageGunSeconds(*reinterpret_cast<const WORD*>(items + i * 0x3C));
        if (s > best) best = s;
    }
    return best;
}

// ebp of 0x45CC30: +8 caster, +10h skill {no,type}, -38h effect row {no,...}, -13h/-0Fh buff time in ms
void __cdecl OnKeepTime(char* ebp) {
    __try {
        if (!g_cfg.duration) return;
        void* caster = *reinterpret_cast<void**>(ebp + 8);
        const BYTE* skill = *reinterpret_cast<BYTE**>(ebp + 0x10);
        const WORD effectNo = **reinterpret_cast<WORD**>(ebp - 0x38);
        int& ms = *reinterpret_cast<int*>(ebp - 0x13);
        if (ms <= 0 || skill[1] != 7 || !NageIsHelpfulGunEffect(effectNo) || !IsPlayer(caster)) return;
        const int sec = EquippedGunSeconds(caster);
        if (sec <= 0) return;
        ms = sec * 1000;
        *reinterpret_cast<int*>(ebp - 0x0F) = ms;
        Log("buff caster=%u effect=%u seconds=%d", CharId(caster), effectNo, sec);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
DWORD g_keepTimeBack = VA_KEEPTIME + 6;
__declspec(naked) void KeepTimeStub() {
    __asm {
        pushfd
        pushad
        cld
        push ebp
        call OnKeepTime
        add esp, 4
        popad
        popfd
        mov ecx, dword ptr [ebp - 38h]
        mov dx, word ptr [ecx]
        jmp dword ptr [g_keepTimeBack]
    }
}

// ---- 2. keep buffs over a map change -------------------------------------------------------------
struct Entry { DWORD id, seenTick, count; Slot slot[SLOTS]; };
constexpr int ENTRIES = 4096;
struct Shared { DWORD magic; Entry entry[ENTRIES]; };
constexpr DWORD MAGIC = 0x3142474E;
Shared* g_shared = nullptr;
HANDLE g_mutex = nullptr;

class Lock {
public:
    Lock() { const DWORD r = WaitForSingleObject(g_mutex, 20); ok = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED; }
    ~Lock() { if (ok) ReleaseMutex(g_mutex); }
    bool ok;
};

// Linear probing; when no slot is free an entry nobody has refreshed for the grace time is reused.
Entry* FindEntry(DWORD id, DWORD now, bool create) {
    Entry* reuse = nullptr;
    for (int n = 0, i = id % ENTRIES; n < 64; ++n, i = (i + 1) % ENTRIES) {
        Entry& e = g_shared->entry[i];
        if (e.id == id) return &e;
        if (!reuse && (e.id == 0 || now - e.seenTick > g_cfg.graceSec * 1000u)) reuse = &e;
        if (e.id == 0) break;
    }
    if (!create || !reuse) return nullptr;
    memset(reuse, 0, sizeof *reuse);
    reuse->id = id;
    return reuse;
}

struct Local {
    DWORD since, savedTick, lastTick, nextResyncTick, liveSig;
    void* state;
    int resyncLeft;
    bool pending;
};
std::unordered_map<DWORD, Local> g_local;

bool Travels(const Slot& s) { return s.skillNo != 0 && s.effect != 0 && (s.skillType == 6 || s.skillType == 7) && s.remainMs > 0; }

DWORD LiveSig(void* st) {
    Slot* live = &At<Slot>(st, 0x25C);
    DWORD h = 2166136261u;
    auto mix = [&h](BYTE b) { h ^= b; h *= 16777619u; };
    DWORD count = 0;
    for (int i = 0; i < SLOTS; ++i) {
        if (!Travels(live[i])) continue;
        mix(live[i].skillNo);
        mix(live[i].effect);
        mix(live[i].skillType);
        mix(live[i].level);
        const BYTE* vb = reinterpret_cast<const BYTE*>(&live[i].value);
        for (int k = 0; k < 4; ++k) mix(vb[k]);
        ++count;
    }
    mix(static_cast<BYTE>(count));
    return h;
}

int ResendToPlayer(void* world, DWORD id, void* st) {
    Slot* live = &At<Slot>(st, 0x25C);
    int sent = 0;
    for (int i = 0; i < SLOTS; ++i) {
        const Slot& s = live[i];
        if (!Travels(s)) continue;
        BuffPacket p = { 0x2898, id, id, s.effect, s.skillType, s.skillNo, s.value, s.remainMs, 0, 0, s.level };
        using One = DWORD(__thiscall*)(void*, DWORD, void*, DWORD);
        reinterpret_cast<One>(VA_SEND_ONE)(world, id, &p, sizeof p);
        ++sent;
    }
    return sent;
}

void* FindAct(BYTE type, BYTE no) {
    using Fn = void*(__thiscall*)(void*, DWORD, DWORD);
    return reinterpret_cast<Fn>(VA_FIND_ACT)(reinterpret_cast<void*>(0x56E178), type, no);
}

void Save(DWORD id, void* st, DWORD now) {
    Lock lock;
    if (!lock.ok) return;
    Slot* live = &At<Slot>(st, 0x25C);
    int n = 0;
    Slot keep[SLOTS];
    for (int i = 0; i < SLOTS; ++i) if (Travels(live[i])) keep[n++] = live[i];
    Entry* e = FindEntry(id, now, n > 0);
    if (!e) return;
    memcpy(e->slot, keep, n * sizeof(Slot));
    e->count = n;
    e->seenTick = now;
}

int Restore(void* world, DWORD id, void* st, DWORD now) {
    Slot saved[SLOTS];
    int n = 0;
    DWORD away = 0;
    {
        Lock lock;
        if (!lock.ok) return 0;
        Entry* e = FindEntry(id, now, false);
        if (!e || e->count == 0 || e->count > SLOTS) return 0;
        away = now - e->seenTick;
        if (away > g_cfg.graceSec * 1000u) { e->count = 0; return 0; }
        n = e->count;
        memcpy(saved, e->slot, n * sizeof(Slot));
    }
    int done = 0;
    for (int i = 0; i < n; ++i) {
        Slot s = saved[i];
        s.remainMs -= static_cast<int>(away);
        s.lastSyncMs = s.remainMs;
        if (!Travels(s) || At<BYTE>(st, 0x1AC + s.effect) != 0) continue;   // already running here
        void* act = FindAct(s.skillType, s.skillNo);
        if (!act || At<BYTE>(act, 0x79) == 4) continue;
        using Add = DWORD(__thiscall*)(void*, Slot*, void*);
        if ((reinterpret_cast<Add>(VA_ADD_BUFF)(st, &s, act) & 0xFF) == 0) continue;
        BuffPacket p = { 0x2898, id, id, s.effect, s.skillType, s.skillNo, s.value, s.remainMs, 0, 0, s.level };
        using Area = void(__thiscall*)(void*, DWORD, void*, DWORD, DWORD);
        using One = DWORD(__thiscall*)(void*, DWORD, void*, DWORD);
        reinterpret_cast<Area>(VA_SEND_AREA)(world, id, &p, sizeof p, 0);
        reinterpret_cast<One>(VA_SEND_ONE)(world, id, &p, sizeof p);
        ++done;
    }
    if (done) Log("restore player=%u buffs=%d away=%ums", id, done, away);
    return done;
}

void AfterTick(void* world, void* ch, DWORD now, bool firstTick) {
    __try {
        if (!g_cfg.keep || !IsPlayer(ch)) return;
        const DWORD id = CharId(ch);
        void* st = State(ch);
        Local& l = g_local[id];
        const bool reentered = (l.lastTick != 0 && (now - l.lastTick) >= 2500);
        if (firstTick || l.state != st || reentered) {
            l = { now, now, now, 0, 0, st, 0, true };
        }
        l.lastTick = now;
        if (l.pending) {
            if (now - l.since < static_cast<DWORD>(g_cfg.restoreDelayMs)) return;
            l.pending = false;
            const int done = Restore(world, id, st, now);
            Save(id, st, now);
            l.savedTick = now;
            l.liveSig = LiveSig(st);
            if (done > 0) {
                l.resyncLeft = 2;
                l.nextResyncTick = now + 3500;
            }
        } else {
            if (l.resyncLeft > 0 && static_cast<int>(now - l.nextResyncTick) >= 0) {
                const int resent = ResendToPlayer(world, id, st);
                if (resent > 0) Log("resync player=%u buffs=%d left=%d", id, resent, l.resyncLeft - 1);
                l.resyncLeft--;
                l.nextResyncTick = (l.resyncLeft > 0) ? (now + 4500) : 0;
            }
            const DWORD sig = LiveSig(st);
            if (sig != l.liveSig || (now - l.savedTick) >= 1000) {
                l.savedTick = now;
                l.liveSig = sig;
                Save(id, st, now);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void __fastcall TickHook(void* world, void*, void* ch, DWORD now) {
    void* st = ch ? State(ch) : nullptr;
    const bool first = st && At<DWORD>(st, 0x258) == 0;
    using Tick = void(__thiscall*)(void*, void*, DWORD);
    reinterpret_cast<Tick>(VA_TICK)(world, ch, now);
    AfterTick(world, ch, now, first);
}

// ---- 3. bulk stack move / drop -----------------------------------------------------------------
void SendSysServer(void* sysConn, const void* buf, DWORD len) {
    void* netMgr = *reinterpret_cast<void**>(VA_NETMGR_PTR);
    if (!netMgr || !sysConn) return;
    void** vtbl = *reinterpret_cast<void***>(netMgr);
    using FnSend = void(__stdcall*)(void*, DWORD, const void*, DWORD, DWORD);
    reinterpret_cast<FnSend>(vtbl[0x38 / 4])(netMgr, *reinterpret_cast<DWORD*>(static_cast<char*>(sysConn) + 4), buf, len, 0);
}

void SendBulkReply(void* world, DWORD charId, int seq, int moved) {
    BulkReplyPkt rep = { 0x272F, static_cast<WORD>(0xE000 | ((seq & 0xF) << 8) | (moved & 0xFF)) };
    using One = DWORD(__thiscall*)(void*, DWORD, void*, DWORD);
    reinterpret_cast<One>(VA_SEND_ONE)(world, charId, &rep, sizeof rep);
}

bool DetachOne(void* ch, void* inv, int srcC, BYTE srcSlot, BYTE* outItem3C) {
    memset(outItem3C, 0, 0x3C);
    if (srcC == 0) {
        using Fn = int(__thiscall*)(void*, void*, BYTE);
        return reinterpret_cast<Fn>(VA_INV_DETACH)(inv, outItem3C, srcSlot) != 0;
    }
    using Fn = BYTE(__thiscall*)(void*, void*, BYTE);
    return reinterpret_cast<Fn>(VA_OFFI_DETACH)(static_cast<char*>(ch) + 0x1F2, outItem3C, srcSlot) != 0;
}

bool AttachOne(void* ch, void* inv, int dstC, BYTE dstSlot, BYTE* item3C) {
    if (dstC == 0) {
        using Fn = int(__thiscall*)(void*, void*, BYTE, BYTE);
        return reinterpret_cast<Fn>(VA_INV_ATTACH)(inv, item3C, dstSlot, 1) != 0;
    }
    using Fn = BYTE(__thiscall*)(void*, void*, BYTE);
    return reinterpret_cast<Fn>(VA_OFFI_ATTACH)(static_cast<char*>(ch) + 0x1F2, item3C, dstSlot) != 0;
}

int __cdecl HandleBulkStack(const BYTE* pkt) {
    __try {
        if (!g_cfg.bulkStack || !pkt) return 0;
        const WORD w1 = *reinterpret_cast<const WORD*>(pkt + 6);
        const WORD w2 = *reinterpret_cast<const WORD*>(pkt + 8);
        const int magic = (w1 >> 12) & 0xF;
        if (magic != 0xE && magic != 0xF) return 0;

        const DWORD charId = *reinterpret_cast<const DWORD*>(pkt + 2);
        const int seq = (w1 >> 8) & 0xF;
        const int srcC = (w1 >> 7) & 1;
        const BYTE srcSlot = static_cast<BYTE>(w1 & 0x7F);
        const int dstC = (w2 >> 15) & 1;
        const BYTE dstSlot = static_cast<BYTE>((w2 >> 8) & 0x7F);
        const int want = w2 & 0xFF;

        void* world = *reinterpret_cast<void**>(VA_WORLD_PTR);
        if (!world) return 1;
        using FindCharFn = void*(__thiscall*)(void*, DWORD);
        void* ch = reinterpret_cast<FindCharFn>(VA_FIND_CHAR)(world, charId);
        if (!ch || !IsPlayer(ch)) return 1;

        auto validSlot = [](int c, BYTE s) { return c == 0 ? s < 18 : s < 100; };
        if (At<BYTE>(ch, 0x1A0) == 5 || want < 1 || want > 255 || !validSlot(srcC, srcSlot)) {
            SendBulkReply(world, charId, seq, 0);
            return 1;
        }
        using GetInvFn = void*(__thiscall*)(void*);
        void* inv = reinterpret_cast<GetInvFn>(VA_GET_INV)(ch);
        using HasHandFn = int(__thiscall*)(void*);
        if (!inv || reinterpret_cast<HasHandFn>(VA_HAS_HAND)(inv) != 0) {
            SendBulkReply(world, charId, seq, 0);
            return 1;
        }
        void* sysMgr = *reinterpret_cast<void**>(VA_SYSMGR_PTR);
        using FindSysFn = void*(__thiscall*)(void*, DWORD);
        void* sysConn = sysMgr ? reinterpret_cast<FindSysFn>(VA_FIND_SYSSRV)(sysMgr, 0x1389) : nullptr;
        if (!sysConn || !*reinterpret_cast<void**>(VA_NETMGR_PTR)) {
            SendBulkReply(world, charId, seq, 0);
            return 1;
        }

        int moved = 0;
        if (magic == 0xE) {
            if (!validSlot(dstC, dstSlot) || (srcC == dstC && srcSlot == dstSlot)) {
                SendBulkReply(world, charId, seq, 0);
                return 1;
            }
            const WORD detOp = srcC == 0 ? 0x0C0C : 0x0E0D;
            const WORD attOp = dstC == 0 ? 0x0C0B : 0x0E0B;
            for (int i = 0; i < want; ++i) {
                BYTE item3C[0x3C];
                if (!DetachOne(ch, inv, srcC, srcSlot, item3C)) break;
                if (!AttachOne(ch, inv, dstC, dstSlot, item3C)) {
                    AttachOne(ch, inv, srcC, srcSlot, item3C);
                    break;
                }
                DbSlotPkt d1 = { detOp, charId, srcSlot };
                DbSlotPkt d2 = { attOp, charId, dstSlot };
                SendSysServer(sysConn, &d1, sizeof d1);
                SendSysServer(sysConn, &d2, sizeof d2);
                ++moved;
            }
            SendBulkReply(world, charId, seq, moved);
            if (moved > 0) Log("bulk_move player=%u %d:%u->%d:%u moved=%d/%d", charId, srcC, srcSlot, dstC, dstSlot, moved, want);
        } else {
            using GetIndoorFn = WORD(__thiscall*)(void*);
            using GetPosFn = void*(__thiscall*)(void*);
            if (reinterpret_cast<GetIndoorFn>(VA_GET_INDOOR)(ch) != 0) {
                SendBulkReply(world, charId, seq, 0);
                return 1;
            }
            void* pos = reinterpret_cast<GetPosFn>(VA_GET_CHAR_POS)(ch);
            if (!pos) {
                SendBulkReply(world, charId, seq, 0);
                return 1;
            }
            const BYTE floor = At<BYTE>(pos, 4);
            const float px = At<float>(pos, 5);
            const float pz = At<float>(pos, 0x0D);
            const double scale = *reinterpret_cast<const double*>(VA_DROP_SCALE_DBL);
            const WORD detOp = srcC == 0 ? 0x0C0C : 0x0E0D;
            using AddDropFn = BYTE(__thiscall*)(void*, void*, float, float, BYTE, DWORD*, DWORD, DWORD);
            using AreaFn = void(__thiscall*)(void*, DWORD, void*, DWORD, DWORD);
            for (int i = 0; i < want; ++i) {
                BYTE item3C[0x3C];
                if (!DetachOne(ch, inv, srcC, srcSlot, item3C)) break;
                DWORD serial = 0;
                if ((reinterpret_cast<AddDropFn>(VA_WORLD_ADD_DROP)(world, item3C, px, pz, floor, &serial, 0, 0) & 0xFF) == 0) {
                    AttachOne(ch, inv, srcC, srcSlot, item3C);
                    break;
                }
                DbSlotPkt d1 = { detOp, charId, srcSlot };
                DbDropPkt d2 = { 0x0C0A, charId, serial };
                SendSysServer(sysConn, &d1, sizeof d1);
                SendSysServer(sysConn, &d2, sizeof d2);
                const WORD itemId = *reinterpret_cast<WORD*>(item3C);
                const DWORD extra = *reinterpret_cast<DWORD*>(item3C + 2);
                const WORD tileX = scale > 0.0 ? static_cast<WORD>(static_cast<int>(px / scale)) : 0;
                const WORD tileZ = scale > 0.0 ? static_cast<WORD>(static_cast<int>(pz / scale)) : 0;
                AreaDropPkt area = { 0x0C05, itemId, extra, serial, floor, tileX, tileZ };
                reinterpret_cast<AreaFn>(VA_SEND_AREA)(world, charId, &area, sizeof area, 0);
                ++moved;
            }
            SendBulkReply(world, charId, seq, moved);
            if (moved > 0) Log("bulk_drop player=%u %d:%u moved=%d/%d", charId, srcC, srcSlot, moved, want);
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 1;
    }
}

DWORD g_case0C12Back = VA_CASE_0C12 + 9;
DWORD g_case0C12End = VA_SWITCH_END;
__declspec(naked) void BulkStackStub() {
    __asm {
        pushfd
        pushad
        cld
        push dword ptr [ebp + 0Ch]
        call HandleBulkStack
        add esp, 4
        test eax, eax
        popad
        jz normal_drop
        popfd
        jmp dword ptr [g_case0C12End]
    normal_drop:
        popfd
        mov eax, dword ptr [ebp + 0Ch]
        mov dword ptr [ebp - 0B6E4h], eax
        jmp dword ptr [g_case0C12Back]
    }
}

// ---- install -----------------------------------------------------------------------------------
bool Same(uintptr_t va, const char* bytes, size_t n) {
    __try { return memcmp(reinterpret_cast<void*>(va), bytes, n) == 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
DWORD Target(uintptr_t callVa) { return *reinterpret_cast<int*>(callVa + 1) + callVa + 5; }
void WriteBytes(uintptr_t va, const void* bytes, size_t len) {
    DWORD old;
    if (!VirtualProtect(reinterpret_cast<void*>(va), len, PAGE_EXECUTE_READWRITE, &old)) return;
    memcpy(reinterpret_cast<void*>(va), bytes, len);
    VirtualProtect(reinterpret_cast<void*>(va), len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(va), len);
}
void Write(uintptr_t va, BYTE op, void* to, size_t len) {
    DWORD old;
    if (!VirtualProtect(reinterpret_cast<void*>(va), len, PAGE_EXECUTE_READWRITE, &old)) return;
    BYTE* p = reinterpret_cast<BYTE*>(va);
    p[0] = op;
    *reinterpret_cast<int*>(p + 1) = static_cast<int>(reinterpret_cast<uintptr_t>(to) - va - 5);
    for (size_t i = 5; i < len; ++i) p[i] = 0x90;
    VirtualProtect(p, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, len);
}
bool CallReachesTick() {   // the call goes through one linker thunk (jmp)
    __try {
        if (*reinterpret_cast<BYTE*>(VA_TICK_CALL) != 0xE8) return false;
        const DWORD t = Target(VA_TICK_CALL);
        return t == VA_TICK || (*reinterpret_cast<BYTE*>(t) == 0xE9 && Target(t) == VA_TICK);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool OpenShared() {
    wchar_t name[64];
    swprintf_s(name, L"Local\\NageBuffKeep1");
    g_mutex = CreateMutexW(nullptr, FALSE, L"Local\\NageBuffKeep1.lock");
    HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), name);
    if (!g_mutex || !map) return false;
    g_shared = static_cast<Shared*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
    if (g_shared) g_shared->magic = MAGIC;
    return g_shared != nullptr;
}
bool g_installed = false;
void Install() {
    LoadConfig();
    const bool ok = Same(VA_KEEPTIME, "\x8B\x4D\xC8\x66\x8B\x11\x52", 7) && CallReachesTick() &&
        Same(VA_TICK, "\x55\x8B\xEC\x81\xEC\x8C\x00\x00\x00", 9) && Same(VA_FIND_ACT, "\x55\x8B\xEC", 3) &&
        Same(VA_ADD_BUFF, "\x55\x8B\xEC\x83\xEC\x48", 6) && Same(VA_SEND_AREA, "\x55\x8B\xEC\x83\xEC\x5C", 6) &&
        Same(VA_SEND_ONE, "\x55\x8B\xEC\x83\xEC\x4C", 6);
    if (!ok) { Log("NOT INSTALLED: this is not the expected map server"); return; }
    if (g_cfg.keep && !OpenShared()) { g_cfg.keep = false; Log("shared memory failed, keep is off"); }
    if (g_cfg.duration) Write(VA_KEEPTIME, 0xE9, reinterpret_cast<void*>(&KeepTimeStub), 6);
    if (g_cfg.keep) Write(VA_TICK_CALL, 0xE8, reinterpret_cast<void*>(&TickHook), 5);
    bool unlockDone = false;
    if (g_cfg.unlockMaxMapLv) {
        if (Same(VA_CAN_ENTER_J1, "\x39\x41\x5C\x7C\x15", 5) &&
            Same(VA_CAN_ENTER_J2, "\x39\x42\x64\x7D\x07", 5) &&
            Same(VA_CAN_ENTER_J3, "\x39\x42\x5C\x7C\x15", 5) &&
            Same(VA_CAN_ENTER_J4, "\x39\x41\x64\x7D\x07", 5)) {
            static const BYTE nop2[2] = { 0x90, 0x90 };
            static const BYTE jmp7[2] = { 0xEB, 0x07 };
            WriteBytes(VA_CAN_ENTER_J1 + 3, nop2, 2);
            WriteBytes(VA_CAN_ENTER_J2 + 3, jmp7, 2);
            WriteBytes(VA_CAN_ENTER_J3 + 3, nop2, 2);
            WriteBytes(VA_CAN_ENTER_J4 + 3, jmp7, 2);
            unlockDone = true;
        } else {
            Log("WARN: CanEnterMap bytes mismatch, unlock skipped");
        }
    }
    bool bulkDone = false;
    if (g_cfg.bulkStack) {
        if (Same(VA_CASE_0C12, "\x8B\x45\x0C\x89\x85\x1C\x49\xFF\xFF", 9) &&
            Same(VA_FIND_CHAR, "\x55\x8B\xEC", 3) && Same(VA_FIND_SYSSRV, "\x55\x8B\xEC", 3) &&
            Same(VA_GET_INV, "\x55\x8B\xEC", 3) && Same(VA_HAS_HAND, "\x55\x8B\xEC", 3) &&
            Same(VA_INV_ATTACH, "\x55\x8B\xEC", 3) && Same(VA_INV_DETACH, "\x55\x8B\xEC", 3) &&
            Same(VA_OFFI_ATTACH, "\x55\x8B\xEC", 3) && Same(VA_OFFI_DETACH, "\x55\x8B\xEC", 3) &&
            Same(VA_GET_CHAR_POS, "\x55\x8B\xEC", 3) && Same(VA_GET_INDOOR, "\x55\x8B\xEC", 3) &&
            Same(VA_WORLD_ADD_DROP, "\x55\x8B\xEC", 3)) {
            Write(VA_CASE_0C12, 0xE9, reinterpret_cast<void*>(&BulkStackStub), 9);
            bulkDone = true;
        } else {
            Log("WARN: BulkStack bytes mismatch, bulk skipped");
        }
    }
    g_installed = true;
    Log("installed duration=%d keep=%d unlock_max_map_lv=%d bulk_stack=%d web=%d +0..+7=%d,%d,%d,%d,%d,%d,%d,%d",
        g_cfg.duration, g_cfg.keep, unlockDone ? 1 : 0, bulkDone ? 1 : 0, g_cfg.webSec,
        g_cfg.sec[0], g_cfg.sec[1], g_cfg.sec[2], g_cfg.sec[3], g_cfg.sec[4], g_cfg.sec[5], g_cfg.sec[6], g_cfg.sec[7]);
}
} // namespace

int NageGunPlus(WORD id) {
    if (id == 13439) return 100;                                          // web gun SH-Aegis Cannon
    if ((id >= 22501 && id <= 22521) || id == 55593) return 0;            // plain guns
    if (id >= 12881 && id <= 12884) return 7 + (id - 12881);               // 126LevelGun +7..+10, ops/high_guns.json
    if (id == 13453 || id == 13454 || (id >= 13482 && id <= 13490)) return 7; // the other guns' +7, ops/plus7_items.json
    // +1..+3 come in blocks of ten, in this order, for each of these runs
    if (id >= 12861 && id <= 12890) return 1 + (id - 12861) / 10;
    if (id >= 12951 && id <= 13400) return 1 + ((id - 12951) / 10) % 3;
    if (id >= 13411 && id <= 13420) return 2;
    if (id >= 13421 && id <= 13430) return 3;
    if (id >= 13448 && id <= 13450) return 2;
    if (id >= 13451 && id <= 13459) return 3;
    if (id >= 13491 && id <= 13550) return 1 + ((id - 13491) / 10) % 3;
    if (id >= 13821 && id <= 14210) return 4 + ((id - 13821) / 10) % 3;   // +4..+6
    return -1;
}
int NageGunSeconds(WORD id) {
    const int plus = NageGunPlus(id);
    return plus < 0 ? 0 : plus == 100 ? g_cfg.webSec : g_cfg.sec[plus > 10 ? 10 : plus];
}
bool NageIsHelpfulGunEffect(WORD no) { return no == 26 || no == 27 || (no >= 30 && no <= 35); }
extern "C" __declspec(dllexport) int NageBuffInstalled() { return g_installed ? 1 : 0; }

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        GetModuleFileNameW(h, g_ini, MAX_PATH);
        if (wchar_t* dot = wcsrchr(g_ini, L'.')) *dot = 0;
        wcscpy_s(g_log, g_ini);
        wcscat_s(g_log, L".log");
        wcscat_s(g_ini, L".ini");
        Install();
    }
    return TRUE;
}
