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
constexpr COLORREF COL_LED_ALERT    = RGB(248, 86, 86);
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

constexpr int HUD_W   = 148;
constexpr int HUD_H   = 30;
constexpr int PANEL_W = 408;
constexpr int PANEL_H = 550;

enum CtrlId {
    ID_BTN_START_STOP   = 1001,
    ID_BTN_SAVE         = 1002,
    ID_BTN_SET_ANCHOR   = 1003,
    ID_BTN_TEST_BUFF    = 1004,
    ID_BTN_PRESET_FULL  = 1005,
    ID_BTN_PRESET_ASST  = 1006,
    ID_BTN_SCAN_MONS    = 1007,
    ID_BTN_RESET_STATS  = 1008,
    ID_CHK_BASE         = 1100,
    ID_EDT_BASE         = 1200,
    ID_CMB_BASE         = 1300,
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
    int64_t maxBarW = static_cast<int64_t>(rc.right - rc.left - 2);
    if (maxBarW > 0 && maxVal > 0 && cur > 0) {
        int64_t calc = maxBarW * static_cast<int64_t>(cur) / static_cast<int64_t>(maxVal);
        if (calc > maxBarW) calc = maxBarW;
        fillW = static_cast<int>(calc);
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
    _snwprintf_s(buf, _countof(buf), _TRUNCATE, L"%d", val);
    SetWindowTextW(hwnd, buf);
}

std::string GetEditAnsi(HWND hwnd) {
    wchar_t buf[256] = {};
    GetWindowTextW(hwnd, buf, 255);
    return WideToAnsiCP874(buf);
}

void SetEditAnsi(HWND hwnd, const std::string& s) {
    std::wstring w = AnsiToWideCP874(s);
    SetWindowTextW(hwnd, w.c_str());
}

std::wstring FormatNumber(int64_t val) {
    bool neg = val < 0;
    uint64_t absVal = neg
        ? (0ULL - static_cast<uint64_t>(val))
        : static_cast<uint64_t>(val);
    std::wstring digits = std::to_wstring(absVal);
    std::wstring out;
    int len = static_cast<int>(digits.size());
    for (int i = 0; i < len; ++i) {
        if (i > 0 && ((len - i) % 3 == 0)) out.push_back(L',');
        out.push_back(digits[i]);
    }
    return neg ? (L"-" + out) : out;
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
    BotLog("BotUI v2::Init complete hud=%p panel=%p owner=%p", hudHwnd_, panelHwnd_, gameHwnd_);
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
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        wc.lpszClassName,
        L"N-Age 9.0 Auto-Bot v2.0",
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
    btnStartStop_ = makeCtrl(L"BUTTON", L"เริ่มบอท (F9)", WS_VISIBLE | BS_OWNERDRAW, 14, PANEL_H - 60, 246, 34, ID_BTN_START_STOP);
    btnSave_      = makeCtrl(L"BUTTON", L"บันทึกตั้งค่า",  WS_VISIBLE | BS_OWNERDRAW, 268, PANEL_H - 60, 126, 34, ID_BTN_SAVE);

    int ty = 164; // Top of tab content area (body is 158..478 -> 320px tall)

    // ===== TAB 0: HUNT + MONSTER FILTER + PRESETS =====
    btnPresetFull_   = makeCtrl(L"BUTTON", L"พรีเซ็ต: ฟาร์มเต็มระบบ", BS_OWNERDRAW, 20, ty + 4, 178, 24, ID_BTN_PRESET_FULL);
    btnPresetAssist_ = makeCtrl(L"BUTTON", L"พรีเซ็ต: ช่วยเล่นมือ",   BS_OWNERDRAW, 206, ty + 4, 180, 24, ID_BTN_PRESET_ASST);

    chkHuntEnable_   = makeCtrl(L"BUTTON", L"เปิดล่ามอนสเตอร์อัตโนมัติ (Auto-Hunt)", BS_AUTOCHECKBOX, 20, ty + 36, 340, 20, ID_CHK_BASE + 1);
    chkUseAnchor_    = makeCtrl(L"BUTTON", L"จำกัดพื้นที่รอบจุดศูนย์กลาง (Anchor)", BS_AUTOCHECKBOX, 20, ty + 60, 258, 20, ID_CHK_BASE + 2);
    btnSetAnchor_    = makeCtrl(L"BUTTON", L"ตั้งจุดที่นี่", BS_OWNERDRAW, 294, ty + 58, 92, 24, ID_BTN_SET_ANCHOR);
    lblAnchorCoord_  = makeCtrl(L"STATIC", L"จุดเฝ้า: (0, 0) | รัศมี:", SS_LEFT, 24, ty + 87, 198, 20, 0);
    edtAnchorRadius_ = makeCtrl(L"EDIT",   L"45", WS_BORDER | ES_NUMBER | ES_CENTER, 224, ty + 84, 46, 22, ID_EDT_BASE + 1);
    chkReturnAnchor_ = makeCtrl(L"BUTTON", L"เดินกลับจุดศูนย์กลางอัตโนมัติเมื่อออกนอกเขต", BS_AUTOCHECKBOX, 20, ty + 112, 355, 20, ID_CHK_BASE + 3);

    btnScanMonNames_  = makeCtrl(L"BUTTON", L"ดึงมอนรอบตัว", BS_OWNERDRAW, 282, ty + 138, 104, 22, ID_BTN_SCAN_MONS);
    cmbMonFilterMode_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 20, ty + 164, 118, 110, ID_CMB_BASE + 20);
    SendMessageW(cmbMonFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ตีทุกตัว"));
    SendMessageW(cmbMonFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ตีเฉพาะชื่อนี้"));
    SendMessageW(cmbMonFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ข้ามชื่อนี้"));
    edtMonFilterList_ = makeCtrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 144, ty + 165, 242, 22, ID_EDT_BASE + 40);

    const wchar_t* fNames[5] = { L"F1", L"F2", L"F3", L"F4", L"F5" };
    for (int i = 0; i < 5; ++i) {
        chkSkillF_[i] = makeCtrl(L"BUTTON", fNames[i], BS_AUTOCHECKBOX, 22 + i * 54, ty + 216, 48, 20, ID_CHK_BASE + 10 + i);
    }
    edtSkillInterval_ = makeCtrl(L"EDIT", L"2200", WS_BORDER | ES_NUMBER | ES_CENTER, 298, ty + 215, 58, 22, ID_EDT_BASE + 2);
    lblHuntSummary_   = makeCtrl(L"STATIC", L"เป้าหมาย: -", SS_LEFT, 20, ty + 248, 366, 44, 0);

    // ===== TAB 1: POTION + AUTO-REST =====
    chkHpPot_  = makeCtrl(L"BUTTON", L"ปั๊ม HP เมื่อต่ำกว่า (%)", BS_AUTOCHECKBOX, 20, ty + 10, 165, 22, ID_CHK_BASE + 20);
    edtHpPct_  = makeCtrl(L"EDIT",   L"65", WS_BORDER | ES_NUMBER | ES_CENTER, 188, ty + 8, 42, 22, ID_EDT_BASE + 10);
    cmbHpSlot_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 236, ty + 7, 150, 120, ID_CMB_BASE + 1);

    chkSpPot_  = makeCtrl(L"BUTTON", L"ปั๊ม SP เมื่อต่ำกว่า (%)", BS_AUTOCHECKBOX, 20, ty + 44, 165, 22, ID_CHK_BASE + 21);
    edtSpPct_  = makeCtrl(L"EDIT",   L"40", WS_BORDER | ES_NUMBER | ES_CENTER, 188, ty + 42, 42, 22, ID_EDT_BASE + 11);
    cmbSpSlot_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 236, ty + 41, 150, 120, ID_CMB_BASE + 2);

