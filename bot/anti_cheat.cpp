#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <mmsystem.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <string>

#include "anti_cheat.h"
#include "game_api.h"
#include "bot_engine.h"

#pragma comment(lib, "winmm.lib")

namespace nage {
namespace AntiCheat {

namespace {

constexpr uint64_t TOOL_CHECK_INTERVAL_MS      = 3000ULL;
constexpr uint64_t SPEED_CHECK_INTERVAL_MS     = 2500ULL;
constexpr uint64_t SPEED_MAX_WINDOW_MS         = 12000ULL;
constexpr uint64_t INTEGRITY_CHECK_INTERVAL_MS = 5000ULL;
constexpr int      SPEEDHACK_STRIKE_LIMIT      = 3;

struct CodeRegion {
    const char* name;
    uintptr_t va;
    size_t len;
    uint64_t baselineFnv;
    uint32_t baselineCrc;
    bool active;
};

// Critical read-only .text regions verified identical on N-Age-Play.exe & N-Age-Play.normal-192.exe.
// Snapshotted AFTER InstallClientStabilityPatches() completes.
CodeRegion g_regions[] = {
    { "CanAct",        0x00454B50, 0x100, 0, 0, false },
    { "FindItemGuard", 0x00454DD0, 0x040, 0, 0, false },
    { "SkillMeleeRng", 0x004987C0, 0x100, 0, 0, false },
    { "SkillClassify", 0x00522A30, 0x200, 0, 0, false },
    { "Movement",      0x005340A0, 0x200, 0, 0, false },
    { "Heading",       0x00535AA0, 0x100, 0, 0, false },
    { "Ping292F_A",    0x00566400, 0x100, 0, 0, false },
    { "Ping292F_B",    0x00566B80, 0x180, 0, 0, false },
    { "Ping292F_C",    0x00570390, 0x100, 0, 0, false },
    { "PacketSend",    0x00602750, 0x180, 0, 0, false },
    { "Pickup",        0x00603510, 0x100, 0, 0, false },
    { "UseItemHook",   0x00603810, 0x080, 0, 0, false },
    { "Pathfind",      0x0060FFA0, 0x180, 0, 0, false },
};

volatile LONG g_active = 0;
volatile LONG g_violated = 0;

uint64_t g_lastToolCheckWallMs = 0;
uint64_t g_lastIntegrityCheckWallMs = 0;

uint64_t      g_lastSpeedWallMs = 0;
ULONGLONG     g_lastSpeedGtc64  = 0;
DWORD         g_lastSpeedTgt    = 0;
LARGE_INTEGER g_qpcFreq         = {};
LARGE_INTEGER g_lastSpeedQpc    = {};
int           g_speedhackStreak = 0;

uint64_t GetWallClockMs() {
    FILETIME ft = {};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER uli = {};
    uli.LowPart  = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    return uli.QuadPart / 10000ULL;
}

void ResetSpeedBaseline(uint64_t nowWallMs) {
    g_lastSpeedWallMs = nowWallMs;
    g_lastSpeedGtc64  = GetTickCount64();
    g_lastSpeedTgt    = timeGetTime();
    QueryPerformanceCounter(&g_lastSpeedQpc);
}

// Pure POD + SEH helper (no C++ objects with destructors in SEH frame)
bool SafeHashCodeRegion(uintptr_t va, size_t len, uint64_t& outFnv, uint32_t& outCrc) {
    if (va < 0x10000 || len == 0) return false;
    __try {
        const volatile uint8_t* p = reinterpret_cast<const volatile uint8_t*>(va);
        uint64_t fnv = 14695981039346656037ULL;
        uint32_t crc = 0xFFFFFFFFu;
        for (size_t i = 0; i < len; ++i) {
            uint8_t b = p[i];
            fnv ^= static_cast<uint64_t>(b);
            fnv *= 1099511628211ULL;
            crc ^= static_cast<uint32_t>(b);
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
            }
        }
        outFnv = fnv;
        outCrc = ~crc;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::wstring ToLowerWide(const wchar_t* s) {
    std::wstring out;
    if (!s) return out;
    while (*s) {
        out.push_back(static_cast<wchar_t>(std::towlower(*s)));
        ++s;
    }
    return out;
}

std::string WideToAsciiSafe(const std::wstring& s) {
    std::string out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c >= 0x20 && c < 0x7F) out.push_back(static_cast<char>(c));
        else out.push_back('?');
    }
    return out;
}

void TriggerViolation(const char* reason) {
    if (InterlockedExchange(&g_violated, 1) != 0) return;
    InterlockedExchange(&g_active, 0);

    GetBotEngine().Stop(L"ตรวจพบโปรแกรมช่วยเล่น");
    BotLog("ANTICHEAT VIOLATION: %s", reason ? reason : "unknown");

    MessageBoxW(
        GetGameHwnd(),
        L"ระบบป้องกันการโกงตรวจพบโปรแกรมช่วยเล่นหรือการแก้ไขหน่วยความจำของเกม กรุณาปิดโปรแกรมดังกล่าวแล้วเข้าเกมใหม่",
        L"N-Age 9.0 Anti-Cheat",
        MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);

    ExitProcess(0xAC);
}

bool MatchesKnownCheatProcessName(const std::wstring& exeLower) {
    if (exeLower.empty()) return false;
    if (exeLower == L"rpe.exe") return true;

    static const wchar_t* kCheatProcSubstrings[] = {
        L"cheatengine",
        L"cheat engine",
        L"wpepro",
        L"wpe pro",
        L"ollydbg",
        L"x32dbg",
        L"x64dbg",
        L"speedgear",
        L"artmoney",
        L"processhacker",
    };
    for (const wchar_t* pat : kCheatProcSubstrings) {
        if (exeLower.find(pat) != std::wstring::npos) {
            return true;
        }
    }
    return false;
}

bool IsSafeHostWindowClass(const std::wstring& clsLower) {
    if (clsLower.empty()) return false;
    if (clsLower.find(L"chrome_widgetwin") != std::wstring::npos) return true;
    if (clsLower.rfind(L"hwndwrapper[", 0) == 0) return true; // Visual Studio & WPF apps

    static const wchar_t* kSafeClasses[] = {
        L"mozillawindowclass",
        L"consolewindowclass",
        L"cascadia_hosting_window_class",
        L"pseudoconsolewindow",
        L"cabinetwclass",
        L"explorewclass",
        L"progman",
        L"workerw",
        L"shell_traywnd",
        L"notepad",
        L"notepad++",
        L"applicationframewindow",
        L"xlmain",
        L"opusapp",
        L"mspaintapp",
    };
    for (const wchar_t* safe : kSafeClasses) {
        if (clsLower == safe) return true;
    }
    return false;
}

bool IsSafeHostProcess(DWORD pid) {
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return false;
    wchar_t pathBuf[MAX_PATH] = {};
    DWORD sz = MAX_PATH;
    bool safe = false;
    if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &sz) && sz > 0) {
        std::wstring full = ToLowerWide(pathBuf);
        size_t slash = full.find_last_of(L"\\/");
        std::wstring base = (slash != std::wstring::npos) ? full.substr(slash + 1) : full;
        static const wchar_t* kSafeExes[] = {
            L"chrome.exe", L"msedge.exe", L"firefox.exe", L"brave.exe", L"opera.exe",
            L"vivaldi.exe", L"code.exe", L"devenv.exe", L"notepad.exe", L"notepad++.exe",
            L"windowsterminal.exe", L"powershell.exe", L"pwsh.exe", L"cmd.exe",
            L"explorer.exe", L"discord.exe", L"slack.exe", L"teams.exe",
            L"winword.exe", L"excel.exe", L"antigravity.exe",
        };
        for (const wchar_t* ex : kSafeExes) {
            if (base == ex) {
                safe = true;
                break;
            }
        }
    }
    CloseHandle(hProc);
    return safe;
}

