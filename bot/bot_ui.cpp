#include "bot_ui.h"
#include "bot_engine.h"
#include "game_api.h"
#include "shop_ui.h"
#include "stack_mover.h"
#include "client_i18n.h"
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

// 90s Classic N-Age 9.0 Upgraded Palette (brushed khaki-olive, champagne brass, 3D bevels)
constexpr COLORREF COL_FRAME_OUTER  = RGB(24, 20, 12);     // Crisp dark bronze outer outline
constexpr COLORREF COL_FRAME_HI     = RGB(226, 206, 144);  // Champagne-gold 3D bevel highlight
constexpr COLORREF COL_FRAME_TOP    = RGB(144, 128, 82);   // Brushed khaki-olive metallic top
constexpr COLORREF COL_FRAME_BOT    = RGB(102, 90, 56);    // Brushed khaki-olive metallic bottom
constexpr COLORREF COL_FRAME_SHAD   = RGB(58, 49, 28);     // Deep bronze 3D bevel shadow
constexpr COLORREF COL_BG_DEEP      = RGB(32, 27, 18);     // Recessed dark espresso-olive cavity
constexpr COLORREF COL_BG_CARD      = RGB(46, 44, 32);     // Dark olive-charcoal card
constexpr COLORREF COL_BG_EDIT      = RGB(22, 20, 15);     // Sunken CRT-dark olive well
constexpr COLORREF COL_HDR_TOP      = RGB(60, 68, 50);     // Classic N-Age dark olive-green title strip
constexpr COLORREF COL_HDR_BOT      = RGB(36, 42, 30);     // Title strip bottom
constexpr COLORREF COL_BORDER_GOLD  = RGB(214, 188, 108);  // Warm champagne-gold accent rim
constexpr COLORREF COL_BORDER_DIM   = RGB(116, 104, 68);   // Olive-bronze panel rim
constexpr COLORREF COL_BORDER_DARK  = RGB(16, 14, 10);     // Sunken inner dark outline
constexpr COLORREF COL_TEXT_MAIN    = RGB(250, 244, 224);  // Warm ivory primary text
constexpr COLORREF COL_TEXT_GOLD    = RGB(252, 220, 118);  // Warm gold accent text
constexpr COLORREF COL_TEXT_MUTED   = RGB(196, 186, 150);  // Warm khaki-cream muted text
constexpr COLORREF COL_LED_ON       = RGB(84, 238, 122);   // Vivid classic active green LED
constexpr COLORREF COL_LED_PAUSE    = RGB(252, 198, 62);   // Classic amber pause/rest LED
constexpr COLORREF COL_LED_ALERT    = RGB(248, 86, 78);    // Classic alert red LED
constexpr COLORREF COL_LED_OFF      = RGB(118, 114, 92);   // Inactive muted olive LED
constexpr COLORREF COL_BTN_START_T  = RGB(218, 158, 44);   // Champagne-amber start top
constexpr COLORREF COL_BTN_START_B  = RGB(148, 92, 18);    // Bronze-amber start bottom
constexpr COLORREF COL_BTN_STOP_T   = RGB(192, 54, 46);    // Classic crimson stop top
constexpr COLORREF COL_BTN_STOP_B   = RGB(118, 26, 22);    // Deep crimson stop bottom
constexpr COLORREF COL_BTN_OLIVE_T  = RGB(124, 114, 74);   // Brushed khaki-olive button top
constexpr COLORREF COL_BTN_OLIVE_B  = RGB(78, 72, 46);     // Brushed khaki-olive button bottom
constexpr COLORREF COL_BTN_GREEN_T  = RGB(88, 136, 68);    // Classic moss-olive preset top
constexpr COLORREF COL_BTN_GREEN_B  = RGB(52, 86, 40);     // Classic moss-olive preset bottom
constexpr COLORREF COL_HP_BAR       = RGB(224, 44, 48);    // Classic vivid HP crimson
constexpr COLORREF COL_SP_BAR       = RGB(42, 134, 232);   // Classic vivid SP cobalt blue
constexpr COLORREF COL_STM_BAR      = RGB(56, 192, 74);    // Classic vivid STM emerald

constexpr int HUD_W   = 152;
constexpr int HUD_H   = 32;
constexpr int INFO_HUD_W = 436;
constexpr int INFO_HUD_H = 26;
constexpr int PANEL_W = 388;
constexpr int PANEL_H = 492;

enum CtrlId {
    ID_BTN_START_STOP   = 1001,
    ID_BTN_SAVE         = 1002,
    ID_BTN_SET_ANCHOR   = 1003,
    ID_BTN_TEST_BUFF    = 1004,
    ID_BTN_PRESET_FULL  = 1005,
    ID_BTN_PRESET_ASST  = 1006,
    ID_BTN_SCAN_MONS    = 1007,
    ID_BTN_RESET_STATS  = 1008,

    ID_TOG_HUNT         = 1101,
    ID_TOG_ANCHOR       = 1102,
    ID_TOG_RET_ANCHOR   = 1103,
    ID_TOG_POT_ALL      = 1104,
    ID_TOG_BUFF_ALL     = 1105,
    ID_TOG_LOOT_MAIN    = 1106,

    ID_TOG_SKILL_BASE   = 1110, // +0..4 (F1..F5)
    ID_TOG_SKILL_ONLY   = 1115,

    ID_TOG_HP           = 1120,
    ID_TOG_SP           = 1121,
    ID_TOG_STM          = 1122,
    ID_TOG_SAFESTOP     = 1123,
    ID_TOG_REST_MAIN    = 1124,
    ID_TOG_REST_TAB1    = 1125,

    ID_TOG_BUFF_BASE    = 1130, // +0..2
    ID_TOG_PARTY        = 1135,

    ID_TOG_LOOT_TAB2    = 1140,
    ID_TOG_LOOT_MONEY   = 1141,
    ID_TOG_LOOT_ITEMS   = 1142,
    ID_TOG_WALK_LOOT    = 1143,

    ID_TOG_DUR_GUARD    = 1150,
    ID_TOG_ANTI_KS      = 1151,
    ID_TOG_PVP_ALERT    = 1152,
    ID_TOG_PVP_STOP     = 1153,
    ID_TOG_BLOCK_WAR    = 1154,

    ID_TOG_REDUCE_FX    = 1160,
    ID_TOG_LOCK_CAM     = 1161,
    ID_TOG_INFO_HUD     = 1162,
    ID_TOG_HUD_MOVE     = 1163,

    ID_LST_DROPS        = 1170,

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

void Draw3DBevelFrame(HDC hdc, const RECT& rc, COLORREF topLeft, COLORREF botRight) {
    HPEN pTL = CreatePen(PS_SOLID, 1, topLeft);
    HPEN pBR = CreatePen(PS_SOLID, 1, botRight);
    HPEN old = static_cast<HPEN>(SelectObject(hdc, pTL));
    MoveToEx(hdc, rc.left, rc.bottom - 1, nullptr);
    LineTo(hdc, rc.left, rc.top);
    LineTo(hdc, rc.right, rc.top);
    SelectObject(hdc, pBR);
    MoveToEx(hdc, rc.right - 1, rc.top + 1, nullptr);
    LineTo(hdc, rc.right - 1, rc.bottom - 1);
    LineTo(hdc, rc.left, rc.bottom - 1);
    SelectObject(hdc, old);
    DeleteObject(pTL);
    DeleteObject(pBR);
}

void DrawBrassRivet(HDC hdc, int cx, int cy) {
    // 90s Classic 3D metallic brass corner rivet
    HBRUSH body = CreateSolidBrush(RGB(184, 156, 86));
    HPEN ring = CreatePen(PS_SOLID, 1, RGB(42, 34, 18));
    HBRUSH oldBr = static_cast<HBRUSH>(SelectObject(hdc, body));
    HPEN oldPen = static_cast<HPEN>(SelectObject(hdc, ring));
    Ellipse(hdc, cx - 3, cy - 3, cx + 3, cy + 3);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(body);
    DeleteObject(ring);
    SetPixelV(hdc, cx - 1, cy - 1, RGB(246, 228, 168));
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
        COLORREF topC = RGB(
            std::min(255, GetRValue(barCol) + 38),
            std::min(255, GetGValue(barCol) + 38),
            std::min(255, GetBValue(barCol) + 38));
        COLORREF botC = RGB(
            std::max(0, GetRValue(barCol) - 42),
            std::max(0, GetGValue(barCol) - 42),
            std::max(0, GetBValue(barCol) - 42));
        RECT fill = { rc.left + 1, rc.top + 1, rc.left + 1 + fillW, rc.bottom - 1 };
        FillVertGrad(hdc, fill, topC, botC);
    }
    Draw3DBevelFrame(hdc, rc, COL_BORDER_DARK, COL_BORDER_DIM);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 252, 240));
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, font));
    RECT trc = rc;
    DrawTextW(hdc, label, -1, &trc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldF);
}

constexpr int MAX_LIST_CHARS = 480; // the .ini reader takes 511
constexpr DWORD AUTOSAVE_DELAY_MS = 1500;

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
    wchar_t buf[MAX_LIST_CHARS + 1] = {};
    GetWindowTextW(hwnd, buf, MAX_LIST_CHARS + 1);
    for (wchar_t& c : buf) { // full-width separators from a Chinese keyboard
        if (c == 0xFF0C || c == 0x3001 || c == 0xFF1B) c = L',';
    }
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
    const ClientLang lang = GetClientLang();
    const DWORD uiCharset = (lang == ClientLang::Zh) ? GB2312_CHARSET : (lang == ClientLang::En ? ANSI_CHARSET : THAI_CHARSET);
    const wchar_t* uiFace = (lang == ClientLang::Zh) ? L"Microsoft YaHei UI" : L"Tahoma";
    fontMain_  = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, uiCharset, 0, 0, CLEARTYPE_QUALITY, 0, uiFace);
    fontBold_  = CreateFontW(-13, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, uiCharset, 0, 0, CLEARTYPE_QUALITY, 0, uiFace);
    fontSmall_ = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, uiCharset, 0, 0, CLEARTYPE_QUALITY, 0, uiFace);
    fontTitle_ = CreateFontW(-14, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, uiCharset, 0, 0, CLEARTYPE_QUALITY, 0, uiFace);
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
    CreateInfoHudWindow();
    CreatePanelWindow();
    initialized_ = (hudHwnd_ != nullptr && infoHudHwnd_ != nullptr && panelHwnd_ != nullptr);
    BotLog("BotUI v3.4::Init complete hud=%p infoHud=%p panel=%p owner=%p",
        hudHwnd_, infoHudHwnd_, panelHwnd_, gameHwnd_);
    return initialized_;
}

