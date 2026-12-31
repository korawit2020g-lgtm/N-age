#include "stack_mover.h"
#include "game_api.h"
#include "bot_ui.h"
#include "client_i18n.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace nage {

namespace {

constexpr int kChatColorSystem = 1;

constexpr const wchar_t* kSplitWndClass = L"Nage9StackSplitWnd";
constexpr const wchar_t* kBadgeWndClass = L"Nage9StackBadgeWnd";
constexpr int kSplitW = 276;
constexpr int kSplitH = 154;

constexpr int kIdSplitEdit = 201;
constexpr int kIdSplitP1 = 202;
constexpr int kIdSplitP10 = 203;
constexpr int kIdSplitP50 = 204;
constexpr int kIdSplitHalf = 205;
constexpr int kIdSplitOk = 206;
constexpr int kIdSplitCancel = 207;

constexpr COLORREF kColBg = RGB(0x1E, 0x1B, 0x16);
constexpr COLORREF kColEditBg = RGB(0x12, 0x10, 0x0C);
constexpr COLORREF kColGold = RGB(0xB8, 0x93, 0x48);
constexpr COLORREF kColGoldBright = RGB(0xE8, 0xC8, 0x7A);
constexpr COLORREF kColText = RGB(0xF2, 0xE6, 0xC9);
constexpr COLORREF kColTextDim = RGB(0xC9, 0xB8, 0x96);

WNDPROC g_origSplitEditProc = nullptr;
bool g_splitClassRegistered = false;
bool g_badgeClassRegistered = false;

static std::wstring FormatItemDisplayName(const InvSlotInfo& slot) {
    if (!slot.name.empty()) {
        std::wstring w = ClientAnsiToWide(slot.name);
        if (!w.empty()) return w;
    }
    wchar_t buf[32] = {};
    swprintf_s(buf, L"#%u", static_cast<unsigned>(slot.itemId));
    return buf;
}

static const wchar_t* ContainerLabel(SlotContainer c) {
    switch (c) {
    case SlotContainer::QuickSlot: return Tr(L"ช่องยา", L"QuickSlot", L"快捷栏");
    case SlotContainer::Officetel: return Tr(L"คลัง", L"Storage", L"仓库");
    default: return Tr(L"กระเป๋า", L"Bag", L"背包");
    }
}

static const char* ContainerCode(SlotContainer c) {
    switch (c) {
    case SlotContainer::QuickSlot: return "qslot";
    case SlotContainer::Officetel: return "offi";
    default: return "inv";
    }
}

static bool IsSameSlot(SlotContainer c1, int g1, SlotContainer c2, int g2) {
    return c1 == c2 && g1 == g2;
}

static bool IsContainerStillOpen(SlotContainer c) {
    if (c == SlotContainer::Inventory) return IsInventoryOpen();
    if (c == SlotContainer::Officetel) return IsOfficetelOpen();
    return IsInWorld(); // QuickSlots stay visible on HUD
}

static const wchar_t* ActionTag(bool isSplit, bool isDrop) {
    if (isSplit) {
        return isDrop
            ? Tr(L"[แยกกองทิ้ง]", L"[SplitDrop]", L"[拆分丢弃]")
            : Tr(L"[แยกกอง]", L"[Split]", L"[拆分]");
    }
    return isDrop
        ? Tr(L"[ทิ้งยกกอง]", L"[StackDrop]", L"[整组丢弃]")
        : Tr(L"[ย้ายยกกอง]", L"[StackMove]", L"[整组移动]");
}

static const wchar_t* GenericTag(bool isSplit) {
    return isSplit
        ? Tr(L"[แยกกอง]", L"[Split]", L"[拆分]")
        : Tr(L"[ยกกอง]", L"[Stack]", L"[整组]");
}

} // namespace

StackMover& GetStackMover() {
    static StackMover s_instance;
    return s_instance;
}

bool StackMover::IsTransferring() const {
    return state_ == State::SendingDetach ||
           state_ == State::WaitDetachAck ||
           state_ == State::WaitBulkAck ||
           state_ == State::SendingAttach ||
           state_ == State::WaitAttachAck ||
           state_ == State::SendingDrop ||
           state_ == State::WaitDropAck;
}

bool StackMover::IsActive() const {
    return state_ != State::Idle;
}

bool StackMover::IsSplitWindow(HWND h) const {
    if (!h || !splitWnd_ || !IsWindow(splitWnd_)) return false;
    return (h == splitWnd_ || IsChild(splitWnd_, h) != FALSE);
}

bool StackMover::IsSplitPromptOpen() const {
    return (splitWnd_ != nullptr && IsWindow(splitWnd_) && IsWindowVisible(splitWnd_) != FALSE);
}

void StackMover::ResetToIdle(HWND hwnd) {
    ClearStackCursorPreview();
    CloseSplitPrompt(false);
    HideBadgeWindow();
    if (dragActive_ && hwnd && IsWindow(hwnd) && GetCapture() == hwnd) {
        ReleaseCapture();
    }
    dragActive_ = false;
    dragStartX_ = 0;
    dragStartY_ = 0;
    if (hwnd && IsWindow(hwnd)) {
        KillTimer(hwnd, STACK_MOVE_TIMER_ID);
    }
    state_ = State::Idle;
    dropMode_ = false;
    splitAmount_ = 0;
    splitMaxCount_ = 0;
    srcContainer_ = SlotContainer::Inventory;
    dstContainer_ = SlotContainer::Inventory;
    srcGrid_ = -1;
    srcServerSlot_ = -1;
    dstGrid_ = -1;
    dstServerSlot_ = -1;
    lastAttachContainer_ = SlotContainer::Inventory;
    lastAttachGrid_ = -1;
    srcTblIdx_ = -999;
    plannedCount_ = 0;
    movedCount_ = 0;
    itemName_.clear();
    stepStartTick_ = 0;
    cancelRequested_ = false;
    attachRetriedToSrc_ = false;
    bulkWant_ = 0;
    bulkFallback_ = false;
}

void StackMover::FinishTransfer(HWND hwnd, const std::wstring& msg, int colorType) {
    if (!msg.empty()) {
        PushClientChatMessage(msg, colorType);
    }
    ResetToIdle(hwnd);
}

bool StackMover::ClientToGameCoords(HWND hwnd, int mx, int my, int& outGx, int& outGy) const {
    outGx = 0;
    outGy = 0;
    if (!hwnd || !IsWindow(hwnd)) return false;
    RECT cli = {};
    if (!GetClientRect(hwnd, &cli)) return false;
    int cliW = cli.right - cli.left;
    int cliH = cli.bottom - cli.top;
    if (cliW <= 0 || cliH <= 0) return false;
    int scrW = cliW;
    int scrH = cliH;
    GetNativeHudRenderSize(scrW, scrH);
    if (scrW <= 0 || scrH <= 0) return false;
    outGx = (mx * scrW) / cliW;
    outGy = (my * scrH) / cliH;
    return true;
}

LRESULT CALLBACK StackMover::SplitEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    StackMover* self = reinterpret_cast<StackMover*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_SETCURSOR) {
        GetBotUI().EnsureBotCursorVisible(LoadCursorW(nullptr, IDC_IBEAM));
        return TRUE;
    }
    if (msg == WM_KEYDOWN) {
        if (wp == VK_RETURN && self) {
            self->ConfirmSplitPrompt();
            return 0;
        }
        if (wp == VK_ESCAPE && self) {
            HWND g = self->gameHwnd_;
            self->CloseSplitPrompt(true);
            self->ResetToIdle(g);
            return 0;
        }
    } else if (msg == WM_CHAR) {
        if (wp == L'\r' || wp == 0x1B) {
            return 0; // Suppress system beep
        }
    }
    if (g_origSplitEditProc) {
        return CallWindowProcW(g_origSplitEditProc, hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK StackMover::SplitWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    StackMover* self = reinterpret_cast<StackMover*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        if (cs && cs->lpCreateParams) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        }
        return TRUE;
    }

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_SETCURSOR: {
        HWND target = reinterpret_cast<HWND>(wp);
        HCURSOR cur = LoadCursorW(nullptr, IDC_ARROW);
        if (target && IsWindow(target)) {
            wchar_t cls[32] = {};
            GetClassNameW(target, cls, 31);
            if (_wcsicmp(cls, L"Edit") == 0) {
                cur = LoadCursorW(nullptr, IDC_IBEAM);
            } else if (_wcsicmp(cls, L"Button") == 0) {
                cur = LoadCursorW(nullptr, IDC_HAND);
            }
        }
        GetBotUI().EnsureBotCursorVisible(cur);
        return TRUE;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps = {};
        HDC hdc = BeginPaint(hwnd, &ps);
        if (hdc && self) {
            RECT rc = {};
            GetClientRect(hwnd, &rc);
            HBRUSH bg = self->splitBgBrush_ ? self->splitBgBrush_ : CreateSolidBrush(kColBg);
            FillRect(hdc, &rc, bg);
            if (!self->splitBgBrush_) DeleteObject(bg);

            // Inner gold accent border
            HPEN pen = CreatePen(PS_SOLID, 1, kColGold);
            HPEN oldPen = static_cast<HPEN>(SelectObject(hdc, pen));
            HBRUSH oldBr = static_cast<HBRUSH>(SelectObject(hdc, GetStockObject(NULL_BRUSH)));
            Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);
            SelectObject(hdc, oldBr);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);

            // Header bar divider
            HPEN divPen = CreatePen(PS_SOLID, 1, RGB(0x4E, 0x3F, 0x22));
            oldPen = static_cast<HPEN>(SelectObject(hdc, divPen));
            MoveToEx(hdc, 12, 30, nullptr);
            LineTo(hdc, rc.right - 12, 30);
            SelectObject(hdc, oldPen);
            DeleteObject(divPen);

            SetBkMode(hdc, TRANSPARENT);
            HFONT oldFont = static_cast<HFONT>(SelectObject(hdc, self->splitFontBold_ ? self->splitFontBold_ : GetStockObject(DEFAULT_GUI_FONT)));
            SetTextColor(hdc, kColGoldBright);
            RECT rTitle = { 12, 7, rc.right - 12, 28 };
            DrawTextW(hdc, Tr(L"แยกกองไอเท็ม", L"Split Stack", L"拆分堆叠"), -1, &rTitle,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            SelectObject(hdc, self->splitFont_ ? self->splitFont_ : GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(hdc, kColText);
            wchar_t sub[256] = {};
            swprintf_s(sub,
                Tr(L"%ls  (มี %d ชิ้น)", L"%ls  (%d total)", L"%ls  (共 %d 个)"),
                self->itemName_.c_str(), self->splitMaxCount_);
            RECT rSub = { 12, 35, rc.right - 12, 55 };
            DrawTextW(hdc, sub, -1, &rSub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            SetTextColor(hdc, kColTextDim);
            RECT rLbl = { 14, 61, 108, 86 };
            DrawTextW(hdc, Tr(L"จำนวน:", L"Amount:", L"数量:"), -1, &rLbl,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            SelectObject(hdc, oldFont);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLOREDIT:
        if (self) {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, kColGoldBright);
            SetBkColor(hdc, kColEditBg);
            return reinterpret_cast<LRESULT>(self->splitEditBrush_ ? self->splitEditBrush_ : GetStockObject(BLACK_BRUSH));
        }
        break;

    case WM_CTLCOLORSTATIC:
        if (self) {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, kColText);
            SetBkColor(hdc, kColBg);
            return reinterpret_cast<LRESULT>(self->splitBgBrush_ ? self->splitBgBrush_ : GetStockObject(BLACK_BRUSH));
        }
        break;

    case WM_COMMAND:
        if (self && HIWORD(wp) == BN_CLICKED) {
            switch (LOWORD(wp)) {
            case kIdSplitP1:
                self->ApplySplitPreset(1);
                return 0;
            case kIdSplitP10:
                self->ApplySplitPreset(10);
                return 0;
            case kIdSplitP50:
                self->ApplySplitPreset(50);
                return 0;
            case kIdSplitHalf:
                self->ApplySplitPreset(std::max(1, self->splitMaxCount_ / 2));
                return 0;
            case kIdSplitOk:
                self->ConfirmSplitPrompt();
                return 0;
            case kIdSplitCancel: {
                HWND g = self->gameHwnd_;
                self->CloseSplitPrompt(true);
                self->ResetToIdle(g);
                return 0;
            }
            default:
                break;
            }
        }
        break;

    case WM_CLOSE:
        if (self) {
            HWND g = self->gameHwnd_;
            self->CloseSplitPrompt(true);
            self->ResetToIdle(g);
        }
        return 0;

    case WM_DESTROY:
        if (self) {
            if (self->splitEdit_ && g_origSplitEditProc) {
                SetWindowLongPtrW(self->splitEdit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_origSplitEditProc));
                g_origSplitEditProc = nullptr;
            }
            self->splitEdit_ = nullptr;
            self->splitWnd_ = nullptr;
        }
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

void StackMover::ApplySplitPreset(int val) {
    if (!splitEdit_ || !IsWindow(splitEdit_)) return;
    int maxVal = std::max(1, splitMaxCount_);
    int clamped = std::clamp(val, 1, maxVal);
    wchar_t buf[16] = {};
    swprintf_s(buf, L"%d", clamped);
    SetWindowTextW(splitEdit_, buf);
    SetFocus(splitEdit_);
    SendMessageW(splitEdit_, EM_SETSEL, 0, -1);
}

void StackMover::CloseSplitPrompt(bool restoreFocus) {
    if (splitEdit_ && IsWindow(splitEdit_) && g_origSplitEditProc) {
        SetWindowLongPtrW(splitEdit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_origSplitEditProc));
        g_origSplitEditProc = nullptr;
    }
    if (splitWnd_ && IsWindow(splitWnd_)) {
        DestroyWindow(splitWnd_);
    }
    splitEdit_ = nullptr;
    splitWnd_ = nullptr;
    GetBotUI().SyncCursorVisibility();

    if (splitFont_) {
        DeleteObject(splitFont_);
        splitFont_ = nullptr;
    }
    if (splitFontBold_) {
        DeleteObject(splitFontBold_);
        splitFontBold_ = nullptr;
    }
    if (splitBgBrush_) {
        DeleteObject(splitBgBrush_);
        splitBgBrush_ = nullptr;
    }
    if (splitEditBrush_) {
        DeleteObject(splitEditBrush_);
        splitEditBrush_ = nullptr;
    }

    if (restoreFocus && gameHwnd_ && IsWindow(gameHwnd_)) {
        SetActiveWindow(gameHwnd_);
        SetFocus(gameHwnd_);
    }
}

