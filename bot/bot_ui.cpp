#include "bot_ui.h"
#include "bot_engine.h"
#include "game_api.h"
#include <commctrl.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")

namespace nage {

namespace {

// Classic 2004 N-Age Cyber-Teal Gunmetal Palette
constexpr COLORREF COL_BG_DEEP      = RGB(11, 23, 31);
constexpr COLORREF COL_BG_CARD      = RGB(16, 35, 46);
constexpr COLORREF COL_BG_EDIT      = RGB(9, 19, 26);
constexpr COLORREF COL_HDR_TOP      = RGB(23, 66, 82);
constexpr COLORREF COL_HDR_BOT      = RGB(12, 34, 44);
constexpr COLORREF COL_BORDER_CYAN  = RGB(66, 204, 196);
constexpr COLORREF COL_BORDER_DIM   = RGB(35, 92, 108);
constexpr COLORREF COL_TEXT_MAIN    = RGB(224, 246, 246);
constexpr COLORREF COL_TEXT_MUTED   = RGB(144, 204, 210);
constexpr COLORREF COL_LED_ON       = RGB(54, 238, 126);
constexpr COLORREF COL_LED_PAUSE    = RGB(255, 198, 56);
constexpr COLORREF COL_LED_OFF      = RGB(105, 122, 128);
constexpr COLORREF COL_BTN_START_T  = RGB(236, 134, 34);
constexpr COLORREF COL_BTN_START_B  = RGB(174, 76, 10);
constexpr COLORREF COL_BTN_STOP_T   = RGB(204, 54, 54);
constexpr COLORREF COL_BTN_STOP_B   = RGB(130, 22, 22);
constexpr COLORREF COL_BTN_TEAL_T   = RGB(30, 88, 104);
constexpr COLORREF COL_BTN_TEAL_B   = RGB(16, 48, 60);
constexpr COLORREF COL_HP_BAR       = RGB(214, 52, 62);
constexpr COLORREF COL_SP_BAR       = RGB(42, 144, 232);
constexpr COLORREF COL_STM_BAR      = RGB(228, 178, 42);

constexpr int HUD_W = 148;
constexpr int HUD_H = 30;
constexpr int PANEL_W = 368;
constexpr int PANEL_H = 486;

// Control IDs
enum CtrlId {
    ID_BTN_START_STOP = 1001,
    ID_BTN_SAVE       = 1002,
    ID_BTN_SET_ANCHOR = 1003,
    ID_BTN_TEST_BUFF  = 1004,
    ID_CHK_BASE       = 1100,
    ID_EDT_BASE       = 1200,
    ID_CMB_BASE       = 1300,
};

void FillVertGrad(HDC hdc, const RECT& rc, COLORREF c1, COLORREF c2) {
    int h = rc.bottom - rc.top;
    if (h <= 0) return;
    int r1 = GetRValue(c1), g1 = GetGValue(c1), b1 = GetBValue(c1);
    int r2 = GetRValue(c2), g2 = GetGValue(c2), b2 = GetBValue(c2);
    for (int y = 0; y < h; ++y) {
        int r = r1 + (r2 - r1) * y / h;
        int g = g1 + (g2 - g1) * y / h;
        int b = b1 + (b2 - b1) * y / h;
        HBRUSH br = CreateSolidBrush(RGB(r, g, b));
        RECT line = { rc.left, rc.top + y, rc.right, rc.top + y + 1 };
        FillRect(hdc, &line, br);
        DeleteObject(br);
    }
}

void DrawBorderRect(HDC hdc, const RECT& rc, COLORREF col) {
    HBRUSH br = CreateSolidBrush(col);
    FrameRect(hdc, &rc, br);
    DeleteObject(br);
}

void DrawProgressBar(HDC hdc, const RECT& rc, int cur, int maxVal, COLORREF barCol, const wchar_t* label, HFONT font) {
    HBRUSH bg = CreateSolidBrush(COL_BG_EDIT);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    int fillW = 0;
    if (maxVal > 0 && cur > 0) {
        fillW = (rc.right - rc.left - 2) * cur / maxVal;
        if (fillW > rc.right - rc.left - 2) fillW = rc.right - rc.left - 2;
    }
    if (fillW > 0) {
        RECT fill = { rc.left + 1, rc.top + 1, rc.left + 1 + fillW, rc.bottom - 1 };
        HBRUSH fb = CreateSolidBrush(barCol);
        FillRect(hdc, &fill, fb);
        DeleteObject(fb);
    }
    DrawBorderRect(hdc, rc, COL_BORDER_DIM);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, font));
    RECT trc = rc;
    DrawTextW(hdc, label, -1, &trc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldF);
}

int GetEditInt(HWND hwnd, int fallback) {
    wchar_t buf[32] = {};
    GetWindowTextW(hwnd, buf, 31);
    if (buf[0] == L'\0') return fallback;
    return _wtoi(buf);
}

void SetEditInt(HWND hwnd, int val) {
    wchar_t buf[32];
    swprintf_s(buf, L"%d", val);
    SetWindowTextW(hwnd, buf);
}

} // namespace

BotUI& GetBotUI() {
    static BotUI instance;
    return instance;
}