    chkStmPot_  = makeCtrl(L"BUTTON", L"ปั๊ม STM เมื่อต่ำกว่า (%)", BS_AUTOCHECKBOX, 20, ty + 78, 165, 22, ID_CHK_BASE + 22);
    edtStmPct_  = makeCtrl(L"EDIT",   L"30", WS_BORDER | ES_NUMBER | ES_CENTER, 188, ty + 76, 42, 22, ID_EDT_BASE + 12);
    cmbStmSlot_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 236, ty + 75, 150, 120, ID_CMB_BASE + 3);

    edtPotCooldown_ = makeCtrl(L"EDIT", L"950", WS_BORDER | ES_NUMBER | ES_CENTER, 212, ty + 114, 62, 22, ID_EDT_BASE + 13);
    chkSafeStop_    = makeCtrl(L"BUTTON", L"หยุดบอทฉุกเฉินเมื่อ HP ต่ำกว่า (%)", BS_AUTOCHECKBOX, 20, ty + 146, 232, 22, ID_CHK_BASE + 23);
    edtSafeStopPct_ = makeCtrl(L"EDIT", L"18", WS_BORDER | ES_NUMBER | ES_CENTER, 256, ty + 144, 44, 22, ID_EDT_BASE + 14);

    chkAutoRest_   = makeCtrl(L"BUTTON", L"พักฟื้นอัตโนมัติเมื่อ HP/SP ต่ำ (Auto-Rest)", BS_AUTOCHECKBOX, 20, ty + 196, 355, 22, ID_CHK_BASE + 24);
    edtRestHp_     = makeCtrl(L"EDIT", L"35", WS_BORDER | ES_NUMBER | ES_CENTER, 76,  ty + 224, 38, 22, ID_EDT_BASE + 15);
    edtRestSp_     = makeCtrl(L"EDIT", L"20", WS_BORDER | ES_NUMBER | ES_CENTER, 174, ty + 224, 38, 22, ID_EDT_BASE + 16);
    edtRestResume_ = makeCtrl(L"EDIT", L"85", WS_BORDER | ES_NUMBER | ES_CENTER, 298, ty + 224, 40, 22, ID_EDT_BASE + 17);

    // ===== TAB 2: BUFF + PARTY ASSIST =====
    const wchar_t* skillSlotLabels[10] = {
        L"หน้า1: F1", L"หน้า1: F2", L"หน้า1: F3", L"หน้า1: F4", L"หน้า1: F5",
        L"หน้า2: F1", L"หน้า2: F2", L"หน้า2: F3", L"หน้า2: F4", L"หน้า2: F5"
    };
    for (int i = 0; i < 3; ++i) {
        int ry = ty + 12 + i * 38;
        wchar_t lbl[32];
        _snwprintf_s(lbl, _countof(lbl), _TRUNCATE, L"บัพช่องที่ %d", i + 1);
        chkBuff_[i]     = makeCtrl(L"BUTTON", lbl, BS_AUTOCHECKBOX, 20, ry, 98, 22, ID_CHK_BASE + 30 + i);
        cmbBuffSlot_[i] = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 122, ry - 2, 114, 160, ID_CMB_BASE + 10 + i);
        for (int s = 0; s < 10; ++s) {
            SendMessageW(cmbBuffSlot_[i], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(skillSlotLabels[s]));
        }
        edtBuffSec_[i]  = makeCtrl(L"EDIT", L"120", WS_BORDER | ES_NUMBER | ES_CENTER, 244, ry - 1, 56, 22, ID_EDT_BASE + 20 + i);
    }
    btnTestBuff_ = makeCtrl(L"BUTTON", L"ทดสอบกดบัพตอนนี้", BS_OWNERDRAW, 20, ty + 132, 162, 26, ID_BTN_TEST_BUFF);

    chkPartyAssist_ = makeCtrl(L"BUTTON", L"เปิดช่วยปาร์ตี้อัตโนมัติ (สาย ESP / ซัพพอร์ต)", BS_AUTOCHECKBOX, 20, ty + 190, 355, 22, ID_CHK_BASE + 35);
    cmbPartySlot_   = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 96, ty + 220, 114, 160, ID_CMB_BASE + 15);
    for (int s = 0; s < 10; ++s) {
        SendMessageW(cmbPartySlot_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(skillSlotLabels[s]));
    }
    edtPartySec_    = makeCtrl(L"EDIT", L"15", WS_BORDER | ES_NUMBER | ES_CENTER, 254, ty + 221, 50, 22, ID_EDT_BASE + 25);
    lblPartyStatus_ = makeCtrl(L"STATIC", L"สมาชิกในปาร์ตี้: 0 คน | ช่วยปาร์ตี้แล้ว: 0 ครั้ง", SS_LEFT, 20, ty + 256, 366, 38, 0);

    // ===== TAB 3: LOOT + FILTER + BAG-FULL =====
    chkLootEnable_ = makeCtrl(L"BUTTON", L"เปิดเก็บของอัตโนมัติ (Auto-Loot)", BS_AUTOCHECKBOX, 20, ty + 6, 300, 20, ID_CHK_BASE + 40);
    chkLootMoney_  = makeCtrl(L"BUTTON", L"เก็บเงิน (Money)", BS_AUTOCHECKBOX, 24, ty + 32, 154, 20, ID_CHK_BASE + 41);
    chkLootItems_  = makeCtrl(L"BUTTON", L"เก็บไอเท็ม (Items)", BS_AUTOCHECKBOX, 192, ty + 32, 168, 20, ID_CHK_BASE + 42);
    chkWalkToLoot_ = makeCtrl(L"BUTTON", L"เดินไปเก็บของที่ตกไกล", BS_AUTOCHECKBOX, 24, ty + 58, 194, 20, ID_CHK_BASE + 43);
    edtLootRange_  = makeCtrl(L"EDIT",   L"28", WS_BORDER | ES_NUMBER | ES_CENTER, 294, ty + 56, 46, 22, ID_EDT_BASE + 30);

    cmbLootFilterMode_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 20, ty + 106, 134, 120, ID_CMB_BASE + 30);
    SendMessageW(cmbLootFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"เก็บทุกอย่าง"));
    SendMessageW(cmbLootFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"อุปกรณ์/ของมีค่า"));
    SendMessageW(cmbLootFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"เฉพาะชื่อนี้"));
    SendMessageW(cmbLootFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ยกเว้นชื่อนี้"));
    edtLootFilterList_ = makeCtrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 160, ty + 107, 226, 22, ID_EDT_BASE + 45);
    lblBagStatus_      = makeCtrl(L"STATIC", L"สถานะกระเป๋า: ปกติ (หากเต็มจะสลับเก็บเฉพาะเงิน)", SS_LEFT, 20, ty + 136, 366, 20, 0);
    lstDrops_          = makeCtrl(L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOINTEGRALHEIGHT, 20, ty + 162, 366, 136, 0);

    // ===== TAB 4: SAFETY GUARDS + FARM STATS =====
    chkDurGuard_   = makeCtrl(L"BUTTON", L"กันของพัง: หยุดบอทเมื่อความทนทาน <= (%)", BS_AUTOCHECKBOX, 20, ty + 8, 286, 22, ID_CHK_BASE + 50);
    edtDurMin_     = makeCtrl(L"EDIT", L"15", WS_BORDER | ES_NUMBER | ES_CENTER, 310, ty + 7, 42, 22, ID_EDT_BASE + 50);
    lblDurDetail_  = makeCtrl(L"STATIC", L"ความทนทานต่ำสุดตอนนี้: -", SS_LEFT, 24, ty + 34, 360, 20, 0);
    chkAntiKs_     = makeCtrl(L"BUTTON", L"Anti-KS: ไม่แย่งมอนสเตอร์ที่มีผู้เล่นอื่นตีอยู่ใกล้ๆ", BS_AUTOCHECKBOX, 20, ty + 60, 364, 20, ID_CHK_BASE + 51);
    chkPvpAlert_   = makeCtrl(L"BUTTON", L"แจ้งเตือนเสียงเมื่อโดน PvP หรือ HP ลดฮวบกะทันหัน", BS_AUTOCHECKBOX, 20, ty + 86, 364, 20, ID_CHK_BASE + 52);
    chkPvpStop_    = makeCtrl(L"BUTTON", L"หยุดบอทฉุกเฉินทันทีเมื่อโดน PvP / ดาเมจหนัก", BS_AUTOCHECKBOX, 20, ty + 112, 364, 20, ID_CHK_BASE + 53);
    chkBlockWar_   = makeCtrl(L"BUTTON", L"ล็อกล่ามอนอัตโนมัติในแผนที่สงคราม (Union Battle)", BS_AUTOCHECKBOX, 20, ty + 138, 364, 20, ID_CHK_BASE + 54);

    lblStatsCard_  = makeCtrl(L"STATIC", L"เวลาทำงาน: 00:00:00", SS_LEFT, 26, ty + 194, 354, 72, 0);
    btnResetStats_ = makeCtrl(L"BUTTON", L"รีเซ็ตสถิติ", BS_OWNERDRAW, 280, ty + 270, 102, 24, ID_BTN_RESET_STATS);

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
            if (wn.size() > 16) wn = wn.substr(0, 16) + L"..";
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
    if (tabIndex < 0) tabIndex = 0;
    if (tabIndex > 4) tabIndex = 4;
    activeTab_ = tabIndex;
    auto showList = [](const std::vector<HWND>& list, bool show) {
        for (HWND h : list) {
            if (h) ShowWindow(h, show ? SW_SHOW : SW_HIDE);
        }
    };

    showList({ btnPresetFull_, btnPresetAssist_, chkHuntEnable_, chkUseAnchor_, btnSetAnchor_,
               lblAnchorCoord_, edtAnchorRadius_, chkReturnAnchor_, btnScanMonNames_,
               cmbMonFilterMode_, edtMonFilterList_, chkSkillF_[0], chkSkillF_[1], chkSkillF_[2],
               chkSkillF_[3], chkSkillF_[4], edtSkillInterval_, lblHuntSummary_ }, tabIndex == 0);

    showList({ chkHpPot_, edtHpPct_, cmbHpSlot_, chkSpPot_, edtSpPct_, cmbSpSlot_,
               chkStmPot_, edtStmPct_, cmbStmSlot_, edtPotCooldown_, chkSafeStop_, edtSafeStopPct_,
               chkAutoRest_, edtRestHp_, edtRestSp_, edtRestResume_ }, tabIndex == 1);

    showList({ chkBuff_[0], cmbBuffSlot_[0], edtBuffSec_[0],
               chkBuff_[1], cmbBuffSlot_[1], edtBuffSec_[1],
               chkBuff_[2], cmbBuffSlot_[2], edtBuffSec_[2],
               btnTestBuff_, chkPartyAssist_, cmbPartySlot_, edtPartySec_, lblPartyStatus_ }, tabIndex == 2);

    showList({ chkLootEnable_, chkLootMoney_, chkLootItems_, chkWalkToLoot_, edtLootRange_,
               cmbLootFilterMode_, edtLootFilterList_, lblBagStatus_, lstDrops_ }, tabIndex == 3);

    showList({ chkDurGuard_, edtDurMin_, lblDurDetail_, chkAntiKs_, chkPvpAlert_, chkPvpStop_,
               chkBlockWar_, lblStatsCard_, btnResetStats_ }, tabIndex == 4);

    if (tabIndex == 1) {
        RefreshQuickSlotCombos();
    }
    RefreshLiveReadout();
    InvalidateRect(panelHwnd_, nullptr, TRUE);
}