void StackMover::OpenSplitPrompt(HWND hwnd, const InvSlotInfo& slot, int clientX, int clientY) {
    ClearStackCursorPreview();
    CloseSplitPrompt(false);

    gameHwnd_ = hwnd;
    state_ = State::PromptSplit;
    dropMode_ = false;
    splitAmount_ = 0;
    splitMaxCount_ = slot.count;
    srcContainer_ = slot.container;
    srcGrid_ = slot.gridIdx;
    srcServerSlot_ = slot.serverSlot;
    srcTblIdx_ = slot.tblIdx;
    itemName_ = FormatItemDisplayName(slot);
    SetStackCursorPreview(slot.tblIdx);

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    if (!g_splitClassRegistered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &StackMover::SplitWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kSplitWndClass;
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            g_splitClassRegistered = true;
        }
    }

    const bool isZh = (GetClientLang() == ClientLang::Zh);
    const wchar_t* fontFace = isZh ? L"Microsoft YaHei UI" : L"Segoe UI";
    const DWORD charset = isZh ? GB2312_CHARSET : DEFAULT_CHARSET;
    splitFont_ = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, charset,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, fontFace);
    splitFontBold_ = CreateFontW(-14, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, charset,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, fontFace);
    splitBgBrush_ = CreateSolidBrush(kColBg);
    splitEditBrush_ = CreateSolidBrush(kColEditBg);

    POINT pt = { clientX + 12, clientY + 12 };
    ClientToScreen(hwnd, &pt);
    int px = pt.x;
    int py = pt.y;

    HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
        const RECT& wa = mi.rcWork;
        if (px + kSplitW > wa.right) px = wa.right - kSplitW - 8;
        if (py + kSplitH > wa.bottom) py = wa.bottom - kSplitH - 8;
        if (px < wa.left) px = wa.left + 8;
        if (py < wa.top) py = wa.top + 8;
    }

    splitWnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        kSplitWndClass,
        Tr(L"แยกกองไอเท็ม", L"Split Stack", L"拆分堆叠"),
        WS_POPUP | WS_CLIPCHILDREN,
        px, py, kSplitW, kSplitH,
        hwnd,
        nullptr,
        hInst,
        this);

    if (!splitWnd_) {
        ResetToIdle(hwnd);
        return;
    }

    int defaultAmt = std::max(1, slot.count / 2);
    wchar_t defBuf[16] = {};
    swprintf_s(defBuf, L"%d", defaultAmt);

    splitEdit_ = CreateWindowExW(
        0,
        L"EDIT",
        defBuf,
        WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER | ES_CENTER,
        96, 61, 162, 24,
        splitWnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSplitEdit)),
        hInst,
        nullptr);
    if (splitEdit_) {
        SendMessageW(splitEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(splitFontBold_), TRUE);
        SendMessageW(splitEdit_, EM_LIMITTEXT, 4, 0);
        SetWindowLongPtrW(splitEdit_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        g_origSplitEditProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(splitEdit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&StackMover::SplitEditProc)));
    }

    auto makeBtn = [&](const wchar_t* text, int id, int x, int y, int w, int h) {
        HWND b = CreateWindowExW(
            0, L"BUTTON", text,
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            x, y, w, h,
            splitWnd_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            hInst,
            nullptr);
        if (b && splitFont_) {
            SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(splitFont_), TRUE);
        }
    };

    makeBtn(L"1", kIdSplitP1, 14, 92, 56, 22);
    makeBtn(L"10", kIdSplitP10, 74, 92, 56, 22);
    makeBtn(L"50", kIdSplitP50, 134, 92, 56, 22);
    makeBtn(Tr(L"ครึ่ง", L"Half", L"一半"), kIdSplitHalf, 194, 92, 64, 22);

    makeBtn(Tr(L"ตกลง", L"OK", L"确定"), kIdSplitOk, 14, 120, 120, 25);
    makeBtn(Tr(L"ยกเลิก", L"Cancel", L"取消"), kIdSplitCancel, 142, 120, 116, 25);

    ShowWindow(splitWnd_, SW_SHOW);
    UpdateWindow(splitWnd_);
    SetActiveWindow(splitWnd_);
    if (splitEdit_) {
        SetFocus(splitEdit_);
        SendMessageW(splitEdit_, EM_SETSEL, 0, -1);
    }
    GetBotUI().SyncCursorVisibility();
}

void StackMover::ConfirmSplitPrompt() {
    if (state_ != State::PromptSplit) return;

    int chosen = 0;
    if (splitEdit_ && IsWindow(splitEdit_)) {
        wchar_t buf[16] = {};
        GetWindowTextW(splitEdit_, buf, 16);
        chosen = _wtoi(buf);
    }

    InvSlotInfo src;
    bool okSrc = ReadContainerSlot(srcContainer_, srcGrid_, src);
    HWND g = gameHwnd_;
    if (!okSrc || src.count < 2 || src.tblIdx != srcTblIdx_) {
        CloseSplitPrompt(true);
        ResetToIdle(g);
        PushClientChatMessage(Tr(
            L"[แยกกอง] ยกเลิกเพราะจำนวนไอเท็มเปลี่ยนไป",
            L"[Split] Cancelled: stack changed",
            L"[拆分] 已取消：物品数量已变化"), kChatColorSystem);
        return;
    }

    if (chosen <= 0) chosen = 1;
    if (chosen > src.count) chosen = src.count;

    CloseSplitPrompt(true);
    ArmSource(src, chosen);
}

void StackMover::OnCaptureLost() {
    dragActive_ = false;
}

