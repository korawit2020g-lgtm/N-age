#include "stack_mover.h"
#include "game_api.h"
#include "client_i18n.h"
#include <algorithm>
#include <cstdio>

namespace nage {

namespace {

constexpr int kChatColorSystem = 1;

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

} // namespace

StackMover& GetStackMover() {
    static StackMover s_instance;
    return s_instance;
}

bool StackMover::IsTransferring() const {
    return state_ == State::SendingDetach ||
           state_ == State::WaitDetachAck ||
           state_ == State::SendingAttach ||
           state_ == State::WaitAttachAck ||
           state_ == State::SendingDrop ||
           state_ == State::WaitDropAck;
}

bool StackMover::IsActive() const {
    return state_ != State::Idle;
}

void StackMover::ResetToIdle(HWND hwnd) {
    if (hwnd && IsWindow(hwnd)) {
        KillTimer(hwnd, STACK_MOVE_TIMER_ID);
    }
    state_ = State::Idle;
    dropMode_ = false;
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

void StackMover::ArmSource(const InvSlotInfo& slot) {
    state_ = State::Armed;
    dropMode_ = false;
    srcContainer_ = slot.container;
    srcGrid_ = slot.gridIdx;
    srcServerSlot_ = slot.serverSlot;
    srcTblIdx_ = slot.tblIdx;
    itemName_ = FormatItemDisplayName(slot);

    wchar_t buf[320] = {};
    swprintf_s(buf,
        Tr(L"[ยกกอง] เลือก %ls x%d (%ls %d) -> SHIFT/ALT+คลิก ช่องปลายทาง หรือคลิกพื้นเพื่อทิ้ง (ESC ยกเลิก)",
           L"[Stack] Selected %ls x%d (%ls %d) -> SHIFT/ALT+Click target slot or ground to drop (ESC cancel)",
           L"[整组] 已选 %ls x%d (%ls %d) -> SHIFT/ALT+点击 目标栏位或地面丢弃 (ESC 取消)"),
        itemName_.c_str(), slot.count, ContainerLabel(slot.container), slot.serverSlot + 1);
    PushClientChatMessage(buf, kChatColorSystem);
}

void StackMover::HandleIdleClick(const InvSlotInfo& clicked) {
    if (clicked.count <= 0) {
        PushClientChatMessage(Tr(
            L"[ยกกอง] ช่องนี้ว่างเปล่า — กด SHIFT+คลิก หรือ ALT+คลิก กองเพชร/ยาก่อน",
            L"[Stack] Empty slot — SHIFT+Click or ALT+Click a stacked item first",
            L"[整组] 此栏位为空，请先 SHIFT/ALT+点击 宝石或药水堆"), kChatColorSystem);
        return;
    }
    if (clicked.count == 1) {
        PushClientChatMessage(Tr(
            L"[ยกกอง] ช่องนี้มี 1 ชิ้น (คลิกปกติเพื่อย้าย/ทิ้งได้เลย)",
            L"[Stack] Only 1 item here (use normal click to move/drop)",
            L"[整组] 此处仅有 1 个物品（普通点击即可移动或丢弃）"), kChatColorSystem);
        return;
    }
    ArmSource(clicked);
}

bool StackMover::StartTransfer(HWND hwnd, const InvSlotInfo& src, const InvSlotInfo& dst) {
    int maxCnt = (src.maxCount >= 1) ? src.maxCount : 1;
    if (dst.count > 0 && dst.maxCount >= 1) {
        maxCnt = std::min(maxCnt, dst.maxCount);
    }
    int room = (dst.count == 0) ? maxCnt : (maxCnt - dst.count);
    int planned = std::min(src.count, room);
    if (planned <= 0) {
        PushClientChatMessage(Tr(
            L"[ย้ายยกกอง] ช่องปลายทางเต็มแล้ว",
            L"[StackMove] Destination slot is full",
            L"[整组移动] 目标栏位已满"), kChatColorSystem);
        return false;
    }

    dropMode_ = false;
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
    stepStartTick_ = GetTickCount();
    state_ = State::SendingDetach;

    if (!SetTimer(hwnd, STACK_MOVE_TIMER_ID, STACK_MOVE_TICK_MS, nullptr)) {
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[ย้ายยกกอง] ไม่สามารถเริ่มตัวจับเวลาได้ กรุณาลองใหม่",
            L"[StackMove] Failed to start timer, please retry",
            L"[整组移动] 无法启动计时器，请重试"), kChatColorSystem);
        return false;
    }

