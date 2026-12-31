#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include "game_api.h"
#include "bot_engine.h"
#include "bot_ui.h"
#include "shop_ui.h"
#include "restart_notice.h"
#include "buff_timer.h"
#include "anti_cheat.h"
#include "discord_rpc.h"
#include "stack_mover.h"
#include "client_i18n.h"

#pragma comment(lib, "bcrypt.lib")

namespace {

constexpr UINT WM_BOT_INIT = WM_APP + 0x42;
#ifdef NAGE_BOT_QA_BUILD
constexpr UINT WM_BOT_CTRL = WM_APP + 0x43; // QA-only control msg: wp=1 showPanel, 2 hidePanel, 3 selectTab(lp), 4 start, 5 stop, 6 presetFull, 7 presetAssist, 8 scanMons
#endif
constexpr UINT_PTR BOT_TIMER_ID = 0x9A6E;

HMODULE g_hModule = nullptr;
INIT_ONCE g_ijlInitOnce = INIT_ONCE_STATIC_INIT;
HMODULE g_origIjl = nullptr;

using FnIjlGetLibVersion = const void*(__stdcall*)();
using FnIjlInit          = int(__stdcall*)(void*);
using FnIjlFree          = int(__stdcall*)(void*);
using FnIjlRead          = int(__stdcall*)(void*, int);
using FnIjlWrite         = int(__stdcall*)(void*, int);
using FnIjlErrorStr      = const char*(__stdcall*)(int);

FnIjlGetLibVersion g_fnGetLibVersion = nullptr;
FnIjlInit          g_fnInit          = nullptr;
FnIjlFree          g_fnFree          = nullptr;
FnIjlRead          g_fnRead          = nullptr;
FnIjlWrite         g_fnWrite         = nullptr;
FnIjlErrorStr      g_fnErrorStr      = nullptr;

HWND g_gameHwnd = nullptr;
PVOID g_origWndProc = nullptr;
HANDLE g_initThread = nullptr;
volatile LONG g_shuttingDown = 0;
volatile LONG g_botInited = 0;
volatile WPARAM g_initNonce = 0;

WNDPROC GetOrigWndProcAtomic() {
    return reinterpret_cast<WNDPROC>(
        InterlockedCompareExchangePointer(&g_origWndProc, nullptr, nullptr));
}

WNDPROC ExchangeOrigWndProcAtomic(WNDPROC next) {
    return reinterpret_cast<WNDPROC>(
        InterlockedExchangePointer(&g_origWndProc, reinterpret_cast<PVOID>(next)));
}

WPARAM GenerateInitNonce() {
    WPARAM nonce = 0;
    NTSTATUS status = BCryptGenRandom(
        nullptr,
        reinterpret_cast<PUCHAR>(&nonce),
        static_cast<ULONG>(sizeof(nonce)),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (status != 0 || nonce == 0) {
        nonce = static_cast<WPARAM>(
            GetTickCount() ^ GetCurrentProcessId() ^ reinterpret_cast<uintptr_t>(&g_initNonce));
        if (nonce == 0) nonce = 1;
    }
    return nonce;
}

BOOL CALLBACK LoadOriginalIjlOnce(PINIT_ONCE, PVOID, PVOID*) {
    if (!g_hModule) return TRUE;

    std::wstring pathBuf(MAX_PATH, L'\0');
    DWORD len = 0;
    for (;;) {
        len = GetModuleFileNameW(g_hModule, &pathBuf[0], static_cast<DWORD>(pathBuf.size()));
        if (len == 0) return TRUE;
        if (len < pathBuf.size()) {
            pathBuf.resize(len);
            break;
        }
        if (pathBuf.size() >= 32768) return TRUE;
        pathBuf.resize(pathBuf.size() * 2, L'\0');
    }

    size_t slash = pathBuf.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return TRUE;

    std::wstring fullPath = pathBuf.substr(0, slash + 1) + L"ijl11_orig.dll";
    g_origIjl = LoadLibraryExW(
        fullPath.c_str(),
        nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);

    if (g_origIjl) {
        g_fnGetLibVersion = reinterpret_cast<FnIjlGetLibVersion>(GetProcAddress(g_origIjl, "ijlGetLibVersion"));
        g_fnInit          = reinterpret_cast<FnIjlInit>(GetProcAddress(g_origIjl, "ijlInit"));
        g_fnFree          = reinterpret_cast<FnIjlFree>(GetProcAddress(g_origIjl, "ijlFree"));
        g_fnRead          = reinterpret_cast<FnIjlRead>(GetProcAddress(g_origIjl, "ijlRead"));
        g_fnWrite         = reinterpret_cast<FnIjlWrite>(GetProcAddress(g_origIjl, "ijlWrite"));
        g_fnErrorStr      = reinterpret_cast<FnIjlErrorStr>(GetProcAddress(g_origIjl, "ijlErrorStr"));
    }
    return TRUE;
}

void EnsureOriginalIjlLoaded() {
    InitOnceExecuteOnce(&g_ijlInitOnce, LoadOriginalIjlOnce, nullptr, nullptr);
}

void TeardownOnGameThread(HWND hwnd) {
    if (InterlockedExchange(&g_shuttingDown, 1) != 0) return;
    KillTimer(hwnd, BOT_TIMER_ID);
    nage::GetStackMover().Shutdown(hwnd);
    nage::DiscordRpc::Shutdown();
    nage::AntiCheat::Shutdown();
    nage::GetBotEngine().Stop(nage::Tr(L"กำลังปิดเกม", L"Closing game", L"正在关闭游戏"));
    nage::RestoreLagReduction();
    nage::GetShopUI().Shutdown();
    nage::GetBotUI().Shutdown();
    nage::ResetNativeHudTracking();
    nage::RemoveClientStabilityPatches();
    nage::ShutdownClientI18n();
    WNDPROC orig = ExchangeOrigWndProcAtomic(nullptr);
    if (orig && hwnd && IsWindow(hwnd)) {
        SetWindowLongPtrA(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig));
    }
    nage::BotLog("Clean teardown completed on game thread.");
}

LRESULT CALLBACK GameSubclassWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_BOT_INIT: {
        WPARAM expected = g_initNonce;
        if (expected != 0 && wp == expected && InterlockedCompareExchange(&g_botInited, 1, 0) == 0) {
            nage::EnsureClientI18nUser32Hooks();
            nage::LogClientI18nStatus();
            SetWindowTextW(hwnd, nage::Tr(L"ยินดีต้อนรับสู่ N-AGE", L"Welcome to N-AGE", L"欢迎来到 N-AGE"));
            nage::InstallClientStabilityPatches();
            nage::ApplyClientNageIni(hwnd, true);
            nage::AntiCheat::Init();
            nage::GetBotUI().Init(hwnd);
            nage::GetShopUI().Init(hwnd);
            nage::DiscordRpc::Init();
            SetTimer(hwnd, BOT_TIMER_ID, 60, nullptr);
            nage::BotLog("Auto-Bot v3.0.0 + In-Game Shop + Discord RPC initialized on game main thread (HWND=%p).", hwnd);
        }
        return 0;
    }

#ifdef NAGE_BOT_QA_BUILD
    case WM_BOT_CTRL:
        switch (wp) {
        case 1: nage::GetBotUI().SetPanelVisible(true); return 1;
        case 2: nage::GetBotUI().SetPanelVisible(false); return 1;
        case 3: nage::GetBotUI().SelectTab(static_cast<int>(lp)); return 1;
        case 4: nage::GetBotEngine().Start(); nage::GetBotUI().RefreshFromEngine(); return 1;
        case 5: nage::GetBotEngine().Stop(nage::Tr(L"หยุดทำงาน", L"Stopped", L"已停止")); nage::GetBotUI().RefreshFromEngine(); return 1;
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
        case 12:
            nage::GetShopUI().SetVisible(lp != 0);
            return 1;
        case 13:
            return reinterpret_cast<LRESULT>(nage::GetShopUI().GetHwnd());
        }
        return 0;
#endif