LRESULT CALLBACK StackMover::BadgeWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    StackMover* self = reinterpret_cast<StackMover*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        if (cs && cs->lpCreateParams) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        }
        return TRUE;
    }

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_DESTROY:
        if (self) {
            self->badgeWnd_ = nullptr;
            self->badgeVisible_ = false;
            self->badgeLastScreenX_ = INT_MIN;
            self->badgeLastScreenY_ = INT_MIN;
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps = {};
        HDC hdc = BeginPaint(hwnd, &ps);
        if (hdc && self) {
            RECT rc = {};
            GetClientRect(hwnd, &rc);
            int rw = rc.right - rc.left;
            int rh = rc.bottom - rc.top;
            if (rw > 0 && rh > 0) {
                HDC mem = CreateCompatibleDC(hdc);
                HBITMAP bmp = CreateCompatibleBitmap(hdc, rw, rh);
                HGDIOBJ oldBmp = SelectObject(mem, bmp);

                COLORREF borderCol = RGB(0xD4, 0xAF, 0x37);
                COLORREF titleCol = RGB(0xF6, 0xDC, 0x8B);
                COLORREF subCol = RGB(0xD8, 0xCB, 0xB2);
                switch (self->badgeTone_) {
                case BadgeTone::ValidSlot:
                    borderCol = RGB(0x4C, 0xE0, 0x7A);
                    subCol = RGB(0xB8, 0xF5, 0xC8);
                    break;
                case BadgeTone::DropReady:
                    borderCol = RGB(0xF5, 0xA6, 0x23);
                    subCol = RGB(0xFF, 0xE0, 0xA3);
                    break;
                case BadgeTone::DropConfirm:
                    borderCol = RGB(0xFF, 0x4D, 0x3A);
                    titleCol = RGB(0xFF, 0xFF, 0xFF);
                    subCol = RGB(0xFF, 0xD0, 0xC8);
                    break;
                case BadgeTone::Invalid:
                    borderCol = RGB(0xE0, 0x52, 0x52);
                    subCol = RGB(0xFF, 0x9A, 0x9A);
                    break;
                case BadgeTone::Busy:
                    borderCol = RGB(0x5B, 0xC0, 0xEB);
                    subCol = RGB(0xC2, 0xEA, 0xFB);
                    break;
                case BadgeTone::Neutral:
                default:
                    break;
                }

                HBRUSH bgBr = CreateSolidBrush(RGB(0x1B, 0x18, 0x14));
                FillRect(mem, &rc, bgBr);
                DeleteObject(bgBr);

                HPEN borderPen = CreatePen(PS_SOLID, 2, borderCol);
                HGDIOBJ oldPen = SelectObject(mem, borderPen);
                HGDIOBJ oldBr = SelectObject(mem, GetStockObject(NULL_BRUSH));
                Rectangle(mem, 1, 1, rw, rh);
                SelectObject(mem, oldBr);
                SelectObject(mem, oldPen);
                DeleteObject(borderPen);

                SetBkMode(mem, TRANSPARENT);
                HFONT fBold = self->badgeFontBold_ ? self->badgeFontBold_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
                HFONT fNorm = self->badgeFont_ ? self->badgeFont_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
                HGDIOBJ oldFont = SelectObject(mem, fBold);
                SetTextColor(mem, titleCol);
                RECT rTitle = { 10, 6, rw - 10, 24 };
                DrawTextW(mem, self->badgeTitle_.c_str(), -1, &rTitle,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

                int subTop = 25;
                if (self->badgeTone_ == BadgeTone::Busy && self->badgeProgressMax_ > 0) {
                    RECT rTrack = { 10, 26, rw - 10, 31 };
                    HBRUSH trackBr = CreateSolidBrush(RGB(0x36, 0x30, 0x24));
                    FillRect(mem, &rTrack, trackBr);
                    DeleteObject(trackBr);

                    int cur = std::clamp(self->badgeProgressCur_, 0, self->badgeProgressMax_);
                    int trackW = rTrack.right - rTrack.left;
                    int fillW = (trackW * cur) / self->badgeProgressMax_;
                    if (fillW > 0) {
                        RECT rFill = { rTrack.left, rTrack.top, rTrack.left + fillW, rTrack.bottom };
                        HBRUSH fillBr = CreateSolidBrush(RGB(0x5B, 0xC0, 0xEB));
                        FillRect(mem, &rFill, fillBr);
                        DeleteObject(fillBr);
                    }
                    subTop = 34;
                }

                SelectObject(mem, fNorm);
                SetTextColor(mem, subCol);
                RECT rSub = { 10, subTop, rw - 10, rh - 5 };
                DrawTextW(mem, self->badgeSub_.c_str(), -1, &rSub,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

                SelectObject(mem, oldFont);
                BitBlt(hdc, 0, 0, rw, rh, mem, 0, 0, SRCCOPY);
                SelectObject(mem, oldBmp);
                DeleteObject(bmp);
                DeleteDC(mem);
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

void StackMover::EnsureBadgeWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (badgeWnd_ && IsWindow(badgeWnd_)) return;

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    if (!g_badgeClassRegistered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &StackMover::BadgeWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kBadgeWndClass;
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            g_badgeClassRegistered = true;
        }
    }

    if (!badgeFont_ || !badgeFontBold_) {
        const bool isZh = (GetClientLang() == ClientLang::Zh);
        const wchar_t* fontFace = isZh ? L"Microsoft YaHei UI" : L"Segoe UI";
        const DWORD charset = isZh ? GB2312_CHARSET : DEFAULT_CHARSET;
        if (!badgeFont_) {
            badgeFont_ = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, charset,
                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, fontFace);
        }
        if (!badgeFontBold_) {
            badgeFontBold_ = CreateFontW(-13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, charset,
                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, fontFace);
        }
    }

    badgeWnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
        kBadgeWndClass,
        L"NageStackBadge",
        WS_POPUP,
        0, 0, 220, 46,
        hwnd,
        nullptr,
        hInst,
        this);
    if (badgeWnd_) {
        SetLayeredWindowAttributes(badgeWnd_, 0, 238, LWA_ALPHA);
    }
}

void StackMover::HideBadgeWindow() {
    if (badgeWnd_ && IsWindow(badgeWnd_)) {
        ShowWindow(badgeWnd_, SW_HIDE);
    }
    badgeVisible_ = false;
    badgeLastScreenX_ = INT_MIN;
    badgeLastScreenY_ = INT_MIN;
}

void StackMover::DestroyBadgeWindow() {
    if (badgeWnd_ && IsWindow(badgeWnd_)) {
        DestroyWindow(badgeWnd_);
    }
    badgeWnd_ = nullptr;
    badgeVisible_ = false;
    badgeLastScreenX_ = INT_MIN;
    badgeLastScreenY_ = INT_MIN;
    if (badgeFont_) {
        DeleteObject(badgeFont_);
        badgeFont_ = nullptr;
    }
    if (badgeFontBold_) {
        DeleteObject(badgeFontBold_);
        badgeFontBold_ = nullptr;
    }
}

void StackMover::RepositionBadge(HWND hwnd, int clientX, int clientY) {
    if (!badgeWnd_ || !IsWindow(badgeWnd_) || badgeW_ <= 0 || badgeH_ <= 0) return;

    POINT pt = {};
    if (clientX >= 0 && clientY >= 0 && hwnd && IsWindow(hwnd)) {
        pt.x = clientX;
        pt.y = clientY;
        ClientToScreen(hwnd, &pt);
    } else if (!GetCursorPos(&pt)) {
        return;
    }

    int px = pt.x + 18;
    int py = pt.y + 18;
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
        const RECT& wa = mi.rcWork;
        if (px + badgeW_ > wa.right) px = pt.x - badgeW_ - 14;
        if (py + badgeH_ > wa.bottom) py = pt.y - badgeH_ - 14;
        if (px < wa.left) px = wa.left + 4;
        if (py < wa.top) py = wa.top + 4;
    }

    if (!badgeVisible_ || px != badgeLastScreenX_ || py != badgeLastScreenY_) {
        SetWindowPos(badgeWnd_, nullptr, px, py, badgeW_, badgeH_,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        badgeLastScreenX_ = px;
        badgeLastScreenY_ = py;
        badgeVisible_ = true;
    }
}

void StackMover::SetBadgeContent(HWND hwnd, const std::wstring& title, const std::wstring& sub,
    BadgeTone tone, int cur, int maxVal, int clientX, int clientY) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (GetForegroundWindow() != hwnd && !IsSplitPromptOpen()) {
        HideBadgeWindow();
        return;
    }
    EnsureBadgeWindow(hwnd);
    if (!badgeWnd_ || !IsWindow(badgeWnd_)) return;

    int newW = 220;
    int newH = (tone == BadgeTone::Busy && maxVal > 0) ? 56 : 46;
    bool contentChanged = (title != badgeTitle_ || sub != badgeSub_ || tone != badgeTone_ ||
        cur != badgeProgressCur_ || maxVal != badgeProgressMax_);

    if (contentChanged || badgeW_ <= 0 || badgeH_ <= 0) {
        HDC hdc = GetDC(nullptr);
        if (hdc) {
            HFONT fBold = badgeFontBold_ ? badgeFontBold_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
            HFONT fNorm = badgeFont_ ? badgeFont_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
            HGDIOBJ old = SelectObject(hdc, fBold);
            RECT r1 = {};
            DrawTextW(hdc, title.c_str(), -1, &r1, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(hdc, fNorm);
            RECT r2 = {};
            DrawTextW(hdc, sub.c_str(), -1, &r2, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(hdc, old);
            ReleaseDC(nullptr, hdc);
            int maxTextW = std::max(r1.right - r1.left, r2.right - r2.left);
            newW = std::clamp(maxTextW + 24, 188, 350);
        }
    }

    bool sizeChanged = (newW != badgeW_ || newH != badgeH_);
    badgeTitle_ = title;
    badgeSub_ = sub;
    badgeTone_ = tone;
    badgeProgressCur_ = cur;
    badgeProgressMax_ = maxVal;
    badgeW_ = newW;
    badgeH_ = newH;

    if (sizeChanged) {
        badgeVisible_ = false;
    }
    RepositionBadge(hwnd, clientX, clientY);
    if (contentChanged || sizeChanged) {
        InvalidateRect(badgeWnd_, nullptr, FALSE);
    }
}

void StackMover::UpdateBadgeForCursor(HWND hwnd, int clientX, int clientY) {
    if (state_ != State::Armed && state_ != State::DropConfirm) return;
    if (!hwnd || !IsWindow(hwnd)) return;

    InvSlotInfo src;
    if (!ReadContainerSlot(srcContainer_, srcGrid_, src) || src.count < 1 || src.tblIdx != srcTblIdx_) {
        HideBadgeWindow();
        return;
    }

    int countToMove = (splitAmount_ > 0) ? std::min(splitAmount_, src.count) : src.count;
    wchar_t titleBuf[256] = {};
    if (splitAmount_ > 0) {
        swprintf_s(titleBuf, Tr(L"แยก %ls x%d", L"Split %ls x%d", L"拆分 %ls x%d"),
            itemName_.c_str(), countToMove);
    } else {
        swprintf_s(titleBuf, L"%ls x%d", itemName_.c_str(), countToMove);
    }
    std::wstring title = titleBuf;
    std::wstring sub = Tr(
        L"ลาก/คลิกช่องปลายทาง หรือพื้น (คลิกขวา ยกเลิก)",
        L"Drag/click slot or ground (RClick cancel)",
        L"拖动/点击目标栏或地面 (右键取消)");
    BadgeTone tone = BadgeTone::Neutral;

    int cx = clientX;
    int cy = clientY;
    if (cx < 0 || cy < 0) {
        POINT cur = {};
        if (GetCursorPos(&cur)) {
            ScreenToClient(hwnd, &cur);
            cx = cur.x;
            cy = cur.y;
        }
    }

    int gx = 0, gy = 0;
    if (ClientToGameCoords(hwnd, cx, cy, gx, gy)) {
        InvSlotInfo hovered;
        if (HitTestAnyStackSlot(gx, gy, hovered)) {
            if (IsSameSlot(hovered.container, hovered.gridIdx, srcContainer_, srcGrid_)) {
                tone = BadgeTone::Neutral;
                sub = Tr(
                    L"ลาก/คลิกช่องปลายทาง หรือพื้น (คลิกขวา ยกเลิก)",
                    L"Drag/click slot or ground (RClick cancel)",
                    L"拖动/点击目标栏或地面 (右键取消)");
            } else if (hovered.container == SlotContainer::QuickSlot && !CanAttachToQuickSlot(src.tblIdx)) {
                tone = BadgeTone::Invalid;
                sub = Tr(
                    L"ใส่ช่องยา (1-4) ไม่ได้",
                    L"Cannot place in QuickSlot (1-4)",
                    L"无法放入快捷栏 (1-4)");
            } else if (hovered.count == 0 || (hovered.tblIdx == srcTblIdx_ && hovered.count < hovered.maxCount)) {
                tone = BadgeTone::ValidSlot;
                sub = dragActive_
                    ? Tr(L"ปล่อยเมาส์ = วางช่องนี้", L"Release = place here", L"松开鼠标 = 放入此栏")
                    : Tr(L"คลิกซ้าย = วางช่องนี้", L"Left-click = place here", L"左键 = 放入此栏");
            } else if (hovered.tblIdx == srcTblIdx_ && hovered.count >= hovered.maxCount) {
                tone = BadgeTone::Invalid;
                sub = Tr(L"ช่องนี้เต็มแล้ว", L"Slot is full", L"此栏位已满");
            } else {
                tone = BadgeTone::Invalid;
                sub = Tr(L"ช่องนี้มีไอเท็มอื่นอยู่", L"Different item in slot", L"此栏位有其他物品");
            }
        } else if (IsPointInsideAnyStackContainerBounds(gx, gy)) {
            tone = BadgeTone::Neutral;
            sub = Tr(
                L"ชี้ช่องว่างเพื่อวาง หรือลากออกพื้นเพื่อทิ้ง",
                L"Point to empty slot or drag outside to drop",
                L"指向空栏位放置 或 拖出地面丢弃");
        } else {
            std::string dropReason;
            if (!CanDropItemTableIdx(src.tblIdx, &dropReason)) {
                tone = BadgeTone::Invalid;
                sub = (dropReason == "indoor_no_drop")
                    ? Tr(L"ทิ้งในอาคารไม่ได้", L"Cannot drop indoors", L"室内无法丢弃")
                    : Tr(L"ไอเท็มนี้ทิ้งไม่ได้", L"Item cannot be dropped", L"此物品无法丢弃");
            } else if (state_ == State::DropConfirm) {
                tone = BadgeTone::DropConfirm;
                swprintf_s(titleBuf, Tr(
                    L"ทิ้ง %ls x%d ลงพื้น?",
                    L"Drop %ls x%d on ground?",
                    L"丢弃 %ls x%d 到地面?"), itemName_.c_str(), countToMove);
                title = titleBuf;
                sub = Tr(
                    L"คลิกซ้ายอีกครั้ง = ยืนยันทิ้ง | คลิกขวา = ยกเลิก",
                    L"Left-click again = drop | RClick = cancel",
                    L"再次左键 = 确认丢弃 | 右键 = 取消");
            } else {
                tone = BadgeTone::DropReady;
                sub = dragActive_
                    ? Tr(L"ปล่อยเมาส์ = ทิ้งทั้งกองลงพื้น", L"Release = drop stack here", L"松开鼠标 = 丢弃整组")
                    : Tr(L"คลิกซ้าย = ทิ้งลงพื้น | คลิกขวา = ยกเลิก", L"Left-click = drop | RClick = cancel", L"左键 = 丢弃 | 右键 = 取消");
            }
        }
    }

    SetBadgeContent(hwnd, title, sub, tone, 0, 0, cx, cy);
}

void StackMover::UpdateBadgeForTransfer(HWND hwnd) {
    if (!IsTransferring() || !hwnd || !IsWindow(hwnd)) return;

    wchar_t titleBuf[256] = {};
    if (dropMode_) {
        swprintf_s(titleBuf, Tr(
            L"กำลังทิ้ง %ls (%d/%d)",
            L"Dropping %ls (%d/%d)",
            L"正在丢弃 %ls (%d/%d)"), itemName_.c_str(), movedCount_, plannedCount_);
    } else {
        swprintf_s(titleBuf, Tr(
            L"กำลังย้าย %ls (%d/%d)",
            L"Moving %ls (%d/%d)",
            L"正在移动 %ls (%d/%d)"), itemName_.c_str(), movedCount_, plannedCount_);
    }
    std::wstring sub = Tr(
        L"คลิกขวา หรือ ESC เพื่อหยุด",
        L"Right-click or ESC to stop",
        L"右键或 ESC 停止");
    SetBadgeContent(hwnd, titleBuf, sub, BadgeTone::Busy, movedCount_, plannedCount_, -1, -1);
}

bool StackMover::TryQuickTransfer(HWND hwnd, const InvSlotInfo& clicked) {
    SlotContainer dstContainer = (clicked.container == SlotContainer::Inventory)
        ? SlotContainer::Officetel
        : SlotContainer::Inventory;
    InvSlotInfo dst;
    if (!FindBestStackTransferTarget(dstContainer, clicked.tblIdx, dst)) {
        PushClientChatMessage(
            dstContainer == SlotContainer::Officetel
                ? Tr(L"[ย้ายยกกอง] คลังเต็มแล้ว", L"[StackMove] Storage is full", L"[整组移动] 仓库已满")
                : Tr(L"[ย้ายยกกอง] กระเป๋าเต็มแล้ว", L"[StackMove] Bag is full", L"[整组移动] 背包已满"),
            kChatColorSystem);
        return true;
    }
    gameHwnd_ = hwnd;
    splitAmount_ = 0;
    StartTransfer(hwnd, clicked, dst);
    return true;
}

void StackMover::ArmSource(const InvSlotInfo& slot, int splitAmount) {
    state_ = State::Armed;
    dropMode_ = false;
    splitAmount_ = (splitAmount > 0) ? std::min(splitAmount, slot.count) : 0;
    srcContainer_ = slot.container;
    srcGrid_ = slot.gridIdx;
    srcServerSlot_ = slot.serverSlot;
    srcTblIdx_ = slot.tblIdx;
    itemName_ = FormatItemDisplayName(slot);
    SetStackCursorPreview(slot.tblIdx);

    wchar_t buf[360] = {};
    if (splitAmount_ > 0) {
        swprintf_s(buf,
            Tr(L"[แยกกอง] เลือก %ls %d/%d (%ls %d) -> คลิกช่องวาง หรือคลิกพื้นเพื่อทิ้ง (คลิกขวา/ESC ยกเลิก)",
               L"[Split] Selected %ls %d/%d (%ls %d) -> Click slot or ground to drop (RClick/ESC cancel)",
               L"[拆分] 已选 %ls %d/%d (%ls %d) -> 点击栏位放置或地面丢弃 (右键/ESC 取消)"),
            itemName_.c_str(), splitAmount_, slot.count, ContainerLabel(slot.container), slot.serverSlot + 1);
    } else {
        swprintf_s(buf,
            Tr(L"[ยกกอง] เลือก %ls x%d (%ls %d) -> ลาก/คลิกช่องวาง หรือพื้นเพื่อทิ้ง (คลิกขวา/ESC ยกเลิก)",
               L"[Stack] Selected %ls x%d (%ls %d) -> Drag/click slot or ground to drop (RClick/ESC cancel)",
               L"[整组] 已选 %ls x%d (%ls %d) -> 拖动/点击栏位或地面丢弃 (右键/ESC 取消)"),
            itemName_.c_str(), slot.count, ContainerLabel(slot.container), slot.serverSlot + 1);
    }
    PushClientChatMessage(buf, kChatColorSystem);
    if (gameHwnd_ && IsWindow(gameHwnd_)) {
        UpdateBadgeForCursor(gameHwnd_, -1, -1);
    }
}

void StackMover::HandleIdleClick(HWND hwnd, const InvSlotInfo& clicked, bool isSplit, int clientX, int clientY) {
    BotLog("StackClick %s: item=%u tbl=%d count=%d/%d %s:%d(slot %d)",
        isSplit ? "CTRL-SPLIT" : "LCLICK-STACK",
        static_cast<unsigned>(clicked.itemId), clicked.tblIdx, clicked.count, clicked.maxCount,
        ContainerCode(clicked.container), clicked.gridIdx, clicked.serverSlot);
    if (clicked.count <= 0) {
        PushClientChatMessage(Tr(
            L"[กองไอเท็ม] ช่องนี้ว่างเปล่า — คลิกซ้าย = ยกกอง, Ctrl+คลิกซ้าย = แยกกอง, ALT+คลิกซ้าย = หยิบ 1 ชิ้นปกติ",
            L"[Stack] Empty slot — LClick = full stack, Ctrl+LClick = split, ALT+LClick = normal 1 item",
            L"[堆叠] 此栏位为空 — 左键 = 整组, Ctrl+左键 = 拆分, ALT+左键 = 普通拿1个"), kChatColorSystem);
        return;
    }
    if (clicked.count == 1) {
        PushClientChatMessage(Tr(
            L"[แยกกอง] ช่องนี้มี 1 ชิ้น แยกไม่ได้",
            L"[Split] Only 1 item here, cannot split",
            L"[拆分] 此处仅有 1 个物品，无法拆分"), kChatColorSystem);
        return;
    }
    if (isSplit) {
        OpenSplitPrompt(hwnd, clicked, clientX, clientY);
    } else {
        gameHwnd_ = hwnd;
        ArmSource(clicked, 0);
        dragActive_ = true;
        dragStartX_ = clientX;
        dragStartY_ = clientY;
        SetCapture(hwnd);
        UpdateBadgeForCursor(hwnd, clientX, clientY);
    }
}

bool StackMover::StartTransfer(HWND hwnd, const InvSlotInfo& src, const InvSlotInfo& dst) {
    const bool isSplit = (splitAmount_ > 0);
    int maxCnt = (src.maxCount >= 1) ? src.maxCount : 1;
    if (dst.count > 0 && dst.maxCount >= 1) {
        maxCnt = std::min(maxCnt, dst.maxCount);
    }
    if (dst.container == SlotContainer::QuickSlot) maxCnt = 1;
    int room = (dst.count == 0) ? maxCnt : (maxCnt - dst.count);
    int want = isSplit ? std::min(splitAmount_, src.count) : src.count;
    int planned = std::min(want, room);
    if (planned <= 0) {
        wchar_t buf[256] = {};
        swprintf_s(buf, Tr(L"%ls ช่องปลายทางเต็มแล้ว", L"%ls Destination slot is full", L"%ls 目标栏位已满"),
            ActionTag(isSplit, false));
        PushClientChatMessage(buf, kChatColorSystem);
        return false;
    }

    dropMode_ = false;
    gameHwnd_ = hwnd;
    ClearStackCursorPreview();
    srcContainer_ = src.container;
    dstContainer_ = dst.container;
    srcGrid_ = src.gridIdx;
    srcServerSlot_ = src.serverSlot;
    dstGrid_ = dst.gridIdx;
    dstServerSlot_ = dst.serverSlot;
    lastAttachContainer_ = SlotContainer::Inventory;
    lastAttachGrid_ = -1;
    srcTblIdx_ = src.tblIdx;
    plannedCount_ = planned;
    movedCount_ = 0;
    itemName_ = FormatItemDisplayName(src);
    cancelRequested_ = false;
    attachRetriedToSrc_ = false;
    bulkWant_ = 0;
    bulkFallback_ = false;
    stepStartTick_ = GetTickCount();
    state_ = State::SendingDetach;

    if (!SetTimer(hwnd, STACK_MOVE_TIMER_ID, STACK_MOVE_TICK_MS, nullptr)) {
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[กองไอเท็ม] ไม่สามารถเริ่มตัวจับเวลาได้ กรุณาลองใหม่",
            L"[Stack] Failed to start timer, please retry",
            L"[堆叠] 无法启动计时器，请重试"), kChatColorSystem);
        return false;
    }

    wchar_t buf[280] = {};
    swprintf_s(buf,
        Tr(L"%ls กำลังย้าย %ls %d ชิ้น (%ls %d -> %ls %d)... กด ESC เพื่อหยุด",
           L"%ls Moving %ls x%d (%ls %d -> %ls %d)... ESC to stop",
           L"%ls 正在移动 %ls x%d (%ls %d -> %ls %d)... 按 ESC 停止"),
        ActionTag(isSplit, false),
        itemName_.c_str(), plannedCount_,
        ContainerLabel(srcContainer_), srcServerSlot_ + 1,
        ContainerLabel(dstContainer_), dstServerSlot_ + 1);
    PushClientChatMessage(buf, kChatColorSystem);
    BotLog("%s START: item=%u tbl=%d %s:%d(slot %d) -> %s:%d(slot %d) planned=%d",
        isSplit ? "StackSplitMove" : "StackMove",
        static_cast<unsigned>(src.itemId), src.tblIdx,
        ContainerCode(srcContainer_), srcGrid_, srcServerSlot_,
        ContainerCode(dstContainer_), dstGrid_, dstServerSlot_, plannedCount_);

    UpdateBadgeForTransfer(hwnd);
    OnTimerTick(hwnd);
    return true;
}