void BotUI::Shutdown() {
    if (!initialized_) return;
    FlushConfig();
    RestoreGameCursor();
    panelDragging_ = false;
    hudDragging_ = false;
    infoHudDragging_ = false;
    initialized_ = false;
    if (panelHwnd_ && IsWindow(panelHwnd_)) {
        DestroyWindow(panelHwnd_);
        panelHwnd_ = nullptr;
    }
    if (infoHudHwnd_ && IsWindow(infoHudHwnd_)) {
        DestroyWindow(infoHudHwnd_);
        infoHudHwnd_ = nullptr;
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

void BotUI::CreateInfoHudWindow() {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = InfoHudWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
    wc.lpszClassName = L"Nage9TopRightInfoHudClass";
    RegisterClassW(&wc);

    infoHudHwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        wc.lpszClassName,
        L"NageInfoHUD",
        WS_POPUP,
        0, 0, INFO_HUD_W, INFO_HUD_H,
        gameHwnd_,
        nullptr,
        wc.hInstance,
        this);
    if (infoHudHwnd_) {
        SetLayeredWindowAttributes(infoHudHwnd_, 0, 224, LWA_ALPHA);
    }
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
        L"N-STATION • AUTO-BOT v3.3",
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
    btnStartStop_ = makeCtrl(L"BUTTON", nage::Tr(L"เริ่มบอท (F9)", L"Start Bot (F9)", L"启动挂机 (F9)"), WS_VISIBLE | BS_OWNERDRAW, 14, PANEL_H - 62, 242, 32, ID_BTN_START_STOP);
    btnSave_      = makeCtrl(L"BUTTON", nage::Tr(L"บันทึก", L"Save", L"保存"),       WS_VISIBLE | BS_OWNERDRAW, 264, PANEL_H - 62, 110, 32, ID_BTN_SAVE);

    int ty = 148; // Top of tab content area (body is 140..422 -> 282px tall)

    // ===== TAB 0: หลัก (Quick Toggles & Presets) =====
    btnPresetFull_   = makeCtrl(L"BUTTON", nage::Tr(L"ฟาร์มเต็มระบบ", L"Full Auto Farm", L"全自动挂机"), BS_OWNERDRAW, 20, ty + 4, 170, 26, ID_BTN_PRESET_FULL);
    btnPresetAssist_ = makeCtrl(L"BUTTON", nage::Tr(L"ช่วยเล่นมือ", L"Manual Assist", L"手动辅助"),   BS_OWNERDRAW, 198, ty + 4, 170, 26, ID_BTN_PRESET_ASST);

    // 2x3 Toggle Pill Grid (w=112, h=28, x=20, 138, 256)
    chkHuntEnable_   = makeCtrl(L"BUTTON", nage::Tr(L"ล่ามอน", L"Auto Hunt", L"自动打怪"),   BS_OWNERDRAW, 20,  ty + 38, 112, 28, ID_TOG_HUNT);
    chkLootEnable_   = makeCtrl(L"BUTTON", nage::Tr(L"ระบบเก็บ", L"Auto Loot", L"自动拾取"),  BS_OWNERDRAW, 138, ty + 38, 112, 28, ID_TOG_LOOT_MAIN);
    btnQuickPot_     = makeCtrl(L"BUTTON", nage::Tr(L"ปั๊มยา", L"Auto Pot", L"自动吃药"),   BS_OWNERDRAW, 256, ty + 38, 112, 28, ID_TOG_POT_ALL);
    chkAutoRest_     = makeCtrl(L"BUTTON", nage::Tr(L"พักฟื้น", L"Auto Rest", L"自动休息"),  BS_OWNERDRAW, 20,  ty + 72, 112, 28, ID_TOG_REST_MAIN);
    btnQuickBuff_    = makeCtrl(L"BUTTON", nage::Tr(L"บัพ / ตี้", L"Buff / Party", L"增益 / 组队"), BS_OWNERDRAW, 138, ty + 72, 112, 28, ID_TOG_BUFF_ALL);
    chkUseAnchor_    = makeCtrl(L"BUTTON", nage::Tr(L"ล็อกจุด", L"Lock Spot", L"锁定挂机点"),  BS_OWNERDRAW, 256, ty + 72, 112, 28, ID_TOG_ANCHOR);

    // Anchor row
    btnSetAnchor_    = makeCtrl(L"BUTTON", nage::Tr(L"ตั้งจุดที่นี่", L"Set Spot", L"设为挂机点"), BS_OWNERDRAW, 20, ty + 108, 88, 26, ID_BTN_SET_ANCHOR);
    lblAnchorCoord_  = makeCtrl(L"STATIC", L"(0, 0)", SS_LEFT, 114, ty + 111, 86, 20, 0);
    edtAnchorRadius_ = makeCtrl(L"EDIT",   L"45", WS_BORDER | ES_NUMBER | ES_CENTER, 204, ty + 110, 40, 22, ID_EDT_BASE + 1);
    chkReturnAnchor_ = makeCtrl(L"BUTTON", nage::Tr(L"กลับจุด", L"Return Spot", L"返回挂机点"), BS_OWNERDRAW, 266, ty + 108, 102, 26, ID_TOG_RET_ANCHOR);

    // Attack Skills Toggle Row (F1..F5 pills)
    chkSkillOnly_ = makeCtrl(L"BUTTON", nage::Tr(L"สกิลต่อเนื่อง", L"Auto Skill", L"连续技能"), BS_OWNERDRAW, 250, ty + 136, 118, 20, ID_TOG_SKILL_ONLY);
    const wchar_t* fNames[5] = { L"F1", L"F2", L"F3", L"F4", L"F5" };
    for (int i = 0; i < 5; ++i) {
        chkSkillF_[i] = makeCtrl(L"BUTTON", fNames[i], BS_OWNERDRAW, 20 + i * 52, ty + 158, 48, 26, ID_TOG_SKILL_BASE + i);
    }
    edtSkillInterval_ = makeCtrl(L"EDIT", L"2200", WS_BORDER | ES_NUMBER | ES_CENTER, 286, ty + 160, 56, 22, ID_EDT_BASE + 2);

    // 1-line Target Strip
    lblHuntSummary_   = makeCtrl(L"STATIC", nage::Tr(L"เป้า: -  •  มอน 0  •  ของ 0", L"Target: -  •  Mob 0  •  Drop 0", L"目标: -  •  怪物 0  •  掉落 0"), SS_LEFT | SS_ENDELLIPSIS, 20, ty + 192, 348, 20, 0);

    // Display & Native HUD Move Pills (4 compact glass toggles across x=20..368)
    chkReduceEffects_ = makeCtrl(L"BUTTON", nage::Tr(L"ลด Effect", L"Low FX", L"减弱特效"), BS_OWNERDRAW, 20,  ty + 226, 84, 28, ID_TOG_REDUCE_FX);
    chkLockCamera_    = makeCtrl(L"BUTTON", nage::Tr(L"ล็อกกล้อง", L"Lock Cam", L"锁定视角"), BS_OWNERDRAW, 108, ty + 226, 84, 28, ID_TOG_LOCK_CAM);
    chkShowInfoHud_   = makeCtrl(L"BUTTON", nage::Tr(L"แถบ FPS", L"FPS Bar", L"FPS 栏"),   BS_OWNERDRAW, 196, ty + 226, 84, 28, ID_TOG_INFO_HUD);
    chkHudMoveMode_   = makeCtrl(L"BUTTON", nage::Tr(L"ย้าย HUD", L"Move HUD", L"移动 HUD"),  BS_OWNERDRAW, 284, ty + 226, 84, 28, ID_TOG_HUD_MOVE);

    // ===== TAB 1: ยา / บัพ (Potions, Rest, Buffs & Party) =====
    chkHpPot_  = makeCtrl(L"BUTTON", L"HP", BS_OWNERDRAW, 20, ty + 4, 74, 24, ID_TOG_HP);
    edtHpPct_  = makeCtrl(L"EDIT",   L"65", WS_BORDER | ES_NUMBER | ES_CENTER, 110, ty + 5, 38, 22, ID_EDT_BASE + 10);
    cmbHpSlot_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 166, ty + 4, 202, 120, ID_CMB_BASE + 1);

    chkSpPot_  = makeCtrl(L"BUTTON", L"SP", BS_OWNERDRAW, 20, ty + 34, 74, 24, ID_TOG_SP);
    edtSpPct_  = makeCtrl(L"EDIT",   L"40", WS_BORDER | ES_NUMBER | ES_CENTER, 110, ty + 35, 38, 22, ID_EDT_BASE + 11);
    cmbSpSlot_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 166, ty + 34, 202, 120, ID_CMB_BASE + 2);

    chkStmPot_  = makeCtrl(L"BUTTON", L"STM", BS_OWNERDRAW, 20, ty + 64, 74, 24, ID_TOG_STM);
    edtStmPct_  = makeCtrl(L"EDIT",   L"30", WS_BORDER | ES_NUMBER | ES_CENTER, 110, ty + 65, 38, 22, ID_EDT_BASE + 12);
    cmbStmSlot_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 166, ty + 64, 202, 120, ID_CMB_BASE + 3);

    edtPotCooldown_ = makeCtrl(L"EDIT", L"950", WS_BORDER | ES_NUMBER | ES_CENTER, 42, ty + 97, 48, 22, ID_EDT_BASE + 13);
    chkSafeStop_    = makeCtrl(L"BUTTON", nage::Tr(L"หยุดฉุกเฉิน", L"Safe Stop", L"安全停机"), BS_OWNERDRAW, 122, ty + 96, 118, 24, ID_TOG_SAFESTOP);
    edtSafeStopPct_ = makeCtrl(L"EDIT", L"18", WS_BORDER | ES_NUMBER | ES_CENTER, 256, ty + 97, 38, 22, ID_EDT_BASE + 14);

    chkAutoRest2_   = makeCtrl(L"BUTTON", nage::Tr(L"พักฟื้น", L"Rest", L"休息"), BS_OWNERDRAW, 20, ty + 124, 74, 24, ID_TOG_REST_TAB1);
    edtRestHp_      = makeCtrl(L"EDIT", L"35", WS_BORDER | ES_NUMBER | ES_CENTER, 120, ty + 125, 34, 22, ID_EDT_BASE + 15);
    edtRestSp_      = makeCtrl(L"EDIT", L"20", WS_BORDER | ES_NUMBER | ES_CENTER, 180, ty + 125, 34, 22, ID_EDT_BASE + 16);
    edtRestResume_  = makeCtrl(L"EDIT", L"85", WS_BORDER | ES_NUMBER | ES_CENTER, 244, ty + 125, 36, 22, ID_EDT_BASE + 17);

    const wchar_t* skillSlotLabels[10] = {
        nage::Tr(L"หน้า1: F1", L"P1: F1", L"页1: F1"),
        nage::Tr(L"หน้า1: F2", L"P1: F2", L"页1: F2"),
        nage::Tr(L"หน้า1: F3", L"P1: F3", L"页1: F3"),
        nage::Tr(L"หน้า1: F4", L"P1: F4", L"页1: F4"),
        nage::Tr(L"หน้า1: F5", L"P1: F5", L"页1: F5"),
        nage::Tr(L"หน้า2: F1", L"P2: F1", L"页2: F1"),
        nage::Tr(L"หน้า2: F2", L"P2: F2", L"页2: F2"),
        nage::Tr(L"หน้า2: F3", L"P2: F3", L"页2: F3"),
        nage::Tr(L"หน้า2: F4", L"P2: F4", L"页2: F4"),
        nage::Tr(L"หน้า2: F5", L"P2: F5", L"页2: F5")
    };
    for (int i = 0; i < 3; ++i) {
        int ry = ty + 160 + i * 26;
        wchar_t lbl[16];
        _snwprintf_s(lbl, _countof(lbl), _TRUNCATE, nage::Tr(L"บัพ %d", L"Buff %d", L"增益 %d"), i + 1);
        chkBuff_[i]     = makeCtrl(L"BUTTON", lbl, BS_OWNERDRAW, 20, ry, 72, 22, ID_TOG_BUFF_BASE + i);
        cmbBuffSlot_[i] = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 98, ry - 1, 104, 140, ID_CMB_BASE + 10 + i);
        for (int s = 0; s < 10; ++s) {
            SendMessageW(cmbBuffSlot_[i], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(skillSlotLabels[s]));
        }
        edtBuffSec_[i]  = makeCtrl(L"EDIT", L"120", WS_BORDER | ES_NUMBER | ES_CENTER, 208, ry, 44, 22, ID_EDT_BASE + 20 + i);
    }
    btnTestBuff_ = makeCtrl(L"BUTTON", nage::Tr(L"กดบัพเลย", L"Cast Buff", L"立即增益"), BS_OWNERDRAW, 276, ty + 160, 92, 48, ID_BTN_TEST_BUFF);
    lblPartyStatus_ = makeCtrl(L"STATIC", nage::Tr(L"ตี้: 0 | 0", L"Party: 0 | 0", L"组队: 0 | 0"), SS_CENTER, 276, ty + 214, 92, 20, 0);

    chkPartyAssist_ = makeCtrl(L"BUTTON", nage::Tr(L"ช่วยตี้", L"Party", L"助队"), BS_OWNERDRAW, 20, ty + 240, 72, 24, ID_TOG_PARTY);
    cmbPartySlot_   = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 98, ty + 240, 104, 140, ID_CMB_BASE + 15);
    for (int s = 0; s < 10; ++s) {
        SendMessageW(cmbPartySlot_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(skillSlotLabels[s]));
    }
    edtPartySec_    = makeCtrl(L"EDIT", L"15", WS_BORDER | ES_NUMBER | ES_CENTER, 208, ty + 241, 44, 22, ID_EDT_BASE + 25);

    // ===== TAB 2: กรอง (Monster & Loot Filter + Live Drops) =====
    btnScanMonNames_  = makeCtrl(L"BUTTON", nage::Tr(L"ดึงมอนรอบตัว", L"Scan Mobs", L"扫描怪物"), BS_OWNERDRAW, 274, ty + 2, 94, 22, ID_BTN_SCAN_MONS);
    cmbMonFilterMode_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 20, ty + 28, 112, 110, ID_CMB_BASE + 20);
    SendMessageW(cmbMonFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(nage::Tr(L"ตีทุกตัว", L"All Mobs", L"攻击全部")));
    SendMessageW(cmbMonFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(nage::Tr(L"ตีเฉพาะชื่อ", L"Only Listed", L"仅打指定")));
    SendMessageW(cmbMonFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(nage::Tr(L"ข้ามชื่อนี้", L"Skip Listed", L"跳过指定")));
    edtMonFilterList_ = makeCtrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 138, ty + 29, 230, 22, ID_EDT_BASE + 40);

    chkLootEnable2_ = makeCtrl(L"BUTTON", nage::Tr(L"ระบบเก็บ", L"Auto Loot", L"自动拾取"),  BS_OWNERDRAW, 20,  ty + 64, 112, 26, ID_TOG_LOOT_TAB2);
    chkLootMoney_   = makeCtrl(L"BUTTON", nage::Tr(L"เก็บเงิน", L"Loot Money", L"拾取金币"),  BS_OWNERDRAW, 138, ty + 64, 112, 26, ID_TOG_LOOT_MONEY);
    chkLootItems_   = makeCtrl(L"BUTTON", nage::Tr(L"เก็บไอเทม", L"Loot Items", L"拾取物品"), BS_OWNERDRAW, 256, ty + 64, 112, 26, ID_TOG_LOOT_ITEMS);

    chkWalkToLoot_  = makeCtrl(L"BUTTON", nage::Tr(L"เดินเก็บ", L"Walk Loot", L"跑去拾取"), BS_OWNERDRAW, 20, ty + 94, 112, 24, ID_TOG_WALK_LOOT);
    edtLootRange_   = makeCtrl(L"EDIT",   L"28", WS_BORDER | ES_NUMBER | ES_CENTER, 174, ty + 95, 42, 22, ID_EDT_BASE + 30);
    lblBagStatus_   = makeCtrl(L"STATIC", nage::Tr(L"กระเป๋า: ปกติ", L"Bag: OK", L"背包: 正常"), SS_RIGHT, 244, ty + 97, 124, 20, 0);

    cmbLootFilterMode_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 20, ty + 130, 122, 120, ID_CMB_BASE + 30);
    SendMessageW(cmbLootFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(nage::Tr(L"เก็บทุกอย่าง", L"Loot All", L"全部拾取")));
    SendMessageW(cmbLootFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(nage::Tr(L"อุปกรณ์/ของมีค่า", L"Gear / Valuables", L"装备/贵重品")));
    SendMessageW(cmbLootFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(nage::Tr(L"เฉพาะชื่อนี้", L"Only Listed", L"仅拾指定")));
    SendMessageW(cmbLootFilterMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(nage::Tr(L"ยกเว้นชื่อนี้", L"Skip Listed", L"排除指定")));
    edtLootFilterList_ = makeCtrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 148, ty + 131, 220, 22, ID_EDT_BASE + 45);
    SendMessageW(edtLootFilterList_, EM_LIMITTEXT, MAX_LIST_CHARS, 0);
    SendMessageW(edtMonFilterList_, EM_LIMITTEXT, MAX_LIST_CHARS, 0);
    lstDrops_          = makeCtrl(L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOINTEGRALHEIGHT | LBS_NOTIFY, 20, ty + 180, 348, 82, ID_LST_DROPS);

    // ===== TAB 3: ป้องกัน (Safety Guards + Farm Stats) =====
    chkDurGuard_   = makeCtrl(L"BUTTON", nage::Tr(L"กันของพัง", L"Durability Guard", L"耐久保护"), BS_OWNERDRAW, 20, ty + 4, 140, 28, ID_TOG_DUR_GUARD);
    edtDurMin_     = makeCtrl(L"EDIT", L"15", WS_BORDER | ES_NUMBER | ES_CENTER, 186, ty + 7, 42, 22, ID_EDT_BASE + 50);
    lblDurDetail_  = makeCtrl(L"STATIC", nage::Tr(L"ต่ำสุด: -", L"Min: -", L"最低: -"), SS_RIGHT, 252, ty + 8, 116, 20, 0);

    chkAntiKs_     = makeCtrl(L"BUTTON", L"Anti-KS",          BS_OWNERDRAW, 20,  ty + 38, 170, 28, ID_TOG_ANTI_KS);
    chkPvpAlert_   = makeCtrl(L"BUTTON", nage::Tr(L"เตือน PvP", L"PvP Alert", L"PvP 警报"),        BS_OWNERDRAW, 198, ty + 38, 170, 28, ID_TOG_PVP_ALERT);
    chkPvpStop_    = makeCtrl(L"BUTTON", nage::Tr(L"หยุดเมื่อโดน PvP", L"Stop on PvP", L"遇袭停机"), BS_OWNERDRAW, 20,  ty + 72, 170, 28, ID_TOG_PVP_STOP);
    chkBlockWar_   = makeCtrl(L"BUTTON", nage::Tr(L"ล็อกแมพสงคราม", L"Lock War Map", L"禁用战场图"),    BS_OWNERDRAW, 198, ty + 72, 170, 28, ID_TOG_BLOCK_WAR);

    lblStatsCard_  = makeCtrl(L"STATIC", nage::Tr(L"เวลา: 00:00:00", L"Time: 00:00:00", L"时间: 00:00:00"), SS_LEFT, 28, ty + 148, 332, 102, 0);
    btnResetStats_ = makeCtrl(L"BUTTON", nage::Tr(L"รีเซ็ต", L"Reset", L"重置"), BS_OWNERDRAW, 276, ty + 122, 84, 22, ID_BTN_RESET_STATS);

    RefreshQuickSlotCombos();
    syncingControls_ = false;
}

