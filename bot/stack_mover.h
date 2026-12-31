#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <climits>
#include <string>
#include "game_api.h"

namespace nage {

constexpr UINT_PTR STACK_MOVE_TIMER_ID = 0x9A6F;
constexpr UINT STACK_MOVE_TICK_MS = 10;
constexpr DWORD STACK_MOVE_ACK_TIMEOUT_MS = 2500;
constexpr DWORD STACK_BULK_ACK_TIMEOUT_MS = 800;

class StackMover {
public:
    bool OnLButtonDown(HWND hwnd, int clientX, int clientY);
    bool OnLButtonUp(HWND hwnd, int clientX, int clientY);
    void OnCaptureLost();
    bool OnRButtonDown(HWND hwnd, int clientX, int clientY);
    void OnMouseMove(HWND hwnd, int clientX, int clientY);
    void OnWindowInactive(HWND hwnd);
    bool OnEscapeKey(HWND hwnd);
    void OnTimerTick(HWND hwnd);
    void OnSlowWatchdogTick(HWND hwnd);
    void Shutdown(HWND hwnd);
    bool IsActive() const;
    bool IsSplitWindow(HWND h) const;
    bool IsSplitPromptOpen() const;

private:
    enum class State {
        Idle = 0,
        PromptSplit,
        Armed,
        DropConfirm,
        SendingDetach,
        WaitDetachAck,
        WaitBulkAck,
        SendingAttach,
        WaitAttachAck,
        SendingDrop,
        WaitDropAck
    };

    enum class BadgeTone {
        Neutral = 0,
        ValidSlot,
        DropReady,
        DropConfirm,
        Invalid,
        Busy
    };

    bool IsTransferring() const;
    void ResetToIdle(HWND hwnd);
    void FinishTransfer(HWND hwnd, const std::wstring& msg, int colorType = 1);
    void ArmSource(const InvSlotInfo& slot, int splitAmount = 0);
    void OpenSplitPrompt(HWND hwnd, const InvSlotInfo& slot, int clientX, int clientY);
    void CloseSplitPrompt(bool restoreFocus);
    void ConfirmSplitPrompt();
    void ApplySplitPreset(int val);
    void HandleIdleClick(HWND hwnd, const InvSlotInfo& clicked, bool isSplit, int clientX, int clientY);
    bool StartTransfer(HWND hwnd, const InvSlotInfo& src, const InvSlotInfo& dst);
    bool StartGroundDrop(HWND hwnd, const InvSlotInfo& src);
    bool TryQuickTransfer(HWND hwnd, const InvSlotInfo& clicked);
    bool ClientToGameCoords(HWND hwnd, int mx, int my, int& outGx, int& outGy) const;
    void EnsureBadgeWindow(HWND hwnd);
    void HideBadgeWindow();
    void DestroyBadgeWindow();
    void SetBadgeContent(HWND hwnd, const std::wstring& title, const std::wstring& sub,
        BadgeTone tone, int cur, int maxVal, int clientX, int clientY);
    void RepositionBadge(HWND hwnd, int clientX, int clientY);
    void UpdateBadgeForCursor(HWND hwnd, int clientX, int clientY);
    void UpdateBadgeForTransfer(HWND hwnd);
    static LRESULT CALLBACK SplitWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK SplitEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK BadgeWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    State state_ = State::Idle;
    bool dropMode_ = false;
    int splitAmount_ = 0; // 0 = full-stack (Left-Click), > 0 = split-stack (Ctrl+Left-Click)
    HWND gameHwnd_ = nullptr;
    HWND splitWnd_ = nullptr;
    HWND splitEdit_ = nullptr;
    HFONT splitFont_ = nullptr;
    HFONT splitFontBold_ = nullptr;
    HBRUSH splitBgBrush_ = nullptr;
    HBRUSH splitEditBrush_ = nullptr;
    int splitMaxCount_ = 0;
    SlotContainer srcContainer_ = SlotContainer::Inventory;
    SlotContainer dstContainer_ = SlotContainer::Inventory;
    int srcGrid_ = -1;
    int srcServerSlot_ = -1;
    int dstGrid_ = -1;
    int dstServerSlot_ = -1;
    SlotContainer lastAttachContainer_ = SlotContainer::Inventory;
    int lastAttachGrid_ = -1;
    int srcTblIdx_ = -999;
    int plannedCount_ = 0;
    int movedCount_ = 0;
    std::wstring itemName_;
    DWORD stepStartTick_ = 0;
    DWORD lastBusyChatTick_ = 0;
    bool cancelRequested_ = false;
    bool attachRetriedToSrc_ = false;
    uint8_t bulkSeq_ = 0;
    int bulkWant_ = 0;
    bool bulkFallback_ = false;
    bool swallowNextUp_ = false;
    bool dragActive_ = false;
    int dragStartX_ = 0;
    int dragStartY_ = 0;
    HWND badgeWnd_ = nullptr;
    HFONT badgeFont_ = nullptr;
    HFONT badgeFontBold_ = nullptr;
    std::wstring badgeTitle_;
    std::wstring badgeSub_;
    BadgeTone badgeTone_ = BadgeTone::Neutral;
    int badgeProgressCur_ = 0;
    int badgeProgressMax_ = 0;
    int badgeW_ = 0;
    int badgeH_ = 0;
    int badgeLastScreenX_ = INT_MIN;
    int badgeLastScreenY_ = INT_MIN;
    bool badgeVisible_ = false;
};

StackMover& GetStackMover();

} // namespace nage