bool StackMover::StartGroundDrop(HWND hwnd, const InvSlotInfo& src) {
    if (src.count <= 0) return false;
    const bool isSplit = (splitAmount_ > 0);
    std::string reason;
    if (!CanDropItemTableIdx(src.tblIdx, &reason)) {
        BotLog("%s BLOCKED: item=%u tbl=%d reason=%s",
            isSplit ? "StackSplitDrop" : "StackDrop",
            static_cast<unsigned>(src.itemId), src.tblIdx, reason.c_str());
        if (reason == "indoor_no_drop") {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls ทิ้งของในอาคารไม่ได้ (ต้องอยู่ภายนอกอาคาร)",
                L"%ls Cannot drop items indoors",
                L"%ls 室内无法丢弃物品"), ActionTag(isSplit, true));
            PushClientChatMessage(buf, kChatColorSystem);
        } else {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls ไอเท็มนี้ไม่สามารถทิ้งลงพื้นได้",
                L"%ls This item cannot be dropped",
                L"%ls 此物品无法丢弃"), ActionTag(isSplit, true));
            PushClientChatMessage(buf, kChatColorSystem);
        }
        state_ = State::Armed;
        return false;
    }

    int want = isSplit ? std::min(splitAmount_, src.count) : src.count;
    dropMode_ = true;
    gameHwnd_ = hwnd;
    ClearStackCursorPreview();
    srcContainer_ = src.container;
    dstContainer_ = src.container;
    srcGrid_ = src.gridIdx;
    srcServerSlot_ = src.serverSlot;
    dstGrid_ = -1;
    dstServerSlot_ = -1;
    lastAttachContainer_ = src.container;
    lastAttachGrid_ = -1;
    srcTblIdx_ = src.tblIdx;
    plannedCount_ = want;
    movedCount_ = 0;
    itemName_ = FormatItemDisplayName(src);
    cancelRequested_ = false;
    attachRetriedToSrc_ = false;
    bulkWant_ = 0;
    bulkFallback_ = false;
    stepStartTick_ = GetTickCount();
    state_ = State::SendingDetach;

    if (!SetTimer(hwnd, STACK_MOVE_TIMER_ID, STACK_MOVE_TICK_MS, nullptr)) {
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[กองไอเท็ม] ไม่สามารถเริ่มตัวจับเวลาได้ กรุณาลองใหม่",
            L"[Stack] Failed to start timer, please retry",
            L"[堆叠] 无法启动计时器，请重试"), kChatColorSystem);
        return false;
    }

    wchar_t buf[280] = {};
    swprintf_s(buf,
        Tr(L"%ls กำลังทิ้ง %ls %d ชิ้น (%ls %d)... กด ESC เพื่อหยุด",
           L"%ls Dropping %ls x%d (%ls %d)... ESC to stop",
           L"%ls 正在丢弃 %ls x%d (%ls %d)... 按 ESC 停止"),
        ActionTag(isSplit, true),
        itemName_.c_str(), plannedCount_, ContainerLabel(srcContainer_), srcServerSlot_ + 1);
    PushClientChatMessage(buf, kChatColorSystem);
    BotLog("%s START: item=%u tbl=%d %s:%d(slot %d) planned=%d",
        isSplit ? "StackSplitDrop" : "StackDrop",
        static_cast<unsigned>(src.itemId), src.tblIdx,
        ContainerCode(srcContainer_), srcGrid_, srcServerSlot_, plannedCount_);

    UpdateBadgeForTransfer(hwnd);
    OnTimerTick(hwnd);
    return true;
}