    wchar_t buf[256] = {};
    swprintf_s(buf,
        Tr(L"[ย้ายยกกอง] กำลังย้าย %ls %d ชิ้น (%ls %d -> %ls %d)... กด ESC เพื่อหยุด",
           L"[StackMove] Moving %ls x%d (%ls %d -> %ls %d)... ESC to stop",
           L"[整组移动] 正在移动 %ls x%d (%ls %d -> %ls %d)... 按 ESC 停止"),
        itemName_.c_str(), plannedCount_,
        ContainerLabel(srcContainer_), srcServerSlot_ + 1,
        ContainerLabel(dstContainer_), dstServerSlot_ + 1);
    PushClientChatMessage(buf, kChatColorSystem);
    BotLog("StackMove START: item=%u tbl=%d %s:%d(slot %d) -> %s:%d(slot %d) planned=%d",
        static_cast<unsigned>(src.itemId), src.tblIdx,
        ContainerCode(srcContainer_), srcGrid_, srcServerSlot_,
        ContainerCode(dstContainer_), dstGrid_, dstServerSlot_, plannedCount_);

    OnTimerTick(hwnd);
    return true;
}

bool StackMover::StartGroundDrop(HWND hwnd, const InvSlotInfo& src) {
    if (src.count <= 0) return false;
    std::string reason;
    if (!CanDropItemTableIdx(src.tblIdx, &reason)) {
        BotLog("StackDrop BLOCKED: item=%u tbl=%d reason=%s",
            static_cast<unsigned>(src.itemId), src.tblIdx, reason.c_str());
        if (reason == "indoor_no_drop") {
            PushClientChatMessage(Tr(
                L"[ทิ้งยกกอง] ทิ้งของในอาคารไม่ได้ (ต้องอยู่ภายนอกอาคาร)",
                L"[StackDrop] Cannot drop items indoors",
                L"[整组丢弃] 室内无法丢弃物品"), kChatColorSystem);
        } else {
            PushClientChatMessage(Tr(
                L"[ทิ้งยกกอง] ไอเท็มนี้ไม่สามารถทิ้งลงพื้นได้",
                L"[StackDrop] This item cannot be dropped",
                L"[整组丢弃] 此物品无法丢弃"), kChatColorSystem);
        }
        state_ = State::Armed;
        return false;
    }

    dropMode_ = true;
    srcContainer_ = src.container;
    dstContainer_ = src.container;
    srcGrid_ = src.gridIdx;
    srcServerSlot_ = src.serverSlot;
    dstGrid_ = -1;
    dstServerSlot_ = -1;
    lastAttachContainer_ = src.container;
    lastAttachGrid_ = -1;
    srcTblIdx_ = src.tblIdx;
    plannedCount_ = src.count;
    movedCount_ = 0;
    itemName_ = FormatItemDisplayName(src);
    cancelRequested_ = false;
    attachRetriedToSrc_ = false;
    stepStartTick_ = GetTickCount();
    state_ = State::SendingDetach;

    if (!SetTimer(hwnd, STACK_MOVE_TIMER_ID, STACK_MOVE_TICK_MS, nullptr)) {
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[ทิ้งยกกอง] ไม่สามารถเริ่มตัวจับเวลาได้ กรุณาลองใหม่",
            L"[StackDrop] Failed to start timer, please retry",
            L"[整组丢弃] 无法启动计时器，请重试"), kChatColorSystem);
        return false;
    }

    wchar_t buf[256] = {};
    swprintf_s(buf,
        Tr(L"[ทิ้งยกกอง] กำลังทิ้ง %ls %d ชิ้น (%ls %d)... กด ESC เพื่อหยุด",
           L"[StackDrop] Dropping %ls x%d (%ls %d)... ESC to stop",
           L"[整组丢弃] 正在丢弃 %ls x%d (%ls %d)... 按 ESC 停止"),
        itemName_.c_str(), plannedCount_, ContainerLabel(srcContainer_), srcServerSlot_ + 1);
    PushClientChatMessage(buf, kChatColorSystem);
    BotLog("StackDrop START: item=%u tbl=%d %s:%d(slot %d) planned=%d",
        static_cast<unsigned>(src.itemId), src.tblIdx,
        ContainerCode(srcContainer_), srcGrid_, srcServerSlot_, plannedCount_);

    OnTimerTick(hwnd);
    return true;
}