bool BotUI::IsToggleActive(int ctrlId) const {
    const auto& cfg = GetBotEngine().config;
    switch (ctrlId) {
    case ID_TOG_HUNT:       return cfg.huntEnabled;
    case ID_TOG_ANCHOR:     return cfg.useAnchor;
    case ID_TOG_RET_ANCHOR: return cfg.returnToAnchor;
    case ID_TOG_POT_ALL:    return cfg.hpPotEnabled || cfg.spPotEnabled || cfg.stmPotEnabled;
    case ID_TOG_BUFF_ALL:   return cfg.buffs[0].enabled || cfg.buffs[1].enabled || cfg.buffs[2].enabled || cfg.partyAssistEnabled;
    case ID_TOG_LOOT_MAIN:
    case ID_TOG_LOOT_TAB2:  return cfg.lootEnabled;
    case ID_TOG_HP:         return cfg.hpPotEnabled;
    case ID_TOG_SP:         return cfg.spPotEnabled;
    case ID_TOG_STM:        return cfg.stmPotEnabled;
    case ID_TOG_SAFESTOP:   return cfg.safeStopLowHp;
    case ID_TOG_REST_MAIN:
    case ID_TOG_REST_TAB1:  return cfg.autoRestEnabled;
    case ID_TOG_PARTY:      return cfg.partyAssistEnabled;
    case ID_TOG_LOOT_MONEY: return cfg.lootMoney;
    case ID_TOG_LOOT_ITEMS: return cfg.lootItems;
    case ID_TOG_WALK_LOOT:  return cfg.walkToLoot;
    case ID_TOG_DUR_GUARD:  return cfg.durabilityGuardEnabled;
    case ID_TOG_ANTI_KS:    return cfg.antiKsEnabled;
    case ID_TOG_PVP_ALERT:  return cfg.pvpAlertEnabled;
    case ID_TOG_PVP_STOP:   return cfg.pvpStopOnSuddenDmg;
    case ID_TOG_BLOCK_WAR:  return true;
    case ID_TOG_REDUCE_FX:  return cfg.reduceEffects;
    case ID_TOG_LOCK_CAM:   return cfg.lockCamera;
    case ID_TOG_INFO_HUD:   return cfg.showInfoHud;
    case ID_TOG_HUD_MOVE:   return cfg.hudMoveMode;
    default:
        if (ctrlId == ID_TOG_SKILL_ONLY) {
            return cfg.skillOnlyMode;
        }
        if (ctrlId >= ID_TOG_SKILL_BASE && ctrlId < ID_TOG_SKILL_BASE + 5) {
            return cfg.attackSkillEnabled[ctrlId - ID_TOG_SKILL_BASE];
        }
        if (ctrlId >= ID_TOG_BUFF_BASE && ctrlId < ID_TOG_BUFF_BASE + 3) {
            return cfg.buffs[ctrlId - ID_TOG_BUFF_BASE].enabled;
        }
        return false;
    }
}

void BotUI::InvalidateToggleButtons() {
    HWND allToggles[] = {
        chkHuntEnable_, chkLootEnable_, btnQuickPot_, chkAutoRest_, btnQuickBuff_, chkUseAnchor_,
        chkReturnAnchor_, chkSkillF_[0], chkSkillF_[1], chkSkillF_[2], chkSkillF_[3], chkSkillF_[4],
        chkSkillOnly_,
        chkReduceEffects_, chkLockCamera_, chkShowInfoHud_, chkHudMoveMode_,
        chkHpPot_, chkSpPot_, chkStmPot_, chkSafeStop_, chkAutoRest2_,
        chkBuff_[0], chkBuff_[1], chkBuff_[2], chkPartyAssist_,
        chkLootEnable2_, chkLootMoney_, chkLootItems_, chkWalkToLoot_,
        chkDurGuard_, chkAntiKs_, chkPvpAlert_, chkPvpStop_, chkBlockWar_
    };
    for (HWND h : allToggles) {
        if (h) InvalidateRect(h, nullptr, FALSE);
    }
}

void BotUI::HandleToggleClick(int ctrlId) {
    auto& cfg = GetBotEngine().config;
    switch (ctrlId) {
    case ID_TOG_HUNT:       cfg.huntEnabled = !cfg.huntEnabled; break;
    case ID_TOG_ANCHOR:     cfg.useAnchor = !cfg.useAnchor; break;
    case ID_TOG_RET_ANCHOR: cfg.returnToAnchor = !cfg.returnToAnchor; break;
    case ID_TOG_POT_ALL: {
        bool anyOn = cfg.hpPotEnabled || cfg.spPotEnabled || cfg.stmPotEnabled;
        cfg.hpPotEnabled = cfg.spPotEnabled = cfg.stmPotEnabled = !anyOn;
        break;
    }
    case ID_TOG_BUFF_ALL: {
        bool anyOn = cfg.buffs[0].enabled || cfg.buffs[1].enabled || cfg.buffs[2].enabled || cfg.partyAssistEnabled;
        if (anyOn) {
            cfg.buffs[0].enabled = cfg.buffs[1].enabled = cfg.buffs[2].enabled = false;
            cfg.partyAssistEnabled = false;
        } else {
            cfg.buffs[0].enabled = true;
        }
        break;
    }
    case ID_TOG_LOOT_MAIN:
    case ID_TOG_LOOT_TAB2:
        cfg.lootEnabled = !cfg.lootEnabled;
        if (cfg.lootEnabled && !cfg.lootMoney && !cfg.lootItems) {
            cfg.lootMoney = true;
            cfg.lootItems = true;
        }
        break;
    case ID_TOG_HP:         cfg.hpPotEnabled = !cfg.hpPotEnabled; break;
    case ID_TOG_SP:         cfg.spPotEnabled = !cfg.spPotEnabled; break;
    case ID_TOG_STM:        cfg.stmPotEnabled = !cfg.stmPotEnabled; break;
    case ID_TOG_SAFESTOP:   cfg.safeStopLowHp = !cfg.safeStopLowHp; break;
    case ID_TOG_REST_MAIN:
    case ID_TOG_REST_TAB1:  cfg.autoRestEnabled = !cfg.autoRestEnabled; break;
    case ID_TOG_PARTY:      cfg.partyAssistEnabled = !cfg.partyAssistEnabled; break;
    case ID_TOG_LOOT_MONEY:
        cfg.lootMoney = !cfg.lootMoney;
        if (cfg.lootMoney) {
            cfg.lootEnabled = true;
        } else if (!cfg.lootItems) {
            cfg.lootEnabled = false;
        }
        break;
    case ID_TOG_LOOT_ITEMS:
        cfg.lootItems = !cfg.lootItems;
        if (cfg.lootItems) {
            cfg.lootEnabled = true;
        } else if (!cfg.lootMoney) {
            cfg.lootEnabled = false;
        }
        break;
    case ID_TOG_WALK_LOOT:  cfg.walkToLoot = !cfg.walkToLoot; break;
    case ID_TOG_DUR_GUARD:  cfg.durabilityGuardEnabled = !cfg.durabilityGuardEnabled; break;
    case ID_TOG_ANTI_KS:    cfg.antiKsEnabled = !cfg.antiKsEnabled; break;
    case ID_TOG_PVP_ALERT:  cfg.pvpAlertEnabled = !cfg.pvpAlertEnabled; break;
    case ID_TOG_PVP_STOP:   cfg.pvpStopOnSuddenDmg = !cfg.pvpStopOnSuddenDmg; break;
    case ID_TOG_BLOCK_WAR:  cfg.blockWarMap = true; break;
    case ID_TOG_REDUCE_FX:
        cfg.reduceEffects = !cfg.reduceEffects;
        ApplyLagReduction(cfg.reduceEffects);
        break;
    case ID_TOG_LOCK_CAM:
        cfg.lockCamera = !cfg.lockCamera;
        break;
    case ID_TOG_INFO_HUD:
        cfg.showInfoHud = !cfg.showInfoHud;
        UpdateInfoHudPosition();
        break;
    case ID_TOG_HUD_MOVE:
        cfg.hudMoveMode = !cfg.hudMoveMode;
        GetBotEngine().stats.statusText = cfg.hudMoveMode
            ? nage::Tr(L"โหมดย้าย HUD เปิด: ลากกรอบ HP/SP หรือ F1-F5", L"HUD Move ON: Drag HP/SP or F1-F5", L"HUD 移动已开启: 拖动 HP/SP 或 F1-F5")
            : nage::Tr(L"ล็อกตำแหน่ง HUD แล้ว (กด Alt+ลาก ได้ตลอด)", L"HUD locked (Alt+Drag anytime)", L"HUD 已锁定 (可随时 Alt+拖动)");
        break;
    default:
        if (ctrlId == ID_TOG_SKILL_ONLY) {
            cfg.skillOnlyMode = !cfg.skillOnlyMode;
            SetContinuousSkillMode(cfg.skillOnlyMode);
        } else if (ctrlId >= ID_TOG_SKILL_BASE && ctrlId < ID_TOG_SKILL_BASE + 5) {
            int i = ctrlId - ID_TOG_SKILL_BASE;
            cfg.attackSkillEnabled[i] = !cfg.attackSkillEnabled[i];
        } else if (ctrlId >= ID_TOG_BUFF_BASE && ctrlId < ID_TOG_BUFF_BASE + 3) {
            int i = ctrlId - ID_TOG_BUFF_BASE;
            cfg.buffs[i].enabled = !cfg.buffs[i].enabled;
        }
        break;
    }
    InvalidateToggleButtons();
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
            labels[s] = std::wstring(nage::Tr(L"ช่อง ", L"Slot ", L"栏位 ")) + std::to_wstring(s + 1) + nage::Tr(L" (ว่าง)", L" (Empty)", L" (空)");
        } else {
            std::wstring wn = AnsiToWideCP874(nm);
            if (wn.size() > 16) wn = wn.substr(0, 16) + L"..";
            labels[s] = std::wstring(nage::Tr(L"ช่อง ", L"Slot ", L"栏位 ")) + std::to_wstring(s + 1) + L": " + wn;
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
    if (tabIndex > 3) tabIndex = 3;
    activeTab_ = tabIndex;
    auto showList = [](const std::vector<HWND>& list, bool show) {
        for (HWND h : list) {
            if (h) ShowWindow(h, show ? SW_SHOW : SW_HIDE);
        }
    };

    showList({ btnPresetFull_, btnPresetAssist_, chkHuntEnable_, chkLootEnable_, btnQuickPot_,
               chkAutoRest_, btnQuickBuff_, chkUseAnchor_, btnSetAnchor_, lblAnchorCoord_,
               edtAnchorRadius_, chkReturnAnchor_, chkSkillF_[0], chkSkillF_[1], chkSkillF_[2],
               chkSkillF_[3], chkSkillF_[4], chkSkillOnly_, edtSkillInterval_, lblHuntSummary_,
               chkReduceEffects_, chkLockCamera_, chkShowInfoHud_, chkHudMoveMode_ }, tabIndex == 0);

    showList({ chkHpPot_, edtHpPct_, cmbHpSlot_, chkSpPot_, edtSpPct_, cmbSpSlot_,
               chkStmPot_, edtStmPct_, cmbStmSlot_, edtPotCooldown_, chkSafeStop_, edtSafeStopPct_,
               chkAutoRest2_, edtRestHp_, edtRestSp_, edtRestResume_,
               chkBuff_[0], cmbBuffSlot_[0], edtBuffSec_[0],
               chkBuff_[1], cmbBuffSlot_[1], edtBuffSec_[1],
               chkBuff_[2], cmbBuffSlot_[2], edtBuffSec_[2],
               btnTestBuff_, chkPartyAssist_, cmbPartySlot_, edtPartySec_, lblPartyStatus_ }, tabIndex == 1);

    showList({ btnScanMonNames_, cmbMonFilterMode_, edtMonFilterList_,
               chkLootEnable2_, chkLootMoney_, chkLootItems_, chkWalkToLoot_, edtLootRange_,
               cmbLootFilterMode_, edtLootFilterList_, lblBagStatus_, lstDrops_ }, tabIndex == 2);

    showList({ chkDurGuard_, edtDurMin_, lblDurDetail_, chkAntiKs_, chkPvpAlert_, chkPvpStop_,
               chkBlockWar_, lblStatsCard_, btnResetStats_ }, tabIndex == 3);

    if (tabIndex == 1) {
        RefreshQuickSlotCombos();
    }
    InvalidateToggleButtons();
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

    SetEditInt(edtAnchorRadius_, static_cast<int>(cfg.anchorRadius));
    SendMessageW(cmbMonFilterMode_, CB_SETCURSEL, cfg.monsterFilterMode, 0);
    SetEditAnsi(edtMonFilterList_, cfg.monsterFilterList);
    SetEditInt(edtSkillInterval_, cfg.attackSkillIntervalMs);

    SetEditInt(edtHpPct_, cfg.hpPotPercent);
    SendMessageW(cmbHpSlot_, CB_SETCURSEL, cfg.hpPotSlot, 0);

    SetEditInt(edtSpPct_, cfg.spPotPercent);
    SendMessageW(cmbSpSlot_, CB_SETCURSEL, cfg.spPotSlot, 0);

    SetEditInt(edtStmPct_, cfg.stmPotPercent);
    SendMessageW(cmbStmSlot_, CB_SETCURSEL, cfg.stmPotSlot, 0);

    SetEditInt(edtPotCooldown_, cfg.potCooldownMs);
    SetEditInt(edtSafeStopPct_, cfg.safeStopHpPercent);

    SetEditInt(edtRestHp_, cfg.restBelowHpPct);
    SetEditInt(edtRestSp_, cfg.restBelowSpPct);
    SetEditInt(edtRestResume_, cfg.restResumePct);

    for (int i = 0; i < 3; ++i) {
        SendMessageW(cmbBuffSlot_[i], CB_SETCURSEL, cfg.buffs[i].slot, 0);
        SetEditInt(edtBuffSec_[i], cfg.buffs[i].intervalSec);
    }

    SendMessageW(cmbPartySlot_, CB_SETCURSEL, cfg.partyAssistSlot, 0);
    SetEditInt(edtPartySec_, cfg.partyAssistIntervalSec);

    SetEditInt(edtLootRange_, static_cast<int>(cfg.lootRange));
    SendMessageW(cmbLootFilterMode_, CB_SETCURSEL, cfg.lootFilterMode, 0);
    SetEditAnsi(edtLootFilterList_, cfg.lootFilterList);

    SetEditInt(edtDurMin_, cfg.durabilityMinPercent);

    syncingControls_ = false;
    InvalidateToggleButtons();
}