bool StackMover::OnLButtonDown(HWND hwnd, int clientX, int clientY) {
    const bool altDown = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool anyMod = altDown || ctrlDown;

    if (IsTransferring()) {
        swallowNextUp_ = true;
        if (anyMod) {
            if (!cancelRequested_) {
                cancelRequested_ = true;
                wchar_t buf[160] = {};
                swprintf_s(buf, Tr(L"%ls กำลังหยุด...", L"%ls Stopping...", L"%ls 正在停止..."),
                    GenericTag(splitAmount_ > 0));
                PushClientChatMessage(buf, kChatColorSystem);
            }
        } else {
            DWORD now = GetTickCount();
            if (lastBusyChatTick_ == 0 || (now - lastBusyChatTick_) >= 1500) {
                lastBusyChatTick_ = now;
                wchar_t buf[200] = {};
                swprintf_s(buf, Tr(
                    L"%ls กำลังดำเนินการอยู่ กด ESC เพื่อหยุด",
                    L"%ls Working... press ESC to stop",
                    L"%ls 正在处理中，按 ESC 停止"), GenericTag(splitAmount_ > 0));
                PushClientChatMessage(buf, kChatColorSystem);
            }
        }
        return true;
    }

    if (state_ == State::PromptSplit) {
        CloseSplitPrompt(false);
        ResetToIdle(hwnd);
        if (!(ctrlDown && !altDown)) {
            swallowNextUp_ = true;
            return true;
        }
        // Fall through into Idle handling if player immediately Ctrl+Clicks another stack
    }

    if (!IsInWorld() || IsChatInputActive()) {
        return false;
    }

    if (state_ == State::Idle) {
        // ALT+Left-Click = native 1-item pickup & ALT+Drag HUD moving; Shift passes through natively.
        if (altDown || shiftDown) {
            return false;
        }
        int gx = 0, gy = 0;
        if (!ClientToGameCoords(hwnd, clientX, clientY, gx, gy)) {
            return false;
        }
        InvSlotInfo clicked;
        if (!HitTestAnyStackSlot(gx, gy, clicked)) {
            return false;
        }
        if (clicked.container == SlotContainer::QuickSlot) {
            return false;
        }
        if (clicked.count < 2) {
            if (!ctrlDown) {
                return false; // Silent native passthrough for empty slots & 1-item gear
            }
            if (clicked.count <= 0) {
                return false;
            }
            swallowNextUp_ = true;
            PushClientChatMessage(Tr(
                L"[แยกกอง] ช่องนี้มี 1 ชิ้น แยกไม่ได้",
                L"[Split] Only 1 item here, cannot split",
                L"[拆分] 此处仅有 1 个物品，无法拆分"), kChatColorSystem);
            return true;
        }
        std::string reason;
        const bool safe = IsInventoryTransferSafe(false, &reason);
        const bool holding = IsCursorHoldingItem();
        if (!safe || holding) {
            if (!ctrlDown) {
                // Silent native passthrough when Upgrade / NPC Shop / Trade / Stall / Modal / cursor active
                return false;
            }
            swallowNextUp_ = true;
            if (!safe) {
                BotLog("StackMove BLOCKED (idle): reason=%s", reason.c_str());
                PushClientChatMessage(Tr(
                    L"[แยกกอง] กรุณาปิดร้านค้า/ตีบวก/หน้าต่างแลกเปลี่ยนก่อนใช้งาน",
                    L"[Split] Close shop/upgrade/trade before splitting",
                    L"[拆分] 请先关闭商店、强化或交易窗口"), kChatColorSystem);
            } else {
                PushClientChatMessage(Tr(
                    L"[แยกกอง] กรุณาวางไอเท็มที่ถืออยู่บนเมาส์ก่อน",
                    L"[Split] Drop the item on cursor first",
                    L"[拆分] 请先放下鼠标上的物品"), kChatColorSystem);
            }
            return true;
        }
        swallowNextUp_ = true;
        HandleIdleClick(hwnd, clicked, /*isSplit=*/ctrlDown, clientX, clientY);
        return true;
    }

    // state_ == State::Armed or State::DropConfirm
    const bool isSplitMode = (splitAmount_ > 0);
    int gx = 0, gy = 0;
    if (!ClientToGameCoords(hwnd, clientX, clientY, gx, gy)) {
        return false;
    }
    InvSlotInfo clicked;
    bool hitSlot = HitTestAnyStackSlot(gx, gy, clicked);

    // Ctrl+Left-Click on any stack (2+) switches directly to Split dialog
    if (ctrlDown && !altDown && hitSlot && clicked.count >= 2 && clicked.container != SlotContainer::QuickSlot) {
        swallowNextUp_ = true;
        std::string reason;
        if (!IsInventoryTransferSafe(false, &reason) || IsCursorHoldingItem()) {
            ResetToIdle(hwnd);
            return true;
        }
        OpenSplitPrompt(hwnd, clicked, clientX, clientY);
        return true;
    }

    // Clicked outside any slot: let clicks on Bag/Storage frames (tabs, title bar, close button) pass through
    if (!hitSlot && IsPointInsideAnyStackContainerBounds(gx, gy)) {
        return false;
    }

    swallowNextUp_ = true;
    std::string reason;
    if (!IsInventoryTransferSafe(false, &reason)) {
        BotLog("StackMove BLOCKED (armed): reason=%s", reason.c_str());
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[กองไอเท็ม] ยกเลิกเพราะเปิดร้านค้า/หน้าต่างอื่นอยู่",
            L"[Stack] Cancelled: shop/trade/dialog opened",
            L"[堆叠] 已取消：打开了商店/交易/对话框"), kChatColorSystem);
        return true;
    }
    if (IsCursorHoldingItem()) {
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[กองไอเท็ม] กรุณาวางไอเท็มที่ถืออยู่บนเมาส์ก่อน แล้วลองใหม่",
            L"[Stack] Drop the item on cursor first",
            L"[堆叠] 请先放下鼠标上的物品"), kChatColorSystem);
        return true;
    }

    InvSlotInfo src;
    if (!ReadContainerSlot(srcContainer_, srcGrid_, src) || src.count < 1 || src.tblIdx != srcTblIdx_) {
        ResetToIdle(hwnd);
        if (hitSlot && !altDown && !shiftDown && clicked.container != SlotContainer::QuickSlot && clicked.count >= 2) {
            HandleIdleClick(hwnd, clicked, /*isSplit=*/ctrlDown, clientX, clientY);
        }
        return true;
    }

    if (!hitSlot) {
        std::string dropReason;
        if (!CanDropItemTableIdx(src.tblIdx, &dropReason)) {
            BotLog("%s BLOCKED (confirm): item=%u tbl=%d reason=%s",
                isSplitMode ? "StackSplitDrop" : "StackDrop",
                static_cast<unsigned>(src.itemId), src.tblIdx, dropReason.c_str());
            if (dropReason == "indoor_no_drop") {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"%ls ทิ้งของในอาคารไม่ได้ (ต้องอยู่ภายนอกอาคาร)",
                    L"%ls Cannot drop items indoors",
                    L"%ls 室内无法丢弃物品"), ActionTag(isSplitMode, true));
                PushClientChatMessage(buf, kChatColorSystem);
            } else {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"%ls ไอเท็มนี้ไม่สามารถทิ้งลงพื้นได้",
                    L"%ls This item cannot be dropped",
                    L"%ls 此物品无法丢弃"), ActionTag(isSplitMode, true));
                PushClientChatMessage(buf, kChatColorSystem);
            }
            UpdateBadgeForCursor(hwnd, clientX, clientY);
            return true;
        }

        if (state_ == State::DropConfirm) {
            StartGroundDrop(hwnd, src);
        } else {
            state_ = State::DropConfirm;
            int dropCnt = isSplitMode ? std::min(splitAmount_, src.count) : src.count;
            wchar_t buf[300] = {};
            if (isSplitMode) {
                swprintf_s(buf,
                    Tr(L"[แยกกองทิ้ง] ทิ้ง %ls %d/%d ชิ้น? คลิกซ้ายพื้นอีกครั้งเพื่อยืนยัน | คลิกขวา/ESC ยกเลิก",
                       L"[SplitDrop] Drop %ls %d/%d? Left-click ground again to confirm | RClick/ESC cancel",
                       L"[拆分丢弃] 丢弃 %ls %d/%d? 再次左键地面确认 | 右键/ESC 取消"),
                    itemName_.c_str(), dropCnt, src.count);
            } else {
                swprintf_s(buf,
                    Tr(L"[ทิ้งยกกอง] ทิ้ง %ls ทั้งหมด %d ชิ้น? คลิกซ้ายพื้นอีกครั้งเพื่อยืนยัน | คลิกขวา/ESC ยกเลิก",
                       L"[StackDrop] Drop ALL %ls x%d? Left-click ground again to confirm | RClick/ESC cancel",
                       L"[整组丢弃] 丢弃全部 %ls x%d? 再次左键地面确认 | 右键/ESC 取消"),
                    itemName_.c_str(), dropCnt);
            }
            PushClientChatMessage(buf, kChatColorSystem);
            UpdateBadgeForCursor(hwnd, clientX, clientY);
        }
        return true;
    }

    // Clicked a slot while Armed or DropConfirm
    state_ = State::Armed;

    if (IsSameSlot(clicked.container, clicked.gridIdx, srcContainer_, srcGrid_)) {
        ResetToIdle(hwnd);
        wchar_t buf[180] = {};
        swprintf_s(buf, Tr(L"%ls ยกเลิกการเลือกแล้ว", L"%ls Selection cancelled", L"%ls 已取消选择"),
            GenericTag(isSplitMode));
        PushClientChatMessage(buf, kChatColorSystem);
        return true;
    }

    if (clicked.container == SlotContainer::QuickSlot && !CanAttachToQuickSlot(src.tblIdx)) {
        wchar_t buf[220] = {};
        swprintf_s(buf, Tr(
            L"%ls ไอเท็มนี้ใส่ช่องยา (1-4) ไม่ได้",
            L"%ls This item cannot be placed in QuickSlots (1-4)",
            L"%ls 此物品无法放入快捷栏 (1-4)"), ActionTag(isSplitMode, false));
        PushClientChatMessage(buf, kChatColorSystem);
        UpdateBadgeForCursor(hwnd, clientX, clientY);
        return true;
    }

    if (clicked.count == 0 || (clicked.tblIdx == srcTblIdx_ && clicked.count < clicked.maxCount)) {
        StartTransfer(hwnd, src, clicked);
        return true;
    }

    if (clicked.tblIdx == srcTblIdx_ && clicked.count >= clicked.maxCount) {
        wchar_t buf[256] = {};
        swprintf_s(buf, Tr(
            L"%ls ช่องปลายทางเต็มแล้ว (%d/%d) กรุณาเลือกช่องอื่น",
            L"%ls Destination full (%d/%d), pick another slot",
            L"%ls 目标栏位已满 (%d/%d)，请选择其他栏位"),
            ActionTag(isSplitMode, false), clicked.count, clicked.maxCount);
        PushClientChatMessage(buf, kChatColorSystem);
        UpdateBadgeForCursor(hwnd, clientX, clientY);
        return true;
    }

    wchar_t buf[280] = {};
    swprintf_s(buf, Tr(
        L"%ls ช่องปลายทางมีไอเท็มอื่นอยู่ กรุณาเลือกช่องว่างหรือกองชนิดเดียวกัน",
        L"%ls Different item in slot — pick empty or same stack",
        L"%ls 目标栏位有其他物品，请选择空位或同种物品"), ActionTag(isSplitMode, false));
    PushClientChatMessage(buf, kChatColorSystem);
    UpdateBadgeForCursor(hwnd, clientX, clientY);
    return true;
}

