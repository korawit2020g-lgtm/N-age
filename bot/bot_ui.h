#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace nage {

class BotUI {
public:
    bool Init(HWND gameHwnd);
    void Shutdown();
    void OnTimerTick();
    void OnGameWindowMoved();
    void TogglePanel();
    void RefreshFromEngine();
    bool IsPanelVisible() const;

private:
    static LRESULT CALLBACK HudWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK PanelWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    void CreateFontsAndBrushes();
    void DestroyFontsAndBrushes();
    void CreateHudWindow();
    void CreatePanelWindow();
    void BuildPanelControls();
    void SwitchTab(int tabIndex);
    void SyncControlsFromConfig();
    void ApplyControlsToConfig();
    void RefreshLiveReadout();
    void RefreshQuickSlotCombos();
    void UpdateHudPosition();
    void PaintHud(HDC hdc, const RECT& rc);
    void PaintPanel(HDC hdc, const RECT& rc);
    void DrawBevelButton(HDC hdc, const RECT& rc, const wchar_t* text, COLORREF topCol, COLORREF botCol, COLORREF borderCol, COLORREF textCol, bool pressed);

    HWND gameHwnd_ = nullptr;
    HWND hudHwnd_ = nullptr;
    HWND panelHwnd_ = nullptr;
    bool panelOpen_ = false;
    bool initialized_ = false;
    int activeTab_ = 0;
    int hudHoverPart_ = 0; // 0=none, 1=toggle, 2=settings
    bool hudDragging_ = false;
    POINT hudDragStartScreen_ = {};
    int hudDragStartOffX_ = 0;
    int hudDragStartOffY_ = 0;
    bool syncingControls_ = false;

    // Fonts & Brushes
    HFONT fontMain_ = nullptr;
    HFONT fontBold_ = nullptr;
    HFONT fontSmall_ = nullptr;
    HFONT fontTitle_ = nullptr;
    HBRUSH brushBg_ = nullptr;
    HBRUSH brushCard_ = nullptr;
    HBRUSH brushEdit_ = nullptr;

    // Control handles grouped by tab
    // Common footer buttons
    HWND btnStartStop_ = nullptr;
    HWND btnSave_ = nullptr;

    // Tab 0: Hunt
    HWND chkHuntEnable_ = nullptr;
    HWND chkUseAnchor_ = nullptr;
    HWND chkReturnAnchor_ = nullptr;
    HWND edtAnchorRadius_ = nullptr;
    HWND btnSetAnchor_ = nullptr;
    HWND lblAnchorCoord_ = nullptr;
    HWND chkSkillF_[5] = {};
    HWND edtSkillInterval_ = nullptr;
    HWND lblHuntSummary_ = nullptr;

    // Tab 1: Potion
    HWND chkHpPot_ = nullptr;
    HWND edtHpPct_ = nullptr;
    HWND cmbHpSlot_ = nullptr;
    HWND chkSpPot_ = nullptr;
    HWND edtSpPct_ = nullptr;
    HWND cmbSpSlot_ = nullptr;
    HWND chkStmPot_ = nullptr;
    HWND edtStmPct_ = nullptr;
    HWND cmbStmSlot_ = nullptr;
    HWND edtPotCooldown_ = nullptr;
    HWND chkSafeStop_ = nullptr;
    HWND edtSafeStopPct_ = nullptr;

    // Tab 2: Buff
    HWND chkBuff_[3] = {};
    HWND cmbBuffSlot_[3] = {};
    HWND edtBuffSec_[3] = {};
    HWND btnTestBuff_ = nullptr;
    HWND lblBuffNote_ = nullptr;

    // Tab 3: Loot
    HWND chkLootEnable_ = nullptr;
    HWND chkLootMoney_ = nullptr;
    HWND chkLootItems_ = nullptr;
    HWND chkWalkToLoot_ = nullptr;
    HWND edtLootRange_ = nullptr;
    HWND lstDrops_ = nullptr;
};

BotUI& GetBotUI();

} // namespace nage