    case WM_ERASEBKGND: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        if (hdc) {
            RECT rc = {};
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            return 1;
        }
        break;
    }

    case WM_TIMER:
        if (wp == nage::STACK_MOVE_TIMER_ID) {
            nage::GetStackMover().OnTimerTick(hwnd);
            return 0;
        }
        if (wp == BOT_TIMER_ID) {
            static unsigned s_perfTick = 0;
            ++s_perfTick;
            nage::AntiCheat::Tick();
            nage::GetBotEngine().TickOnMainThread();
            nage::GetStackMover().OnSlowWatchdogTick(hwnd);
            if ((s_perfTick % 16u) == 0u) {
                nage::ApplyLagReduction(nage::GetBotEngine().config.reduceEffects);
                nage::EnforceClientNageIniAudio();
                nage::SyncDisplayWindowRect(hwnd);
            }
            if ((s_perfTick % 3u) == 0u) {
                const auto& ps = nage::GetBotEngine().stats.lastPlayer;
                if (ps.inWorld) {
                    const auto& cfg = nage::GetBotEngine().config;
                    nage::ApplyNativeHudOffsets(
                        cfg.nativeMainHudDx, cfg.nativeMainHudDy,
                        cfg.nativeSkillHudDx, cfg.nativeSkillHudDy);
                } else {
                    nage::ResetNativeHudTracking();
                }
                nage::DiscordRpc::Update(ps.inWorld, ps.mapId, ps.level);
                nage::GetBotUI().OnTimerTick();
                nage::GetShopUI().OnTimerTick();
                nage::UpdateRestartNotice(hwnd, ps.inWorld);
                nage::UpdateBuffTimer(hwnd, ps.inWorld);
            }
            return 0;
        }
        break;

    case WM_SETCURSOR:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
    case WM_CAPTURECHANGED:
    case WM_MOUSEWHEEL:
    case WM_MOUSEMOVE:
    case WM_MOVE:
    case WM_SIZE:
    case WM_WINDOWPOSCHANGED:
    case WM_EXITSIZEMOVE:
    case WM_DISPLAYCHANGE:
    case WM_ACTIVATE: {
        static bool s_rBtnDown = false;
        static POINT s_rBtnDownPt = {};
        static nage::NativeHudGroup s_nativeDragGroup = nage::NativeHudGroup::None;
        static POINT s_nativeDragStartPt = {};
        static int s_nativeDragStartDx = 0;
        static int s_nativeDragStartDy = 0;

        auto toGameCoords = [hwnd](int mx, int my, POINT& outPt, int& outCliW, int& outCliH, int& outScrW, int& outScrH) -> bool {
            RECT cli = {};
            if (!GetClientRect(hwnd, &cli)) return false;
            outCliW = cli.right - cli.left;
            outCliH = cli.bottom - cli.top;
            if (outCliW <= 0 || outCliH <= 0) return false;
            outScrW = outCliW;
            outScrH = outCliH;
            nage::GetNativeHudRenderSize(outScrW, outScrH);
            outPt.x = (mx * outScrW) / outCliW;
            outPt.y = (my * outScrH) / outCliH;
            return true;
        };

        auto isHudDragArmed = []() -> bool {
            if (!nage::IsInWorld() || nage::IsChatInputActive()) return false;
            return ((GetKeyState(VK_MENU) & 0x8000) != 0) || nage::GetBotEngine().config.hudMoveMode;
        };

        if (msg == WM_SETCURSOR) {
            if (s_nativeDragGroup != nage::NativeHudGroup::None) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                return TRUE;
            }
            break;
        }

        if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
            int mx = static_cast<short>(LOWORD(lp));
            int my = static_cast<short>(HIWORD(lp));
            if (nage::GetStackMover().OnLButtonDown(hwnd, mx, my)) {
                return 0;
            }
            if (msg == WM_LBUTTONDBLCLK) {
                break;
            }
            if (isHudDragArmed()) {
                POINT gpt = {};
                int cliW = 0, cliH = 0, scrW = 0, scrH = 0;
                if (toGameCoords(mx, my, gpt, cliW, cliH, scrW, scrH)) {
                    RECT rSkill = {}, rMain = {};
                    nage::NativeHudGroup hit = nage::NativeHudGroup::None;
                    if (nage::GetNativeHudRect(nage::NativeHudGroup::SkillHotbar, rSkill) &&
                        PtInRect(&rSkill, gpt)) {
                        hit = nage::NativeHudGroup::SkillHotbar;
                    } else if (nage::GetNativeHudRect(nage::NativeHudGroup::MainHpQuick, rMain) &&
                               PtInRect(&rMain, gpt)) {
                        hit = nage::NativeHudGroup::MainHpQuick;
                    }
                    if (hit != nage::NativeHudGroup::None) {
                        auto& cfg = nage::GetBotEngine().config;
                        s_nativeDragGroup = hit;
                        s_nativeDragStartPt = { mx, my };
                        if (hit == nage::NativeHudGroup::MainHpQuick) {
                            s_nativeDragStartDx = cfg.nativeMainHudDx;
                            s_nativeDragStartDy = cfg.nativeMainHudDy;
                        } else {
                            s_nativeDragStartDx = cfg.nativeSkillHudDx;
                            s_nativeDragStartDy = cfg.nativeSkillHudDy;
                        }
                        SetCapture(hwnd);
                        SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                        return 0;
                    }
                }
            }
            break;
        }

        if (msg == WM_CAPTURECHANGED) {
            nage::GetStackMover().OnCaptureLost();
        }

        if (msg == WM_LBUTTONUP) {
            int mx = static_cast<short>(LOWORD(lp));
            int my = static_cast<short>(HIWORD(lp));
            if (nage::GetStackMover().OnLButtonUp(hwnd, mx, my)) {
                return 0;
            }
            if (s_nativeDragGroup != nage::NativeHudGroup::None) {
                s_nativeDragGroup = nage::NativeHudGroup::None;
                if (GetCapture() == hwnd) ReleaseCapture();
                nage::GetBotEngine().SaveConfig();
                return 0;
            }
            break;
        }

        if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK) {
            int mx = static_cast<short>(LOWORD(lp));
            int my = static_cast<short>(HIWORD(lp));
            if (nage::GetStackMover().OnRButtonDown(hwnd, mx, my)) {
                return 0;
            }
            if (msg == WM_RBUTTONDBLCLK) {
                break;
            }
            if (isHudDragArmed()) {
                POINT gpt = {};
                int cliW = 0, cliH = 0, scrW = 0, scrH = 0;
                if (toGameCoords(mx, my, gpt, cliW, cliH, scrW, scrH)) {
                    RECT rSkill = {}, rMain = {};
                    auto& cfg = nage::GetBotEngine().config;
                    if (nage::GetNativeHudRect(nage::NativeHudGroup::SkillHotbar, rSkill) &&
                        PtInRect(&rSkill, gpt)) {
                        cfg.nativeSkillHudDx = 0;
                        cfg.nativeSkillHudDy = 0;
                        nage::ApplyNativeHudOffsets(cfg.nativeMainHudDx, cfg.nativeMainHudDy, 0, 0);
                        nage::GetBotEngine().SaveConfig();
                        return 0;
                    }
                    if (nage::GetNativeHudRect(nage::NativeHudGroup::MainHpQuick, rMain) &&
                        PtInRect(&rMain, gpt)) {
                        cfg.nativeMainHudDx = 0;
                        cfg.nativeMainHudDy = 0;
                        nage::ApplyNativeHudOffsets(0, 0, cfg.nativeSkillHudDx, cfg.nativeSkillHudDy);
                        nage::GetBotEngine().SaveConfig();
                        return 0;
                    }
                }
            }
            s_rBtnDown = true;
            s_rBtnDownPt.x = static_cast<short>(LOWORD(lp));
            s_rBtnDownPt.y = static_cast<short>(HIWORD(lp));
            break;
        }
        if (msg == WM_RBUTTONUP || msg == WM_CAPTURECHANGED) {
            s_rBtnDown = false;
            if (msg == WM_CAPTURECHANGED && s_nativeDragGroup != nage::NativeHudGroup::None) {
                s_nativeDragGroup = nage::NativeHudGroup::None;
                nage::GetBotEngine().SaveConfig();
            }
            break;
        }
        if (msg == WM_ACTIVATE) {
            if (LOWORD(wp) == WA_INACTIVE) {
                nage::GetStackMover().OnWindowInactive(hwnd);
                s_rBtnDown = false;
                if (s_nativeDragGroup != nage::NativeHudGroup::None) {
                    s_nativeDragGroup = nage::NativeHudGroup::None;
                    ReleaseCapture();
                    nage::GetBotEngine().SaveConfig();
                } else {
                    ReleaseCapture();
                }
            }
            nage::GetBotUI().OnGameWindowMoved();
            nage::GetShopUI().OnGameWindowMoved();
            break;
        }
        if (msg == WM_MOVE || msg == WM_SIZE || msg == WM_WINDOWPOSCHANGED ||
            msg == WM_EXITSIZEMOVE || msg == WM_DISPLAYCHANGE) {
            WNDPROC orig = GetOrigWndProcAtomic();
            LRESULT res = orig ? CallWindowProcA(orig, hwnd, msg, wp, lp) : DefWindowProcA(hwnd, msg, wp, lp);
            nage::SyncDisplayWindowRect(hwnd);
            nage::GetBotUI().OnGameWindowMoved();
            nage::GetShopUI().OnGameWindowMoved();
            return res;
        }
        if (msg == WM_MOUSEMOVE) {
            int mvX = static_cast<short>(LOWORD(lp));
            int mvY = static_cast<short>(HIWORD(lp));
            if (nage::GetStackMover().IsActive()) {
                nage::GetStackMover().OnMouseMove(hwnd, mvX, mvY);
            }
            if (s_nativeDragGroup != nage::NativeHudGroup::None) {
                int mx = mvX;
                int my = mvY;
                POINT gpt = {};
                int cliW = 0, cliH = 0, scrW = 0, scrH = 0;
                if (toGameCoords(mx, my, gpt, cliW, cliH, scrW, scrH)) {
                    int ddx = ((mx - s_nativeDragStartPt.x) * scrW) / cliW;
                    int ddy = ((my - s_nativeDragStartPt.y) * scrH) / cliH;
                    auto& cfg = nage::GetBotEngine().config;
                    if (s_nativeDragGroup == nage::NativeHudGroup::MainHpQuick) {
                        cfg.nativeMainHudDx = std::max(-2400, std::min(2400, s_nativeDragStartDx + ddx));
                        cfg.nativeMainHudDy = std::max(-2400, std::min(2400, s_nativeDragStartDy + ddy));
                    } else {
                        cfg.nativeSkillHudDx = std::max(-2400, std::min(2400, s_nativeDragStartDx + ddx));
                        cfg.nativeSkillHudDy = std::max(-2400, std::min(2400, s_nativeDragStartDy + ddy));
                    }
                    nage::ApplyNativeHudOffsets(
                        cfg.nativeMainHudDx, cfg.nativeMainHudDy,
                        cfg.nativeSkillHudDx, cfg.nativeSkillHudDy);
                }
                return 0;
            }
            if ((wp & MK_RBUTTON) == 0) {
                s_rBtnDown = false;
            }
        }
        if (nage::IsInWorld() && nage::GetBotEngine().config.lockCamera) {
            if (msg == WM_MOUSEWHEEL) {
                return 0;
            }
            if (msg == WM_MOUSEMOVE && (wp & MK_RBUTTON) != 0) {
                int mx = static_cast<short>(LOWORD(lp));
                int my = static_cast<short>(HIWORD(lp));
                if (!s_rBtnDown) {
                    s_rBtnDown = true;
                    s_rBtnDownPt.x = mx;
                    s_rBtnDownPt.y = my;
                } else {
                    int threshX = std::max(4, GetSystemMetrics(SM_CXDRAG));
                    int threshY = std::max(4, GetSystemMetrics(SM_CYDRAG));
                    if (std::abs(mx - s_rBtnDownPt.x) >= threshX ||
                        std::abs(my - s_rBtnDownPt.y) >= threshY) {
                        return 0;
                    }
                }
            }
        }
        break;
    }

    case WM_SYSKEYDOWN:
        if (wp == VK_ESCAPE && nage::GetStackMover().OnEscapeKey(hwnd)) {
            return 0;
        }
        break;

    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && nage::GetStackMover().OnEscapeKey(hwnd)) {
            return 0;
        }
        if (nage::IsInWorld() && !nage::IsChatInputActive()) {
            if (wp == VK_F8) {
                auto& eng = nage::GetBotEngine();
                eng.config.skillOnlyMode = !eng.config.skillOnlyMode;
                nage::SetContinuousSkillMode(eng.config.skillOnlyMode);
                eng.SaveConfig();
                nage::GetBotUI().RefreshFromEngine();
                nage::PushClientChatMessage(
                    eng.config.skillOnlyMode
                        ? nage::Tr(L"[สกิลต่อเนื่อง] เปิดใช้งาน (ใช้ได้ทั้งกดเองและบอท | กด F8 ปิด)",
                                   L"[Auto Skill] ON (Manual + Bot | F8 to toggle)",
                                   L"[连续技能] 已开启 (手动+挂机 | 按 F8 切换)")
                        : nage::Tr(L"[สกิลต่อเนื่อง] ปิดใช้งาน (ตีธรรมดาปกติ | กด F8 เปิด)",
                                   L"[Auto Skill] OFF (Normal attack | F8 to toggle)",
                                   L"[连续技能] 已关闭 (普通攻击 | 按 F8 切换)"),
                    1);
                return 0;
            }
            if (wp == VK_F9) {
                nage::GetBotEngine().Toggle();
                nage::GetBotUI().RefreshFromEngine();
                return 0;
            }
            if (wp == VK_F10) {
                nage::GetShopUI().Toggle();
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
        WNDPROC orig = GetOrigWndProcAtomic();
        TeardownOnGameThread(hwnd);
        if (orig) return CallWindowProcA(orig, hwnd, msg, wp, lp);
        return DefWindowProcA(hwnd, msg, wp, lp);
    }
    }

    WNDPROC orig = GetOrigWndProcAtomic();
    LPARAM fwdLp = lp;
    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_LBUTTONDBLCLK ||
        msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP || msg == WM_RBUTTONDBLCLK ||
        msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP || msg == WM_MBUTTONDBLCLK) {
        int gx = 0, gy = 0;
        if (nage::ScaleClientPointToGame(hwnd, static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)), gx, gy)) {
            fwdLp = MAKELPARAM(static_cast<uint16_t>(gx), static_cast<uint16_t>(gy));
        }
    }
    if (orig) {
        return CallWindowProcA(orig, hwnd, msg, wp, fwdLp);
    }
    return DefWindowProcA(hwnd, msg, wp, fwdLp);
}