bool StackMover::OnLButtonUp(HWND hwnd, int clientX, int clientY) {
    if (dragActive_) {
        int sx = dragStartX_;
        int sy = dragStartY_;
        dragActive_ = false;
        if (hwnd && GetCapture() == hwnd) {
            ReleaseCapture();
        }
        swallowNextUp_ = false;

        if (state_ == State::Armed && splitAmount_ == 0) {
            std::string reason;
            if (!IsInWorld() || !IsInventoryTransferSafe(false, &reason) || IsCursorHoldingItem()) {
                ResetToIdle(hwnd);
                return true;
            }
            InvSlotInfo src;
            if (!ReadContainerSlot(srcContainer_, srcGrid_, src) || src.count < 1 || src.tblIdx != srcTblIdx_) {
                ResetToIdle(hwnd);
                return true;
            }

            int gx = 0, gy = 0;
            if (!ClientToGameCoords(hwnd, clientX, clientY, gx, gy)) {
                return true; // Stay Armed
            }

            InvSlotInfo target;
            bool hitTarget = HitTestAnyStackSlot(gx, gy, target);
            if (hitTarget) {
                if (IsSameSlot(target.container, target.gridIdx, srcContainer_, srcGrid_)) {
                    BotLog("StackDrag release on src %s:%d -> stay Armed", ContainerCode(target.container), target.gridIdx);
                    UpdateBadgeForCursor(hwnd, clientX, clientY);
                    return true; // Simple click (no drag) -> stay Armed for 2-click flow
                }
                if (target.container == SlotContainer::QuickSlot && !CanAttachToQuickSlot(src.tblIdx)) {
                    wchar_t buf[220] = {};
                    swprintf_s(buf, Tr(
                        L"%ls ไอเท็มนี้ใส่ช่องยา (1-4) ไม่ได้",
                        L"%ls This item cannot be placed in QuickSlots (1-4)",
                        L"%ls 此物品无法放入快捷栏 (1-4)"), ActionTag(false, false));
                    PushClientChatMessage(buf, kChatColorSystem);
                    UpdateBadgeForCursor(hwnd, clientX, clientY);
                    return true;
                }
                if (target.count == 0 || (target.tblIdx == srcTblIdx_ && target.count < target.maxCount)) {
                    BotLog("StackDrag drop to slot %s:%d -> transfer", ContainerCode(target.container), target.gridIdx);
                    StartTransfer(hwnd, src, target);
                    return true;
                }
                if (target.tblIdx == srcTblIdx_ && target.count >= target.maxCount) {
                    wchar_t buf[256] = {};
                    swprintf_s(buf, Tr(
                        L"%ls ช่องปลายทางเต็มแล้ว (%d/%d) กรุณาเลือกช่องอื่น",
                        L"%ls Destination full (%d/%d), pick another slot",
                        L"%ls 目标栏位已满 (%d/%d)，请选择其他栏位"),
                        ActionTag(false, false), target.count, target.maxCount);
                    PushClientChatMessage(buf, kChatColorSystem);
                    UpdateBadgeForCursor(hwnd, clientX, clientY);
                    return true;
                }
                wchar_t buf[280] = {};
                swprintf_s(buf, Tr(
                    L"%ls ช่องปลายทางมีไอเท็มอื่นอยู่ กรุณาเลือกช่องว่างหรือกองชนิดเดียวกัน",
                    L"%ls Different item in slot — pick empty or same stack",
                    L"%ls 目标栏位有其他物品，请选择空位或同种物品"), ActionTag(false, false));
                PushClientChatMessage(buf, kChatColorSystem);
                UpdateBadgeForCursor(hwnd, clientX, clientY);
                return true;
            }

            // Released outside any slot: drop if dragged >= 12px and outside all container frames
            int dx = std::abs(clientX - sx);
            int dy = std::abs(clientY - sy);
            const bool insideBounds = IsPointInsideAnyStackContainerBounds(gx, gy);
            if ((dx < 12 && dy < 12) || insideBounds) {
                BotLog("StackDrag stay Armed: dx=%d dy=%d insideBounds=%d g=(%d,%d)",
                    dx, dy, insideBounds ? 1 : 0, gx, gy);
                UpdateBadgeForCursor(hwnd, clientX, clientY);
                return true; // Stay Armed without accidental drop
            }
            BotLog("StackDrag drop to ground: dx=%d dy=%d g=(%d,%d)", dx, dy, gx, gy);
            if (!StartGroundDrop(hwnd, src)) {
                ResetToIdle(hwnd);
            }
            return true;
        }
        return true;
    }

    if (swallowNextUp_) {
        swallowNextUp_ = false;
        return true;
    }
    return false;
}

bool StackMover::OnRButtonDown(HWND hwnd, int clientX, int clientY) {
    if (IsTransferring()) {
        if (!cancelRequested_) {
            cancelRequested_ = true;
            wchar_t buf[160] = {};
            swprintf_s(buf, Tr(L"%ls กำลังหยุด...", L"%ls Stopping...", L"%ls 正在停止..."),
                GenericTag(splitAmount_ > 0));
            PushClientChatMessage(buf, kChatColorSystem);
        }
        return true;
    }
    if (state_ == State::PromptSplit) {
        CloseSplitPrompt(true);
        ResetToIdle(hwnd);
        return true;
    }
    if (state_ == State::Armed || state_ == State::DropConfirm) {
        const bool isSplitMode = (splitAmount_ > 0);
        ResetToIdle(hwnd);
        wchar_t buf[180] = {};
        swprintf_s(buf, Tr(L"%ls ยกเลิกการเลือกแล้ว", L"%ls Selection cancelled", L"%ls 已取消选择"),
            GenericTag(isSplitMode));
        PushClientChatMessage(buf, kChatColorSystem);
        return true;
    }

    // Idle: Ctrl + Right-Click for 1-click quick stack transfer between Bag <-> Storage
    if (state_ == State::Idle && IsInWorld() && !IsChatInputActive() && IsOfficetelOpen()) {
        const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool altDown = (GetKeyState(VK_MENU) & 0x8000) != 0;
        if (ctrlDown && !altDown) {
            int gx = 0, gy = 0;
            if (ClientToGameCoords(hwnd, clientX, clientY, gx, gy)) {
                InvSlotInfo clicked;
                if (HitTestAnyStackSlot(gx, gy, clicked) &&
                    clicked.count >= 2 &&
                    (clicked.container == SlotContainer::Inventory || clicked.container == SlotContainer::Officetel)) {
                    std::string reason;
                    if (!IsInventoryTransferSafe(false, &reason)) {
                        BotLog("StackQuickTransfer BLOCKED: reason=%s", reason.c_str());
                        PushClientChatMessage(Tr(
                            L"[กองไอเท็ม] กรุณาปิดร้านค้า/หน้าต่างแลกเปลี่ยนก่อนใช้งาน",
                            L"[Stack] Close shop/trade/dialog before moving stacks",
                            L"[堆叠] 请先关闭商店、交易或对话框"), kChatColorSystem);
                        return true;
                    }
                    if (IsCursorHoldingItem()) {
                        PushClientChatMessage(Tr(
                            L"[กองไอเท็ม] กรุณาวางไอเท็มที่ถืออยู่บนเมาส์ก่อน",
                            L"[Stack] Drop the item on cursor first",
                            L"[堆叠] 请先放下鼠标上的物品"), kChatColorSystem);
                        return true;
                    }
                    return TryQuickTransfer(hwnd, clicked);
                }
            }
        }
    }
    return false;
}

