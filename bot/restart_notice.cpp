#include "restart_notice.h"
#include "client_i18n.h"
#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdio>

namespace nage {
namespace {
constexpr int BANNER_W = 560, BANNER_H = 58;
constexpr int KEEP_AFTER_SEC = 60;   // how long "restarting now" stays after the countdown ends
std::atomic<LONGLONG> g_deadlineMs{ 0 };   // GetTickCount64 based; 0 = no notice
HWND g_wnd = nullptr;

int SecondsLeft() {
    const LONGLONG at = g_deadlineMs.load();
    if (at == 0) return INT_MIN;
    const LONGLONG ms = at - static_cast<LONGLONG>(GetTickCount64());
    if (ms <= -KEEP_AFTER_SEC * 1000LL) return INT_MIN;
    return ms > 0 ? static_cast<int>((ms + 999) / 1000) : 0;
}

LRESULT CALLBACK NoticeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        PaintRestartNotice(mem, rc, SecondsLeft());
        BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_NCDESTROY) g_wnd = nullptr;
    return DefWindowProcW(hwnd, msg, wp, lp);
}
} // namespace

void SetRestartNotice(int secondsLeft) {
    if (secondsLeft == INT_MIN) { g_deadlineMs.store(0); return; }
    secondsLeft = std::max(-KEEP_AFTER_SEC, std::min(secondsLeft, 24 * 3600));
    g_deadlineMs.store(static_cast<LONGLONG>(GetTickCount64()) + secondsLeft * 1000LL);
}

void PaintRestartNotice(HDC hdc, const RECT& rc, int secondsLeft) {
    const bool urgent = secondsLeft <= 60;
    HBRUSH bg = CreateSolidBrush(urgent ? RGB(112, 20, 16) : RGB(40, 36, 22));
    HBRUSH edge = CreateSolidBrush(urgent ? RGB(255, 120, 90) : RGB(214, 178, 84));
    FillRect(hdc, &rc, bg);
    FrameRect(hdc, &rc, edge);
    DeleteObject(bg);
    DeleteObject(edge);

    wchar_t title[128];
    if (secondsLeft > 0) {
        _snwprintf_s(title, _countof(title), _TRUNCATE,
            Tr(L"เซิร์ฟเวอร์จะรีสตาร์ทใน %d:%02d นาที", L"Server restart in %d:%02d", L"服务器将在 %d:%02d 后重启"),
            secondsLeft / 60, secondsLeft % 60);
    } else {
        wcscpy_s(title, Tr(L"เซิร์ฟเวอร์กำลังรีสตาร์ท", L"Server is restarting now", L"服务器正在重启"));
    }
    const wchar_t* hint = Tr(L"กรุณาหยุดเทรดและตีบวก แล้วออกจากเกม กลับเข้าได้ในราว 12 นาทีหลังปิด",
        L"Please stop trading/upgrading and log out. Back about 12 minutes after shutdown.",
        L"请停止交易和强化并退出游戏，关服后约 12 分钟恢复。");

    const bool zh = GetClientLang() == ClientLang::Zh;
    const wchar_t* face = zh ? L"Microsoft YaHei UI" : L"Tahoma";
    HFONT big = CreateFontW(-19, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
    HFONT small_ = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ old = SelectObject(hdc, big);
    SetTextColor(hdc, urgent ? RGB(255, 255, 255) : RGB(255, 222, 130));
    RECT a = { rc.left + 8, rc.top + 4, rc.right - 8, rc.top + 33 };
    DrawTextW(hdc, title, -1, &a, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(hdc, small_);
    SetTextColor(hdc, RGB(236, 232, 216));
    RECT b = { rc.left + 8, rc.top + 33, rc.right - 8, rc.bottom - 4 };
    DrawTextW(hdc, hint, -1, &b, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(hdc, old);
    DeleteObject(big);
    DeleteObject(small_);
}

void UpdateRestartNotice(HWND gameHwnd, bool inWorld) {
    const int left = SecondsLeft();
    RECT cli = {};
    const bool show = left != INT_MIN && inWorld && gameHwnd && IsWindowVisible(gameHwnd) && !IsIconic(gameHwnd) &&
                      GetClientRect(gameHwnd, &cli) && cli.right >= 200 && cli.bottom >= 150;
    if (!show) {
        if (g_wnd) DestroyWindow(g_wnd);
        return;
    }
    if (!g_wnd) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = NoticeProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"Nage9RestartNoticeClass";
        RegisterClassW(&wc);
        g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
            wc.lpszClassName, L"NageRestartNotice", WS_POPUP, 0, 0, BANNER_W, BANNER_H, gameHwnd, nullptr, wc.hInstance, nullptr);
        if (!g_wnd) return;
        SetLayeredWindowAttributes(g_wnd, 0, 236, LWA_ALPHA);
    }
    POINT tl = { 0, 0 };
    ClientToScreen(gameHwnd, &tl);
    const int w = std::min(BANNER_W, static_cast<int>(cli.right) - 16);
    const int x = tl.x + (cli.right - w) / 2, y = tl.y + 64;
    RECT wr = {};
    GetWindowRect(g_wnd, &wr);
    if (!IsWindowVisible(g_wnd) || wr.left != x || wr.top != y || wr.right - wr.left != w)
        SetWindowPos(g_wnd, nullptr, x, y, w, BANNER_H, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    static int s_painted = INT_MIN;
    if (left != s_painted) { s_painted = left; InvalidateRect(g_wnd, nullptr, FALSE); }
}
} // namespace nage