bool MatchesKnownCheatWindowClass(const std::wstring& clsLower) {
    if (clsLower.empty()) return false;
    static const wchar_t* kCheatClasses[] = {
        L"ollydbg",
        L"cheatengine",
        L"wpepro",
        L"wpe pro",
        L"artmoney",
        L"processhacker",
    };
    for (const wchar_t* pat : kCheatClasses) {
        if (clsLower.find(pat) != std::wstring::npos) return true;
    }
    return false;
}

bool MatchesKnownCheatWindowTitle(const std::wstring& titleLower) {
    if (titleLower.empty()) return false;
    if (titleLower == L"rpe" || titleLower == L"rpe.exe" ||
        titleLower.rfind(L"rpe ", 0) == 0 || titleLower.find(L"rpe.exe") != std::wstring::npos) {
        return true;
    }
    static const wchar_t* kCheatTitles[] = {
        L"cheat engine",
        L"cheatengine",
        L"wpe pro",
        L"wpepro",
        L"ollydbg",
        L"x32dbg",
        L"x64dbg",
        L"speed gear",
        L"speedgear",
        L"artmoney",
        L"process hacker",
        L"processhacker",
    };
    for (const wchar_t* pat : kCheatTitles) {
        if (titleLower.find(pat) != std::wstring::npos) return true;
    }
    return false;
}

struct WindowScanCtx {
    DWORD selfPid = 0;
    bool detected = false;
    char reason[256] = {};
};