void BotUI::ApplyControlsToConfig() {
    if (syncingControls_) return;
    auto& cfg = GetBotEngine().config;

    int r = GetEditInt(edtAnchorRadius_, 45);
    cfg.anchorRadius = static_cast<float>(std::max(5, std::min(120, r)));

    int mf = static_cast<int>(SendMessageW(cmbMonFilterMode_, CB_GETCURSEL, 0, 0));
    if (mf >= 0 && mf <= 2) cfg.monsterFilterMode = mf;
    cfg.monsterFilterList = GetEditAnsi(edtMonFilterList_);

    cfg.attackSkillIntervalMs = std::max(100, std::min(15000, GetEditInt(edtSkillInterval_, 2200)));

    cfg.hpPotPercent = std::max(5, std::min(99, GetEditInt(edtHpPct_, 65)));
    int hs = static_cast<int>(SendMessageW(cmbHpSlot_, CB_GETCURSEL, 0, 0));
    if (hs >= 0 && hs <= 3) cfg.hpPotSlot = hs;

    cfg.spPotPercent = std::max(5, std::min(99, GetEditInt(edtSpPct_, 40)));
    int ss = static_cast<int>(SendMessageW(cmbSpSlot_, CB_GETCURSEL, 0, 0));
    if (ss >= 0 && ss <= 3) cfg.spPotSlot = ss;

    cfg.stmPotPercent = std::max(5, std::min(99, GetEditInt(edtStmPct_, 30)));
    int ms = static_cast<int>(SendMessageW(cmbStmSlot_, CB_GETCURSEL, 0, 0));
    if (ms >= 0 && ms <= 3) cfg.stmPotSlot = ms;

    cfg.potCooldownMs     = std::max(400, std::min(10000, GetEditInt(edtPotCooldown_, 950)));
    cfg.safeStopHpPercent = std::max(5, std::min(99, GetEditInt(edtSafeStopPct_, 18)));

    cfg.restBelowHpPct  = std::max(5, std::min(99, GetEditInt(edtRestHp_, 35)));
    cfg.restBelowSpPct  = std::max(5, std::min(99, GetEditInt(edtRestSp_, 20)));
    cfg.restResumePct   = std::max(5, std::min(99, GetEditInt(edtRestResume_, 85)));

    for (int i = 0; i < 3; ++i) {
        int bs = static_cast<int>(SendMessageW(cmbBuffSlot_[i], CB_GETCURSEL, 0, 0));
        if (bs >= 0 && bs <= 9) cfg.buffs[i].slot = bs;
        cfg.buffs[i].intervalSec = std::max(5, std::min(3600, GetEditInt(edtBuffSec_[i], 120)));
    }

    int ps = static_cast<int>(SendMessageW(cmbPartySlot_, CB_GETCURSEL, 0, 0));
    if (ps >= 0 && ps <= 9) cfg.partyAssistSlot = ps;
    cfg.partyAssistIntervalSec = std::max(3, std::min(600, GetEditInt(edtPartySec_, 15)));

    cfg.lootRange = static_cast<float>(std::max(5, std::min(60, GetEditInt(edtLootRange_, 28))));
    int lf = static_cast<int>(SendMessageW(cmbLootFilterMode_, CB_GETCURSEL, 0, 0));
    if (lf >= 0 && lf <= 3) cfg.lootFilterMode = lf;
    cfg.lootFilterList = GetEditAnsi(edtLootFilterList_);

    cfg.durabilityMinPercent = std::max(5, std::min(99, GetEditInt(edtDurMin_, 15)));
    cfg.blockWarMap          = true; // Hard-enforced policy
}

bool BotUI::IsWindowOwnedByBotUi(HWND h) const {
    if (!h || !IsWindow(h)) return false;
    if (h == hudHwnd_ || h == infoHudHwnd_ || h == panelHwnd_) return true;
    if (GetShopUI().IsShopWindow(h)) return true;
    if (GetStackMover().IsSplitWindow(h)) return true;
    if (panelHwnd_ && IsChild(panelHwnd_, h)) return true;
    if (panelHwnd_ && (GetWindow(h, GW_OWNER) == panelHwnd_ || GetAncestor(h, GA_ROOTOWNER) == panelHwnd_)) {
        return true;
    }
    // Win32 COMBOBOX dropdown popups are top-level "ComboLBox" windows in our process
    wchar_t cls[32] = {};
    if (GetClassNameW(h, cls, 31) > 0 && _wcsicmp(cls, L"ComboLBox") == 0) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId()) return true;
    }
    return false;
}

void BotUI::EnsureBotCursorVisible(HCURSOR cur) {
    if (cur) {
        SetCursor(cur);
    }
    // Peek current thread cursor display count; boost only when game hid it (< 0)
    int cnt = ShowCursor(TRUE);
    if (cnt > 0) {
        // Already visible before our probe; restore immediately
        ShowCursor(FALSE);
        return;
    }
    cursorShowBoost_++;
    while (cnt < 0 && cursorShowBoost_ < 16) {
        cnt = ShowCursor(TRUE);
        cursorShowBoost_++;
    }
}

void BotUI::RestoreGameCursor() {
    while (cursorShowBoost_ > 0) {
        ShowCursor(FALSE);
        --cursorShowBoost_;
    }
}

void BotUI::SyncCursorVisibility() {
    if (!initialized_) return;
    if (panelDragging_ || hudDragging_ || infoHudDragging_) {
        EnsureBotCursorVisible(LoadCursorW(nullptr, IDC_SIZEALL));
        return;
    }
    bool anyVisible = (hudHwnd_ && IsWindowVisible(hudHwnd_)) ||
                      (infoHudHwnd_ && IsWindowVisible(infoHudHwnd_)) ||
                      (panelHwnd_ && IsWindowVisible(panelHwnd_)) ||
                      GetStackMover().IsSplitPromptOpen();
    if (!anyVisible) {
        RestoreGameCursor();
        return;
    }
    POINT pt = {};
    if (!GetCursorPos(&pt)) return;
    HWND hUnder = WindowFromPoint(pt);
    if (IsWindowOwnedByBotUi(hUnder)) {
        // Keep OS cursor visible even if the game loop decrements ShowCursor again
        EnsureBotCursorVisible(nullptr);
    } else {
        RestoreGameCursor();
    }
}

void BotUI::ClampPanelToVirtualScreen(int& x, int& y) const {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) {
        vx = 0; vy = 0;
        vw = GetSystemMetrics(SM_CXSCREEN);
        vh = GetSystemMetrics(SM_CYSCREEN);
    }
    // Allow dragging freely across monitors while keeping at least 64x36px grabbable on-screen
    int minX = vx - PANEL_W + 64;
    int maxX = vx + vw - 64;
    int minY = vy;
    int maxY = vy + vh - 36;
    if (x < minX) x = minX;
    if (x > maxX) x = maxX;
    if (y < minY) y = minY;
    if (y > maxY) y = maxY;
}