void StackMover::OnMouseMove(HWND hwnd, int clientX, int clientY) {
    if (state_ == State::Armed || state_ == State::DropConfirm) {
        UpdateBadgeForCursor(hwnd, clientX, clientY);
    } else if (IsTransferring()) {
        UpdateBadgeForTransfer(hwnd);
    }
}

void StackMover::OnWindowInactive(HWND hwnd) {
    if (dragActive_) {
        dragActive_ = false;
        if (hwnd && IsWindow(hwnd) && GetCapture() == hwnd) {
            ReleaseCapture();
        }
    }
    HideBadgeWindow();
}

bool StackMover::OnEscapeKey(HWND hwnd) {
    if (IsTransferring()) {
        if (!cancelRequested_) {
            cancelRequested_ = true;
            wchar_t buf[160] = {};
            swprintf_s(buf, Tr(L"%ls กำลังหยุด...", L"%ls Stopping...", L"%ls 正在停止..."),
                GenericTag(splitAmount_ > 0));
            PushClientChatMessage(buf, kChatColorSystem);
        }
        return true;
    }
    if (state_ == State::PromptSplit) {
        CloseSplitPrompt(true);
        ResetToIdle(hwnd);
        return true;
    }
    if (state_ == State::Armed || state_ == State::DropConfirm) {
        const bool isSplitMode = (splitAmount_ > 0);
        ResetToIdle(hwnd);
        wchar_t buf[180] = {};
        swprintf_s(buf, Tr(L"%ls ยกเลิกการเลือกแล้ว", L"%ls Selection cancelled", L"%ls 已取消选择"),
            GenericTag(isSplitMode));
        PushClientChatMessage(buf, kChatColorSystem);
        return true;
    }
    return false;
}

