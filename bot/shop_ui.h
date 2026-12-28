#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <atomic>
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
    static void RequestShutdown();
    void OnTimerTick();
    void OnGameWindowMoved();
    void Toggle();
    void SetVisible(bool show);
    void OpenInboxTab();
    void OpenUpgradeRecoveryTab();
    void OpenTab(int tabIdx);
    void OpenRedeemOverlay();
    void OpenDiscordOrWiki();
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
    void ShowRedeemOverlay(bool show);
    void ShowGiftOverlay(bool show, int mallId = 0, const std::wstring& title = L"", int price = 0, const std::string& currencyType = "points");
    void ShowRecoverOverlay(bool show, int charPropId = 0, const std::string& backupId = "", int itemId = 0, int itemCount = 1, const std::wstring& itemName = L"");
    void ShowBreakConfirmOverlay(bool show, long long breakId = 0, int charPropId = 0, int itemId = 0, const std::wstring& itemName = L"", int upgradeGrade = 0, int feeAmount = 0, const std::string& feeCurrency = "points");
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
    void StartFetchMaps();
    void StartFetchOnlineCount();
    void StartFetchMe();
    void StartFetchBosses();
    void StartFetchCraftCatalog();
    void StartFetchVip();
    void StartFetchMissions();
    void StartFetchOffice(int charPropId);
    void StartFetchRecover(int charPropId);
    void StartFetchUpgradeBreaks();
    void StartRecoverUpgradeBreak(long long breakId, int charPropId);
    void StartLogin(const std::wstring& loginId, const std::wstring& password);
    void StartBuy(int mallId, int quantity, const std::wstring& giftCharName = L"");
    void StartCraft(int recipeId, int charPropId, bool useWarehouse);
    void StartBuyVip(int packageId);
    void StartClaimMission(int missionId);
    void StartSubmitRecover(int charPropId, const std::string& backupId, int itemId, int itemCount, const std::wstring& reason);
    void StartDeliver(long long inboxId, int charPropId);
    void StartPullPendingMileage(int charPropId);
    void StartRedeemCode(const std::wstring& code);
    void StartDailyCheckin();
    void StartClaimLevelReward(int rewardId, int charPropId);
    void StartClaimTopupTier(int tierId);
    void StartPromoteSHero(int charPropId);
    void StartOnlinePulse();
    void StartTmwCreate(int amountBaht);
    void StartTmwConfirm();
    void StartTmwCancel();
    void RequestIconAsync(int itemId);
    void IconWorkerLoop();
    int GetSelectedCharPropId() const;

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
    HWND edtRedeem_ = nullptr;
    HWND btnDoRedeem_ = nullptr;
    HWND btnCancelRedeem_ = nullptr;
    HWND edtGiftChar_ = nullptr;
    HWND btnDoGift_ = nullptr;
    HWND btnCancelGift_ = nullptr;
    HWND edtRecoverReason_ = nullptr;
    HWND btnDoRecover_ = nullptr;
    HWND btnCancelRecover_ = nullptr;
    HWND cmbChar_ = nullptr;

    bool initialized_ = false;
    bool visible_ = false;
    bool loginOverlayOpen_ = false;
    bool redeemOverlayOpen_ = false;
    bool giftOverlayOpen_ = false;
    bool recoverOverlayOpen_ = false;
    bool breakConfirmOpen_ = false;
    long long breakConfirmId_ = 0;
    int breakConfirmCharId_ = 0;
    int breakConfirmItemId_ = 0;
    std::wstring breakConfirmItemName_;
    int breakConfirmGrade_ = 0;
    int breakConfirmFee_ = 0;
    std::string breakConfirmCurrency_ = "points";
    int giftMallId_ = 0;
    std::wstring giftItemTitle_;
    int giftItemPrice_ = 0;
    std::string giftCurrencyType_ = "points";

    int recCharPropId_ = 0;
    std::string recBackupId_;
    int recItemId_ = 0;
    int recItemCount_ = 1;
    std::wstring recItemName_;

    bool dragging_ = false;
    POINT dragStartScreen_ = {};
    int dragStartWinX_ = 0;
    int dragStartWinY_ = 0;
    bool btnDragging_ = false;
    bool btnLeftPendingDrag_ = false;
    bool btnLeftDidDrag_ = false;
    bool btnHasCustomOffset_ = false;
    int btnOffsetX_ = 0;
    int btnOffsetY_ = 0;
    POINT btnDragStartScreen_ = {};
    int btnDragStartOffX_ = 0;
    int btnDragStartOffY_ = 0;
    bool btnHover_ = false;
    int sidebarHoverIdx_ = -1; // -1=none, 0=collapse, 1..8=AUTO..WIKI
    bool sidebarCollapsed_ = false;
    bool sidebarLoadedCfg_ = false;
    bool invTabHover_ = false;
    int invTabHeight_ = 94;
    int cursorShowBoost_ = 0;

    int activeCat_ = 0; // 0..6=mall, 7=CRAFT, 8=VIP, 9=MISSIONS, 10=REWARDS, 11=BOSS, 12=OFFICE/RECOVER, 13=MAIL, 14=TOPUP_QR
    int craftCatFilter_ = 0; // 0=all,1=weapon,2=costume,3=vehicle,4=rare,5=etc
    bool craftUseWarehouse_ = false;
    int officeSubTab_ = 0; // 0=OFFICE (remote warehouse), 1=RECOVER ITEM
    int lastOfficeCharId_ = 0;
    int scrollY_ = 0;
    int hoverBtnIdx_ = -1;
    int hoverGiftBtnIdx_ = -1;
    int hoverTabIdx_ = -1;
    int hoverHeaderBtn_ = 0; // 1=refresh, 2=login/logout, 3=close, 4=topup_qr
    bool hoverPullBtn_ = false;
    bool hoverCheckinBtn_ = false;
    int hoverRewardIdx_ = -1;
    int hoverCraftSub_ = -1; // 0..5=cat filter, 10=warehouse toggle, 100+i=craft btn
    int hoverVipIdx_ = -1;
    int hoverMissionIdx_ = -1;
    int hoverOfficeSub_ = -1; // 0=office, 1=recover, 2=refresh, 100+i=recover item
    int selectedTopupIdx_ = 1;
    int hoverTopupCtrl_ = 0;
    int pendingBuyMallId_ = 0;
    int pendingCraftRecipeId_ = 0;
    int pendingVipPkgId_ = 0;
    int mileageClaimSentTotal_ = 0;
    std::atomic<ULONGLONG> nextOnlinePulseTickMs_{ 0 };
    std::atomic<bool> onlinePulseInFlight_{ false };
    ULONGLONG lastBossTickMs_ = 0;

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
int GetServerOnlineCount(); // -1 = unknown

} // namespace nage