bool StackMover::OnLButtonDown(HWND hwnd, int clientX, int clientY) {
    bool modDown = ((GetKeyState(VK_MENU) & 0x8000) != 0) ||
                   ((GetKeyState(VK_SHIFT) & 0x8000) != 0);

    if (IsTransferring()) {
        swallowNextUp_ = true;
        if (modDown) {
            if (!cancelRequested_) {
                cancelRequested_ = true;
                PushClientChatMessage(Tr(
                    L"[ยกกอง] กำลังหยุด...",
                    L"[Stack] Stopping...",
                    L"[整组] 正在停止..."), kChatColorSystem);
            }
        } else {
            DWORD now = GetTickCount();
            if (lastBusyChatTick_ == 0 || (now - lastBusyChatTick_) >= 1500) {
                lastBusyChatTick_ = now;
                PushClientChatMessage(Tr(
                    L"[ยกกอง] กำลังดำเนินการอยู่ กด ESC เพื่อหยุด",
                    L"[Stack] Working... press ESC to stop",
                    L"[整组] 正在处理中，按 ESC 停止"), kChatColorSystem);
            }
        }
        return true;
    }

    if (!modDown || !IsInWorld() || IsChatInputActive()) {
        return false;
    }

    int gx = 0, gy = 0;
    if (!ClientToGameCoords(hwnd, clientX, clientY, gx, gy)) {
        return false;
    }

    InvSlotInfo clicked;
    bool hitSlot = HitTestAnyStackSlot(gx, gy, clicked);

    if (state_ == State::Idle) {
        if (!hitSlot) {
            return false; // Leave ALT+Drag native HUD and normal ground clicks untouched
        }
        swallowNextUp_ = true;
        std::string reason;
        if (!IsInventoryTransferSafe(false, &reason)) {
            BotLog("StackMove BLOCKED (idle): reason=%s", reason.c_str());
            PushClientChatMessage(Tr(
                L"[ยกกอง] กรุณาปิดร้านค้า/หน้าต่างแลกเปลี่ยนก่อนใช้งาน",
                L"[Stack] Close shop/trade/dialog before stack moving",
                L"[整组] 请先关闭商店、交易或对话框"), kChatColorSystem);
            return true;
        }
        if (IsCursorHoldingItem()) {
            PushClientChatMessage(Tr(
                L"[ยกกอง] กรุณาวางไอเท็มที่ถืออยู่บนเมาส์ก่อน แล้วค่อยกด SHIFT/ALT+คลิก",
                L"[Stack] Drop the item on cursor before SHIFT/ALT+Click",
                L"[整组] 请先放下鼠标上的物品再 SHIFT/ALT+点击"), kChatColorSystem);
            return true;
        }
        HandleIdleClick(clicked);
        return true;
    }

    // state_ == State::Armed or State::DropConfirm
    swallowNextUp_ = true;
    std::string reason;
    if (!IsInventoryTransferSafe(false, &reason)) {
        BotLog("StackMove BLOCKED (armed): reason=%s", reason.c_str());
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[ยกกอง] ยกเลิกเพราะเปิดร้านค้า/หน้าต่างอื่นอยู่",
            L"[Stack] Cancelled: shop/trade/dialog opened",
            L"[整组] 已取消：打开了商店/交易/对话框"), kChatColorSystem);
        return true;
    }
    if (IsCursorHoldingItem()) {
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[ยกกอง] กรุณาวางไอเท็มที่ถืออยู่บนเมาส์ก่อน แล้วลองใหม่",
            L"[Stack] Drop the item on cursor first",
            L"[整组] 请先放下鼠标上的物品"), kChatColorSystem);
        return true;
    }

    InvSlotInfo src;
    if (!ReadContainerSlot(srcContainer_, srcGrid_, src) || src.count < 1 || src.tblIdx != srcTblIdx_) {
        ResetToIdle(hwnd);
        if (hitSlot) HandleIdleClick(clicked);
        return true;
    }

    if (!hitSlot) {
        std::string dropReason;
        if (!CanDropItemTableIdx(src.tblIdx, &dropReason)) {
            BotLog("StackDrop BLOCKED (confirm): item=%u tbl=%d reason=%s",
                static_cast<unsigned>(src.itemId), src.tblIdx, dropReason.c_str());
            if (dropReason == "indoor_no_drop") {
                PushClientChatMessage(Tr(
                    L"[ทิ้งยกกอง] ทิ้งของในอาคารไม่ได้ (ต้องอยู่ภายนอกอาคาร)",
                    L"[StackDrop] Cannot drop items indoors",
                    L"[整组丢弃] 室内无法丢弃物品"), kChatColorSystem);
            } else {
                PushClientChatMessage(Tr(
                    L"[ทิ้งยกกอง] ไอเท็มนี้ไม่สามารถทิ้งลงพื้นได้",
                    L"[StackDrop] This item cannot be dropped",
                    L"[整组丢弃] 此物品无法丢弃"), kChatColorSystem);
            }
            return true;
        }

        if (state_ == State::DropConfirm) {
            StartGroundDrop(hwnd, src);
        } else {
            state_ = State::DropConfirm;
            wchar_t buf[320] = {};
            swprintf_s(buf,
                Tr(L"[ทิ้งยกกอง] ยืนยันทิ้ง %ls ทั้งหมด %d ชิ้น ลงพื้น? กด SHIFT+คลิก หรือ ALT+คลิก พื้นอีกครั้งเพื่อยืนยัน (ESC/คลิกขวา ยกเลิก)",
                   L"[StackDrop] Drop ALL %ls x%d on ground? SHIFT/ALT+Click ground again to confirm (ESC/RClick cancel)",
                   L"[整组丢弃] 确认将全部 %ls x%d 丢到地面？再次 SHIFT/ALT+点击 地面确认 (ESC/右键 取消)"),
                itemName_.c_str(), src.count);
            PushClientChatMessage(buf, kChatColorSystem);
        }
        return true;
    }

    // Clicked a slot while Armed or DropConfirm
    state_ = State::Armed;

    if (IsSameSlot(clicked.container, clicked.gridIdx, srcContainer_, srcGrid_)) {
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[ยกกอง] ยกเลิกการเลือกแล้ว",
            L"[Stack] Selection cancelled",
            L"[整组] 已取消选择"), kChatColorSystem);
        return true;
    }

    if (clicked.container == SlotContainer::QuickSlot && !CanAttachToQuickSlot(src.tblIdx)) {
        PushClientChatMessage(Tr(
            L"[ย้ายยกกอง] ไอเท็มนี้ใส่ช่องยา (1-4) ไม่ได้",
            L"[StackMove] This item cannot be placed in QuickSlots (1-4)",
            L"[整组移动] 此物品无法放入快捷栏 (1-4)"), kChatColorSystem);
        return true;
    }

    if (clicked.count == 0 || (clicked.tblIdx == srcTblIdx_ && clicked.count < clicked.maxCount)) {
        StartTransfer(hwnd, src, clicked);
        return true;
    }

    if (clicked.tblIdx == srcTblIdx_ && clicked.count >= clicked.maxCount) {
        wchar_t buf[256] = {};
        swprintf_s(buf, Tr(
            L"[ย้ายยกกอง] ช่องปลายทางเต็มแล้ว (%d/%d) กรุณาเลือกช่องอื่น",
            L"[StackMove] Destination full (%d/%d), pick another slot",
            L"[整组移动] 目标栏位已满 (%d/%d)，请选择其他栏位"),
            clicked.count, clicked.maxCount);
        PushClientChatMessage(buf, kChatColorSystem);
        return true;
    }

    // Different item in destination slot
    if (clicked.count >= 2) {
        ArmSource(clicked);
    } else {
        PushClientChatMessage(Tr(
            L"[ย้ายยกกอง] ช่องปลายทางมีไอเท็มอื่นอยู่ กรุณาเลือกช่องว่างหรือกองชนิดเดียวกัน",
            L"[StackMove] Different item in slot — pick empty or same stack",
            L"[整组移动] 目标栏位有其他物品，请选择空位或同种物品"), kChatColorSystem);
    }
    return true;
}