void BotUI::CreateFontsAndBrushes() {
    fontMain_  = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, THAI_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Tahoma");
    fontBold_  = CreateFontW(-13, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, THAI_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Tahoma");
    fontSmall_ = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, THAI_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Tahoma");
    fontTitle_ = CreateFontW(-14, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, THAI_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Tahoma");
    brushBg_   = CreateSolidBrush(COL_BG_DEEP);
    brushCard_ = CreateSolidBrush(COL_BG_CARD);
    brushEdit_ = CreateSolidBrush(COL_BG_EDIT);
}

void BotUI::DestroyFontsAndBrushes() {
    if (fontMain_)  { DeleteObject(fontMain_);  fontMain_  = nullptr; }
    if (fontBold_)  { DeleteObject(fontBold_);  fontBold_  = nullptr; }
    if (fontSmall_) { DeleteObject(fontSmall_); fontSmall_ = nullptr; }
    if (fontTitle_) { DeleteObject(fontTitle_); fontTitle_ = nullptr; }
    if (brushBg_)   { DeleteObject(brushBg_);   brushBg_   = nullptr; }
    if (brushCard_) { DeleteObject(brushCard_); brushCard_ = nullptr; }
    if (brushEdit_) { DeleteObject(brushEdit_); brushEdit_ = nullptr; }
}

bool BotUI::Init(HWND gameHwnd) {
    if (initialized_) return true;
    gameHwnd_ = gameHwnd;
    CreateFontsAndBrushes();
    CreateHudWindow();
    CreatePanelWindow();
    initialized_ = (hudHwnd_ != nullptr && panelHwnd_ != nullptr);
    BotLog("BotUI::Init complete hud=%p panel=%p owner=%p", hudHwnd_, panelHwnd_, gameHwnd_);
    return initialized_;
}

void BotUI::Shutdown() {
    if (!initialized_) return;
    initialized_ = false;
    if (panelHwnd_ && IsWindow(panelHwnd_)) {
        DestroyWindow(panelHwnd_);
        panelHwnd_ = nullptr;
    }
    if (hudHwnd_ && IsWindow(hudHwnd_)) {
        DestroyWindow(hudHwnd_);
        hudHwnd_ = nullptr;
    }
    DestroyFontsAndBrushes();
}

void BotUI::CreateHudWindow() {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = HudWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = L"Nage9AutoBotHudClass";
    RegisterClassW(&wc);

    hudHwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        wc.lpszClassName,
        L"NageBotHUD",
        WS_POPUP,
        0, 0, HUD_W, HUD_H,
        gameHwnd_,
        nullptr,
        wc.hInstance,
        this);
}

void BotUI::CreatePanelWindow() {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = PanelWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"Nage9AutoBotPanelClass";
    RegisterClassW(&wc);

    panelHwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        wc.lpszClassName,
        L"N-Age 9.0 Auto-Bot",
        WS_POPUP,
        0, 0, PANEL_W, PANEL_H,
        gameHwnd_,
        nullptr,
        wc.hInstance,
        this);

    if (panelHwnd_) {
        BuildPanelControls();
        SyncControlsFromConfig();
        SwitchTab(0);
    }
}