DWORD WINAPI WatcherThreadProc(LPVOID) {
    EnsureOriginalIjlLoaded();

    // Wait briefly for game process to finish startup and create its main window
    for (int i = 0; i < 600 && !g_shuttingDown; ++i) {
        if (!nage::IsClientSupported()) {
            nage::BotLog("Non-N-Age host process or unsupported EXE; proxy-only mode.");
            return 0;
        }
        HWND hw = nage::GetGameHwnd();
        if (hw && IsWindow(hw)) {
            g_gameHwnd = hw;
            WPARAM nonce = GenerateInitNonce();
            g_initNonce = nonce;

            WNDPROC currentProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrA(hw, GWLP_WNDPROC));
            if (currentProc && currentProc != GameSubclassWndProc) {
                ExchangeOrigWndProcAtomic(currentProc);
                WNDPROC prevProc = reinterpret_cast<WNDPROC>(
                    SetWindowLongPtrA(hw, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(GameSubclassWndProc)));
                if (prevProc) {
                    if (prevProc != currentProc) {
                        ExchangeOrigWndProcAtomic(prevProc);
                    }
                    PostMessageA(hw, WM_BOT_INIT, nonce, 0);
                    return 0;
                }
                ExchangeOrigWndProcAtomic(nullptr);
            }
        }
        Sleep(100);
    }
    return 0;
}

} // namespace

