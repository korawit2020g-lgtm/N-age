#include "buff_timer.h"
#include "game_api.h"
#include <algorithm>
#include <cmath>
#include <cwchar>

namespace nage {
namespace {
constexpr COLORREF KEY = RGB(255, 0, 255);      // transparent colour of the overlay
constexpr int MAX_BUFFS = 10;
constexpr int TEXT_PAD = 3;                     // the numbers may be slightly wider than the icon
HWND g_wnd = nullptr;
std::vector<BuffTime> g_shown;
POINT g_origin = {};
double g_sx = 1, g_sy = 1;

template <class T> bool Peek(uintptr_t va, T& out) {
    __try { out = *reinterpret_cast<const volatile T*>(va); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

LRESULT CALLBACK TimerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        HBRUSH key = CreateSolidBrush(KEY);
        FillRect(mem, &rc, key);
        DeleteObject(key);
        PaintBuffTimes(mem, g_shown, g_origin.x, g_origin.y, g_sx, g_sy);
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

std::vector<BuffTime> ReadBuffTimes() {
    std::vector<BuffTime> out;
    BYTE count = 0;
    DWORD clock = 0;
    float mapBonus = 0, own5 = 0, own7 = 0;
    if (!Peek(addr::LP_RANGE_BUFF_COUNT, count) || count == 0 || count > MAX_BUFFS || !Peek(addr::GAME_CLOCK_MS, clock)) return out;
    Peek(addr::RANGE_BUFF_MAP_BONUS, mapBonus);
    Peek(addr::LP_RANGE_BUFF_BASE5, own5);
    Peek(addr::LP_RANGE_BUFF_BASE7, own7);
    int drawn = 0;
    for (int i = 0; i < count; ++i) {
        BYTE effect = 0;
        float value = 0;
        DWORD end = 0;
        if (!Peek(addr::LP_RANGE_BUFF_EFFECT + i, effect) || !Peek(addr::LP_RANGE_BUFF_VALUE + i * 4, value) ||
            !Peek(addr::LP_RANGE_BUFF_END + i * 4, end)) return {};
        // Same tests as the game's icon loop (0x0049F6D0): FPU fcomp + test ah,40h + jne DRAWS when equal, SKIPS when not equal.
        if (effect == 0 ||
            (effect == 5 && std::fabs((mapBonus + own5) - value) > 1e-4f) ||
            (effect == 7 && std::fabs((mapBonus + own7) - value) > 1e-4f)) continue;
        const uintptr_t icon = addr::RANGE_BUFF_ICON + drawn++ * 0xFC;
        int x = 0, y = 0, w = 0, h = 0;
        if (!Peek(icon + 0xC0, x) || !Peek(icon + 0xC4, y) || !Peek(icon + 0xD8, w) || !Peek(icon + 0xDC, h)) return {};
        const int left = static_cast<int>(end - clock);
        if (left <= 0 || left > 24 * 3600 * 1000 || w < 8 || w > 128 || h < 8 || h > 128 || x < 0 || y < 0 || x > 8000 || y > 8000) continue;
        out.push_back({ { x, y, x + w, y + h }, (left + 999) / 1000 });
    }
    return out;
}

void FormatBuffTime(int s, wchar_t (&out)[16]) {
    if (s >= 3600) swprintf_s(out, L"%dh%02d", s / 3600, s / 60 % 60);
    else swprintf_s(out, L"%d:%02d", s / 60, s % 60);
}

void PaintBuffTimes(HDC hdc, const std::vector<BuffTime>& buffs, int ox, int oy, double sx, double sy) {
    const int px = std::max(10, static_cast<int>(11 * sy + 0.5));
    HFONT font = CreateFontW(-px, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, L"Tahoma");
    HGDIOBJ old = SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    for (const auto& b : buffs) {
        wchar_t text[16];
        FormatBuffTime(b.secondsLeft, text);
        RECT r = { static_cast<int>(b.icon.left * sx) - ox - TEXT_PAD, static_cast<int>(b.icon.top * sy) - oy,
                   static_cast<int>(b.icon.right * sx) - ox + TEXT_PAD, static_cast<int>(b.icon.bottom * sy) - oy - 1 };
        const UINT fmt = DT_CENTER | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP;
        SetTextColor(hdc, RGB(0, 0, 0));
        for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy) {
            RECT o = r;
            OffsetRect(&o, dx, dy);
            DrawTextW(hdc, text, -1, &o, fmt);
        }
        SetTextColor(hdc, b.secondsLeft <= 60 ? RGB(255, 96, 80) : RGB(255, 240, 150));
        DrawTextW(hdc, text, -1, &r, fmt);
    }
    SelectObject(hdc, old);
    DeleteObject(font);
}

void UpdateBuffTimer(HWND gameHwnd, bool inWorld) {
    RECT cli = {};
    int rw = 0, rh = 0;
    std::vector<BuffTime> now;
    if (inWorld && gameHwnd && IsWindowVisible(gameHwnd) && !IsIconic(gameHwnd) && GetClientRect(gameHwnd, &cli) &&
        cli.right >= 200 && cli.bottom >= 150 && GetNativeHudRenderSize(rw, rh)) now = ReadBuffTimes();
    if (now.empty()) {
        if (g_wnd) DestroyWindow(g_wnd);
        g_shown.clear();
        return;
    }
    const double sx = static_cast<double>(cli.right) / rw, sy = static_cast<double>(cli.bottom) / rh;
    RECT box = now[0].icon;
    for (const auto& b : now) UnionRect(&box, &box, &b.icon);
    const POINT origin = { static_cast<int>(box.left * sx) - TEXT_PAD - 1, static_cast<int>(box.top * sy) };
    const int w = static_cast<int>(box.right * sx) + TEXT_PAD + 1 - origin.x, h = static_cast<int>(box.bottom * sy) + 1 - origin.y;
    if (!g_wnd) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = TimerProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"Nage9BuffTimerClass";
        RegisterClassW(&wc);
        g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
            wc.lpszClassName, L"NageBuffTimer", WS_POPUP, 0, 0, w, h, gameHwnd, nullptr, wc.hInstance, nullptr);
        if (!g_wnd) return;
        SetLayeredWindowAttributes(g_wnd, KEY, 0, LWA_COLORKEY);
    }
    bool changed = now.size() != g_shown.size() || origin.x != g_origin.x || origin.y != g_origin.y || sx != g_sx || sy != g_sy;
    for (size_t i = 0; !changed && i < now.size(); ++i)
        changed = now[i].secondsLeft != g_shown[i].secondsLeft || !EqualRect(&now[i].icon, &g_shown[i].icon);
    g_shown = std::move(now);
    g_origin = origin;
    g_sx = sx;
    g_sy = sy;
    POINT tl = origin;
    ClientToScreen(gameHwnd, &tl);
    RECT wr = {};
    GetWindowRect(g_wnd, &wr);
    if (!IsWindowVisible(g_wnd) || wr.left != tl.x || wr.top != tl.y || wr.right - wr.left != w || wr.bottom - wr.top != h)
        SetWindowPos(g_wnd, nullptr, tl.x, tl.y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (changed) InvalidateRect(g_wnd, nullptr, FALSE);
}
} // namespace nage