void BotUI::BuildPanelControls() {
    syncingControls_ = true;
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    auto makeCtrl = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) -> HWND {
        HWND hw = CreateWindowExW(0, cls, text, WS_CHILD | style, x, y, w, h,
            panelHwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
        SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(fontMain_), TRUE);
        return hw;
    };

    // Footer buttons (always visible)
    btnStartStop_ = makeCtrl(L"BUTTON", L"เริ่มบอท (F9)", WS_VISIBLE | BS_OWNERDRAW, 14, PANEL_H - 60, 218, 34, ID_BTN_START_STOP);
    btnSave_      = makeCtrl(L"BUTTON", L"บันทึกตั้งค่า",  WS_VISIBLE | BS_OWNERDRAW, 240, PANEL_H - 60, 114, 34, ID_BTN_SAVE);

    int ty = 158; // Top of tab content area

    // ===== TAB 0: HUNT =====
    chkHuntEnable_   = makeCtrl(L"BUTTON", L"เปิดล่ามอนสเตอร์อัตโนมัติ (Auto-Hunt)", BS_AUTOCHECKBOX, 20, ty + 6, 320, 22, ID_CHK_BASE + 1);
    chkUseAnchor_    = makeCtrl(L"BUTTON", L"จำกัดพื้นที่รอบจุดศูนย์กลาง (Anchor)", BS_AUTOCHECKBOX, 20, ty + 34, 240, 22, ID_CHK_BASE + 2);
    btnSetAnchor_    = makeCtrl(L"BUTTON", L"ตั้งจุดที่นี่", BS_OWNERDRAW, 266, ty + 32, 82, 24, ID_BTN_SET_ANCHOR);
    lblAnchorCoord_  = makeCtrl(L"STATIC", L"จุดเฝ้า: (0, 0) | รัศมี:", SS_LEFT, 24, ty + 62, 192, 20, 0);
    edtAnchorRadius_ = makeCtrl(L"EDIT",   L"45", WS_BORDER | ES_NUMBER | ES_CENTER, 218, ty + 59, 46, 22, ID_EDT_BASE + 1);
    chkReturnAnchor_ = makeCtrl(L"BUTTON", L"เดินกลับจุดศูนย์กลางอัตโนมัติเมื่อออกนอกเขต", BS_AUTOCHECKBOX, 20, ty + 88, 326, 22, ID_CHK_BASE + 3);

    // Attack Skills F1..F5
    const wchar_t* fNames[5] = { L"F1", L"F2", L"F3", L"F4", L"F5" };
    for (int i = 0; i < 5; ++i) {
        chkSkillF_[i] = makeCtrl(L"BUTTON", fNames[i], BS_AUTOCHECKBOX, 24 + i * 64, ty + 140, 56, 22, ID_CHK_BASE + 10 + i);
    }
    edtSkillInterval_ = makeCtrl(L"EDIT", L"2200", WS_BORDER | ES_NUMBER | ES_CENTER, 208, ty + 168, 60, 22, ID_EDT_BASE + 2);
    lblHuntSummary_   = makeCtrl(L"STATIC", L"เป้าหมาย: -", SS_LEFT, 20, ty + 206, 328, 38, 0);

    // ===== TAB 1: POTION =====
    chkHpPot_  = makeCtrl(L"BUTTON", L"ปั๊ม HP เมื่อต่ำกว่า (%)", BS_AUTOCHECKBOX, 20, ty + 12, 165, 22, ID_CHK_BASE + 20);
    edtHpPct_  = makeCtrl(L"EDIT",   L"65", WS_BORDER | ES_NUMBER | ES_CENTER, 190, ty + 10, 42, 22, ID_EDT_BASE + 10);
    cmbHpSlot_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 238, ty + 9, 112, 120, ID_CMB_BASE + 1);

    chkSpPot_  = makeCtrl(L"BUTTON", L"ปั๊ม SP เมื่อต่ำกว่า (%)", BS_AUTOCHECKBOX, 20, ty + 48, 165, 22, ID_CHK_BASE + 21);
    edtSpPct_  = makeCtrl(L"EDIT",   L"40", WS_BORDER | ES_NUMBER | ES_CENTER, 190, ty + 46, 42, 22, ID_EDT_BASE + 11);
    cmbSpSlot_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 238, ty + 45, 112, 120, ID_CMB_BASE + 2);

    chkStmPot_  = makeCtrl(L"BUTTON", L"ปั๊ม STM เมื่อต่ำกว่า (%)", BS_AUTOCHECKBOX, 20, ty + 84, 165, 22, ID_CHK_BASE + 22);
    edtStmPct_  = makeCtrl(L"EDIT",   L"30", WS_BORDER | ES_NUMBER | ES_CENTER, 190, ty + 82, 42, 22, ID_EDT_BASE + 12);
    cmbStmSlot_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 238, ty + 81, 112, 120, ID_CMB_BASE + 3);

    edtPotCooldown_ = makeCtrl(L"EDIT", L"950", WS_BORDER | ES_NUMBER | ES_CENTER, 210, ty + 126, 62, 22, ID_EDT_BASE + 13);
    chkSafeStop_    = makeCtrl(L"BUTTON", L"หยุดบอทฉุกเฉินเมื่อ HP ต่ำกว่า (%)", BS_AUTOCHECKBOX, 20, ty + 162, 222, 22, ID_CHK_BASE + 23);
    edtSafeStopPct_ = makeCtrl(L"EDIT", L"18", WS_BORDER | ES_NUMBER | ES_CENTER, 246, ty + 160, 44, 22, ID_EDT_BASE + 14);

    // ===== TAB 2: BUFF =====
    const wchar_t* buffSlotLabels[10] = {
        L"หน้า1: F1", L"หน้า1: F2", L"หน้า1: F3", L"หน้า1: F4", L"หน้า1: F5",
        L"หน้า2: F1", L"หน้า2: F2", L"หน้า2: F3", L"หน้า2: F4", L"หน้า2: F5"
    };
    for (int i = 0; i < 3; ++i) {
        int ry = ty + 16 + i * 42;
        wchar_t lbl[32];
        swprintf_s(lbl, L"บัพช่องที่ %d", i + 1);
        chkBuff_[i]     = makeCtrl(L"BUTTON", lbl, BS_AUTOCHECKBOX, 20, ry, 96, 22, ID_CHK_BASE + 30 + i);
        cmbBuffSlot_[i] = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 120, ry - 2, 108, 160, ID_CMB_BASE + 10 + i);
        for (int s = 0; s < 10; ++s) {
            SendMessageW(cmbBuffSlot_[i], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(buffSlotLabels[s]));
        }
        edtBuffSec_[i]  = makeCtrl(L"EDIT", L"120", WS_BORDER | ES_NUMBER | ES_CENTER, 236, ry - 1, 52, 22, ID_EDT_BASE + 20 + i);
    }
    btnTestBuff_ = makeCtrl(L"BUTTON", L"ทดสอบกดบัพตอนนี้", BS_OWNERDRAW, 20, ty + 150, 152, 28, ID_BTN_TEST_BUFF);
    lblBuffNote_ = makeCtrl(L"STATIC", L"ใส่สกิลบัพไว้ในช่อง F1-F5 แล้วตั้งเวลาวนบัพ (วินาที)\nระบบจะสลับช่องและกดบัพให้อัตโนมัติเมื่อครบเวลา", SS_LEFT, 20, ty + 188, 326, 40, 0);

    // ===== TAB 3: LOOT =====
    chkLootEnable_ = makeCtrl(L"BUTTON", L"เปิดเก็บของอัตโนมัติ (Auto-Loot)", BS_AUTOCHECKBOX, 20, ty + 8, 280, 22, ID_CHK_BASE + 40);
    chkLootMoney_  = makeCtrl(L"BUTTON", L"เก็บเงิน (Money)", BS_AUTOCHECKBOX, 24, ty + 36, 150, 22, ID_CHK_BASE + 41);
    chkLootItems_  = makeCtrl(L"BUTTON", L"เก็บไอเท็ม (Items)", BS_AUTOCHECKBOX, 184, ty + 36, 155, 22, ID_CHK_BASE + 42);
    chkWalkToLoot_ = makeCtrl(L"BUTTON", L"เดินไปเก็บของที่ตกไกล", BS_AUTOCHECKBOX, 24, ty + 64, 185, 22, ID_CHK_BASE + 43);
    edtLootRange_  = makeCtrl(L"EDIT",   L"28", WS_BORDER | ES_NUMBER | ES_CENTER, 276, ty + 62, 46, 22, ID_EDT_BASE + 30);
    lstDrops_      = makeCtrl(L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOINTEGRALHEIGHT, 20, ty + 110, 328, 128, 0);

    RefreshQuickSlotCombos();
    syncingControls_ = false;
}

void BotUI::RefreshQuickSlotCombos() {
    HWND combos[3] = { cmbHpSlot_, cmbSpSlot_, cmbStmSlot_ };
    int sels[3] = {
        GetBotEngine().config.hpPotSlot,
        GetBotEngine().config.spPotSlot,
        GetBotEngine().config.stmPotSlot
    };

    std::wstring labels[4];
    for (int s = 0; s < 4; ++s) {
        std::string nm = GetQuickSlotItemName(s);
        if (nm.empty()) {
            labels[s] = L"ช่อง " + std::to_wstring(s + 1) + L" (ว่าง)";
        } else {
            std::wstring wn = AnsiToWideCP874(nm);
            if (wn.size() > 14) wn = wn.substr(0, 14) + L"..";
            labels[s] = L"ช่อง " + std::to_wstring(s + 1) + L": " + wn;
        }
    }

    for (int c = 0; c < 3; ++c) {
        if (!combos[c]) continue;
        SendMessageW(combos[c], CB_RESETCONTENT, 0, 0);
        for (int s = 0; s < 4; ++s) {
            SendMessageW(combos[c], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(labels[s].c_str()));
        }
        SendMessageW(combos[c], CB_SETCURSEL, sels[c], 0);
    }
}

