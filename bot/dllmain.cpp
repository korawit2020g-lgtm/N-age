#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstring>
#include "game_api.h"
#include "bot_engine.h"
#include "bot_ui.h"

namespace {

constexpr UINT WM_BOT_INIT = WM_APP + 0x42;
constexpr UINT WM_BOT_CTRL = WM_APP + 0x43; // Non-intrusive control msg: wp=1 showPanel, 2 hidePanel, 3 selectTab(lp), 4 start, 5 stop, 6 presetFull, 7 presetAssist, 8 scanMons
constexpr UINT_PTR BOT_TIMER_ID = 0x9A6E;

HMODULE g_hModule = nullptr;
HMODULE g_origIjl = nullptr;
FARPROC g_fnGetLibVersion = nullptr;
FARPROC g_fnInit = nullptr;
FARPROC g_fnFree = nullptr;
FARPROC g_fnRead = nullptr;
FARPROC g_fnWrite = nullptr;
FARPROC g_fnErrorStr = nullptr;

HWND g_gameHwnd = nullptr;
WNDPROC g_origWndProc = nullptr;
HANDLE g_initThread = nullptr;
volatile LONG g_shuttingDown = 0;

void LoadOriginalIjl(HMODULE selfMod) {
    if (g_origIjl) return;
    char dir[MAX_PATH] = {};
    GetModuleFileNameA(selfMod, dir, MAX_PATH);
    char* slash = strrchr(dir, '\\');
    if (slash) *(slash + 1) = '\0';
    lstrcatA(dir, "ijl11_orig.dll");
    g_origIjl = LoadLibraryA(dir);
    if (!g_origIjl) {
        g_origIjl = LoadLibraryA("ijl11_orig.dll");
    }
    if (g_origIjl) {
        g_fnGetLibVersion = GetProcAddress(g_origIjl, "ijlGetLibVersion");
        g_fnInit          = GetProcAddress(g_origIjl, "ijlInit");
        g_fnFree          = GetProcAddress(g_origIjl, "ijlFree");
        g_fnRead          = GetProcAddress(g_origIjl, "ijlRead");
        g_fnWrite         = GetProcAddress(g_origIjl, "ijlWrite");
        g_fnErrorStr      = GetProcAddress(g_origIjl, "ijlErrorStr");
    }
}

void TeardownOnGameThread(HWND hwnd) {
    if (InterlockedExchange(&g_shuttingDown, 1) != 0) return;
    KillTimer(hwnd, BOT_TIMER_ID);
    nage::GetBotEngine().Stop(L"กำลังปิดเกม");
    nage::GetBotUI().Shutdown();
    if (g_origWndProc && hwnd && IsWindow(hwnd)) {
        SetWindowLongPtrA(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_origWndProc));
        g_origWndProc = nullptr;
    }
    nage::BotLog("Clean teardown completed on game thread.");
}