bool StackMover::OnLButtonUp() {
    if (swallowNextUp_) {
        swallowNextUp_ = false;
        return true;
    }
    return false;
}

bool StackMover::OnRButtonDown(HWND hwnd) {
    if (IsTransferring()) {
        if (!cancelRequested_) {
            cancelRequested_ = true;
            PushClientChatMessage(Tr(
                L"[ยกกอง] กำลังหยุด...",
                L"[Stack] Stopping...",
                L"[整组] 正在停止..."), kChatColorSystem);
        }
        return true;
    }
    if (state_ == State::Armed || state_ == State::DropConfirm) {
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[ยกกอง] ยกเลิกการเลือกแล้ว",
            L"[Stack] Selection cancelled",
            L"[整组] 已取消选择"), kChatColorSystem);
        return true;
    }
    return false;
}

bool StackMover::OnEscapeKey(HWND hwnd) {
    if (IsTransferring()) {
        if (!cancelRequested_) {
            cancelRequested_ = true;
            PushClientChatMessage(Tr(
                L"[ยกกอง] กำลังหยุด...",
                L"[Stack] Stopping...",
                L"[整组] 正在停止..."), kChatColorSystem);
        }
        return true;
    }
    if (state_ == State::Armed || state_ == State::DropConfirm) {
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[ยกกอง] ยกเลิกการเลือกแล้ว",
            L"[Stack] Selection cancelled",
            L"[整组] 已取消选择"), kChatColorSystem);
        return true;
    }
    return false;
}