void BotUI::SwitchTab(int tabIndex) {
    activeTab_ = tabIndex;
    auto showList = [](const std::vector<HWND>& list, bool show) {
        for (HWND h : list) {
            if (h) ShowWindow(h, show ? SW_SHOW : SW_HIDE);
        }
    };

    showList({ chkHuntEnable_, chkUseAnchor_, btnSetAnchor_, lblAnchorCoord_, edtAnchorRadius_,
               chkReturnAnchor_, chkSkillF_[0], chkSkillF_[1], chkSkillF_[2], chkSkillF_[3], chkSkillF_[4],
               edtSkillInterval_, lblHuntSummary_ }, tabIndex == 0);

    showList({ chkHpPot_, edtHpPct_, cmbHpSlot_, chkSpPot_, edtSpPct_, cmbSpSlot_,
               chkStmPot_, edtStmPct_, cmbStmSlot_, edtPotCooldown_, chkSafeStop_, edtSafeStopPct_ }, tabIndex == 1);

    showList({ chkBuff_[0], cmbBuffSlot_[0], edtBuffSec_[0],
               chkBuff_[1], cmbBuffSlot_[1], edtBuffSec_[1],
               chkBuff_[2], cmbBuffSlot_[2], edtBuffSec_[2],
               btnTestBuff_, lblBuffNote_ }, tabIndex == 2);

    showList({ chkLootEnable_, chkLootMoney_, chkLootItems_, chkWalkToLoot_, edtLootRange_, lstDrops_ }, tabIndex == 3);

    if (tabIndex == 1) {
        RefreshQuickSlotCombos();
    }
    InvalidateRect(panelHwnd_, nullptr, TRUE);
}