LRESULT CALLBACK GameSubclassWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_BOT_INIT:
        nage::GetBotUI().Init(hwnd);
        SetTimer(hwnd, BOT_TIMER_ID, 200, nullptr);
        nage::BotLog("Auto-Bot v2.0 initialized on game main thread (HWND=%p).", hwnd);
        return 0;

    case WM_BOT_CTRL:
        switch (wp) {
        case 1: nage::GetBotUI().SetPanelVisible(true); return 1;
        case 2: nage::GetBotUI().SetPanelVisible(false); return 1;
        case 3: nage::GetBotUI().SelectTab(static_cast<int>(lp)); return 1;
        case 4: nage::GetBotEngine().Start(); nage::GetBotUI().RefreshFromEngine(); return 1;
        case 5: nage::GetBotEngine().Stop(L"หยุดทำงาน"); nage::GetBotUI().RefreshFromEngine(); return 1;
        case 6: nage::GetBotEngine().ApplyPresetFullFarm(); nage::GetBotUI().RefreshFromEngine(); return 1;
        case 7: nage::GetBotEngine().ApplyPresetManualAssist(); nage::GetBotUI().RefreshFromEngine(); return 1;
        case 8: {
            std::string found = nage::GetBotEngine().CaptureNearbyMonsterNames();
            nage::BotLog("SCAN-MONS result='%s'", found.c_str());
            return 1;
        }
        case 9: {
            // Set anchor to custom coords (lp = (zInt << 16) | (xInt & 0xFFFF)) for automated walk/hunt test
            int ax = static_cast<int>(LOWORD(lp));
            int az = static_cast<int>(HIWORD(lp));
            auto& eng = nage::GetBotEngine();
            eng.config.useAnchor = true;
            eng.config.returnToAnchor = true;
            eng.config.anchorX = static_cast<float>(ax);
            eng.config.anchorZ = static_cast<float>(az);
            nage::BotLog("CTRL ANCHOR SET -> (%d, %d)", ax, az);
            return 1;
        }
        case 10:
            return reinterpret_cast<LRESULT>(nage::GetBotUI().GetPanelHwnd());
        case 11:
            return reinterpret_cast<LRESULT>(nage::GetBotUI().GetHudHwnd());
        }
        return 0;

    case WM_TIMER:
        if (wp == BOT_TIMER_ID) {
            nage::GetBotEngine().TickOnMainThread();
            nage::GetBotUI().OnTimerTick();
            return 0;
        }
        break;

    case WM_MOVE:
    case WM_SIZE:
    case WM_ACTIVATE:
        nage::GetBotUI().OnGameWindowMoved();
        break;

    case WM_KEYDOWN:
        if (nage::IsInWorld() && !nage::IsChatInputActive()) {
            if (wp == VK_F9) {
                nage::GetBotEngine().Toggle();
                nage::GetBotUI().RefreshFromEngine();
                return 0;
            }
            if (wp == VK_HOME) {
                nage::GetBotUI().TogglePanel();
                return 0;
            }
        }
        break;

    case WM_CLOSE:
    case WM_DESTROY: {
        WNDPROC orig = g_origWndProc;
        TeardownOnGameThread(hwnd);
        if (orig) return CallWindowProcA(orig, hwnd, msg, wp, lp);
        return DefWindowProcA(hwnd, msg, wp, lp);
    }
    }

    if (g_origWndProc) {
        return CallWindowProcA(g_origWndProc, hwnd, msg, wp, lp);
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

DWORD WINAPI WatcherThreadProc(LPVOID) {
    // Wait briefly for game process to finish startup and create its main window
    for (int i = 0; i < 600 && !g_shuttingDown; ++i) {
        if (!nage::IsClientSupported()) {
            nage::BotLog("Non-N-Age host process or unsupported EXE; proxy-only mode.");
            return 0;
        }
        HWND hw = nage::GetGameHwnd();
        if (hw && IsWindow(hw)) {
            g_gameHwnd = hw;
            g_origWndProc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrA(hw, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(GameSubclassWndProc)));
            if (g_origWndProc) {
                PostMessageA(hw, WM_BOT_INIT, 0, 0);
                return 0;
            }
        }
        Sleep(100);
    }
    return 0;
}

} // namespace

extern "C" {
__declspec(naked) void proxy_ijlGetLibVersion() { __asm jmp dword ptr [g_fnGetLibVersion] }
__declspec(naked) void proxy_ijlInit()          { __asm jmp dword ptr [g_fnInit] }
__declspec(naked) void proxy_ijlFree()          { __asm jmp dword ptr [g_fnFree] }
__declspec(naked) void proxy_ijlRead()          { __asm jmp dword ptr [g_fnRead] }
__declspec(naked) void proxy_ijlWrite()         { __asm jmp dword ptr [g_fnWrite] }
__declspec(naked) void proxy_ijlErrorStr()      { __asm jmp dword ptr [g_fnErrorStr] }
}

BOOL WINAPI DllMain(HMODULE hModule, DWORD ulReason, LPVOID) {
    if (ulReason == DLL_PROCESS_ATTACH) {
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
        LoadOriginalIjl(hModule);
        g_initThread = CreateThread(nullptr, 0, WatcherThreadProc, nullptr, 0, nullptr);
    } else if (ulReason == DLL_PROCESS_DETACH) {
        InterlockedExchange(&g_shuttingDown, 1);
        if (g_initThread) {
            CloseHandle(g_initThread);
            g_initThread = nullptr;
        }
    }
    return TRUE;
}