void StackMover::OnTimerTick(HWND hwnd) {
    if (!IsTransferring()) {
        KillTimer(hwnd, STACK_MOVE_TIMER_ID);
        return;
    }

    const bool isSplit = (splitAmount_ > 0);
    const wchar_t* tag = ActionTag(isSplit, dropMode_);
    const wchar_t* gtag = GenericTag(isSplit);
    const char* logOp = dropMode_ ? (isSplit ? "StackSplitDrop" : "StackDrop") : (isSplit ? "StackSplitMove" : "StackMove");

    if (!IsClientSupported() || !IsInWorld()) {
        BotLog("%s STOP: left world (done=%d/%d)", logOp, movedCount_, plannedCount_);
        ResetToIdle(hwnd);
        return;
    }

    PlayerState ps = ReadPlayerState();
    if (!ps.inWorld || ps.dead || ps.hp <= 0) {
        BotLog("%s STOP: player dead/invalid (done=%d/%d)", logOp, movedCount_, plannedCount_);
        ResetToIdle(hwnd);
        return;
    }

    bool srcOpen = IsContainerStillOpen(srcContainer_);
    bool dstOpen = dropMode_ ? true : IsContainerStillOpen(dstContainer_);
    if (!srcOpen || !dstOpen) {
        if (state_ == State::SendingDetach && !IsCursorHoldingItem()) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls หยุดแล้วเพราะปิดหน้าต่าง (ดำเนินการสำเร็จ %d/%d ชิ้น)",
                L"%ls Stopped (window closed, %d/%d done)",
                L"%ls 窗口已关闭，已停止 (已完成 %d/%d)"), gtag, movedCount_, plannedCount_);
            BotLog("%s STOP: window closed (done=%d/%d)", logOp, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        cancelRequested_ = true;
    }

    DWORD now = GetTickCount();

    switch (state_) {
    case State::SendingDetach: {
        if (cancelRequested_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls หยุดแล้ว (สำเร็จ %d/%d ชิ้น)",
                L"%ls Stopped (%d/%d done)",
                L"%ls 已停止 (已完成 %d/%d)"), gtag, movedCount_, plannedCount_);
            BotLog("%s CANCELLED: done=%d/%d", logOp, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        if (IsInvPacketPending()) {
            if ((now - stepStartTick_) > STACK_MOVE_ACK_TIMEOUT_MS) {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"%ls หมดเวลารอเซิร์ฟเวอร์ (สำเร็จ %d ชิ้น)",
                    L"%ls Server timeout (%d done)",
                    L"%ls 等待服务器超时 (已完成 %d)"), gtag, movedCount_);
                BotLog("%s TIMEOUT waiting clear before detach (done=%d/%d)", logOp, movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
            }
            return;
        }
        if (IsCursorHoldingItem()) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls หยุดเพราะมีไอเท็มบนเมาส์ (สำเร็จ %d ชิ้น)",
                L"%ls Aborted: item on cursor (%d done)",
                L"%ls 鼠标上有物品，已中止 (已完成 %d)"), gtag, movedCount_);
            BotLog("%s ABORT: cursor occupied before detach (done=%d/%d)", logOp, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        InvSlotInfo src;
        if (!ReadContainerSlot(srcContainer_, srcGrid_, src) || src.count <= 0 || src.tblIdx != srcTblIdx_) {
            wchar_t buf[256] = {};
            swprintf_s(buf,
                dropMode_
                    ? Tr(L"%ls ทิ้ง %ls สำเร็จ %d ชิ้น!", L"%ls Dropped %ls x%d!", L"%ls 成功丢弃 %ls x%d！")
                    : Tr(L"%ls ย้าย %ls สำเร็จ %d ชิ้น!", L"%ls Moved %ls x%d!", L"%ls 成功移动 %ls x%d！"),
                tag, itemName_.c_str(), movedCount_);
            BotLog("%s DONE (src empty): done=%d/%d", logOp, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        if (!dropMode_) {
            InvSlotInfo dst;
            if (!ReadContainerSlot(dstContainer_, dstGrid_, dst) ||
                (dst.count > 0 && (dst.tblIdx != srcTblIdx_ || dst.count >= dst.maxCount))) {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"%ls ย้าย %ls สำเร็จ %d ชิ้น!",
                    L"%ls Moved %ls x%d!",
                    L"%ls 成功移动 %ls x%d！"), tag, itemName_.c_str(), movedCount_);
                BotLog("%s DONE (dst full): moved=%d/%d", logOp, movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
                return;
            }
        }

        if (!bulkFallback_ && !cancelRequested_ &&
            (srcContainer_ == SlotContainer::Inventory || srcContainer_ == SlotContainer::Officetel) &&
            (dropMode_ || dstContainer_ == SlotContainer::Inventory || dstContainer_ == SlotContainer::Officetel)) {
            int bulkWant = 0;
            if (dropMode_) {
                int rem = plannedCount_ - movedCount_;
                int maxKeepOne = src.count - 1;
                bulkWant = std::min(rem, maxKeepOne);
            } else {
                InvSlotInfo dstCheck;
                if (ReadContainerSlot(dstContainer_, dstGrid_, dstCheck) &&
                    dstCheck.count > 0 && dstCheck.tblIdx == srcTblIdx_) {
                    int rem = plannedCount_ - movedCount_;
                    int maxKeepOne = src.count - 1;
                    int room = std::max(0, dstCheck.maxCount - dstCheck.count);
                    bulkWant = std::min({ rem, maxKeepOne, room });
                }
            }
            if (bulkWant >= 2) {
                bulkSeq_ = static_cast<uint8_t>((bulkSeq_ + 1) & 0xFu);
                bool okBulk = dropMode_
                    ? SendBulkStackDrop(bulkSeq_, srcContainer_, srcServerSlot_, bulkWant)
                    : SendBulkStackMove(bulkSeq_, srcContainer_, srcServerSlot_, dstContainer_, dstServerSlot_, bulkWant);
                if (okBulk) {
                    bulkWant_ = bulkWant;
                    state_ = State::WaitBulkAck;
                    stepStartTick_ = now;
                    BotLog("%s BULK SENT: seq=%u want=%d", logOp, static_cast<unsigned>(bulkSeq_), bulkWant);
                    break;
                }
                bulkFallback_ = true;
            }
        }

        if (!SendContainerDetach(srcContainer_, srcGrid_)) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls หยุดการทำงาน (สำเร็จ %d ชิ้น)",
                L"%ls Stopped (%d done)",
                L"%ls 已停止 (已完成 %d)"), gtag, movedCount_);
            BotLog("%s ABORT: SendContainerDetach(%s:%d) failed (done=%d/%d)",
                logOp, ContainerCode(srcContainer_), srcGrid_, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        state_ = State::WaitDetachAck;
        stepStartTick_ = now;
        break;
    }

    case State::WaitBulkAck: {
        int moved = 0;
        if (ConsumeBulkStackReply(bulkSeq_, moved)) {
            if (moved > 0) {
                AdjustContainerSlotCount(srcContainer_, srcGrid_, -moved);
                if (!dropMode_) {
                    AdjustContainerSlotCount(dstContainer_, dstGrid_, moved);
                }
                movedCount_ += moved;
                UpdateBadgeForTransfer(hwnd);
            }
            BotLog("%s BULK ACK: seq=%u moved=%d/%d total=%d/%d",
                logOp, static_cast<unsigned>(bulkSeq_), moved, bulkWant_, movedCount_, plannedCount_);
            bulkWant_ = 0;
            if (moved == 0) {
                bulkFallback_ = true;
                state_ = State::SendingDetach;
                stepStartTick_ = now;
                break;
            }
            if (cancelRequested_) {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"%ls หยุดแล้ว (สำเร็จ %d/%d ชิ้น)",
                    L"%ls Stopped (%d/%d done)",
                    L"%ls 已停止 (已完成 %d/%d)"), gtag, movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
                return;
            }
            if (movedCount_ >= plannedCount_) {
                wchar_t buf[256] = {};
                swprintf_s(buf,
                    dropMode_
                        ? Tr(L"%ls ทิ้ง %ls สำเร็จ %d ชิ้น!", L"%ls Dropped %ls x%d!", L"%ls 成功丢弃 %ls x%d！")
                        : Tr(L"%ls ย้าย %ls สำเร็จ %d ชิ้น!", L"%ls Moved %ls x%d!", L"%ls 成功移动 %ls x%d！"),
                    tag, itemName_.c_str(), movedCount_);
                BotLog("%s DONE (bulk): moved=%d/%d", logOp, movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
                return;
            }
            state_ = State::SendingDetach;
            stepStartTick_ = now;
            break;
        }
        if ((now - stepStartTick_) > STACK_BULK_ACK_TIMEOUT_MS) {
            BotLog("%s BULK TIMEOUT (seq=%u), falling back to native", logOp, static_cast<unsigned>(bulkSeq_));
            bulkWant_ = 0;
            bulkFallback_ = true;
            state_ = State::SendingDetach;
            stepStartTick_ = now;
        }
        break;
    }

    case State::WaitDetachAck: {
        if (IsInvPacketPending()) {
            if ((now - stepStartTick_) > STACK_MOVE_ACK_TIMEOUT_MS) {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"%ls หมดเวลารอเซิร์ฟเวอร์ (สำเร็จ %d ชิ้น)",
                    L"%ls Server timeout (%d done)",
                    L"%ls 等待服务器超时 (已完成 %d)"), gtag, movedCount_);
                BotLog("%s TIMEOUT waiting detach ACK (done=%d/%d)", logOp, movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
            }
            return;
        }
        int heldTbl = -999;
        if (!IsCursorHoldingItem(&heldTbl) || heldTbl != srcTblIdx_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls หยุดการทำงาน (สำเร็จ %d ชิ้น)",
                L"%ls Stopped (%d done)",
                L"%ls 已停止 (已完成 %d)"), gtag, movedCount_);
            BotLog("%s STOP: detach rejected heldTbl=%d expected=%d (done=%d/%d)",
                logOp, heldTbl, srcTblIdx_, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        state_ = dropMode_ ? State::SendingDrop : State::SendingAttach;
        stepStartTick_ = now;
        break;
    }

    case State::SendingDrop: {
        if (IsInvPacketPending()) {
            if ((now - stepStartTick_) > STACK_MOVE_ACK_TIMEOUT_MS) {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"%ls หมดเวลารอเซิร์ฟเวอร์ (ทิ้งแล้ว %d ชิ้น)",
                    L"%ls Server timeout (%d dropped)",
                    L"%ls 等待服务器超时 (已丢弃 %d)"), tag, movedCount_);
                BotLog("%s TIMEOUT before drop (done=%d/%d)", logOp, movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
            }
            return;
        }
        int heldTbl = -999;
        if (!IsCursorHoldingItem(&heldTbl) || heldTbl != srcTblIdx_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls หยุดการทิ้ง (ทิ้งสำเร็จ %d ชิ้น)",
                L"%ls Stopped (%d dropped)",
                L"%ls 已停止 (已丢弃 %d)"), tag, movedCount_);
            BotLog("%s ABORT: cursor mismatch before drop heldTbl=%d expected=%d", logOp, heldTbl, srcTblIdx_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        if (!CanDropItemTableIdx(srcTblIdx_) || cancelRequested_) {
            cancelRequested_ = true;
            if (SendContainerAttach(srcContainer_, srcGrid_, /*requireOpen=*/false)) {
                lastAttachContainer_ = srcContainer_;
                lastAttachGrid_ = srcGrid_;
                state_ = State::WaitAttachAck;
                stepStartTick_ = now;
                return;
            }
        }

        if (!SendGroundDropAtPlayer()) {
            cancelRequested_ = true;
            if (SendContainerAttach(srcContainer_, srcGrid_, /*requireOpen=*/false)) {
                lastAttachContainer_ = srcContainer_;
                lastAttachGrid_ = srcGrid_;
                state_ = State::WaitAttachAck;
                stepStartTick_ = now;
                return;
            }
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls ทิ้งไม่สำเร็จ (ทิ้งไปแล้ว %d ชิ้น)",
                L"%ls Drop failed (%d dropped)",
                L"%ls 丢弃失败 (已丢弃 %d)"), tag, movedCount_);
            BotLog("%s ABORT: SendGroundDropAtPlayer failed (done=%d/%d)", logOp, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        state_ = State::WaitDropAck;
        stepStartTick_ = now;
        break;
    }

    case State::WaitDropAck: {
        if (IsInvPacketPending()) {
            if ((now - stepStartTick_) > STACK_MOVE_ACK_TIMEOUT_MS) {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"%ls หมดเวลารอเซิร์ฟเวอร์ (ทิ้งแล้ว %d ชิ้น)",
                    L"%ls Server timeout (%d dropped)",
                    L"%ls 等待服务器超时 (已丢弃 %d)"), tag, movedCount_);
                BotLog("%s TIMEOUT waiting drop ACK (done=%d/%d)", logOp, movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
            }
            return;
        }

        if (IsCursorHoldingItem()) {
            if (!attachRetriedToSrc_) {
                attachRetriedToSrc_ = true;
                cancelRequested_ = true;
                if (SendContainerAttach(srcContainer_, srcGrid_, /*requireOpen=*/false)) {
                    lastAttachContainer_ = srcContainer_;
                    lastAttachGrid_ = srcGrid_;
                    state_ = State::WaitAttachAck;
                    stepStartTick_ = now;
                    return;
                }
            }
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls เซิร์ฟเวอร์ปฏิเสธการทิ้ง (ทิ้งสำเร็จ %d ชิ้น)",
                L"%ls Server rejected drop (%d dropped)",
                L"%ls 服务器拒绝丢弃 (已丢弃 %d)"), tag, movedCount_);
            BotLog("%s STOP: drop rejected (done=%d/%d)", logOp, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        ++movedCount_;
        UpdateBadgeForTransfer(hwnd);

        InvSlotInfo src;
        bool okSrc = ReadContainerSlot(srcContainer_, srcGrid_, src);
        if (cancelRequested_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls หยุดแล้ว (ทิ้งสำเร็จ %d/%d ชิ้น)",
                L"%ls Stopped (%d/%d dropped)",
                L"%ls 已停止 (已丢弃 %d/%d)"), tag, movedCount_, plannedCount_);
            BotLog("%s STOPPED: done=%d/%d", logOp, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        if (!okSrc || movedCount_ >= plannedCount_ || src.count <= 0 || src.tblIdx != srcTblIdx_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls ทิ้ง %ls สำเร็จ %d ชิ้น!",
                L"%ls Dropped %ls x%d!",
                L"%ls 成功丢弃 %ls x%d！"), tag, itemName_.c_str(), movedCount_);
            BotLog("%s DONE: dropped=%d/%d", logOp, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        state_ = State::SendingDetach;
        stepStartTick_ = now;
        break;
    }

    case State::SendingAttach: {
        if (IsInvPacketPending()) {
            if ((now - stepStartTick_) > STACK_MOVE_ACK_TIMEOUT_MS) {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"%ls หมดเวลารอเซิร์ฟเวอร์ (ย้ายแล้ว %d ชิ้น)",
                    L"%ls Server timeout (moved %d)",
                    L"%ls 等待服务器超时 (已移动 %d)"), tag, movedCount_);
                BotLog("%s TIMEOUT waiting clear before attach (moved=%d/%d)", logOp, movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
            }
            return;
        }
        int heldTbl = -999;
        if (!IsCursorHoldingItem(&heldTbl) || heldTbl != srcTblIdx_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls หยุดการย้าย (ย้ายสำเร็จ %d ชิ้น)",
                L"%ls Stopped (moved %d)",
                L"%ls 已停止移动 (已移动 %d)"), tag, movedCount_);
            BotLog("%s ABORT: cursor mismatch before attach heldTbl=%d expected=%d", logOp, heldTbl, srcTblIdx_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        SlotContainer targetC = dstContainer_;
        int targetGrid = dstGrid_;
        InvSlotInfo dst;
        bool dstValid = ReadContainerSlot(dstContainer_, dstGrid_, dst) &&
                        (dst.count == 0 || (dst.tblIdx == srcTblIdx_ && dst.count < dst.maxCount));
        if (!dstValid) {
            targetC = srcContainer_;
            targetGrid = srcGrid_;
            cancelRequested_ = true;
        }

        if (!SendContainerAttach(targetC, targetGrid, /*requireOpen=*/false)) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls หยุดการย้าย (ย้ายสำเร็จ %d ชิ้น)",
                L"%ls Stopped (moved %d)",
                L"%ls 已停止移动 (已移动 %d)"), tag, movedCount_);
            BotLog("%s ABORT: SendContainerAttach(%s:%d) failed (moved=%d/%d)",
                logOp, ContainerCode(targetC), targetGrid, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        lastAttachContainer_ = targetC;
        lastAttachGrid_ = targetGrid;
        state_ = State::WaitAttachAck;
        stepStartTick_ = now;
        break;
    }

    case State::WaitAttachAck: {
        if (IsInvPacketPending()) {
            if ((now - stepStartTick_) > STACK_MOVE_ACK_TIMEOUT_MS) {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"%ls หมดเวลารอเซิร์ฟเวอร์ (ย้ายแล้ว %d ชิ้น)",
                    L"%ls Server timeout (moved %d)",
                    L"%ls 等待服务器超时 (已移动 %d)"), tag, movedCount_);
                BotLog("%s TIMEOUT waiting attach ACK (moved=%d/%d)", logOp, movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
            }
            return;
        }

        if (IsCursorHoldingItem()) {
            if (!dropMode_ && IsSameSlot(lastAttachContainer_, lastAttachGrid_, dstContainer_, dstGrid_) && !attachRetriedToSrc_) {
                attachRetriedToSrc_ = true;
                cancelRequested_ = true;
                if (SendContainerAttach(srcContainer_, srcGrid_, /*requireOpen=*/false)) {
                    lastAttachContainer_ = srcContainer_;
                    lastAttachGrid_ = srcGrid_;
                    stepStartTick_ = now;
                    return;
                }
            }
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls เซิร์ฟเวอร์ปฏิเสธการวางของ (สำเร็จ %d ชิ้น)",
                L"%ls Server rejected putdown (%d done)",
                L"%ls 服务器拒绝放置 (已完成 %d)"), gtag, movedCount_);
            BotLog("%s STOP: attach rejected (last=%s:%d done=%d/%d)",
                logOp, ContainerCode(lastAttachContainer_), lastAttachGrid_, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        if (!dropMode_ && IsSameSlot(lastAttachContainer_, lastAttachGrid_, dstContainer_, dstGrid_)) {
            ++movedCount_;
            UpdateBadgeForTransfer(hwnd);
        }

        InvSlotInfo src, dst;
        bool okSrc = ReadContainerSlot(srcContainer_, srcGrid_, src);
        bool okDst = dropMode_ ? false : ReadContainerSlot(dstContainer_, dstGrid_, dst);

        if (cancelRequested_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls หยุดแล้ว (สำเร็จ %d/%d ชิ้น)",
                L"%ls Stopped (%d/%d done)",
                L"%ls 已停止 (已完成 %d/%d)"), gtag, movedCount_, plannedCount_);
            BotLog("%s STOPPED: done=%d/%d", logOp, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        if (!okSrc || !okDst ||
            movedCount_ >= plannedCount_ ||
            src.count <= 0 || src.tblIdx != srcTblIdx_ ||
            (dst.count > 0 && (dst.tblIdx != srcTblIdx_ || dst.count >= dst.maxCount))) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"%ls ย้าย %ls สำเร็จ %d ชิ้น!",
                L"%ls Moved %ls x%d successfully!",
                L"%ls 成功移动 %ls x%d！"), tag, itemName_.c_str(), movedCount_);
            BotLog("%s DONE: moved=%d/%d", logOp, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        state_ = State::SendingDetach;
        stepStartTick_ = now;
        break;
    }

    default:
        ResetToIdle(hwnd);
        break;
    }
}

void StackMover::OnSlowWatchdogTick(HWND hwnd) {
    if ((state_ == State::PromptSplit || state_ == State::Armed || state_ == State::DropConfirm) &&
        (!IsInWorld() || !IsContainerStillOpen(srcContainer_))) {
        CloseSplitPrompt(false);
        ResetToIdle(hwnd);
        return;
    }
    if (IsActive() && hwnd && IsWindow(hwnd) && GetForegroundWindow() != hwnd && !IsSplitPromptOpen()) {
        HideBadgeWindow();
    }
}

void StackMover::Shutdown(HWND hwnd) {
    CloseSplitPrompt(false);
    DestroyBadgeWindow();
    ResetToIdle(hwnd);
    swallowNextUp_ = false;
}

} // namespace nage