BOOL CALLBACK EnumCheatWindowsProc(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<WindowScanCtx*>(lp);
    if (!ctx || ctx->detected) return FALSE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == ctx->selfPid) return TRUE;

    wchar_t clsBuf[128] = {};
    int clsLen = GetClassNameW(hwnd, clsBuf, 127);
    std::wstring clsLower = (clsLen > 0) ? ToLowerWide(clsBuf) : L"";

    if (MatchesKnownCheatWindowClass(clsLower)) {
        ctx->detected = true;
        std::string clsAscii = WideToAsciiSafe(clsLower);
        std::snprintf(ctx->reason, sizeof(ctx->reason), "Forbidden tool window class: %s", clsAscii.c_str());
        return FALSE;
    }

    if (IsSafeHostWindowClass(clsLower)) {
        return TRUE;
    }

    if (!IsWindowVisible(hwnd)) {
        return TRUE;
    }

    wchar_t titleBuf[256] = {};
    int titleLen = GetWindowTextW(hwnd, titleBuf, 255);
    if (titleLen <= 0) return TRUE;

    std::wstring titleLower = ToLowerWide(titleBuf);
    if (MatchesKnownCheatWindowTitle(titleLower)) {
        if (!IsSafeHostProcess(pid)) {
            ctx->detected = true;
            std::string titleAscii = WideToAsciiSafe(titleLower);
            std::snprintf(ctx->reason, sizeof(ctx->reason), "Forbidden tool window: %s", titleAscii.c_str());
            return FALSE;
        }
    }
    return TRUE;
}

void CheckDebuggersAndCheatTools() {
    // 1. Debugger detection
    if (IsDebuggerPresent()) {
        TriggerViolation("Debugger detected (IsDebuggerPresent)");
        return;
    }
    BOOL remoteDbg = FALSE;
    if (CheckRemoteDebuggerPresent(GetCurrentProcess(), &remoteDbg) && remoteDbg) {
        TriggerViolation("Remote debugger detected (CheckRemoteDebuggerPresent)");
        return;
    }

    // 2. Process snapshot scan for known cheat tools
    DWORD selfPid = GetCurrentProcessId();
    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe = {};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(hSnap, &pe)) {
            do {
                if (pe.th32ProcessID == selfPid) continue;
                std::wstring exeLower = ToLowerWide(pe.szExeFile);
                if (MatchesKnownCheatProcessName(exeLower)) {
                    CloseHandle(hSnap);
                    char reason[256] = {};
                    std::string exeAscii = WideToAsciiSafe(exeLower);
                    std::snprintf(reason, sizeof(reason), "Forbidden cheat process: %s", exeAscii.c_str());
                    TriggerViolation(reason);
                    return;
                }
            } while (Process32NextW(hSnap, &pe));
        }
        CloseHandle(hSnap);
    }

    // 3. Window class/title scan (catches renamed cheat executables while ignoring browsers/IDEs)
    WindowScanCtx ctx = {};
    ctx.selfPid = selfPid;
    EnumWindows(EnumCheatWindowsProc, reinterpret_cast<LPARAM>(&ctx));
    if (ctx.detected) {
        TriggerViolation(ctx.reason);
    }
}

void CheckSpeedhackDrift(uint64_t nowWallMs) {
    if (g_lastSpeedWallMs == 0 || nowWallMs < g_lastSpeedWallMs) {
        // Initial baseline or backwards NTP clock step -> re-anchor cleanly
        ResetSpeedBaseline(nowWallMs);
        g_speedhackStreak = 0;
        return;
    }

    uint64_t dWallMs = nowWallMs - g_lastSpeedWallMs;
    if (dWallMs < SPEED_CHECK_INTERVAL_MS) {
        return;
    }

    ULONGLONG nowGtc64 = GetTickCount64();
    DWORD     nowTgt   = timeGetTime();
    LARGE_INTEGER nowQpc = {};
    QueryPerformanceCounter(&nowQpc);

    // If system slept/suspended or wall-clock jumped massively (>12s), re-anchor without false positive
    if (dWallMs > SPEED_MAX_WINDOW_MS) {
        ResetSpeedBaseline(nowWallMs);
        g_speedhackStreak = 0;
        return;
    }

    double dWall = static_cast<double>(dWallMs);
    double dGtc  = (nowGtc64 >= g_lastSpeedGtc64) ? static_cast<double>(nowGtc64 - g_lastSpeedGtc64) : 0.0;
    double dTgt  = static_cast<double>(static_cast<DWORD>(nowTgt - g_lastSpeedTgt));
    double dQpc  = (g_qpcFreq.QuadPart > 0 && nowQpc.QuadPart >= g_lastSpeedQpc.QuadPart)
        ? (static_cast<double>(nowQpc.QuadPart - g_lastSpeedQpc.QuadPart) * 1000.0 / static_cast<double>(g_qpcFreq.QuadPart))
        : dWall;

    g_lastSpeedWallMs = nowWallMs;
    g_lastSpeedGtc64  = nowGtc64;
    g_lastSpeedTgt    = nowTgt;
    g_lastSpeedQpc    = nowQpc;

    double rGtc = dGtc / dWall;
    double rTgt = dTgt / dWall;
    double rQpc = dQpc / dWall;

    bool tooFast = (rTgt > 1.40 || rGtc > 1.40 || rQpc > 1.40);
    bool tooSlow = (rTgt < 0.50 || rGtc < 0.50 || rQpc < 0.50);

    if (tooFast || tooSlow) {
        ++g_speedhackStreak;
        BotLog("ANTICHEAT WARN: Clock drift sample %d/%d (gtc=%.2fx tgt=%.2fx qpc=%.2fx wall=%llums)",
            g_speedhackStreak, SPEEDHACK_STRIKE_LIMIT, rGtc, rTgt, rQpc,
            static_cast<unsigned long long>(dWallMs));
        if (g_speedhackStreak >= SPEEDHACK_STRIKE_LIMIT) {
            char reason[256] = {};
            std::snprintf(reason, sizeof(reason),
                "Speedhack clock drift detected (gtc=%.2fx tgt=%.2fx qpc=%.2fx)",
                rGtc, rTgt, rQpc);
            TriggerViolation(reason);
        }
    } else {
        g_speedhackStreak = 0;
    }
}