extern "C" {

const void* __stdcall proxy_ijlGetLibVersion() {
    EnsureOriginalIjlLoaded();
    return g_fnGetLibVersion ? g_fnGetLibVersion() : nullptr;
}

int __stdcall proxy_ijlInit(void* jcprops) {
    EnsureOriginalIjlLoaded();
    return g_fnInit ? g_fnInit(jcprops) : -1;
}

int __stdcall proxy_ijlFree(void* jcprops) {
    EnsureOriginalIjlLoaded();
    return g_fnFree ? g_fnFree(jcprops) : -1;
}

int __stdcall proxy_ijlRead(void* jcprops, int iotype) {
    EnsureOriginalIjlLoaded();
    return g_fnRead ? g_fnRead(jcprops, iotype) : -1;
}

int __stdcall proxy_ijlWrite(void* jcprops, int iotype) {
    EnsureOriginalIjlLoaded();
    return g_fnWrite ? g_fnWrite(jcprops, iotype) : -1;
}

const char* __stdcall proxy_ijlErrorStr(int code) {
    EnsureOriginalIjlLoaded();
    return g_fnErrorStr ? g_fnErrorStr(code) : nullptr;
}

} // extern "C"

BOOL WINAPI DllMain(HMODULE hModule, DWORD ulReason, LPVOID) {
    if (ulReason == DLL_PROCESS_ATTACH) {
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
        // Opt out of Windows DPI virtualization early so 1920x1080/1920x1200 monitors report true physical pixels.
        if (HMODULE u32 = GetModuleHandleA("user32.dll")) {
            using FnSetDpiCtx = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
            if (auto fn = reinterpret_cast<FnSetDpiCtx>(GetProcAddress(u32, "SetProcessDpiAwarenessContext"))) {
                if (!fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
                    fn(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
                }
            } else {
                using FnSetDpiAware = BOOL(WINAPI*)();
                if (auto fn2 = reinterpret_cast<FnSetDpiAware>(GetProcAddress(u32, "SetProcessDPIAware"))) {
                    fn2();
                }
            }
        }
        nage::InitClientI18nEarly();
        g_initThread = CreateThread(nullptr, 0, WatcherThreadProc, nullptr, 0, nullptr);
    } else if (ulReason == DLL_PROCESS_DETACH) {
        InterlockedExchange(&g_shuttingDown, 1);
        nage::ShopUI::RequestShutdown();
        nage::DiscordRpc::DetachOnProcessExit();
        if (g_initThread) {
            CloseHandle(g_initThread);
            g_initThread = nullptr;
        }
    }
    return TRUE;
}
