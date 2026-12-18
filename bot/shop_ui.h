#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace nage {

class ShopUI {
public:
    bool Init(HWND gameHwnd);
    void Shutdown();
    void OnTimerTick();
    void OnGameWindowMoved();
    void Toggle();
    void SetVisible(bool show);
    void OpenInboxTab();
    bool IsVisible() const { return visible_; }
    bool IsShopWindow(HWND h) const;
    HWND GetHwnd() const { return shopHwnd_; }
    HWND GetHudBtnHwnd() const { return shopBtnHwnd_; }
    HWND GetInvTabHwnd() const { return invTabHwnd_; }

private:
    static LRESULT CALLBACK ShopWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK ShopBtnWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK InvTabWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    void CreateShopWindow();
    void CreateShopBtnWindow();
    void CreateInvTabWindow();
    void CreateLoginControls();
    void UpdateShopBtnPosition();
    void UpdateInvTabPosition();
    void ShowLoginOverlay(bool show);
    void LayoutControls();
    void PaintShop(HDC hdc, const RECT& rc);
    void PaintShopBtn(HDC hdc, const RECT& rc);
    void PaintInvTab(HDC hdc, const RECT& rc);
    void EnsureCursorVisible(HCURSOR cur);
    void RestoreCursor();
    void SyncCursorVisibility();
    void ClampToVirtualScreen(int& x, int& y) const;

    void LoadServerBaseUrl();
    void StartFetchCatalog();
    void StartFetchMe();
    void StartLogin(const std::wstring& loginId, const std::wstring& password);
    void StartBuy(int mallId, int quantity);
    void StartDeliver(long long inboxId, int charPropId);
    void StartPullPendingMileage(int charPropId);
    void RequestIconAsync(int itemId);
    void IconWorkerLoop();

    void HandleClick(int x, int y);
    void HandleMouseMove(int x, int y);
    void HandleWheel(int delta);
    int  GetMaxScroll() const;

    HWND gameHwnd_ = nullptr;
    HWND shopHwnd_ = nullptr;
    HWND shopBtnHwnd_ = nullptr;
    HWND invTabHwnd_ = nullptr;
    HWND edtLogin_ = nullptr;
    HWND edtPass_ = nullptr;
    HWND btnDoLogin_ = nullptr;
    HWND btnCancelLogin_ = nullptr;
    HWND cmbChar_ = nullptr;

    bool initialized_ = false;
    bool visible_ = false;
    bool loginOverlayOpen_ = false;
    bool dragging_ = false;
    POINT dragStartScreen_ = {};
    int dragStartWinX_ = 0;
    int dragStartWinY_ = 0;
    bool btnDragging_ = false;
    bool btnHasCustomOffset_ = false;
    int btnOffsetX_ = 0;
    int btnOffsetY_ = 0;
    POINT btnDragStartScreen_ = {};
    int btnDragStartOffX_ = 0;
    int btnDragStartOffY_ = 0;
    bool btnHover_ = false;
    bool invTabHover_ = false;
    int invTabHeight_ = 94;
    int cursorShowBoost_ = 0;

    int activeCat_ = 0; // 0=all,1=fashion_set,2=fashion_head,3=vehicle,4=utility,5=rare,6=inbox
    int scrollY_ = 0;
    int hoverBtnIdx_ = -1;
    int hoverTabIdx_ = -1;
    int hoverHeaderBtn_ = 0; // 1=refresh, 2=login/logout, 3=close
    bool hoverPullBtn_ = false;
    int pendingBuyMallId_ = 0;
    int mileageClaimSentTotal_ = 0;

    HFONT fontMain_ = nullptr;
    HFONT fontBold_ = nullptr;
    HFONT fontSmall_ = nullptr;
    HFONT fontTitle_ = nullptr;
    HBRUSH brushEdit_ = nullptr;
    ULONG_PTR gdipToken_ = 0;

    std::thread iconWorker_;
    std::mutex iconQueueMtx_;
    std::condition_variable iconQueueCv_;
    std::deque<int> iconQueue_;
    bool iconWorkerStop_ = false;
};

ShopUI& GetShopUI();

} // namespace nage