void CheckCodeIntegrity() {
    for (auto& r : g_regions) {
        if (!r.active) continue;
        uint64_t curFnv = 0;
        uint32_t curCrc = 0;
        if (!SafeHashCodeRegion(r.va, r.len, curFnv, curCrc) ||
            curFnv != r.baselineFnv || curCrc != r.baselineCrc) {
            char reason[256] = {};
            std::snprintf(reason, sizeof(reason),
                "Client .text code tamper in %s @ 0x%08X (len=0x%X)",
                r.name, static_cast<unsigned int>(r.va), static_cast<unsigned int>(r.len));
            TriggerViolation(reason);
            return;
        }
    }
}

} // namespace

void Init() {
    InterlockedExchange(&g_violated, 0);
    QueryPerformanceFrequency(&g_qpcFreq);

    uint64_t nowWall = GetWallClockMs();
    ResetSpeedBaseline(nowWall);
    g_speedhackStreak = 0;
    g_lastToolCheckWallMs = 0; // trigger an initial lightweight check on first tick
    g_lastIntegrityCheckWallMs = nowWall;

    int snapCount = 0;
    if (IsClientSupported()) {
        for (auto& r : g_regions) {
            r.active = false;
            uint64_t fnv = 0;
            uint32_t crc = 0;
            if (SafeHashCodeRegion(r.va, r.len, fnv, crc)) {
                r.baselineFnv = fnv;
                r.baselineCrc = crc;
                r.active = true;
                ++snapCount;
            }
        }
    }

    InterlockedExchange(&g_active, 1);
    BotLog("AntiCheat v2.5 initialized (%d .text integrity regions snapshotted).", snapCount);
}

void Tick() {
    if (InterlockedCompareExchange(&g_active, 0, 0) == 0) return;
    if (InterlockedCompareExchange(&g_violated, 0, 0) != 0) return;

    uint64_t nowWall = GetWallClockMs();

    // 1. Speedhack clock-drift detector (~2.5s wall-clock window)
    CheckSpeedhackDrift(nowWall);
    if (IsTriggered()) return;

    // 2. Known cheat tools & debugger detection (every 3s)
    if (g_lastToolCheckWallMs == 0 || nowWall < g_lastToolCheckWallMs ||
        (nowWall - g_lastToolCheckWallMs) >= TOOL_CHECK_INTERVAL_MS) {
        g_lastToolCheckWallMs = nowWall;
        CheckDebuggersAndCheatTools();
        if (IsTriggered()) return;
    }

    // 3. Client .text code integrity re-verification (every 5s)
    if (nowWall < g_lastIntegrityCheckWallMs ||
        (nowWall - g_lastIntegrityCheckWallMs) >= INTEGRITY_CHECK_INTERVAL_MS) {
        g_lastIntegrityCheckWallMs = nowWall;
        CheckCodeIntegrity();
    }
}

void Shutdown() {
    InterlockedExchange(&g_active, 0);
    for (auto& r : g_regions) {
        r.active = false;
    }
}

bool IsTriggered() {
    return InterlockedCompareExchange(&g_violated, 0, 0) != 0;
}

} // namespace AntiCheat
} // namespace nage