void StackMover::OnTimerTick(HWND hwnd) {
    if (!IsTransferring()) {
        KillTimer(hwnd, STACK_MOVE_TIMER_ID);
        return;
    }

    if (!IsClientSupported() || !IsInWorld()) {
        BotLog("Stack%s STOP: left world (done=%d/%d)", dropMode_ ? "Drop" : "Move", movedCount_, plannedCount_);
        ResetToIdle(hwnd);
        return;
    }

    PlayerState ps = ReadPlayerState();
    if (!ps.inWorld || ps.dead || ps.hp <= 0) {
        BotLog("Stack%s STOP: player dead/invalid (done=%d/%d)", dropMode_ ? "Drop" : "Move", movedCount_, plannedCount_);
        ResetToIdle(hwnd);
        return;
    }

    bool srcOpen = IsContainerStillOpen(srcContainer_);
    bool dstOpen = dropMode_ ? true : IsContainerStillOpen(dstContainer_);
    if (!srcOpen || !dstOpen) {
        if (state_ == State::SendingDetach && !IsCursorHoldingItem()) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ยกกอง] หยุดแล้วเพราะปิดหน้าต่าง (ดำเนินการสำเร็จ %d/%d ชิ้น)",
                L"[Stack] Stopped (window closed, %d/%d done)",
                L"[整组] 窗口已关闭，已停止 (已完成 %d/%d)"), movedCount_, plannedCount_);
            BotLog("Stack%s STOP: window closed (done=%d/%d)", dropMode_ ? "Drop" : "Move", movedCount_, plannedCount_);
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
                L"[ยกกอง] หยุดแล้ว (สำเร็จ %d/%d ชิ้น)",
                L"[Stack] Stopped (%d/%d done)",
                L"[整组] 已停止 (已完成 %d/%d)"), movedCount_, plannedCount_);
            BotLog("Stack%s CANCELLED: done=%d/%d", dropMode_ ? "Drop" : "Move", movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        if (IsInvPacketPending()) {
            if ((now - stepStartTick_) > STACK_MOVE_ACK_TIMEOUT_MS) {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"[ยกกอง] หมดเวลารอเซิร์ฟเวอร์ (สำเร็จ %d ชิ้น)",
                    L"[Stack] Server timeout (%d done)",
                    L"[整组] 等待服务器超时 (已完成 %d)"), movedCount_);
                BotLog("Stack%s TIMEOUT waiting clear before detach (done=%d/%d)", dropMode_ ? "Drop" : "Move", movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
            }
            return;
        }
        if (IsCursorHoldingItem()) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ยกกอง] หยุดเพราะมีไอเท็มบนเมาส์ (สำเร็จ %d ชิ้น)",
                L"[Stack] Aborted: item on cursor (%d done)",
                L"[整组] 鼠标上有物品，已中止 (已完成 %d)"), movedCount_);
            BotLog("Stack%s ABORT: cursor occupied before detach (done=%d/%d)", dropMode_ ? "Drop" : "Move", movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        InvSlotInfo src;
        if (!ReadContainerSlot(srcContainer_, srcGrid_, src) || src.count <= 0 || src.tblIdx != srcTblIdx_) {
            wchar_t buf[256] = {};
            swprintf_s(buf,
                dropMode_
                    ? Tr(L"[ทิ้งยกกอง] ทิ้ง %ls สำเร็จ %d ชิ้น!", L"[StackDrop] Dropped %ls x%d!", L"[整组丢弃] 成功丢弃 %ls x%d！")
                    : Tr(L"[ย้ายยกกอง] ย้าย %ls สำเร็จ %d ชิ้น!", L"[StackMove] Moved %ls x%d!", L"[整组移动] 成功移动 %ls x%d！"),
                itemName_.c_str(), movedCount_);
            BotLog("Stack%s DONE (src empty): done=%d/%d", dropMode_ ? "Drop" : "Move", movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        if (!dropMode_) {
            InvSlotInfo dst;
            if (!ReadContainerSlot(dstContainer_, dstGrid_, dst) ||
                (dst.count > 0 && (dst.tblIdx != srcTblIdx_ || dst.count >= dst.maxCount))) {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"[ย้ายยกกอง] ย้าย %ls สำเร็จ %d ชิ้น!",
                    L"[StackMove] Moved %ls x%d!",
                    L"[整组移动] 成功移动 %ls x%d！"), itemName_.c_str(), movedCount_);
                BotLog("StackMove DONE (dst full): moved=%d/%d", movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
                return;
            }
        }

        if (!SendContainerDetach(srcContainer_, srcGrid_)) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ยกกอง] หยุดการทำงาน (สำเร็จ %d ชิ้น)",
                L"[Stack] Stopped (%d done)",
                L"[整组] 已停止 (已完成 %d)"), movedCount_);
            BotLog("Stack%s ABORT: SendContainerDetach(%s:%d) failed (done=%d/%d)",
                dropMode_ ? "Drop" : "Move", ContainerCode(srcContainer_), srcGrid_, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        state_ = State::WaitDetachAck;
        stepStartTick_ = now;
        break;
    }

    case State::WaitDetachAck: {
        if (IsInvPacketPending()) {
            if ((now - stepStartTick_) > STACK_MOVE_ACK_TIMEOUT_MS) {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"[ยกกอง] หมดเวลารอเซิร์ฟเวอร์ (สำเร็จ %d ชิ้น)",
                    L"[Stack] Server timeout (%d done)",
                    L"[整组] 等待服务器超时 (已完成 %d)"), movedCount_);
                BotLog("Stack%s TIMEOUT waiting detach ACK (done=%d/%d)", dropMode_ ? "Drop" : "Move", movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
            }
            return;
        }
        int heldTbl = -999;
        if (!IsCursorHoldingItem(&heldTbl) || heldTbl != srcTblIdx_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ยกกอง] หยุดการทำงาน (สำเร็จ %d ชิ้น)",
                L"[Stack] Stopped (%d done)",
                L"[整组] 已停止 (已完成 %d)"), movedCount_);
            BotLog("Stack%s STOP: detach rejected heldTbl=%d expected=%d (done=%d/%d)",
                dropMode_ ? "Drop" : "Move", heldTbl, srcTblIdx_, movedCount_, plannedCount_);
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
                    L"[ทิ้งยกกอง] หมดเวลารอเซิร์ฟเวอร์ (ทิ้งแล้ว %d ชิ้น)",
                    L"[StackDrop] Server timeout (%d dropped)",
                    L"[整组丢弃] 等待服务器超时 (已丢弃 %d)"), movedCount_);
                BotLog("StackDrop TIMEOUT before drop (done=%d/%d)", movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
            }
            return;
        }
        int heldTbl = -999;
        if (!IsCursorHoldingItem(&heldTbl) || heldTbl != srcTblIdx_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ทิ้งยกกอง] หยุดการทิ้ง (ทิ้งสำเร็จ %d ชิ้น)",
                L"[StackDrop] Stopped (%d dropped)",
                L"[整组丢弃] 已停止 (已丢弃 %d)"), movedCount_);
            BotLog("StackDrop ABORT: cursor mismatch before drop heldTbl=%d expected=%d", heldTbl, srcTblIdx_);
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
                L"[ทิ้งยกกอง] ทิ้งไม่สำเร็จ (ทิ้งไปแล้ว %d ชิ้น)",
                L"[StackDrop] Drop failed (%d dropped)",
                L"[整组丢弃] 丢弃失败 (已丢弃 %d)"), movedCount_);
            BotLog("StackDrop ABORT: SendGroundDropAtPlayer failed (done=%d/%d)", movedCount_, plannedCount_);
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
                    L"[ทิ้งยกกอง] หมดเวลารอเซิร์ฟเวอร์ (ทิ้งแล้ว %d ชิ้น)",
                    L"[StackDrop] Server timeout (%d dropped)",
                    L"[整组丢弃] 等待服务器超时 (已丢弃 %d)"), movedCount_);
                BotLog("StackDrop TIMEOUT waiting drop ACK (done=%d/%d)", movedCount_, plannedCount_);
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
                L"[ทิ้งยกกอง] เซิร์ฟเวอร์ปฏิเสธการทิ้ง (ทิ้งสำเร็จ %d ชิ้น)",
                L"[StackDrop] Server rejected drop (%d dropped)",
                L"[整组丢弃] 服务器拒绝丢弃 (已丢弃 %d)"), movedCount_);
            BotLog("StackDrop STOP: drop rejected (done=%d/%d)", movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        ++movedCount_;

        InvSlotInfo src;
        bool okSrc = ReadContainerSlot(srcContainer_, srcGrid_, src);
        if (cancelRequested_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ทิ้งยกกอง] หยุดแล้ว (ทิ้งสำเร็จ %d/%d ชิ้น)",
                L"[StackDrop] Stopped (%d/%d dropped)",
                L"[整组丢弃] 已停止 (已丢弃 %d/%d)"), movedCount_, plannedCount_);
            BotLog("StackDrop STOPPED: done=%d/%d", movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        if (!okSrc || movedCount_ >= plannedCount_ || src.count <= 0 || src.tblIdx != srcTblIdx_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ทิ้งยกกอง] ทิ้ง %ls สำเร็จ %d ชิ้น!",
                L"[StackDrop] Dropped %ls x%d!",
                L"[整组丢弃] 成功丢弃 %ls x%d！"), itemName_.c_str(), movedCount_);
            BotLog("StackDrop DONE: dropped=%d/%d", movedCount_, plannedCount_);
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
                    L"[ย้ายยกกอง] หมดเวลารอเซิร์ฟเวอร์ (ย้ายแล้ว %d ชิ้น)",
                    L"[StackMove] Server timeout (moved %d)",
                    L"[整组移动] 等待服务器超时 (已移动 %d)"), movedCount_);
                BotLog("StackMove TIMEOUT waiting clear before attach (moved=%d/%d)", movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
            }
            return;
        }
        int heldTbl = -999;
        if (!IsCursorHoldingItem(&heldTbl) || heldTbl != srcTblIdx_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ย้ายยกกอง] หยุดการย้าย (ย้ายสำเร็จ %d ชิ้น)",
                L"[StackMove] Stopped (moved %d)",
                L"[整组移动] 已停止移动 (已移动 %d)"), movedCount_);
            BotLog("StackMove ABORT: cursor mismatch before attach heldTbl=%d expected=%d", heldTbl, srcTblIdx_);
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
                L"[ย้ายยกกอง] หยุดการย้าย (ย้ายสำเร็จ %d ชิ้น)",
                L"[StackMove] Stopped (moved %d)",
                L"[整组移动] 已停止移动 (已移动 %d)"), movedCount_);
            BotLog("StackMove ABORT: SendContainerAttach(%s:%d) failed (moved=%d/%d)",
                ContainerCode(targetC), targetGrid, movedCount_, plannedCount_);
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
                    L"[ย้ายยกกอง] หมดเวลารอเซิร์ฟเวอร์ (ย้ายแล้ว %d ชิ้น)",
                    L"[StackMove] Server timeout (moved %d)",
                    L"[整组移动] 等待服务器超时 (已移动 %d)"), movedCount_);
                BotLog("StackMove TIMEOUT waiting attach ACK (moved=%d/%d)", movedCount_, plannedCount_);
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
                L"[ยกกอง] เซิร์ฟเวอร์ปฏิเสธการวางของ (สำเร็จ %d ชิ้น)",
                L"[Stack] Server rejected putdown (%d done)",
                L"[整组] 服务器拒绝放置 (已完成 %d)"), movedCount_);
            BotLog("Stack%s STOP: attach rejected (last=%s:%d done=%d/%d)",
                dropMode_ ? "Drop" : "Move", ContainerCode(lastAttachContainer_), lastAttachGrid_, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        if (!dropMode_ && IsSameSlot(lastAttachContainer_, lastAttachGrid_, dstContainer_, dstGrid_)) {
            ++movedCount_;
        }

        InvSlotInfo src, dst;
        bool okSrc = ReadContainerSlot(srcContainer_, srcGrid_, src);
        bool okDst = dropMode_ ? false : ReadContainerSlot(dstContainer_, dstGrid_, dst);

        if (cancelRequested_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ยกกอง] หยุดแล้ว (สำเร็จ %d/%d ชิ้น)",
                L"[Stack] Stopped (%d/%d done)",
                L"[整组] 已停止 (已完成 %d/%d)"), movedCount_, plannedCount_);
            BotLog("Stack%s STOPPED: done=%d/%d", dropMode_ ? "Drop" : "Move", movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        if (!okSrc || !okDst ||
            movedCount_ >= plannedCount_ ||
            src.count <= 0 || src.tblIdx != srcTblIdx_ ||
            (dst.count > 0 && (dst.tblIdx != srcTblIdx_ || dst.count >= dst.maxCount))) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ย้ายยกกอง] ย้าย %ls สำเร็จ %d ชิ้น!",
                L"[StackMove] Moved %ls x%d successfully!",
                L"[整组移动] 成功移动 %ls x%d！"), itemName_.c_str(), movedCount_);
            BotLog("StackMove DONE: moved=%d/%d", movedCount_, plannedCount_);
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
    if ((state_ == State::Armed || state_ == State::DropConfirm) &&
        (!IsInWorld() || !IsContainerStillOpen(srcContainer_))) {
        ResetToIdle(hwnd);
    }
}

void StackMover::Shutdown(HWND hwnd) {
    ResetToIdle(hwnd);
    swallowNextUp_ = false;
}

} // namespace nage