void BotUI::UpdateHudPosition() {
    if (!initialized_ || !gameHwnd_ || !IsWindow(gameHwnd_)) return;

    UpdateInfoHudPosition();

    bool show = IsInWorld() && IsWindowVisible(gameHwnd_) && !IsIconic(gameHwnd_);
    if (!show) {
        if (IsWindowVisible(hudHwnd_)) ShowWindow(hudHwnd_, SW_HIDE);
        if (IsWindowVisible(panelHwnd_)) ShowWindow(panelHwnd_, SW_HIDE);
        RestoreGameCursor();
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

    // v2.7.0: Legacy horizontal BOT HUD bar is hidden because the unified right-edge vertical sidebar in ShopUI now hosts AUTO.
    if (IsWindowVisible(hudHwnd_)) ShowWindow(hudHwnd_, SW_HIDE);

    if (panelOpen_) {
        int px = cfg.panelPosSaved ? (tl.x + cfg.panelOffsetX) : (tl.x + cliW - PANEL_W - 12);
        int py = cfg.panelPosSaved ? (tl.y + cfg.panelOffsetY) : (tl.y + 92);
        ClampPanelToVirtualScreen(px, py);

        if (!IsWindowVisible(panelHwnd_)) {
            SetWindowPos(panelHwnd_, nullptr, px, py, PANEL_W, PANEL_H,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            SyncControlsFromConfig();
            RefreshQuickSlotCombos();
        } else if (!panelDragging_) {
            RECT wr = {};
            GetWindowRect(panelHwnd_, &wr);
            if (wr.left != px || wr.top != py) {
                SetWindowPos(panelHwnd_, nullptr, px, py, PANEL_W, PANEL_H,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
    } else if (IsWindowVisible(panelHwnd_)) {
        ShowWindow(panelHwnd_, SW_HIDE);
        SyncCursorVisibility();
    }
}

void BotUI::UpdateInfoHudPosition() {
    if (!initialized_ || !infoHudHwnd_ || !gameHwnd_ || !IsWindow(gameHwnd_)) return;
    RECT cli = {};
    if (!GetClientRect(gameHwnd_, &cli)) return;
    int cliW = cli.right - cli.left;
    int cliH = cli.bottom - cli.top;
    bool show = IsInWorld() && IsWindowVisible(gameHwnd_) && !IsIconic(gameHwnd_) &&
                GetBotEngine().config.showInfoHud && cliW >= 200 && cliH >= 150;
    if (!show) {
        if (IsWindowVisible(infoHudHwnd_)) ShowWindow(infoHudHwnd_, SW_HIDE);
        return;
    }

    POINT tl = { 0, 0 };
    ClientToScreen(gameHwnd_, &tl);
    auto& cfg = GetBotEngine().config;
    int ox = cfg.infoHudOffsetX;
    int oy = cfg.infoHudOffsetY;
    if (ox < 0 || oy < 0) {
        ox = 10;
        oy = 6;
    }
    ox = std::max(0, std::min(ox, cliW - INFO_HUD_W));
    oy = std::max(0, std::min(oy, cliH - INFO_HUD_H));
    int x = tl.x + ox;
    int y = tl.y + oy;

    bool wasVis = (IsWindowVisible(infoHudHwnd_) != FALSE);
    RECT wr = {};
    bool haveWr = (GetWindowRect(infoHudHwnd_, &wr) != FALSE);
    if (!wasVis || !haveWr || wr.left != x || wr.top != y ||
        (wr.right - wr.left) != INFO_HUD_W || (wr.bottom - wr.top) != INFO_HUD_H) {
        UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | (wasVis ? 0 : SWP_SHOWWINDOW);
        SetWindowPos(infoHudHwnd_, nullptr, x, y, INFO_HUD_W, INFO_HUD_H, flags);
    }
    InvalidateRect(infoHudHwnd_, nullptr, FALSE);
}

void BotUI::OnGameWindowMoved() {
    UpdateHudPosition();
}

void BotUI::SetPanelVisible(bool show) {
    if (!initialized_ || !IsInWorld()) return;
    panelOpen_ = show;
    if (!show) FlushConfig();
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

    SetWindowTextW(btnStartStop_, eng.stats.running
        ? nage::Tr(L"หยุดบอท (F9)", L"Stop Bot (F9)", L"停止挂机 (F9)")
        : nage::Tr(L"เริ่มบอท (F9)", L"Start Bot (F9)", L"启动挂机 (F9)"));
    InvalidateRect(btnStartStop_, nullptr, FALSE);

    // Tab 0: Main
    wchar_t abuf[64];
    _snwprintf_s(abuf, _countof(abuf), _TRUNCATE, L"(%.0f, %.0f)", eng.config.anchorX, eng.config.anchorZ);
    SetWindowTextW(lblAnchorCoord_, abuf);

    wchar_t sbuf[160];
    _snwprintf_s(sbuf, _countof(sbuf), _TRUNCATE,
        nage::Tr(L"เป้า: %s  •  มอน %d  •  ของ %d", L"Target: %s  •  Mob %d  •  Drop %d", L"目标: %s  •  怪物 %d  •  掉落 %d"),
        eng.stats.targetText.c_str(), eng.stats.nearbyMonsters, eng.stats.nearbyDrops);
    SetWindowTextW(lblHuntSummary_, sbuf);

    // Tab 1: Party Assist badge
    wchar_t pbuf[64];
    _snwprintf_s(pbuf, _countof(pbuf), _TRUNCATE, nage::Tr(L"ตี้: %d | %d", L"Party: %d | %d", L"组队: %d | %d"),
        eng.stats.partyCount, eng.stats.partyAssistCount);
    SetWindowTextW(lblPartyStatus_, pbuf);

    // Tab 2: Bag-Full + Live drops
    SetWindowTextW(lblBagStatus_, eng.stats.bagFull
        ? nage::Tr(L"กระเป๋าเต็ม!", L"Bag Full!", L"背包已满!")
        : nage::Tr(L"กระเป๋า: ปกติ", L"Bag: OK", L"背包: 正常"));

    if (activeTab_ == 2 && IsWindowVisible(lstDrops_)) {
        RefreshDropList();
    }

    // Tab 3: Durability & Session Stats
    if (eng.stats.durability.hasEquipped) {
        wchar_t dbuf[64];
        _snwprintf_s(dbuf, _countof(dbuf), _TRUNCATE, nage::Tr(L"ต่ำสุด: %d%%", L"Min: %d%%", L"最低: %d%%"), eng.stats.durability.lowestPct);
        SetWindowTextW(lblDurDetail_, dbuf);
    } else {
        SetWindowTextW(lblDurDetail_, nage::Tr(L"ต่ำสุด: -", L"Min: -", L"最低: -"));
    }

    DWORD sec = eng.stats.sessionElapsedSec;
    DWORD hh = sec / 3600;
    DWORD mm = (sec % 3600) / 60;
    DWORD ss = sec % 60;
    std::wstring mGainStr = FormatNumber(eng.stats.moneyGained);
    std::wstring mHrStr   = FormatNumber(static_cast<int64_t>(eng.stats.moneyPerHr));
    std::wstring eGainStr = FormatNumber(static_cast<int64_t>(eng.stats.expGained));
    std::wstring eHrStr   = FormatNumber(static_cast<int64_t>(eng.stats.expPerHr));

    wchar_t stCard[280];
    _snwprintf_s(stCard, _countof(stCard), _TRUNCATE,
        nage::Tr(
            L"เวลา: %02u:%02u:%02u\n"
            L"ฆ่า: %d ตัว  (%.0f/ชม.)\n"
            L"เงิน+: %s  (%s/ชม.)\n"
            L"EXP+: %s  (%s/ชม.)",
            L"Time: %02u:%02u:%02u\n"
            L"Kills: %d  (%.0f/hr)\n"
            L"Money+: %s  (%s/hr)\n"
            L"EXP+: %s  (%s/hr)",
            L"时间: %02u:%02u:%02u\n"
            L"击杀: %d  (%.0f/时)\n"
            L"金币+: %s  (%s/时)\n"
            L"经验+: %s  (%s/时)"),
        hh, mm, ss,
        eng.stats.kills, eng.stats.killsPerHr,
        mGainStr.c_str(), mHrStr.c_str(),
        eGainStr.c_str(), eHrStr.c_str());
    SetWindowTextW(lblStatsCard_, stCard);

    RECT topHdr = { 0, 0, PANEL_W, 140 };
    InvalidateRect(panelHwnd_, &topHdr, FALSE);
}

// Picked names first (marked), then the other items on the ground nearby. Rebuilt only when it changed,
// so scrolling and clicking are not interrupted by the timer.
void BotUI::RefreshDropList() {
    const auto& eng = GetBotEngine();
    const auto& ps = eng.stats.lastPlayer;
    const std::string& list = eng.config.lootFilterList;
    std::vector<std::string> names;
    std::vector<std::wstring> text;
    for (const std::string& n : SplitNameList(list)) {
        names.push_back(n);
        text.push_back(L"[x] " + AnsiToWideCP874(n));
    }
    int shown = 0;
    for (const auto& d : ScanGroundDrops(ps.x, ps.z, eng.config.lootRange)) {
        if (d.isMoney || IsNameInList(list, d.name)) continue;
        if (std::find(names.begin(), names.end(), d.name) != names.end()) continue;
        names.push_back(d.name);
        text.push_back(L"[  ] " + AnsiToWideCP874(d.name));
        if (++shown >= 20) break;
    }
    if (text.empty()) text.push_back(nage::Tr(L"(ไม่มีของตกในระยะ)", L"(No drops in range)", L"(范围内无掉落)"));
    if (text == dropRowText_) return;

    LRESULT top = SendMessageW(lstDrops_, LB_GETTOPINDEX, 0, 0);
    SendMessageW(lstDrops_, WM_SETREDRAW, FALSE, 0);
    SendMessageW(lstDrops_, LB_RESETCONTENT, 0, 0);
    for (const std::wstring& t : text) {
        SendMessageW(lstDrops_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(t.c_str()));
    }
    SendMessageW(lstDrops_, LB_SETTOPINDEX, top, 0);
    SendMessageW(lstDrops_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(lstDrops_, nullptr, TRUE);
    dropRowNames_.swap(names);
    dropRowText_.swap(text);
}

void BotUI::OnDropListClick() {
    LRESULT row = SendMessageW(lstDrops_, LB_GETCURSEL, 0, 0);
    SendMessageW(lstDrops_, LB_SETCURSEL, static_cast<WPARAM>(-1), 0);
    if (row < 0 || row >= static_cast<LRESULT>(dropRowNames_.size())) return;

    auto& cfg = GetBotEngine().config;
    std::string next = ToggleNameInList(cfg.lootFilterList, dropRowNames_[static_cast<size_t>(row)]);
    if (next.size() > static_cast<size_t>(MAX_LIST_CHARS)) {
        GetBotEngine().stats.statusText = nage::Tr(L"รายชื่อเต็มแล้ว", L"The list is full", L"列表已满");
        return;
    }
    cfg.lootFilterList = next;
    // The name list is only used by the last two modes.
    // An empty list picks up everything, so say so instead of leaving "Only Listed" selected.
    if (next.empty()) cfg.lootFilterMode = 0;
    else if (cfg.lootFilterMode < 2) cfg.lootFilterMode = 2;
    SyncControlsFromConfig();
    MarkConfigDirty();
    RefreshDropList();
}

void BotUI::MarkConfigDirty() {
    if (syncingControls_) return;
    configDirtyTick_ = GetTickCount();
    if (configDirtyTick_ == 0) configDirtyTick_ = 1;
}

void BotUI::FlushConfig() {
    if (configDirtyTick_ == 0) return;
    configDirtyTick_ = 0;
    GetBotEngine().SaveConfig();
}

void BotUI::RefreshFromEngine() {
    if (!initialized_) return;
    if (hudHwnd_ && IsWindowVisible(hudHwnd_)) {
        InvalidateRect(hudHwnd_, nullptr, FALSE);
    }
    if (infoHudHwnd_ && IsWindowVisible(infoHudHwnd_)) {
        InvalidateRect(infoHudHwnd_, nullptr, FALSE);
    }
    if (panelOpen_ && panelHwnd_ && IsWindowVisible(panelHwnd_)) {
        RefreshLiveReadout();
    }
}

void BotUI::OnTimerTick() {
    if (!initialized_) return;
    UpdateHudPosition();
    RefreshFromEngine();
    SyncCursorVisibility();
    if (configDirtyTick_ != 0 && (!IsInWorld() || GetTickCount() - configDirtyTick_ >= AUTOSAVE_DELAY_MS)) {
        FlushConfig();
    }
}

void BotUI::DrawBevelButton(HDC hdc, const RECT& rc, const wchar_t* text,
                            COLORREF topCol, COLORREF botCol, COLORREF borderCol,
                            COLORREF textCol, bool pressed) {
    RECT inner = { rc.left + 1, rc.top + 1, rc.right - 1, rc.bottom - 1 };
    FillVertGrad(hdc, inner, pressed ? botCol : topCol, pressed ? topCol : botCol);

    // Clean Dark Modern highlight + dark outline (no muddy washout)
    COLORREF hiCol = RGB(
        std::min(255, GetRValue(topCol) + 22),
        std::min(255, GetGValue(topCol) + 24),
        std::min(255, GetBValue(topCol) + 28));
    COLORREF shCol = RGB(
        std::max(0, GetRValue(botCol) - 20),
        std::max(0, GetGValue(botCol) - 20),
        std::max(0, GetBValue(botCol) - 20));
    Draw3DBevelFrame(hdc, inner, pressed ? shCol : hiCol, pressed ? hiCol : shCol);
    DrawBorderRect(hdc, rc, COL_BORDER_DARK);

    if (borderCol != COL_BORDER_DARK) {
        RECT accent = { rc.left + 1, rc.top + 1, rc.right - 1, rc.bottom - 1 };
        DrawBorderRect(hdc, accent, borderCol);
    }

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, textCol);
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, fontBold_));
    RECT trc = rc;
    if (pressed) OffsetRect(&trc, 1, 1);
    DrawTextW(hdc, text, -1, &trc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdc, oldF);
}

void BotUI::DrawTogglePill(HDC hdc, const RECT& rc, const wchar_t* text,
                           bool active, bool pressed, bool locked, bool centerOnly) {
    COLORREF topCol, botCol, borderCol, dotCol, textCol;
    if (centerOnly) {
        if (active) {
            topCol    = RGB(178, 134, 46);
            botCol    = RGB(122, 86, 24);
            borderCol = COL_BORDER_GOLD;
            textCol   = RGB(255, 252, 240);
        } else {
            topCol    = RGB(54, 52, 38);
            botCol    = RGB(38, 36, 26);
            borderCol = COL_BORDER_DIM;
            textCol   = COL_TEXT_MUTED;
        }
        dotCol = borderCol;
    } else if (locked) {
        topCol    = RGB(88, 66, 26);
        botCol    = RGB(60, 44, 16);
        borderCol = COL_BORDER_GOLD;
        dotCol    = COL_TEXT_GOLD;
        textCol   = COL_TEXT_GOLD;
    } else if (active) {
        topCol    = RGB(58, 96, 48);
        botCol    = RGB(38, 64, 32);
        borderCol = COL_LED_ON;
        dotCol    = COL_LED_ON;
        textCol   = RGB(248, 252, 242);
    } else {
        topCol    = RGB(54, 52, 38);
        botCol    = RGB(38, 36, 26);
        borderCol = COL_BORDER_DIM;
        dotCol    = COL_LED_OFF;
        textCol   = COL_TEXT_MUTED;
    }

    RECT inner = { rc.left + 1, rc.top + 1, rc.right - 1, rc.bottom - 1 };
    FillVertGrad(hdc, inner, pressed ? botCol : topCol, pressed ? topCol : botCol);
    Draw3DBevelFrame(hdc, inner,
        pressed ? COL_FRAME_SHAD : COL_FRAME_HI,
        pressed ? COL_BORDER_DIM : COL_FRAME_SHAD);
    DrawBorderRect(hdc, rc, COL_BORDER_DARK);
    if (active || locked) {
        RECT rim = { rc.left + 1, rc.top + 1, rc.right - 1, rc.bottom - 1 };
        DrawBorderRect(hdc, rim, borderCol);
    }

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, textCol);
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, (active || locked) ? fontBold_ : fontMain_));

    if (centerOnly) {
        RECT trc = rc;
        if (pressed) OffsetRect(&trc, 1, 1);
        DrawTextW(hdc, text, -1, &trc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else {
        int cy = (rc.top + rc.bottom) / 2 + (pressed ? 1 : 0);
        int cx = rc.left + 11 + (pressed ? 1 : 0);
        HBRUSH dbr = CreateSolidBrush(dotCol);
        HPEN dpen = CreatePen(PS_SOLID, 1, COL_BORDER_DARK);
        HBRUSH oldBr = static_cast<HBRUSH>(SelectObject(hdc, dbr));
        HPEN oldPen = static_cast<HPEN>(SelectObject(hdc, dpen));
        Ellipse(hdc, cx - 3, cy - 3, cx + 4, cy + 4);
        SelectObject(hdc, oldBr);
        SelectObject(hdc, oldPen);
        DeleteObject(dbr);
        DeleteObject(dpen);

        RECT trc = { rc.left + 20, rc.top, rc.right - 4, rc.bottom };
        if (pressed) OffsetRect(&trc, 1, 1);
        DrawTextW(hdc, text, -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    SelectObject(hdc, oldF);
}

void BotUI::PaintHud(HDC hdc, const RECT& rc) {
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HBITMAP oldBmp = static_cast<HBITMAP>(SelectObject(mem, bmp));

    const auto& eng = GetBotEngine();
    bool on = eng.stats.running;
    bool paused = eng.stats.paused || eng.stats.resting || eng.stats.warMapLocked;

    // Outer 90s Classic khaki-olive metallic plate with 3D bevel
    FillVertGrad(mem, rc, COL_FRAME_TOP, COL_FRAME_BOT);
    RECT outerBevel = { 1, 1, rc.right - 1, rc.bottom - 1 };
    Draw3DBevelFrame(mem, outerBevel, COL_FRAME_HI, COL_FRAME_SHAD);
    DrawBorderRect(mem, rc, eng.stats.pvpAlertActive ? COL_LED_ALERT : COL_FRAME_OUTER);

    // Recessed left status area (BOT ON / BOT OFF)
    RECT leftRc = { 6, 4, 92, rc.bottom - 4 };
    FillVertGrad(mem, leftRc,
        hudHoverPart_ == 1 ? RGB(72, 76, 54) : COL_HDR_TOP,
        hudHoverPart_ == 1 ? RGB(48, 52, 36) : COL_BG_EDIT);
    DrawBorderRect(mem, leftRc, hudHoverPart_ == 1 ? COL_BORDER_GOLD : COL_BORDER_DIM);

    COLORREF ledCol = eng.stats.pvpAlertActive ? COL_LED_ALERT
                    : (on ? (paused ? COL_LED_PAUSE : COL_LED_ON) : COL_LED_OFF);
    HBRUSH ledBr = CreateSolidBrush(ledCol);
    HPEN ledPen = CreatePen(PS_SOLID, 1, COL_BORDER_DARK);
    HBRUSH oldBr = static_cast<HBRUSH>(SelectObject(mem, ledBr));
    HPEN oldPen = static_cast<HPEN>(SelectObject(mem, ledPen));
    Ellipse(mem, 12, 11, 22, 21);
    SelectObject(mem, oldBr);
    SelectObject(mem, oldPen);
    DeleteObject(ledBr);
    DeleteObject(ledPen);

    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, on ? COL_LED_ON : COL_TEXT_MAIN);
    HFONT oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
    RECT lblRc = { 26, 4, 90, rc.bottom - 4 };
    DrawTextW(mem, on ? L"BOT ON" : L"BOT OFF", -1, &lblRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(mem, oldF);

    // Right classic khaki-olive button ("ตั้งค่า")
    RECT rightRc = { 96, 4, rc.right - 6, rc.bottom - 4 };
    DrawBevelButton(mem, rightRc, nage::Tr(L"ตั้งค่า", L"Setup", L"设置"),
        (hudHoverPart_ == 2 || panelOpen_) ? RGB(154, 136, 80) : COL_BTN_OLIVE_T,
        (hudHoverPart_ == 2 || panelOpen_) ? RGB(108, 94, 54)  : COL_BTN_OLIVE_B,
        (hudHoverPart_ == 2 || panelOpen_) ? COL_BORDER_GOLD   : COL_BORDER_DIM,
        COL_TEXT_MAIN, panelOpen_);

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void BotUI::PaintInfoHud(HDC hdc, const RECT& rc) {
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HBITMAP oldBmp = static_cast<HBITMAP>(SelectObject(mem, bmp));

    FillVertGrad(mem, rc, COL_HDR_TOP, COL_BG_DEEP);
    RECT ibev = { 1, 1, rc.right - 1, rc.bottom - 1 };
    Draw3DBevelFrame(mem, ibev, COL_FRAME_HI, COL_FRAME_SHAD);
    DrawBorderRect(mem, rc, COL_FRAME_OUTER);
    RECT accent = { 2, 2, 5, rc.bottom - 2 };
    HBRUSH accBr = CreateSolidBrush(COL_BORDER_GOLD);
    FillRect(mem, &accent, accBr);
    DeleteObject(accBr);

    PlayerState ps = ReadPlayerState();
    int fps = ReadNativeFps();
    std::wstring mapName = GetMapDisplayName(ps.mapId);
    if (mapName.size() > 28) mapName = mapName.substr(0, 27) + L"…";

    wchar_t coordBuf[64], fpsBuf[32];
    _snwprintf_s(coordBuf, _countof(coordBuf), _TRUNCATE, L"X:%.0f Z:%.0f", ps.x, ps.z);
    if (fps > 0) {
        _snwprintf_s(fpsBuf, _countof(fpsBuf), _TRUNCATE, L"FPS:%d", fps);
    } else {
        _snwprintf_s(fpsBuf, _countof(fpsBuf), _TRUNCATE, L"FPS:--");
    }
    wchar_t onlineBuf[48];
    const int online = GetServerOnlineCount();
    const wchar_t* onlineLabel = nage::Tr(L"ออนไลน์", L"Online", L"在线");
    if (online >= 0) {
        _snwprintf_s(onlineBuf, _countof(onlineBuf), _TRUNCATE, L"%s:%d", onlineLabel, online);
    } else {
        _snwprintf_s(onlineBuf, _countof(onlineBuf), _TRUNCATE, L"%s:--", onlineLabel);
    }
    COLORREF fpsCol = (fps >= 45) ? COL_LED_ON : (fps >= 25 ? COL_LED_PAUSE : (fps > 0 ? COL_LED_ALERT : COL_TEXT_MUTED));

    SetBkMode(mem, TRANSPARENT);
    int curX = 10;
    const int rightLimit = rc.right - 8;

    // Reserve right widths for FPS + coord segments so map name truncates cleanly without overlap
    HFONT oldF = static_cast<HFONT>(SelectObject(mem, fontSmall_));
    SIZE szFps = {}, szCoord = {}, szSep = {}, szOnline = {};
    const wchar_t* sep = L"  •  ";
    GetTextExtentPoint32W(mem, fpsBuf, static_cast<int>(wcslen(fpsBuf)), &szFps);
    GetTextExtentPoint32W(mem, coordBuf, static_cast<int>(wcslen(coordBuf)), &szCoord);
    GetTextExtentPoint32W(mem, sep, static_cast<int>(wcslen(sep)), &szSep);
    GetTextExtentPoint32W(mem, onlineBuf, static_cast<int>(wcslen(onlineBuf)), &szOnline);

    int maxMapW = std::max<int>(60, static_cast<int>(rightLimit - curX - szFps.cx - szCoord.cx - szOnline.cx - szSep.cx * 3));
    SelectObject(mem, fontBold_);
    SetTextColor(mem, COL_TEXT_MAIN);
    RECT mapRc = { curX, 0, curX + maxMapW, rc.bottom };
    DrawTextW(mem, mapName.c_str(), -1, &mapRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SIZE szMap = {};
    GetTextExtentPoint32W(mem, mapName.c_str(), static_cast<int>(mapName.size()), &szMap);
    curX += std::min(maxMapW, static_cast<int>(szMap.cx));

    SelectObject(mem, fontSmall_);
    SetTextColor(mem, COL_TEXT_MUTED);
    RECT s1 = { curX, 0, curX + szSep.cx, rc.bottom };
    DrawTextW(mem, sep, -1, &s1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    curX += szSep.cx;

    SetTextColor(mem, COL_TEXT_GOLD);
    RECT cRc = { curX, 0, curX + szCoord.cx + 2, rc.bottom };
    DrawTextW(mem, coordBuf, -1, &cRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    curX += szCoord.cx;

    SetTextColor(mem, COL_TEXT_MUTED);
    RECT s2 = { curX, 0, curX + szSep.cx, rc.bottom };
    DrawTextW(mem, sep, -1, &s2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    curX += szSep.cx;

    SetTextColor(mem, fpsCol);
    RECT fRc = { curX, 0, curX + szFps.cx + 2, rc.bottom };
    DrawTextW(mem, fpsBuf, -1, &fRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    curX += szFps.cx;

    SetTextColor(mem, COL_TEXT_MUTED);
    RECT s3 = { curX, 0, curX + szSep.cx, rc.bottom };
    DrawTextW(mem, sep, -1, &s3, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    curX += szSep.cx;

    SetTextColor(mem, online >= 0 ? COL_LED_ON : COL_TEXT_MUTED);
    RECT oRc = { curX, 0, rightLimit, rc.bottom };
    DrawTextW(mem, onlineBuf, -1, &oRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(mem, oldF);

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

LRESULT CALLBACK BotUI::InfoHudWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    BotUI* self = reinterpret_cast<BotUI*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<BotUI*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return 0;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        self->PaintInfoHud(hdc, rc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    switch (msg) {
    case WM_SETCURSOR:
        self->EnsureBotCursorVisible(LoadCursorW(nullptr, IDC_SIZEALL));
        return TRUE;
    case WM_LBUTTONDOWN: {
        RECT cli = {};
        if (!self->gameHwnd_ || !GetClientRect(self->gameHwnd_, &cli)) return 0;
        int cliW = cli.right - cli.left;
        int cliH = cli.bottom - cli.top;
        auto& cfg = GetBotEngine().config;
        int ox = cfg.infoHudOffsetX;
        int oy = cfg.infoHudOffsetY;
        if (ox < 0 || oy < 0) {
            ox = 10;
            oy = 6;
        }
        ox = std::max(0, std::min(ox, cliW - INFO_HUD_W));
        oy = std::max(0, std::min(oy, cliH - INFO_HUD_H));
        self->infoHudDragging_ = true;
        self->infoHudDragStartOffX_ = ox;
        self->infoHudDragStartOffY_ = oy;
        GetCursorPos(&self->infoHudDragStartScreen_);
        SetCapture(hwnd);
        self->EnsureBotCursorVisible(LoadCursorW(nullptr, IDC_SIZEALL));
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (self->infoHudDragging_) {
            POINT pt = {};
            GetCursorPos(&pt);
            int dx = pt.x - self->infoHudDragStartScreen_.x;
            int dy = pt.y - self->infoHudDragStartScreen_.y;
            RECT cli = {};
            int cliW = 0, cliH = 0;
            if (self->gameHwnd_ && GetClientRect(self->gameHwnd_, &cli)) {
                cliW = cli.right - cli.left;
                cliH = cli.bottom - cli.top;
            }
            int maxX = std::max(0, cliW - INFO_HUD_W);
            int maxY = std::max(0, cliH - INFO_HUD_H);
            auto& cfg = GetBotEngine().config;
            cfg.infoHudOffsetX = std::max(0, std::min(maxX, self->infoHudDragStartOffX_ + dx));
            cfg.infoHudOffsetY = std::max(0, std::min(maxY, self->infoHudDragStartOffY_ + dy));
            self->UpdateInfoHudPosition();
            return 0;
        }
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        if (self->infoHudDragging_) {
            self->infoHudDragging_ = false;
            if (msg == WM_LBUTTONUP && GetCapture() == hwnd) {
                ReleaseCapture();
            }
            GetBotEngine().SaveConfig();
            self->SyncCursorVisibility();
        }
        return 0;
    case WM_RBUTTONUP: {
        auto& cfg = GetBotEngine().config;
        cfg.infoHudOffsetX = -1;
        cfg.infoHudOffsetY = -1;
        self->UpdateInfoHudPosition();
        GetBotEngine().SaveConfig();
        return 0;
    }
    case WM_MOUSELEAVE:
        self->SyncCursorVisibility();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void BotUI::PaintPanel(HDC hdcScreen, const RECT& rc) {
    HDC hdc = CreateCompatibleDC(hdcScreen);
    HBITMAP bmp = CreateCompatibleBitmap(hdcScreen, rc.right, rc.bottom);
    HBITMAP oldBmp = static_cast<HBITMAP>(SelectObject(hdc, bmp));

    const auto& eng = GetBotEngine();
    const auto& ps = eng.stats.lastPlayer;

    // 1. 90s Classic N-Age Khaki-Olive Metallic Frame with 3D Bevel & Brass Rivets
    FillVertGrad(hdc, rc, COL_FRAME_TOP, COL_FRAME_BOT);
    RECT outerBevel = { 1, 1, rc.right - 1, rc.bottom - 1 };
    Draw3DBevelFrame(hdc, outerBevel, COL_FRAME_HI, COL_FRAME_SHAD);
    DrawBorderRect(hdc, rc, COL_FRAME_OUTER);
    DrawBrassRivet(hdc, 6, 6);
    DrawBrassRivet(hdc, rc.right - 7, 6);
    DrawBrassRivet(hdc, 6, rc.bottom - 7);
    DrawBrassRivet(hdc, rc.right - 7, rc.bottom - 7);

    // 2. Classic Dark Olive Title Strip (6..30) with champagne-gold left accent
    RECT hdr = { 12, 6, rc.right - 12, 30 };
    FillVertGrad(hdc, hdr, COL_HDR_TOP, COL_HDR_BOT);
    Draw3DBevelFrame(hdc, hdr, COL_FRAME_SHAD, COL_BORDER_DIM);
    DrawBorderRect(hdc, hdr, COL_BORDER_DARK);
    RECT hdrAccent = { hdr.left + 1, hdr.top + 1, hdr.left + 4, hdr.bottom - 1 };
    HBRUSH hAccBr = CreateSolidBrush(COL_BORDER_GOLD);
    FillRect(hdc, &hdrAccent, hAccBr);
    DeleteObject(hAccBr);

    COLORREF ledCol = eng.stats.pvpAlertActive ? COL_LED_ALERT
                    : (eng.stats.running ? (eng.stats.paused || eng.stats.resting ? COL_LED_PAUSE : COL_LED_ON) : COL_LED_OFF);
    HBRUSH ledBr = CreateSolidBrush(ledCol);
    HPEN ledPen = CreatePen(PS_SOLID, 1, COL_BORDER_DARK);
    HBRUSH oldBr = static_cast<HBRUSH>(SelectObject(hdc, ledBr));
    HPEN oldPen = static_cast<HPEN>(SelectObject(hdc, ledPen));
    Ellipse(hdc, 21, 13, 31, 23);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(ledBr);
    DeleteObject(ledPen);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, COL_TEXT_GOLD);
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, fontTitle_));
    RECT titleRc = { 37, 6, rc.right - 44, 30 };
    DrawTextW(hdc, L"N-STATION  •  AUTO-BOT 90s", -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(hdc, oldF);

    // Close [X] button inside right side of title bar
    RECT closeRc = { rc.right - 36, 9, rc.right - 16, 27 };
    DrawBevelButton(hdc, closeRc, L"X", COL_BTN_OLIVE_T, COL_BTN_OLIVE_B, COL_BORDER_DIM, COL_TEXT_MAIN, false);

    // 3. Recessed Interior Cavity (8..W-8, 34..H-8)
    RECT cavity = { 8, 34, rc.right - 8, rc.bottom - 8 };
    FillRect(hdc, &cavity, brushBg_);
    DrawBorderRect(hdc, cavity, COL_BORDER_DIM);

    // 4. Compact Telemetry Card (38..108)
    RECT card = { 14, 38, rc.right - 14, 108 };
    FillRect(hdc, &card, brushCard_);
    DrawBorderRect(hdc, card, COL_BORDER_DIM);

    std::wstring charW = ps.name.empty() ? L"-" : AnsiToWideCP874(ps.name);
    wchar_t infoLine[128];
    _snwprintf_s(infoLine, _countof(infoLine), _TRUNCATE, L"%s  Lv.%d  •  X:%.0f Z:%.0f", charW.c_str(), ps.level, ps.x, ps.z);
    oldF = static_cast<HFONT>(SelectObject(hdc, fontBold_));
    SetTextColor(hdc, COL_TEXT_GOLD);
    RECT infoRc = { 20, 42, rc.right - 104, 58 };
    DrawTextW(hdc, infoLine, -1, &infoRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    // Durability Badge (top-right inside telemetry card)
    wchar_t durBadge[48];
    COLORREF durCol = COL_TEXT_MUTED;
    if (eng.stats.durability.hasEquipped) {
        _snwprintf_s(durBadge, _countof(durBadge), _TRUNCATE, nage::Tr(L"ทนทาน: %d%%", L"Dur: %d%%", L"耐久: %d%%"), eng.stats.durability.lowestPct);
        durCol = (eng.stats.durability.lowestPct <= eng.config.durabilityMinPercent) ? COL_LED_ALERT
               : (eng.stats.durability.lowestPct <= 35 ? COL_LED_PAUSE : COL_LED_ON);
    } else {
        _snwprintf_s(durBadge, _countof(durBadge), _TRUNCATE, nage::Tr(L"ทนทาน: -", L"Dur: -", L"耐久: -"));
    }
    SelectObject(hdc, fontSmall_);
    SetTextColor(hdc, durCol);
    RECT durRc = { rc.right - 102, 42, rc.right - 20, 58 };
    DrawTextW(hdc, durBadge, -1, &durRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    // HP / SP / STM mini bars
    wchar_t hpTxt[48], spTxt[48], stmTxt[48];
    _snwprintf_s(hpTxt, _countof(hpTxt), _TRUNCATE, L"HP %d/%d", ps.hp, ps.maxHp);
    _snwprintf_s(spTxt, _countof(spTxt), _TRUNCATE, L"SP %d/%d", ps.sp, ps.maxSp);
    _snwprintf_s(stmTxt, _countof(stmTxt), _TRUNCATE, L"STM %d/%d", ps.stm, ps.maxStm);
    DrawProgressBar(hdc, { 20, 62, 132, 78 }, ps.hp, ps.maxHp, COL_HP_BAR, hpTxt, fontSmall_);
    DrawProgressBar(hdc, { 138, 62, 250, 78 }, ps.sp, ps.maxSp, COL_SP_BAR, spTxt, fontSmall_);
    DrawProgressBar(hdc, { 256, 62, 368, 78 }, ps.stm, ps.maxStm, COL_STM_BAR, stmTxt, fontSmall_);

    // Row 3: Compact status + right kill/loot counters
    SelectObject(hdc, fontSmall_);
    COLORREF stCol = eng.stats.pvpAlertActive ? COL_LED_ALERT
                   : (eng.stats.bagFull || eng.stats.resting || eng.stats.warMapLocked ? COL_LED_PAUSE
                   : (eng.stats.running ? COL_LED_ON : COL_TEXT_MUTED));
    SetTextColor(hdc, stCol);
    RECT stRc = { 20, 84, 224, 102 };
    DrawTextW(hdc, eng.stats.statusText.c_str(), -1, &stRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    SetTextColor(hdc, COL_TEXT_MAIN);
    wchar_t cntLine[96];
    _snwprintf_s(cntLine, _countof(cntLine), _TRUNCATE, nage::Tr(L"ฆ่า %d  •  เก็บ %d", L"Kill %d  •  Loot %d", L"击杀 %d  •  拾取 %d"), eng.stats.kills, eng.stats.lootCount);
    RECT cntRc = { 226, 84, 368, 102 };
    DrawTextW(hdc, cntLine, -1, &cntRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    // 5. 4-Tab Bar (114..140)
    const wchar_t* tabLabels[4] = {
        nage::Tr(L"หลัก", L"Main", L"主页"),
        nage::Tr(L"ยา / บัพ", L"Pot / Buff", L"药水/增益"),
        nage::Tr(L"กรอง", L"Filter", L"过滤"),
        nage::Tr(L"ป้องกัน", L"Guard", L"防护")
    };
    const int tabEdges[5] = { 14, 104, 194, 284, rc.right - 14 };
    for (int t = 0; t < 4; ++t) {
        int left = tabEdges[t];
        int right = (t == 3) ? tabEdges[4] : (tabEdges[t + 1] - 2);
        RECT trc = { left, 114, right, 140 };
        bool active = (t == activeTab_);
        DrawBevelButton(hdc, trc, tabLabels[t],
            active ? RGB(152, 132, 76)   : COL_BTN_OLIVE_T,
            active ? COL_BG_CARD         : COL_BTN_OLIVE_B,
            active ? COL_BORDER_GOLD     : COL_BORDER_DIM,
            active ? COL_TEXT_MAIN       : COL_TEXT_MUTED, false);
        if (active) {
            RECT topCap = { trc.left + 2, trc.top + 1, trc.right - 2, trc.top + 3 };
            HBRUSH capBr = CreateSolidBrush(COL_BORDER_GOLD);
            FillRect(hdc, &topCap, capBr);
            DeleteObject(capBr);
        }
    }

    // 6. Tab Content Frame (140..422)
    RECT body = { 14, 140, rc.right - 14, PANEL_H - 70 };
    FillRect(hdc, &body, brushCard_);
    DrawBorderRect(hdc, body, COL_BORDER_DARK);
    RECT bodyIn = { body.left + 1, body.top + 1, body.right - 1, body.bottom - 1 };
    DrawBorderRect(hdc, bodyIn, COL_BORDER_DIM);

    // Short painted labels & dividers
    SelectObject(hdc, fontSmall_);
    SetTextColor(hdc, COL_TEXT_MUTED);
    int ty = 148;

    auto drawSep = [&](int y) {
        HPEN sep = CreatePen(PS_SOLID, 1, COL_BORDER_DIM);
        HPEN oldP = static_cast<HPEN>(SelectObject(hdc, sep));
        MoveToEx(hdc, 20, y, nullptr);
        LineTo(hdc, rc.right - 20, y);
        SelectObject(hdc, oldP);
        DeleteObject(sep);
    };

    if (activeTab_ == 0) {
        RECT rm = { 247, ty + 111, 264, ty + 131 };
        DrawTextW(hdc, L"m", -1, &rm, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT sSk = { 20, ty + 141, 246, ty + 156 };
        DrawTextW(hdc, nage::Tr(L"สกิลโจมตี (F1–F5)", L"Attack Skills (F1–F5)", L"攻击技能 (F1–F5)"), -1, &sSk, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT ms = { 345, ty + 160, 370, ty + 182 };
        DrawTextW(hdc, L"ms", -1, &ms, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        drawSep(ty + 218);
        RECT hudHint = { 20, ty + 258, 368, ty + 274 };
        DrawTextW(hdc, nage::Tr(L"Alt+ลากซ้าย ย้ายกรอบ HP/SP หรือ F1–F5  •  Alt+คลิกขวา รีเซ็ต", L"Alt+Drag moves HP/SP or F1–F5  •  Alt+RightClick resets", L"Alt+左键拖动移动 HP/SP 或 F1–F5  •  Alt+右键重置"), -1, &hudHint, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else if (activeTab_ == 1) {
        for (int i = 0; i < 3; ++i) {
            int ry = ty + 5 + i * 30;
            RECT lt = { 98, ry, 110, ry + 22 };
            DrawTextW(hdc, L"<", -1, &lt, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            RECT pc = { 150, ry, 164, ry + 22 };
            DrawTextW(hdc, L"%", -1, &pc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }

        RECT cd = { 20, ty + 97, 40, ty + 119 };
        DrawTextW(hdc, L"CD", -1, &cd, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT ms = { 92, ty + 97, 116, ty + 119 };
        DrawTextW(hdc, L"ms", -1, &ms, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT slt = { 244, ty + 97, 256, ty + 119 };
        DrawTextW(hdc, L"<", -1, &slt, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        RECT spc = { 296, ty + 97, 314, ty + 119 };
        DrawTextW(hdc, L"%", -1, &spc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT rhp = { 100, ty + 125, 119, ty + 147 };
        DrawTextW(hdc, L"HP", -1, &rhp, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT rsp = { 160, ty + 125, 179, ty + 147 };
        DrawTextW(hdc, L"SP", -1, &rsp, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT rrs = { 220, ty + 125, 242, ty + 147 };
        DrawTextW(hdc, nage::Tr(L"ต่อ", L"To", L"至"), -1, &rrs, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT rpc = { 282, ty + 125, 298, ty + 147 };
        DrawTextW(hdc, L"%", -1, &rpc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        drawSep(ty + 154);

        for (int i = 0; i < 3; ++i) {
            int ry = ty + 160 + i * 26;
            RECT su = { 255, ry, 272, ry + 22 };
            DrawTextW(hdc, nage::Tr(L"วิ", L"s", L"秒"), -1, &su, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
        RECT psu = { 255, ty + 241, 272, ty + 263 };
        DrawTextW(hdc, nage::Tr(L"วิ", L"s", L"秒"), -1, &psu, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else if (activeTab_ == 2) {
        RECT mfLbl = { 20, ty + 3, 266, ty + 23 };
        DrawTextW(hdc, nage::Tr(L"กรองมอน (คั่นด้วย ,)", L"Monster Filter (comma-sep)", L"怪物过滤 (逗号分隔)"), -1, &mfLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        drawSep(ty + 58);

        RECT rng = { 140, ty + 95, 172, ty + 117 };
        DrawTextW(hdc, nage::Tr(L"ระยะ", L"Dist", L"范围"), -1, &rng, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT rm = { 220, ty + 95, 238, ty + 117 };
        DrawTextW(hdc, L"m", -1, &rm, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        drawSep(ty + 124);
        RECT hint = { 20, ty + 157, 368, ty + 178 };
        DrawTextW(hdc, nage::Tr(L"คลิกของด้านล่างเพื่อเลือก/ยกเลิก ได้หลายอย่าง (พิมพ์เองคั่นด้วย ,)", L"Click items below to pick several (typed: use ,)", L"点击下方物品可多选 (手动输入用 , 分隔)"), -1, &hint, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    } else if (activeTab_ == 3) {
        RECT le = { 166, ty + 7, 184, ty + 29 };
        DrawTextW(hdc, L"<=", -1, &le, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        RECT pc = { 232, ty + 7, 248, ty + 29 };
        DrawTextW(hdc, L"%", -1, &pc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        drawSep(ty + 110);

        RECT sc = { 20, ty + 118, rc.right - 20, ty + 258 };
        FillRect(hdc, &sc, brushEdit_);
        Draw3DBevelFrame(hdc, sc, COL_BORDER_DARK, COL_BORDER_DIM);

        SelectObject(hdc, fontBold_);
        SetTextColor(hdc, COL_TEXT_GOLD);
        RECT stTitle = { 28, ty + 124, 268, ty + 144 };
        DrawTextW(hdc, nage::Tr(L"สถิติการฟาร์ม", L"Farm Stats", L"挂机统计"), -1, &stTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    // Bottom Hotkey & Drag Hint
    SelectObject(hdc, fontSmall_);
    SetTextColor(hdc, COL_TEXT_MUTED);
    RECT hint = { 14, PANEL_H - 24, rc.right - 14, PANEL_H - 10 };
    DrawTextW(hdc, nage::Tr(L"F9 เปิด/ปิด  •  Home ซ่อน  •  ลากหัวเพื่อย้าย", L"F9 Toggle  •  Home Hide  •  Drag to Move", L"F9 开关  •  Home 隐藏  •  拖动面板移动"), -1, &hint, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldF);

    BitBlt(hdcScreen, 0, 0, rc.right, rc.bottom, hdc, 0, 0, SRCCOPY);
    SelectObject(hdc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(hdc);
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

    case WM_SETCURSOR: {
        HCURSOR cur = self->hudDragging_
            ? LoadCursorW(nullptr, IDC_SIZEALL)
            : LoadCursorW(nullptr, IDC_HAND);
        self->EnsureBotCursorVisible(cur);
        return TRUE;
    }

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
        int part = (x < 94) ? 1 : 2;
        if (part != self->hudHoverPart_) {
            self->hudHoverPart_ = part;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->hudHoverPart_ = 0;
        InvalidateRect(hwnd, nullptr, FALSE);
        self->SyncCursorVisibility();
        return 0;

    case WM_LBUTTONDOWN: {
        int x = LOWORD(lp);
        if (x < 94) {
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
        self->EnsureBotCursorVisible(LoadCursorW(nullptr, IDC_SIZEALL));
        return 0;
    }
    case WM_RBUTTONUP:
    case WM_CAPTURECHANGED:
        if (self->hudDragging_) {
            self->hudDragging_ = false;
            if (msg == WM_RBUTTONUP && GetCapture() == hwnd) {
                ReleaseCapture();
            }
            GetBotEngine().SaveConfig();
            self->SyncCursorVisibility();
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

    case WM_SETCURSOR: {
        HWND target = reinterpret_cast<HWND>(wp);
        HCURSOR cur = LoadCursorW(nullptr, IDC_ARROW);
        if (self->panelDragging_) {
            cur = LoadCursorW(nullptr, IDC_SIZEALL);
        } else if (target == hwnd) {
            POINT pt = {};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            RECT rc = {};
            GetClientRect(hwnd, &rc);
            if ((pt.y >= 6 && pt.y <= 30 && pt.x >= rc.right - 38 && pt.x <= rc.right - 12) ||
                (pt.y >= 114 && pt.y <= 140 && pt.x >= 14 && pt.x <= rc.right - 14)) {
                cur = LoadCursorW(nullptr, IDC_HAND);
            } else if (pt.y >= 0 && pt.y <= 34) {
                cur = LoadCursorW(nullptr, IDC_SIZEALL);
            }
        } else if (target && IsWindow(target)) {
            wchar_t cls[32] = {};
            GetClassNameW(target, cls, 31);
            if (_wcsicmp(cls, L"Edit") == 0) {
                cur = LoadCursorW(nullptr, IDC_IBEAM);
            } else if (_wcsicmp(cls, L"Button") == 0 || _wcsicmp(cls, L"ComboBox") == 0) {
                cur = LoadCursorW(nullptr, IDC_HAND);
            }
        }
        self->EnsureBotCursorVisible(cur);
        return TRUE;
    }

    case WM_MOUSEMOVE: {
        if (self->panelDragging_) {
            POINT pt = {};
            GetCursorPos(&pt);
            int newX = self->panelDragStartWinX_ + (pt.x - self->panelDragStartScreen_.x);
            int newY = self->panelDragStartWinY_ + (pt.y - self->panelDragStartScreen_.y);
            self->ClampPanelToVirtualScreen(newX, newY);
            SetWindowPos(hwnd, nullptr, newX, newY, 0, 0,
                SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }

    case WM_MOUSELEAVE:
        self->SyncCursorVisibility();
        return 0;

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
                running
                    ? nage::Tr(L"หยุดบอท (F9)", L"Stop Bot (F9)", L"停止挂机 (F9)")
                    : nage::Tr(L"เริ่มบอท (F9)", L"Start Bot (F9)", L"启动挂机 (F9)"),
                running ? COL_BTN_STOP_T : COL_BTN_START_T,
                running ? COL_BTN_STOP_B : COL_BTN_START_B,
                running ? RGB(232, 138, 122) : COL_FRAME_HI,
                RGB(255, 252, 240), pressed);
            return TRUE;
        }
        if (dis->CtlID == ID_BTN_SAVE || dis->CtlID == ID_BTN_SET_ANCHOR ||
            dis->CtlID == ID_BTN_TEST_BUFF || dis->CtlID == ID_BTN_PRESET_FULL ||
            dis->CtlID == ID_BTN_PRESET_ASST || dis->CtlID == ID_BTN_SCAN_MONS ||
            dis->CtlID == ID_BTN_RESET_STATS) {
            wchar_t txt[64] = {};
            GetWindowTextW(dis->hwndItem, txt, 63);
            COLORREF top = (dis->CtlID == ID_BTN_PRESET_FULL) ? COL_BTN_GREEN_T : COL_BTN_OLIVE_T;
            COLORREF bot = (dis->CtlID == ID_BTN_PRESET_FULL) ? COL_BTN_GREEN_B : COL_BTN_OLIVE_B;
            COLORREF rim = (dis->CtlID == ID_BTN_PRESET_FULL) ? COL_LED_ON : COL_BORDER_DIM;
            self->DrawBevelButton(dis->hDC, dis->rcItem, txt, top, bot, rim, COL_TEXT_MAIN, pressed);
            return TRUE;
        }
        if (dis->CtlID >= ID_TOG_HUNT && dis->CtlID <= ID_TOG_HUD_MOVE) {
            wchar_t txt[64] = {};
            GetWindowTextW(dis->hwndItem, txt, 63);
            bool active = self->IsToggleActive(static_cast<int>(dis->CtlID));
            bool locked = (dis->CtlID == ID_TOG_BLOCK_WAR);
            bool centerOnly = (dis->CtlID >= ID_TOG_SKILL_BASE && dis->CtlID < ID_TOG_SKILL_BASE + 5);
            self->DrawTogglePill(dis->hDC, dis->rcItem, txt, active, pressed, locked, centerOnly);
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
        if (y >= 6 && y <= 30 && x >= rc.right - 38 && x <= rc.right - 12) {
            self->TogglePanel();
            return 0;
        }
        // 4-Tab Bar (y 114..140) - matches tabEdges in PaintPanel
        if (y >= 114 && y <= 140 && x >= 14 && x <= rc.right - 14) {
            const int tabEdges[5] = { 14, 104, 194, 284, rc.right - 14 };
            for (int idx = 0; idx < 4; ++idx) {
                if (x >= tabEdges[idx] && x < tabEdges[idx + 1]) {
                    self->SwitchTab(idx);
                    break;
                }
            }
            return 0;
        }
        // Drag panel freely from titlebar OR any empty non-control area
        self->panelDragging_ = true;
        SetCapture(hwnd);
        GetCursorPos(&self->panelDragStartScreen_);
        RECT wr = {};
        GetWindowRect(hwnd, &wr);
        self->panelDragStartWinX_ = wr.left;
        self->panelDragStartWinY_ = wr.top;
        self->EnsureBotCursorVisible(LoadCursorW(nullptr, IDC_SIZEALL));
        return 0;
    }

    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED: {
        if (self->panelDragging_) {
            self->panelDragging_ = false;
            if (msg == WM_LBUTTONUP && GetCapture() == hwnd) {
                ReleaseCapture();
            }
            RECT wr = {};
            GetWindowRect(hwnd, &wr);
            POINT tl = { 0, 0 };
            if (self->gameHwnd_ && IsWindow(self->gameHwnd_)) {
                ClientToScreen(self->gameHwnd_, &tl);
            }
            auto& cfg = GetBotEngine().config;
            cfg.panelPosSaved = true;
            cfg.panelOffsetX = wr.left - tl.x;
            cfg.panelOffsetY = wr.top - tl.y;
            GetBotEngine().SaveConfig();
            self->SyncCursorVisibility();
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
            self->configDirtyTick_ = 0;
            GetBotEngine().SaveConfig();
            GetBotEngine().stats.statusText = nage::Tr(L"บันทึกการตั้งค่าเรียบร้อยแล้ว", L"Settings saved", L"设置已保存");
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
            self->MarkConfigDirty();
            self->SyncControlsFromConfig();
            self->InvalidateToggleButtons();
            GetBotEngine().stats.statusText = nage::Tr(L"ฟาร์มเต็มระบบ", L"Full Auto Farm", L"全自动挂机");
            self->RefreshFromEngine();
            return 0;
        }
        if (id == ID_BTN_PRESET_ASST && code == BN_CLICKED) {
            GetBotEngine().ApplyPresetManualAssist();
            self->MarkConfigDirty();
            self->SyncControlsFromConfig();
            self->InvalidateToggleButtons();
            GetBotEngine().stats.statusText = nage::Tr(L"ช่วยเล่นมือ", L"Manual Assist", L"手动辅助");
            self->RefreshFromEngine();
            return 0;
        }
        if (id == ID_BTN_SCAN_MONS && code == BN_CLICKED) {
            std::string found = GetBotEngine().CaptureNearbyMonsterNames();
            if (!found.empty()) {
                SetEditAnsi(self->edtMonFilterList_, found);
                self->ApplyControlsToConfig();
                GetBotEngine().stats.statusText = nage::Tr(L"ดึงรายชื่อมอนแล้ว", L"Monster list scanned", L"已扫描周围怪物");
            } else {
                GetBotEngine().stats.statusText = nage::Tr(L"ไม่พบมอนใกล้ตัว", L"No monsters nearby", L"附近未发现怪物");
            }
            self->RefreshFromEngine();
            return 0;
        }
        if (id == ID_BTN_RESET_STATS && code == BN_CLICKED) {
            GetBotEngine().ResetSessionStats();
            self->RefreshFromEngine();
            return 0;
        }
        if (code == BN_CLICKED && id >= ID_TOG_HUNT && id <= ID_TOG_HUD_MOVE) {
            self->HandleToggleClick(id);
            self->MarkConfigDirty();
            return 0;
        }
        if (id == ID_LST_DROPS) {
            if (code == LBN_SELCHANGE) self->OnDropListClick(); // same number as CBN_SELCHANGE
            return 0;
        }
        if (code == CBN_SELCHANGE || code == EN_CHANGE) {
            self->ApplyControlsToConfig();
            self->MarkConfigDirty();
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