void BotUI::SyncControlsFromConfig() {
    syncingControls_ = true;
    const auto& cfg = GetBotEngine().config;

    SendMessageW(chkHuntEnable_, BM_SETCHECK, cfg.huntEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkUseAnchor_, BM_SETCHECK, cfg.useAnchor ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkReturnAnchor_, BM_SETCHECK, cfg.returnToAnchor ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditInt(edtAnchorRadius_, static_cast<int>(cfg.anchorRadius));
    SetEditInt(edtSkillInterval_, cfg.attackSkillIntervalMs);
    for (int i = 0; i < 5; ++i) {
        SendMessageW(chkSkillF_[i], BM_SETCHECK, cfg.attackSkillEnabled[i] ? BST_CHECKED : BST_UNCHECKED, 0);
    }

    SendMessageW(chkHpPot_, BM_SETCHECK, cfg.hpPotEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditInt(edtHpPct_, cfg.hpPotPercent);
    SendMessageW(cmbHpSlot_, CB_SETCURSEL, cfg.hpPotSlot, 0);

    SendMessageW(chkSpPot_, BM_SETCHECK, cfg.spPotEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditInt(edtSpPct_, cfg.spPotPercent);
    SendMessageW(cmbSpSlot_, CB_SETCURSEL, cfg.spPotSlot, 0);

    SendMessageW(chkStmPot_, BM_SETCHECK, cfg.stmPotEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditInt(edtStmPct_, cfg.stmPotPercent);
    SendMessageW(cmbStmSlot_, CB_SETCURSEL, cfg.stmPotSlot, 0);

    SetEditInt(edtPotCooldown_, cfg.potCooldownMs);
    SendMessageW(chkSafeStop_, BM_SETCHECK, cfg.safeStopLowHp ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditInt(edtSafeStopPct_, cfg.safeStopHpPercent);

    for (int i = 0; i < 3; ++i) {
        SendMessageW(chkBuff_[i], BM_SETCHECK, cfg.buffs[i].enabled ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(cmbBuffSlot_[i], CB_SETCURSEL, cfg.buffs[i].slot, 0);
        SetEditInt(edtBuffSec_[i], cfg.buffs[i].intervalSec);
    }

    SendMessageW(chkLootEnable_, BM_SETCHECK, cfg.lootEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkLootMoney_, BM_SETCHECK, cfg.lootMoney ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkLootItems_, BM_SETCHECK, cfg.lootItems ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkWalkToLoot_, BM_SETCHECK, cfg.walkToLoot ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditInt(edtLootRange_, static_cast<int>(cfg.lootRange));

    syncingControls_ = false;
}

void BotUI::ApplyControlsToConfig() {
    if (syncingControls_) return;
    auto& cfg = GetBotEngine().config;

    cfg.huntEnabled    = (SendMessageW(chkHuntEnable_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.useAnchor      = (SendMessageW(chkUseAnchor_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.returnToAnchor = (SendMessageW(chkReturnAnchor_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int r = GetEditInt(edtAnchorRadius_, 45);
    if (r < 15) r = 15;
    if (r > 150) r = 150;
    cfg.anchorRadius = static_cast<float>(r);

    int si = GetEditInt(edtSkillInterval_, 2200);
    if (si < 500) si = 500;
    if (si > 30000) si = 30000;
    cfg.attackSkillIntervalMs = si;
    for (int i = 0; i < 5; ++i) {
        cfg.attackSkillEnabled[i] = (SendMessageW(chkSkillF_[i], BM_GETCHECK, 0, 0) == BST_CHECKED);
    }

    cfg.hpPotEnabled = (SendMessageW(chkHpPot_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.hpPotPercent = std::max(5, std::min(99, GetEditInt(edtHpPct_, 65)));
    int hs = static_cast<int>(SendMessageW(cmbHpSlot_, CB_GETCURSEL, 0, 0));
    if (hs >= 0 && hs <= 3) cfg.hpPotSlot = hs;

    cfg.spPotEnabled = (SendMessageW(chkSpPot_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.spPotPercent = std::max(5, std::min(99, GetEditInt(edtSpPct_, 40)));
    int ss = static_cast<int>(SendMessageW(cmbSpSlot_, CB_GETCURSEL, 0, 0));
    if (ss >= 0 && ss <= 3) cfg.spPotSlot = ss;

    cfg.stmPotEnabled = (SendMessageW(chkStmPot_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.stmPotPercent = std::max(5, std::min(99, GetEditInt(edtStmPct_, 30)));
    int ms = static_cast<int>(SendMessageW(cmbStmSlot_, CB_GETCURSEL, 0, 0));
    if (ms >= 0 && ms <= 3) cfg.stmPotSlot = ms;

    cfg.potCooldownMs     = std::max(400, std::min(10000, GetEditInt(edtPotCooldown_, 950)));
    cfg.safeStopLowHp     = (SendMessageW(chkSafeStop_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.safeStopHpPercent = std::max(5, std::min(60, GetEditInt(edtSafeStopPct_, 18)));

    for (int i = 0; i < 3; ++i) {
        cfg.buffs[i].enabled = (SendMessageW(chkBuff_[i], BM_GETCHECK, 0, 0) == BST_CHECKED);
        int bs = static_cast<int>(SendMessageW(cmbBuffSlot_[i], CB_GETCURSEL, 0, 0));
        if (bs >= 0 && bs <= 9) cfg.buffs[i].slot = bs;
        cfg.buffs[i].intervalSec = std::max(5, std::min(3600, GetEditInt(edtBuffSec_[i], 120)));
    }

    cfg.lootEnabled = (SendMessageW(chkLootEnable_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.lootMoney   = (SendMessageW(chkLootMoney_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.lootItems   = (SendMessageW(chkLootItems_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.walkToLoot  = (SendMessageW(chkWalkToLoot_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int lr = GetEditInt(edtLootRange_, 28);
    if (lr < 8) lr = 8;
    if (lr > 60) lr = 60;
    cfg.lootRange = static_cast<float>(lr);
}

void BotUI::UpdateHudPosition() {
    if (!initialized_ || !gameHwnd_ || !IsWindow(gameHwnd_)) return;

    bool show = IsInWorld() && IsWindowVisible(gameHwnd_) && !IsIconic(gameHwnd_);
    if (!show) {
        if (IsWindowVisible(hudHwnd_)) ShowWindow(hudHwnd_, SW_HIDE);
        if (IsWindowVisible(panelHwnd_)) ShowWindow(panelHwnd_, SW_HIDE);
        return;
    }

    RECT cli = {};
    GetClientRect(gameHwnd_, &cli);
    POINT tl = { 0, 0 };
    ClientToScreen(gameHwnd_, &tl);
    int cliW = cli.right - cli.left;
    int cliH = cli.bottom - cli.top;
    if (cliW < 200 || cliH < 150) return;

    auto& cfg = GetBotEngine().config;
    int ox = cfg.hudOffsetX;
    int oy = cfg.hudOffsetY;
    if (ox < 0 || oy < 0 || ox > cliW - HUD_W || oy > cliH - HUD_H) {
        // Default dock: top-right neatly BELOW the game's F1..F5 skill hotbar
        ox = cliW - HUD_W - 10;
        oy = 56;
    }

    SetWindowPos(hudHwnd_, nullptr, tl.x + ox, tl.y + oy, HUD_W, HUD_H,
        SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);

    if (panelOpen_) {
        if (!IsWindowVisible(panelHwnd_)) {
            int px = tl.x + cliW - PANEL_W - 10;
            int py = tl.y + 92;
            SetWindowPos(panelHwnd_, nullptr, px, py, PANEL_W, PANEL_H, SWP_NOZORDER | SWP_SHOWWINDOW);
            SyncControlsFromConfig();
            RefreshQuickSlotCombos();
        }
    } else if (IsWindowVisible(panelHwnd_)) {
        ShowWindow(panelHwnd_, SW_HIDE);
    }
}

void BotUI::OnGameWindowMoved() {
    UpdateHudPosition();
}

void BotUI::TogglePanel() {
    if (!initialized_ || !IsInWorld()) return;
    panelOpen_ = !panelOpen_;
    UpdateHudPosition();
    if (panelOpen_) {
        RefreshLiveReadout();
        InvalidateRect(panelHwnd_, nullptr, TRUE);
    }
}

bool BotUI::IsPanelVisible() const {
    return panelOpen_ && panelHwnd_ && IsWindowVisible(panelHwnd_);
}

void BotUI::RefreshLiveReadout() {
    if (!panelHwnd_) return;
    const auto& eng = GetBotEngine();
    const auto& ps = eng.stats.lastPlayer;

    // Update Start/Stop button label
    SetWindowTextW(btnStartStop_, eng.stats.running ? L"หยุดบอท (F9)" : L"เริ่มบอท (F9)");
    InvalidateRect(btnStartStop_, nullptr, FALSE);

    // Update Hunt tab dynamic labels
    wchar_t abuf[96];
    swprintf_s(abuf, L"จุดเฝ้า: (%.0f, %.0f) | รัศมี:", eng.config.anchorX, eng.config.anchorZ);
    SetWindowTextW(lblAnchorCoord_, abuf);

    wchar_t sbuf[160];
    swprintf_s(sbuf, L"เป้าหมาย: %s\nมอนใกล้เคียง: %d ตัว  |  ของตก: %d ชิ้น",
        eng.stats.targetText.c_str(), eng.stats.nearbyMonsters, eng.stats.nearbyDrops);
    SetWindowTextW(lblHuntSummary_, sbuf);

    // Update Loot tab live list when visible
    if (activeTab_ == 3 && IsWindowVisible(lstDrops_)) {
        auto drops = ScanGroundDrops(ps.x, ps.z, eng.config.lootRange);
        SendMessageW(lstDrops_, LB_RESETCONTENT, 0, 0);
        if (drops.empty()) {
            SendMessageW(lstDrops_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"(ยังไม่มีไอเท็มตกในระยะ)"));
        } else {
            for (size_t i = 0; i < drops.size() && i < 20; ++i) {
                wchar_t line[128];
                std::wstring nm = AnsiToWideCP874(drops[i].name);
                swprintf_s(line, L"%s  (%.1fm)", nm.c_str(), drops[i].distFromPlayer);
                SendMessageW(lstDrops_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line));
            }
        }
    }

    // Repaint top telemetry header only (avoid flickering child controls!)
    RECT topHdr = { 0, 0, PANEL_W, 152 };
    InvalidateRect(panelHwnd_, &topHdr, FALSE);
}

void BotUI::RefreshFromEngine() {
    if (!initialized_) return;
    if (hudHwnd_ && IsWindowVisible(hudHwnd_)) {
        InvalidateRect(hudHwnd_, nullptr, FALSE);
    }
    if (panelOpen_ && panelHwnd_ && IsWindowVisible(panelHwnd_)) {
        RefreshLiveReadout();
    }
}

void BotUI::OnTimerTick() {
    if (!initialized_) return;
    UpdateHudPosition();
    RefreshFromEngine();
}

void BotUI::DrawBevelButton(HDC hdc, const RECT& rc, const wchar_t* text,
                            COLORREF topCol, COLORREF botCol, COLORREF borderCol,
                            COLORREF textCol, bool pressed) {
    FillVertGrad(hdc, rc, pressed ? botCol : topCol, pressed ? topCol : botCol);
    // Top specular highlight
    HPEN hiPen = CreatePen(PS_SOLID, 1, RGB(
        std::min(255, GetRValue(topCol) + 55),
        std::min(255, GetGValue(topCol) + 55),
        std::min(255, GetBValue(topCol) + 55)));
    HPEN oldPen = static_cast<HPEN>(SelectObject(hdc, hiPen));
    MoveToEx(hdc, rc.left + 1, rc.top + 1, nullptr);
    LineTo(hdc, rc.right - 1, rc.top + 1);
    SelectObject(hdc, oldPen);
    DeleteObject(hiPen);

    DrawBorderRect(hdc, rc, borderCol);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, textCol);
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, fontBold_));
    RECT trc = rc;
    if (pressed) OffsetRect(&trc, 1, 1);
    DrawTextW(hdc, text, -1, &trc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldF);
}

void BotUI::PaintHud(HDC hdc, const RECT& rc) {
    const auto& eng = GetBotEngine();
    bool on = eng.stats.running;
    bool paused = eng.stats.paused;

    // Metallic 2004 N-Age gunmetal capsule
    FillVertGrad(hdc, rc, COL_HDR_TOP, COL_BG_DEEP);
    DrawBorderRect(hdc, rc, on ? COL_LED_ON : COL_BORDER_CYAN);

    // Subtle scanlines
    HPEN scanPen = CreatePen(PS_SOLID, 1, RGB(8, 22, 30));
    HPEN oldPen = static_cast<HPEN>(SelectObject(hdc, scanPen));
    for (int y = 2; y < rc.bottom - 2; y += 3) {
        MoveToEx(hdc, 2, y, nullptr);
        LineTo(hdc, rc.right - 2, y);
    }
    SelectObject(hdc, oldPen);
    DeleteObject(scanPen);

    // Left section: LED + BOT ON/OFF
    RECT leftRc = { 2, 2, 88, rc.bottom - 2 };
    if (hudHoverPart_ == 1) {
        FillVertGrad(hdc, leftRc, RGB(32, 92, 108), RGB(18, 52, 64));
    }

    // Glowing hardware LED
    COLORREF ledCol = on ? (paused ? COL_LED_PAUSE : COL_LED_ON) : COL_LED_OFF;
    HBRUSH ledBr = CreateSolidBrush(ledCol);
    HPEN ledPen = CreatePen(PS_SOLID, 1, RGB(230, 255, 240));
    HBRUSH oldBr = static_cast<HBRUSH>(SelectObject(hdc, ledBr));
    oldPen = static_cast<HPEN>(SelectObject(hdc, ledPen));
    Ellipse(hdc, 9, 10, 19, 20);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(ledBr);
    DeleteObject(ledPen);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, on ? COL_LED_ON : COL_TEXT_MAIN);
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, fontBold_));
    RECT lblRc = { 23, 2, 88, rc.bottom - 2 };
    DrawTextW(hdc, on ? L"BOT ON" : L"BOT OFF", -1, &lblRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldF);

    // Vertical divider
    HPEN divPen = CreatePen(PS_SOLID, 1, COL_BORDER_DIM);
    oldPen = static_cast<HPEN>(SelectObject(hdc, divPen));
    MoveToEx(hdc, 90, 4, nullptr);
    LineTo(hdc, 90, rc.bottom - 4);
    SelectObject(hdc, oldPen);
    DeleteObject(divPen);

    // Right section: Settings button
    RECT rightRc = { 93, 3, rc.right - 3, rc.bottom - 3 };
    DrawBevelButton(hdc, rightRc, L"ตั้งค่า",
        (hudHoverPart_ == 2 || panelOpen_) ? RGB(44, 120, 138) : COL_BTN_TEAL_T,
        COL_BTN_TEAL_B, COL_BORDER_CYAN, COL_TEXT_MAIN, panelOpen_);
}

void BotUI::PaintPanel(HDC hdc, const RECT& rc) {
    const auto& eng = GetBotEngine();
    const auto& ps = eng.stats.lastPlayer;

    // Outer background
    FillRect(hdc, &rc, brushBg_);
    DrawBorderRect(hdc, rc, COL_BORDER_CYAN);
    RECT innerFrame = { 1, 1, rc.right - 1, rc.bottom - 1 };
    DrawBorderRect(hdc, innerFrame, COL_BORDER_DIM);

    // Metallic Titlebar (0..30)
    RECT hdr = { 2, 2, rc.right - 2, 30 };
    FillVertGrad(hdc, hdr, COL_HDR_TOP, COL_HDR_BOT);
    // Hardware LED on titlebar
    COLORREF ledCol = eng.stats.running ? (eng.stats.paused ? COL_LED_PAUSE : COL_LED_ON) : COL_LED_OFF;
    HBRUSH ledBr = CreateSolidBrush(ledCol);
    HBRUSH oldBr = static_cast<HBRUSH>(SelectObject(hdc, ledBr));
    Ellipse(hdc, 11, 11, 21, 21);
    SelectObject(hdc, oldBr);
    DeleteObject(ledBr);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, COL_TEXT_MAIN);
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, fontTitle_));
    RECT titleRc = { 28, 2, rc.right - 36, 30 };
    DrawTextW(hdc, L"N-AGE 9.0 :: AUTO-BOT HELPER", -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldF);

    // Close [X] button in titlebar
    RECT closeRc = { rc.right - 28, 6, rc.right - 8, 25 };
    DrawBevelButton(hdc, closeRc, L"X", RGB(165, 42, 42), RGB(105, 18, 18), COL_BORDER_DIM, RGB(255, 235, 235), false);

    // Telemetry Card (36..120)
    RECT card = { 10, 36, rc.right - 10, 120 };
    FillRect(hdc, &card, brushCard_);
    DrawBorderRect(hdc, card, COL_BORDER_DIM);

    // Character Name + Level + Pos
    std::wstring charW = ps.name.empty() ? L"-" : AnsiToWideCP874(ps.name);
    wchar_t infoLine[128];
    swprintf_s(infoLine, L"%s  Lv.%d  |  X:%.0f  Z:%.0f", charW.c_str(), ps.level, ps.x, ps.z);
    oldF = static_cast<HFONT>(SelectObject(hdc, fontBold_));
    SetTextColor(hdc, COL_BORDER_CYAN);
    RECT infoRc = { 18, 41, rc.right - 18, 57 };
    DrawTextW(hdc, infoLine, -1, &infoRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // HP / SP / STM mini bars
    wchar_t hpTxt[48], spTxt[48], stmTxt[48];
    swprintf_s(hpTxt, L"HP %d/%d", ps.hp, ps.maxHp);
    swprintf_s(spTxt, L"SP %d/%d", ps.sp, ps.maxSp);
    swprintf_s(stmTxt, L"STM %d/%d", ps.stm, ps.maxStm);
    DrawProgressBar(hdc, { 18, 60, 128, 76 }, ps.hp, ps.maxHp, COL_HP_BAR, hpTxt, fontSmall_);
    DrawProgressBar(hdc, { 134, 60, 240, 76 }, ps.sp, ps.maxSp, COL_SP_BAR, spTxt, fontSmall_);
    DrawProgressBar(hdc, { 246, 60, rc.right - 18, 76 }, ps.stm, ps.maxStm, COL_STM_BAR, stmTxt, fontSmall_);

    // Live Status + Session Counters
    SelectObject(hdc, fontSmall_);
    SetTextColor(hdc, eng.stats.running ? COL_LED_ON : COL_TEXT_MUTED);
    RECT stRc = { 18, 80, rc.right - 18, 96 };
    std::wstring stLine = L"สถานะ: " + eng.stats.statusText;
    DrawTextW(hdc, stLine.c_str(), -1, &stRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SetTextColor(hdc, COL_TEXT_MAIN);
    wchar_t cntLine[128];
    swprintf_s(cntLine, L"ฆ่ามอน: %d   |   เก็บของ: %d   |   ปั๊มยา: %d   |   บัพ: %d",
        eng.stats.kills, eng.stats.lootCount, eng.stats.potCount, eng.stats.buffCount);
    RECT cntRc = { 18, 99, rc.right - 18, 115 };
    DrawTextW(hdc, cntLine, -1, &cntRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // 4 Tabs (126..152)
    const wchar_t* tabLabels[4] = { L"ล่ามอน", L"ปั๊มยา", L"บัพ", L"เก็บของ" };
    int tabW = (rc.right - 20) / 4;
    for (int t = 0; t < 4; ++t) {
        RECT trc = { 10 + t * tabW, 126, 10 + (t + 1) * tabW - 2, 152 };
        bool active = (t == activeTab_);
        DrawBevelButton(hdc, trc, tabLabels[t],
            active ? RGB(38, 114, 130) : RGB(18, 44, 56),
            active ? RGB(20, 62, 74)   : RGB(12, 28, 36),
            active ? COL_BORDER_CYAN   : COL_BORDER_DIM,
            active ? RGB(255, 255, 255) : COL_TEXT_MUTED, false);
    }

    // Tab Content Frame (152..414)
    RECT body = { 10, 152, rc.right - 10, PANEL_H - 70 };
    FillRect(hdc, &body, brushCard_);
    DrawBorderRect(hdc, body, COL_BORDER_DIM);

    // Static section labels painted directly onto tab body (zero flicker!)
    SelectObject(hdc, fontMain_);
    SetTextColor(hdc, COL_TEXT_MUTED);
    int ty = 158;
    if (activeTab_ == 0) {
        RECT s1 = { 20, ty + 118, 340, ty + 136 };
        DrawTextW(hdc, L"ใช้สกิลโจมตีอัตโนมัติ (เลือกช่อง F1-F5):", -1, &s1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT s2 = { 24, ty + 170, 204, ty + 190 };
        DrawTextW(hdc, L"หน่วงเวลาใช้สกิล (มิลลิวินาที):", -1, &s2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else if (activeTab_ == 1) {
        RECT s1 = { 20, ty + 128, 206, ty + 148 };
        DrawTextW(hdc, L"หน่วงเวลาปั๊มยา (มิลลิวินาที):", -1, &s1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT s2 = { 20, ty + 198, 342, ty + 236 };
        SelectObject(hdc, fontSmall_);
        DrawTextW(hdc, L"หมายเหตุ: วางยา HP/SP/STM ไว้ที่ช่องคีย์ลัด 1-4 ของเกม\nบอทจะดึงยาจากกระเป๋าอัตโนมัติเหมือนกดปุ่ม 1-4 เอง", -1, &s2, DT_LEFT | DT_WORDBREAK);
    } else if (activeTab_ == 2) {
        for (int i = 0; i < 3; ++i) {
            int ry = ty + 16 + i * 42;
            RECT su = { 294, ry, 348, ry + 20 };
            DrawTextW(hdc, L"วินาที", -1, &su, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
    } else if (activeTab_ == 3) {
        RECT s1 = { 214, ty + 64, 272, ty + 84 };
        DrawTextW(hdc, L"ระยะ(m):", -1, &s1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT s2 = { 20, ty + 91, 340, ty + 109 };
        DrawTextW(hdc, L"ไอเท็มที่ตกใกล้ตัวตอนนี้:", -1, &s2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    // Bottom Hotkey Hint
    SelectObject(hdc, fontSmall_);
    SetTextColor(hdc, COL_TEXT_MUTED);
    RECT hint = { 10, PANEL_H - 22, rc.right - 10, PANEL_H - 5 };
    DrawTextW(hdc, L"F9: เปิด/ปิดบอท  |  Home: หน้าต่างบอท  |  คลิกขวาปุ่ม BOT เพื่อย้าย", -1, &hint, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldF);
}

LRESULT CALLBACK BotUI::HudWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    BotUI* self = reinterpret_cast<BotUI*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<BotUI*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return 0;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        self->PaintHud(hdc, rc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_MOUSEMOVE: {
        int x = LOWORD(lp);
        int part = (x < 90) ? 1 : 2;
        if (self->hudDragging_) {
            POINT pt;
            GetCursorPos(&pt);
            int dx = pt.x - self->hudDragStartScreen_.x;
            int dy = pt.y - self->hudDragStartScreen_.y;
            RECT cli = {};
            GetClientRect(self->gameHwnd_, &cli);
            int nx = std::max(4, std::min(static_cast<int>(cli.right - HUD_W - 4), self->hudDragStartOffX_ + dx));
            int ny = std::max(4, std::min(static_cast<int>(cli.bottom - HUD_H - 4), self->hudDragStartOffY_ + dy));
            GetBotEngine().config.hudOffsetX = nx;
            GetBotEngine().config.hudOffsetY = ny;
            self->UpdateHudPosition();
            return 0;
        }
        if (part != self->hudHoverPart_) {
            self->hudHoverPart_ = part;
            InvalidateRect(hwnd, nullptr, FALSE);
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->hudHoverPart_ = 0;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_RBUTTONDOWN: {
        // Right-drag anywhere on HUD pill to reposition it inside the game window
        self->hudDragging_ = true;
        SetCapture(hwnd);
        GetCursorPos(&self->hudDragStartScreen_);
        RECT wr = {}, cli = {};
        GetWindowRect(hwnd, &wr);
        POINT tl = { 0, 0 };
        ClientToScreen(self->gameHwnd_, &tl);
        self->hudDragStartOffX_ = wr.left - tl.x;
        self->hudDragStartOffY_ = wr.top - tl.y;
        return 0;
    }
    case WM_RBUTTONUP:
        if (self->hudDragging_) {
            self->hudDragging_ = false;
            ReleaseCapture();
        }
        return 0;

    case WM_LBUTTONDOWN: {
        int x = LOWORD(lp);
        if (x < 90) {
            GetBotEngine().Toggle();
            self->RefreshFromEngine();
        } else {
            self->TogglePanel();
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK BotUI::PanelWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    BotUI* self = reinterpret_cast<BotUI*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<BotUI*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return 0;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        self->PaintPanel(hdc, rc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetTextColor(hdc, COL_TEXT_MAIN);
        SetBkColor(hdc, COL_BG_CARD);
        return reinterpret_cast<LRESULT>(self->brushCard_);
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetTextColor(hdc, RGB(230, 255, 250));
        SetBkColor(hdc, COL_BG_EDIT);
        return reinterpret_cast<LRESULT>(self->brushEdit_);
    }
    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if (dis->CtlType == ODT_BUTTON) {
            wchar_t txt[64] = {};
            GetWindowTextW(dis->hwndItem, txt, 63);
            bool pressed = (dis->itemState & ODS_SELECTED) != 0;
            if (dis->CtlID == ID_BTN_START_STOP) {
                bool on = GetBotEngine().IsRunning();
                self->DrawBevelButton(dis->hDC, dis->rcItem, txt,
                    on ? COL_BTN_STOP_T : COL_BTN_START_T,
                    on ? COL_BTN_STOP_B : COL_BTN_START_B,
                    on ? RGB(255, 110, 110) : RGB(255, 204, 118),
                    RGB(255, 255, 255), pressed);
            } else {
                self->DrawBevelButton(dis->hDC, dis->rcItem, txt,
                    COL_BTN_TEAL_T, COL_BTN_TEAL_B, COL_BORDER_CYAN, COL_TEXT_MAIN, pressed);
            }
            return TRUE;
        }
        break;
    }
    case WM_LBUTTONDOWN: {
        int x = static_cast<short>(LOWORD(lp));
        int y = static_cast<short>(HIWORD(lp));
        RECT rc;
        GetClientRect(hwnd, &rc);

        // Close [X] button
        if (x >= rc.right - 28 && x <= rc.right - 8 && y >= 6 && y <= 25) {
            self->panelOpen_ = false;
            ShowWindow(hwnd, SW_HIDE);
            InvalidateRect(self->hudHwnd_, nullptr, FALSE);
            return 0;
        }
        // Titlebar drag
        if (y >= 0 && y <= 30) {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        }
        // 4 Tabs click
        if (y >= 126 && y <= 152 && x >= 10 && x <= rc.right - 10) {
            int tabW = (rc.right - 20) / 4;
            int idx = (x - 10) / tabW;
            if (idx >= 0 && idx < 4 && idx != self->activeTab_) {
                self->ApplyControlsToConfig();
                self->SwitchTab(idx);
            }
            return 0;
        }
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id == ID_BTN_START_STOP && code == BN_CLICKED) {
            self->ApplyControlsToConfig();
            GetBotEngine().Toggle();
            self->RefreshFromEngine();
            return 0;
        }
        if (id == ID_BTN_SAVE && code == BN_CLICKED) {
            self->ApplyControlsToConfig();
            GetBotEngine().SaveConfig();
            GetBotEngine().stats.statusText = L"บันทึกการตั้งค่าเรียบร้อยแล้ว";
            self->RefreshFromEngine();
            return 0;
        }
        if (id == ID_BTN_SET_ANCHOR && code == BN_CLICKED) {
            GetBotEngine().SetAnchorHere();
            GetBotEngine().stats.statusText = L"ตั้งจุดศูนย์กลางที่ตำแหน่งปัจจุบันแล้ว";
            self->RefreshFromEngine();
            return 0;
        }
        if (id == ID_BTN_TEST_BUFF && code == BN_CLICKED) {
            self->ApplyControlsToConfig();
            GetBotEngine().ForceCastBuffsNow();
            self->RefreshFromEngine();
            return 0;
        }
        if (code == BN_CLICKED || code == EN_CHANGE || code == CBN_SELCHANGE) {
            self->ApplyControlsToConfig();
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace nage