void BotUI::SelectTab(int tabIndex) {
    if (!initialized_ || !panelHwnd_) return;
    SwitchTab(tabIndex);
}

void BotUI::SyncControlsFromConfig() {
    syncingControls_ = true;
    const auto& cfg = GetBotEngine().config;

    SendMessageW(chkHuntEnable_, BM_SETCHECK, cfg.huntEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkUseAnchor_, BM_SETCHECK, cfg.useAnchor ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkReturnAnchor_, BM_SETCHECK, cfg.returnToAnchor ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditInt(edtAnchorRadius_, static_cast<int>(cfg.anchorRadius));
    SendMessageW(cmbMonFilterMode_, CB_SETCURSEL, cfg.monsterFilterMode, 0);
    SetEditAnsi(edtMonFilterList_, cfg.monsterFilterList);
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

    SendMessageW(chkAutoRest_, BM_SETCHECK, cfg.autoRestEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditInt(edtRestHp_, cfg.restBelowHpPct);
    SetEditInt(edtRestSp_, cfg.restBelowSpPct);
    SetEditInt(edtRestResume_, cfg.restResumePct);

    for (int i = 0; i < 3; ++i) {
        SendMessageW(chkBuff_[i], BM_SETCHECK, cfg.buffs[i].enabled ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(cmbBuffSlot_[i], CB_SETCURSEL, cfg.buffs[i].slot, 0);
        SetEditInt(edtBuffSec_[i], cfg.buffs[i].intervalSec);
    }

    SendMessageW(chkPartyAssist_, BM_SETCHECK, cfg.partyAssistEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(cmbPartySlot_, CB_SETCURSEL, cfg.partyAssistSlot, 0);
    SetEditInt(edtPartySec_, cfg.partyAssistIntervalSec);

    SendMessageW(chkLootEnable_, BM_SETCHECK, cfg.lootEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkLootMoney_, BM_SETCHECK, cfg.lootMoney ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkLootItems_, BM_SETCHECK, cfg.lootItems ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkWalkToLoot_, BM_SETCHECK, cfg.walkToLoot ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditInt(edtLootRange_, static_cast<int>(cfg.lootRange));
    SendMessageW(cmbLootFilterMode_, CB_SETCURSEL, cfg.lootFilterMode, 0);
    SetEditAnsi(edtLootFilterList_, cfg.lootFilterList);

    SendMessageW(chkDurGuard_, BM_SETCHECK, cfg.durabilityGuardEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditInt(edtDurMin_, cfg.durabilityMinPercent);
    SendMessageW(chkAntiKs_, BM_SETCHECK, cfg.antiKsEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkPvpAlert_, BM_SETCHECK, cfg.pvpAlertEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkPvpStop_, BM_SETCHECK, cfg.pvpStopOnSuddenDmg ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkBlockWar_, BM_SETCHECK, cfg.blockWarMap ? BST_CHECKED : BST_UNCHECKED, 0);

    syncingControls_ = false;
}

void BotUI::ApplyControlsToConfig() {
    if (syncingControls_) return;
    auto& cfg = GetBotEngine().config;

    cfg.huntEnabled    = (SendMessageW(chkHuntEnable_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.useAnchor      = (SendMessageW(chkUseAnchor_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.returnToAnchor = (SendMessageW(chkReturnAnchor_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int r = GetEditInt(edtAnchorRadius_, 45);
    cfg.anchorRadius = static_cast<float>(std::max(5, std::min(120, r)));

    int mf = static_cast<int>(SendMessageW(cmbMonFilterMode_, CB_GETCURSEL, 0, 0));
    if (mf >= 0 && mf <= 2) cfg.monsterFilterMode = mf;
    cfg.monsterFilterList = GetEditAnsi(edtMonFilterList_);

    cfg.attackSkillIntervalMs = std::max(400, std::min(15000, GetEditInt(edtSkillInterval_, 2200)));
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
    cfg.safeStopHpPercent = std::max(5, std::min(99, GetEditInt(edtSafeStopPct_, 18)));

    cfg.autoRestEnabled = (SendMessageW(chkAutoRest_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.restBelowHpPct  = std::max(5, std::min(99, GetEditInt(edtRestHp_, 35)));
    cfg.restBelowSpPct  = std::max(5, std::min(99, GetEditInt(edtRestSp_, 20)));
    cfg.restResumePct   = std::max(5, std::min(99, GetEditInt(edtRestResume_, 85)));

    for (int i = 0; i < 3; ++i) {
        cfg.buffs[i].enabled = (SendMessageW(chkBuff_[i], BM_GETCHECK, 0, 0) == BST_CHECKED);
        int bs = static_cast<int>(SendMessageW(cmbBuffSlot_[i], CB_GETCURSEL, 0, 0));
        if (bs >= 0 && bs <= 9) cfg.buffs[i].slot = bs;
        cfg.buffs[i].intervalSec = std::max(5, std::min(3600, GetEditInt(edtBuffSec_[i], 120)));
    }

    cfg.partyAssistEnabled = (SendMessageW(chkPartyAssist_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int ps = static_cast<int>(SendMessageW(cmbPartySlot_, CB_GETCURSEL, 0, 0));
    if (ps >= 0 && ps <= 9) cfg.partyAssistSlot = ps;
    cfg.partyAssistIntervalSec = std::max(3, std::min(600, GetEditInt(edtPartySec_, 15)));

    cfg.lootEnabled = (SendMessageW(chkLootEnable_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.lootMoney   = (SendMessageW(chkLootMoney_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.lootItems   = (SendMessageW(chkLootItems_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.walkToLoot  = (SendMessageW(chkWalkToLoot_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.lootRange   = static_cast<float>(std::max(5, std::min(60, GetEditInt(edtLootRange_, 28))));
    int lf = static_cast<int>(SendMessageW(cmbLootFilterMode_, CB_GETCURSEL, 0, 0));
    if (lf >= 0 && lf <= 3) cfg.lootFilterMode = lf;
    cfg.lootFilterList = GetEditAnsi(edtLootFilterList_);

    cfg.durabilityGuardEnabled = (SendMessageW(chkDurGuard_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.durabilityMinPercent   = std::max(5, std::min(99, GetEditInt(edtDurMin_, 15)));
    cfg.antiKsEnabled          = (SendMessageW(chkAntiKs_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.pvpAlertEnabled        = (SendMessageW(chkPvpAlert_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.pvpStopOnSuddenDmg     = (SendMessageW(chkPvpStop_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.blockWarMap            = (SendMessageW(chkBlockWar_, BM_GETCHECK, 0, 0) == BST_CHECKED);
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
        ox = cliW - HUD_W - 10;
        oy = 56;
    }

    SetWindowPos(hudHwnd_, nullptr, tl.x + ox, tl.y + oy, HUD_W, HUD_H,
        SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);

    if (panelOpen_) {
        if (!IsWindowVisible(panelHwnd_)) {
            int px = tl.x + cliW - PANEL_W - 10;
            int py = tl.y + 90;
            SetWindowPos(panelHwnd_, nullptr, px, py, PANEL_W, PANEL_H,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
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

void BotUI::SetPanelVisible(bool show) {
    if (!initialized_ || !IsInWorld()) return;
    panelOpen_ = show;
    UpdateHudPosition();
    if (panelOpen_) {
        RefreshLiveReadout();
        InvalidateRect(panelHwnd_, nullptr, TRUE);
    }
}

void BotUI::TogglePanel() {
    SetPanelVisible(!panelOpen_);
}

bool BotUI::IsPanelVisible() const {
    return panelOpen_ && panelHwnd_ && IsWindowVisible(panelHwnd_);
}

void BotUI::RefreshLiveReadout() {
    if (!panelHwnd_) return;
    const auto& eng = GetBotEngine();
    const auto& ps = eng.stats.lastPlayer;

    SetWindowTextW(btnStartStop_, eng.stats.running ? L"หยุดบอท (F9)" : L"เริ่มบอท (F9)");
    InvalidateRect(btnStartStop_, nullptr, FALSE);

    // Tab 0
    wchar_t abuf[96];
    _snwprintf_s(abuf, _countof(abuf), _TRUNCATE, L"จุดเฝ้า: (%.0f, %.0f) | รัศมี:", eng.config.anchorX, eng.config.anchorZ);
    SetWindowTextW(lblAnchorCoord_, abuf);

    wchar_t sbuf[192];
    _snwprintf_s(sbuf, _countof(sbuf), _TRUNCATE, L"เป้าหมาย: %s\nมอนใกล้ตัว: %d  |  ผู้เล่นใกล้ตัว: %d  |  ของตก: %d",
        eng.stats.targetText.c_str(), eng.stats.nearbyMonsters, eng.stats.nearbyPlayers, eng.stats.nearbyDrops);
    SetWindowTextW(lblHuntSummary_, sbuf);

    // Tab 2: Party Assist
    wchar_t pbuf[160];
    _snwprintf_s(pbuf, _countof(pbuf), _TRUNCATE, L"สมาชิกปาร์ตี้ตอนนี้: %d คน  |  ช่วยปาร์ตี้แล้ว: %d ครั้ง\n(วางสกิลฮีล/บัพตี้ไว้ที่ F1-F5 แล้วเปิดใช้งานเมื่อเข้าปาร์ตี้)",
        eng.stats.partyCount, eng.stats.partyAssistCount);
    SetWindowTextW(lblPartyStatus_, pbuf);

    // Tab 3: Bag-Full + Live drops
    if (eng.stats.bagFull) {
        SetWindowTextW(lblBagStatus_, L"สถานะกระเป๋า: กระเป๋าเต็ม! กำลังเก็บเฉพาะเงินอัตโนมัติ");
    } else {
        SetWindowTextW(lblBagStatus_, L"สถานะกระเป๋า: ปกติ (หากเต็มจะสลับเก็บเฉพาะเงินอัตโนมัติ)");
    }

    if (activeTab_ == 3 && IsWindowVisible(lstDrops_)) {
        auto drops = ScanGroundDrops(ps.x, ps.z, eng.config.lootRange);
        SendMessageW(lstDrops_, LB_RESETCONTENT, 0, 0);
        if (drops.empty()) {
            SendMessageW(lstDrops_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"(ยังไม่มีไอเท็มตกในระยะ)"));
        } else {
            for (size_t i = 0; i < drops.size() && i < 20; ++i) {
                wchar_t line[128];
                std::wstring nm = AnsiToWideCP874(drops[i].name);
                _snwprintf_s(line, _countof(line), _TRUNCATE, L"%s  (%.1fm)", nm.c_str(), drops[i].distFromPlayer);
                SendMessageW(lstDrops_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line));
            }
        }
    }

    // Tab 4: Durability & Session Stats
    if (eng.stats.durability.hasEquipped) {
        std::wstring dName = AnsiToWideCP874(eng.stats.durability.itemName);
        if (dName.empty()) dName = L"อุปกรณ์ช่อง #" + std::to_wstring(eng.stats.durability.slotIndex + 1);
        wchar_t dbuf[160];
        _snwprintf_s(dbuf, _countof(dbuf), _TRUNCATE, L"ความทนทานต่ำสุด: %d%% (%s %d/%d)",
            eng.stats.durability.lowestPct, dName.c_str(),
            eng.stats.durability.curDur, eng.stats.durability.maxDur);
        SetWindowTextW(lblDurDetail_, dbuf);
    } else {
        SetWindowTextW(lblDurDetail_, L"ความทนทานต่ำสุด: ยังไม่พบอุปกรณ์ที่มีค่าความทนทาน");
    }

    DWORD sec = eng.stats.sessionElapsedSec;
    DWORD hh = sec / 3600;
    DWORD mm = (sec % 3600) / 60;
    DWORD ss = sec % 60;
    std::wstring mGainStr = FormatNumber(eng.stats.moneyGained);
    std::wstring mHrStr   = FormatNumber(static_cast<int64_t>(eng.stats.moneyPerHr));
    std::wstring eGainStr = FormatNumber(static_cast<int64_t>(eng.stats.expGained));
    std::wstring eHrStr   = FormatNumber(static_cast<int64_t>(eng.stats.expPerHr));

    wchar_t stCard[320];
    _snwprintf_s(stCard, _countof(stCard), _TRUNCATE,
        L"เวลาทำงานรอบนี้: %02u:%02u:%02u\n"
        L"ฆ่ามอนสเตอร์: %d ตัว  (%.0f ตัว/ชม.)\n"
        L"เงินที่ได้สุทธิ: %s  (%s/ชม.)\n"
        L"EXP ที่ได้สุทธิ: %s  (%s/ชม.)",
        hh, mm, ss,
        eng.stats.kills, eng.stats.killsPerHr,
        mGainStr.c_str(), mHrStr.c_str(),
        eGainStr.c_str(), eHrStr.c_str());
    SetWindowTextW(lblStatsCard_, stCard);

    RECT topHdr = { 0, 0, PANEL_W, 158 };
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
    bool paused = eng.stats.paused || eng.stats.resting || eng.stats.warMapLocked;

    FillVertGrad(hdc, rc, COL_HDR_TOP, COL_BG_DEEP);
    DrawBorderRect(hdc, rc, eng.stats.pvpAlertActive ? COL_LED_ALERT : (on ? COL_LED_ON : COL_BORDER_CYAN));

    HPEN scanPen = CreatePen(PS_SOLID, 1, RGB(8, 22, 30));
    HPEN oldPen = static_cast<HPEN>(SelectObject(hdc, scanPen));
    for (int y = 2; y < rc.bottom - 2; y += 3) {
        MoveToEx(hdc, 2, y, nullptr);
        LineTo(hdc, rc.right - 2, y);
    }
    SelectObject(hdc, oldPen);
    DeleteObject(scanPen);

    RECT leftRc = { 2, 2, 88, rc.bottom - 2 };
    if (hudHoverPart_ == 1) {
        FillVertGrad(hdc, leftRc, RGB(32, 92, 108), RGB(18, 52, 64));
    }

    COLORREF ledCol = eng.stats.pvpAlertActive ? COL_LED_ALERT
                    : (on ? (paused ? COL_LED_PAUSE : COL_LED_ON) : COL_LED_OFF);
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

    HPEN divPen = CreatePen(PS_SOLID, 1, COL_BORDER_DIM);
    oldPen = static_cast<HPEN>(SelectObject(hdc, divPen));
    MoveToEx(hdc, 90, 4, nullptr);
    LineTo(hdc, 90, rc.bottom - 4);
    SelectObject(hdc, oldPen);
    DeleteObject(divPen);

    RECT rightRc = { 93, 3, rc.right - 3, rc.bottom - 3 };
    DrawBevelButton(hdc, rightRc, L"ตั้งค่า",
        (hudHoverPart_ == 2 || panelOpen_) ? RGB(44, 120, 138) : COL_BTN_TEAL_T,
        COL_BTN_TEAL_B, COL_BORDER_CYAN, COL_TEXT_MAIN, panelOpen_);
}

void BotUI::PaintPanel(HDC hdc, const RECT& rc) {
    const auto& eng = GetBotEngine();
    const auto& ps = eng.stats.lastPlayer;

    FillRect(hdc, &rc, brushBg_);
    DrawBorderRect(hdc, rc, COL_BORDER_CYAN);
    RECT innerFrame = { 1, 1, rc.right - 1, rc.bottom - 1 };
    DrawBorderRect(hdc, innerFrame, COL_BORDER_DIM);

    // Metallic Titlebar (0..30)
    RECT hdr = { 2, 2, rc.right - 2, 30 };
    FillVertGrad(hdc, hdr, COL_HDR_TOP, COL_HDR_BOT);
    COLORREF ledCol = eng.stats.pvpAlertActive ? COL_LED_ALERT
                    : (eng.stats.running ? (eng.stats.paused || eng.stats.resting ? COL_LED_PAUSE : COL_LED_ON) : COL_LED_OFF);
    HBRUSH ledBr = CreateSolidBrush(ledCol);
    HBRUSH oldBr = static_cast<HBRUSH>(SelectObject(hdc, ledBr));
    Ellipse(hdc, 11, 11, 21, 21);
    SelectObject(hdc, oldBr);
    DeleteObject(ledBr);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, COL_TEXT_MAIN);
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, fontTitle_));
    RECT titleRc = { 28, 2, rc.right - 36, 30 };
    DrawTextW(hdc, L"N-AGE 9.0 :: AUTO-BOT HELPER v2.0", -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldF);

    RECT closeRc = { rc.right - 28, 6, rc.right - 8, 25 };
    DrawBevelButton(hdc, closeRc, L"X", RGB(165, 42, 42), RGB(105, 18, 18), COL_BORDER_DIM, RGB(255, 235, 235), false);

    // Telemetry Card (36..126)
    RECT card = { 10, 36, rc.right - 10, 126 };
    FillRect(hdc, &card, brushCard_);
    DrawBorderRect(hdc, card, COL_BORDER_DIM);

    std::wstring charW = ps.name.empty() ? L"-" : AnsiToWideCP874(ps.name);
    wchar_t infoLine[128];
    _snwprintf_s(infoLine, _countof(infoLine), _TRUNCATE, L"%s  Lv.%d  |  X:%.0f  Z:%.0f", charW.c_str(), ps.level, ps.x, ps.z);
    oldF = static_cast<HFONT>(SelectObject(hdc, fontBold_));
    SetTextColor(hdc, COL_BORDER_CYAN);
    RECT infoRc = { 18, 41, rc.right - 110, 57 };
    DrawTextW(hdc, infoLine, -1, &infoRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Durability Badge (top-right inside telemetry card)
    wchar_t durBadge[48];
    COLORREF durCol = COL_TEXT_MUTED;
    if (eng.stats.durability.hasEquipped) {
        _snwprintf_s(durBadge, _countof(durBadge), _TRUNCATE, L"ทนทาน: %d%%", eng.stats.durability.lowestPct);
        durCol = (eng.stats.durability.lowestPct <= eng.config.durabilityMinPercent) ? COL_LED_ALERT
               : (eng.stats.durability.lowestPct <= 35 ? COL_LED_PAUSE : COL_LED_ON);
    } else {
        _snwprintf_s(durBadge, _countof(durBadge), _TRUNCATE, L"ทนทาน: -");
    }
    SelectObject(hdc, fontSmall_);
    SetTextColor(hdc, durCol);
    RECT durRc = { rc.right - 112, 41, rc.right - 18, 57 };
    DrawTextW(hdc, durBadge, -1, &durRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    // HP / SP / STM mini bars
    wchar_t hpTxt[48], spTxt[48], stmTxt[48];
    _snwprintf_s(hpTxt, _countof(hpTxt), _TRUNCATE, L"HP %d/%d", ps.hp, ps.maxHp);
    _snwprintf_s(spTxt, _countof(spTxt), _TRUNCATE, L"SP %d/%d", ps.sp, ps.maxSp);
    _snwprintf_s(stmTxt, _countof(stmTxt), _TRUNCATE, L"STM %d/%d", ps.stm, ps.maxStm);
    DrawProgressBar(hdc, { 18, 61, 138, 77 }, ps.hp, ps.maxHp, COL_HP_BAR, hpTxt, fontSmall_);
    DrawProgressBar(hdc, { 144, 61, 264, 77 }, ps.sp, ps.maxSp, COL_SP_BAR, spTxt, fontSmall_);
    DrawProgressBar(hdc, { 270, 61, rc.right - 18, 77 }, ps.stm, ps.maxStm, COL_STM_BAR, stmTxt, fontSmall_);

    // Live Status + Session Counters
    SelectObject(hdc, fontSmall_);
    COLORREF stCol = eng.stats.pvpAlertActive ? COL_LED_ALERT
                   : (eng.stats.bagFull || eng.stats.resting || eng.stats.warMapLocked ? COL_LED_PAUSE
                   : (eng.stats.running ? COL_LED_ON : COL_TEXT_MUTED));
    SetTextColor(hdc, stCol);
    RECT stRc = { 18, 82, rc.right - 18, 98 };
    std::wstring stLine = L"สถานะ: " + eng.stats.statusText;
    DrawTextW(hdc, stLine.c_str(), -1, &stRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SetTextColor(hdc, COL_TEXT_MAIN);
    std::wstring mShort = FormatNumber(eng.stats.moneyGained);
    std::wstring eShort = FormatNumber(static_cast<int64_t>(eng.stats.expGained));
    wchar_t cntLine[160];
    _snwprintf_s(cntLine, _countof(cntLine), _TRUNCATE, L"ฆ่า: %d  |  เก็บ: %d  |  เงิน+: %s  |  EXP+: %s",
        eng.stats.kills, eng.stats.lootCount, mShort.c_str(), eShort.c_str());
    RECT cntRc = { 18, 102, rc.right - 18, 118 };
    DrawTextW(hdc, cntLine, -1, &cntRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // 5 Tabs (132..158)
    const wchar_t* tabLabels[5] = { L"ล่ามอน", L"ปั๊มยา", L"บัพ/ตี้", L"เก็บของ", L"ป้องกัน/สถิติ" };
    int totalW = rc.right - 20;
    int tabW = totalW / 5;
    for (int t = 0; t < 5; ++t) {
        int left = 10 + t * tabW;
        int right = (t == 4) ? (rc.right - 10) : (left + tabW - 2);
        RECT trc = { left, 132, right, 158 };
        bool active = (t == activeTab_);
        DrawBevelButton(hdc, trc, tabLabels[t],
            active ? RGB(38, 114, 130) : RGB(18, 44, 56),
            active ? RGB(20, 62, 74)   : RGB(12, 28, 36),
            active ? COL_BORDER_CYAN   : COL_BORDER_DIM,
            active ? RGB(255, 255, 255) : COL_TEXT_MUTED, false);
    }

    // Tab Content Frame (158..478)
    RECT body = { 10, 158, rc.right - 10, PANEL_H - 72 };
    FillRect(hdc, &body, brushCard_);
    DrawBorderRect(hdc, body, COL_BORDER_DIM);

    // Static section labels painted directly onto tab body
    SelectObject(hdc, fontMain_);
    SetTextColor(hdc, COL_TEXT_MUTED);
    int ty = 164;

    if (activeTab_ == 0) {
        RECT mr = { 274, ty + 87, 304, ty + 106 };
        DrawTextW(hdc, L"เมตร", -1, &mr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT s1 = { 20, ty + 140, 276, ty + 158 };
        DrawTextW(hdc, L"กรองชื่อมอนสเตอร์ (คั่นชื่อด้วยเครื่องหมาย ,):", -1, &s1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT s2 = { 20, ty + 194, 386, ty + 212 };
        DrawTextW(hdc, L"ใช้สกิลโจมตีอัตโนมัติ (F1-F5) และหน่วงเวลา (ms):", -1, &s2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT ms = { 360, ty + 216, 388, ty + 236 };
        DrawTextW(hdc, L"ms", -1, &ms, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else if (activeTab_ == 1) {
        RECT s1 = { 20, ty + 116, 208, ty + 136 };
        DrawTextW(hdc, L"หน่วงเวลาปั๊มยา (มิลลิวินาที):", -1, &s1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        HPEN sep = CreatePen(PS_SOLID, 1, COL_BORDER_DIM);
        HPEN oldP = static_cast<HPEN>(SelectObject(hdc, sep));
        MoveToEx(hdc, 20, ty + 180, nullptr);
        LineTo(hdc, rc.right - 20, ty + 180);
        SelectObject(hdc, oldP);
        DeleteObject(sep);

        RECT rh = { 20, ty + 225, 74, ty + 245 };
        DrawTextW(hdc, L"พัก HP<=", -1, &rh, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT rs = { 118, ty + 225, 172, ty + 245 };
        DrawTextW(hdc, L"%  SP<=", -1, &rs, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT rr = { 216, ty + 225, 296, ty + 245 };
        DrawTextW(hdc, L"%  ลุยต่อ>=", -1, &rr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT rp = { 342, ty + 225, 370, ty + 245 };
        DrawTextW(hdc, L"%", -1, &rp, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        SelectObject(hdc, fontSmall_);
        RECT note = { 20, ty + 258, 384, ty + 298 };
        DrawTextW(hdc, L"หมายเหตุ: วางยา HP/SP/STM ไว้ที่ช่องคีย์ลัด 1-4 ของเกม\nAuto-Rest จะหยุดล่าชั่วคราวเพื่อพักฟื้นจนกว่า HP/SP จะถึงเกณฑ์ที่ตั้งไว้", -1, &note, DT_LEFT | DT_WORDBREAK);
    } else if (activeTab_ == 2) {
        for (int i = 0; i < 3; ++i) {
            int ry = ty + 12 + i * 38;
            RECT su = { 306, ry, 366, ry + 20 };
            DrawTextW(hdc, L"วินาที", -1, &su, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }

        HPEN sep = CreatePen(PS_SOLID, 1, COL_BORDER_DIM);
        HPEN oldP = static_cast<HPEN>(SelectObject(hdc, sep));
        MoveToEx(hdc, 20, ty + 174, nullptr);
        LineTo(hdc, rc.right - 20, ty + 174);
        SelectObject(hdc, oldP);
        DeleteObject(sep);

        RECT ps1 = { 20, ty + 222, 94, ty + 242 };
        DrawTextW(hdc, L"สกิลช่วยตี้:", -1, &ps1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT ps2 = { 218, ty + 222, 252, ty + 242 };
        DrawTextW(hdc, L"ทุกๆ", -1, &ps2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT ps3 = { 310, ty + 222, 366, ty + 242 };
        DrawTextW(hdc, L"วินาที", -1, &ps3, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else if (activeTab_ == 3) {
        RECT s1 = { 230, ty + 58, 290, ty + 78 };
        DrawTextW(hdc, L"ระยะ(m):", -1, &s1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT s2 = { 20, ty + 86, 384, ty + 104 };
        DrawTextW(hdc, L"กรองไอเท็มที่ต้องการเก็บ (ใส่ชื่อคั่นด้วย ,):", -1, &s2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else if (activeTab_ == 4) {
        RECT sc = { 18, ty + 170, rc.right - 18, ty + 302 };
        FillRect(hdc, &sc, brushEdit_);
        DrawBorderRect(hdc, sc, COL_BORDER_DIM);

        SelectObject(hdc, fontBold_);
        SetTextColor(hdc, COL_BORDER_CYAN);
        RECT stTitle = { 26, ty + 174, rc.right - 26, ty + 192 };
        DrawTextW(hdc, L"สรุปสถิติการฟาร์ม (Session Farm Tracker)", -1, &stTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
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
        if (self->hudDragging_) {
            POINT pt;
            GetCursorPos(&pt);
            int dx = pt.x - self->hudDragStartScreen_.x;
            int dy = pt.y - self->hudDragStartScreen_.y;
            auto& cfg = GetBotEngine().config;
            cfg.hudOffsetX = std::max(0, self->hudDragStartOffX_ + dx);
            cfg.hudOffsetY = std::max(0, self->hudDragStartOffY_ + dy);
            self->UpdateHudPosition();
            return 0;
        }
        int x = LOWORD(lp);
        int part = (x < 90) ? 1 : 2;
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
    case WM_RBUTTONDOWN: {
        self->hudDragging_ = true;
        SetCapture(hwnd);
        GetCursorPos(&self->hudDragStartScreen_);
        RECT wr = {};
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
            GetBotEngine().SaveConfig();
        }
        return 0;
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
        HWND ctrl = reinterpret_cast<HWND>(lp);
        SetTextColor(hdc, COL_TEXT_MAIN);
        if (ctrl == self->lblStatsCard_) {
            SetBkColor(hdc, COL_BG_EDIT);
            return reinterpret_cast<LRESULT>(self->brushEdit_);
        }
        SetBkColor(hdc, COL_BG_CARD);
        return reinterpret_cast<LRESULT>(self->brushCard_);
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetTextColor(hdc, COL_TEXT_MAIN);
        SetBkColor(hdc, COL_BG_EDIT);
        return reinterpret_cast<LRESULT>(self->brushEdit_);
    }

    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        bool pressed = (dis->itemState & ODS_SELECTED) != 0;
        if (dis->CtlID == ID_BTN_START_STOP) {
            bool running = GetBotEngine().IsRunning();
            self->DrawBevelButton(dis->hDC, dis->rcItem,
                running ? L"หยุดบอท (F9)" : L"เริ่มบอท (F9)",
                running ? COL_BTN_STOP_T : COL_BTN_START_T,
                running ? COL_BTN_STOP_B : COL_BTN_START_B,
                running ? RGB(255, 110, 110) : RGB(255, 198, 102),
                RGB(255, 255, 255), pressed);
            return TRUE;
        }
        if (dis->CtlID == ID_BTN_SAVE || dis->CtlID == ID_BTN_SET_ANCHOR ||
            dis->CtlID == ID_BTN_TEST_BUFF || dis->CtlID == ID_BTN_PRESET_FULL ||
            dis->CtlID == ID_BTN_PRESET_ASST || dis->CtlID == ID_BTN_SCAN_MONS ||
            dis->CtlID == ID_BTN_RESET_STATS) {
            wchar_t txt[64] = {};
            GetWindowTextW(dis->hwndItem, txt, 63);
            COLORREF top = (dis->CtlID == ID_BTN_PRESET_FULL) ? RGB(28, 112, 92) : COL_BTN_TEAL_T;
            COLORREF bot = (dis->CtlID == ID_BTN_PRESET_FULL) ? RGB(16, 62, 52)  : COL_BTN_TEAL_B;
            self->DrawBevelButton(dis->hDC, dis->rcItem, txt, top, bot, COL_BORDER_CYAN, COL_TEXT_MAIN, pressed);
            return TRUE;
        }
        break;
    }

    case WM_LBUTTONDOWN: {
        int x = LOWORD(lp);
        int y = HIWORD(lp);
        RECT rc;
        GetClientRect(hwnd, &rc);

        // Close [X] button
        if (y >= 4 && y <= 28 && x >= rc.right - 30 && x <= rc.right - 6) {
            self->TogglePanel();
            return 0;
        }
        // Drag titlebar
        if (y >= 0 && y <= 30) {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        }
        // 5-Tab Bar (y 132..158)
        if (y >= 132 && y <= 158 && x >= 10 && x <= rc.right - 10) {
            int tabW = (rc.right - 20) / 5;
            int idx = (x - 10) / tabW;
            if (idx >= 0 && idx < 5) {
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
            self->RefreshLiveReadout();
            return 0;
        }
        if (id == ID_BTN_TEST_BUFF && code == BN_CLICKED) {
            self->ApplyControlsToConfig();
            GetBotEngine().ForceCastBuffsNow();
            self->RefreshFromEngine();
            return 0;
        }
        if (id == ID_BTN_PRESET_FULL && code == BN_CLICKED) {
            GetBotEngine().ApplyPresetFullFarm();
            self->SyncControlsFromConfig();
            GetBotEngine().stats.statusText = L"ใช้พรีเซ็ต: ฟาร์มเต็มระบบ";
            self->RefreshFromEngine();
            return 0;
        }
        if (id == ID_BTN_PRESET_ASST && code == BN_CLICKED) {
            GetBotEngine().ApplyPresetManualAssist();
            self->SyncControlsFromConfig();
            GetBotEngine().stats.statusText = L"ใช้พรีเซ็ต: ช่วยเล่นมือ (ปั๊มยา/บัพ/เก็บของ)";
            self->RefreshFromEngine();
            return 0;
        }
        if (id == ID_BTN_SCAN_MONS && code == BN_CLICKED) {
            std::string found = GetBotEngine().CaptureNearbyMonsterNames();
            if (!found.empty()) {
                SetEditAnsi(self->edtMonFilterList_, found);
                self->ApplyControlsToConfig();
                GetBotEngine().stats.statusText = L"ดึงรายชื่อมอนรอบตัวสำเร็จ";
            } else {
                GetBotEngine().stats.statusText = L"ไม่พบมอนสเตอร์ในระยะใกล้";
            }
            self->RefreshFromEngine();
            return 0;
        }
        if (id == ID_BTN_RESET_STATS && code == BN_CLICKED) {
            GetBotEngine().ResetSessionStats();
            self->RefreshFromEngine();
            return 0;
        }
        if (code == BN_CLICKED || code == CBN_SELCHANGE || code == EN_CHANGE) {
            self->ApplyControlsToConfig();
            return 0;
        }
        break;
    }

    case WM_KEYDOWN:
        if (wp == VK_F9) {
            GetBotEngine().Toggle();
            self->RefreshFromEngine();
            return 0;
        }
        if (wp == VK_HOME || wp == VK_ESCAPE) {
            self->TogglePanel();
            return 0;
        }
        break;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace nage
