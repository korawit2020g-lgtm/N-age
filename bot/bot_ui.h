#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>
#include <vector>

namespace nage {

class BotUI {
public:
    bool Init(HWND gameHwnd);
    void Shutdown();
    void OnTimerTick();
    void OnGameWindowMoved();
    void TogglePanel();
    void SetPanelVisible(bool show);
    void SelectTab(int tabIndex);
    void RefreshFromEngine();
    bool IsPanelVisible() const;
    HWND GetHudHwnd() const { return hudHwnd_; }
    HWND GetInfoHudHwnd() const { return infoHudHwnd_; }
    HWND GetPanelHwnd() const { return panelHwnd_; }
    void EnsureBotCursorVisible(HCURSOR cur);
    void SyncCursorVisibility();

private:
    static LRESULT CALLBACK HudWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK InfoHudWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK PanelWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    void CreateFontsAndBrushes();
    void DestroyFontsAndBrushes();
    void CreateHudWindow();
    void CreateInfoHudWindow();
    void CreatePanelWindow();
    void BuildPanelControls();
    void SwitchTab(int tabIndex);
    void SyncControlsFromConfig();
    void ApplyControlsToConfig();
    void MarkConfigDirty();
    void FlushConfig();
    void RefreshDropList();
    void OnDropListClick();
    void RefreshLiveReadout();
    void RefreshQuickSlotCombos();
    void UpdateHudPosition();
    void UpdateInfoHudPosition();
    bool IsWindowOwnedByBotUi(HWND h) const;
    void RestoreGameCursor();
    void ClampPanelToVirtualScreen(int& x, int& y) const;
    void PaintHud(HDC hdc, const RECT& rc);
    void PaintInfoHud(HDC hdc, const RECT& rc);
    void PaintPanel(HDC hdc, const RECT& rc);
    void DrawBevelButton(HDC hdc, const RECT& rc, const wchar_t* text, COLORREF topCol, COLORREF botCol, COLORREF borderCol, COLORREF textCol, bool pressed);
    void DrawTogglePill(HDC hdc, const RECT& rc, const wchar_t* text, bool active, bool pressed, bool locked = false, bool centerOnly = false);
    bool IsToggleActive(int ctrlId) const;
    void HandleToggleClick(int ctrlId);
    void InvalidateToggleButtons();

    HWND gameHwnd_ = nullptr;
    HWND hudHwnd_ = nullptr;
    HWND infoHudHwnd_ = nullptr;
    HWND panelHwnd_ = nullptr;
    bool panelOpen_ = false;
    bool initialized_ = false;
    int activeTab_ = 0;
    int hudHoverPart_ = 0; // 0=none, 1=toggle, 2=settings
    bool hudDragging_ = false;
    POINT hudDragStartScreen_ = {};
    int hudDragStartOffX_ = 0;
    int hudDragStartOffY_ = 0;
    bool infoHudDragging_ = false;
    POINT infoHudDragStartScreen_ = {};
    int infoHudDragStartOffX_ = 0;
    int infoHudDragStartOffY_ = 0;
    bool panelDragging_ = false;
    POINT panelDragStartScreen_ = {};
    int panelDragStartWinX_ = 0;
    int panelDragStartWinY_ = 0;
    int cursorShowBoost_ = 0;
    bool syncingControls_ = false;

    // Fonts & Brushes
    HFONT fontMain_ = nullptr;
    HFONT fontBold_ = nullptr;
    HFONT fontSmall_ = nullptr;
    HFONT fontTitle_ = nullptr;
    HBRUSH brushBg_ = nullptr;
    HBRUSH brushCard_ = nullptr;
    HBRUSH brushEdit_ = nullptr;

    // Common footer buttons
    HWND btnStartStop_ = nullptr;
    HWND btnSave_ = nullptr;

    // Tab 0: Main quick toggles, anchor, attack skills, display
    HWND btnPresetFull_ = nullptr;
    HWND btnPresetAssist_ = nullptr;
    HWND chkHuntEnable_ = nullptr;
    HWND btnQuickPot_ = nullptr;
    HWND btnQuickBuff_ = nullptr;
    HWND chkUseAnchor_ = nullptr;
    HWND chkReturnAnchor_ = nullptr;
    HWND edtAnchorRadius_ = nullptr;
    HWND btnSetAnchor_ = nullptr;
    HWND lblAnchorCoord_ = nullptr;
    HWND chkSkillF_[5] = {};
    HWND chkSkillOnly_ = nullptr;
    HWND edtSkillInterval_ = nullptr;
    HWND lblHuntSummary_ = nullptr;
    HWND chkReduceEffects_ = nullptr;
    HWND chkLockCamera_ = nullptr;
    HWND chkShowInfoHud_ = nullptr;
    HWND chkHudMoveMode_ = nullptr;

    // Tab 1: Potion + Auto-Rest + Buff + Party Assist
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
    HWND chkAutoRest_ = nullptr;
    HWND chkAutoRest2_ = nullptr;
    HWND edtRestHp_ = nullptr;
    HWND edtRestSp_ = nullptr;
    HWND edtRestResume_ = nullptr;
    HWND chkBuff_[3] = {};
    HWND cmbBuffSlot_[3] = {};
    HWND edtBuffSec_[3] = {};
    HWND btnTestBuff_ = nullptr;
    HWND chkPartyAssist_ = nullptr;
    HWND cmbPartySlot_ = nullptr;
    HWND edtPartySec_ = nullptr;
    HWND lblPartyStatus_ = nullptr;

    // Tab 2: Monster Filter + Loot Filter + Drops
    HWND cmbMonFilterMode_ = nullptr;
    HWND edtMonFilterList_ = nullptr;
    HWND btnScanMonNames_ = nullptr;
    HWND chkLootEnable_ = nullptr;
    HWND chkLootEnable2_ = nullptr;
    HWND chkLootMoney_ = nullptr;
    HWND chkLootItems_ = nullptr;
    HWND chkWalkToLoot_ = nullptr;
    HWND edtLootRange_ = nullptr;
    HWND cmbLootFilterMode_ = nullptr;
    HWND edtLootFilterList_ = nullptr;
    HWND lblBagStatus_ = nullptr;
    HWND lstDrops_ = nullptr;
    std::vector<std::string> dropRowNames_; // name behind each row of lstDrops_
    std::vector<std::wstring> dropRowText_;
    DWORD configDirtyTick_ = 0;             // last unsaved change, 0 = saved

    // Tab 3: Safety Guards + Farm Stats
    HWND chkDurGuard_ = nullptr;
    HWND edtDurMin_ = nullptr;
    HWND lblDurDetail_ = nullptr;
    HWND chkAntiKs_ = nullptr;
    HWND chkPvpAlert_ = nullptr;
    HWND chkPvpStop_ = nullptr;
    HWND chkBlockWar_ = nullptr;
    HWND lblStatsCard_ = nullptr;
    HWND btnResetStats_ = nullptr;
};

BotUI& GetBotUI();

} // namespace nage
