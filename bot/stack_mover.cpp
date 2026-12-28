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

} // namespace

StackMover& GetStackMover() {
    static StackMover s_instance;
    return s_instance;
}

bool StackMover::IsTransferring() const {
    return state_ == State::SendingDetach ||
           state_ == State::WaitDetachAck ||
           state_ == State::SendingAttach ||
           state_ == State::WaitAttachAck;
}

bool StackMover::IsActive() const {
    return state_ != State::Idle;
}

void StackMover::ResetToIdle(HWND hwnd) {
    if (hwnd && IsWindow(hwnd)) {
        KillTimer(hwnd, STACK_MOVE_TIMER_ID);
    }
    state_ = State::Idle;
    srcGrid_ = -1;
    srcServerSlot_ = -1;
    dstGrid_ = -1;
    dstServerSlot_ = -1;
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
    srcGrid_ = slot.gridIdx;
    srcServerSlot_ = slot.serverSlot;
    srcTblIdx_ = slot.tblIdx;
    itemName_ = FormatItemDisplayName(slot);

    wchar_t buf[256] = {};
    swprintf_s(buf,
        Tr(L"[ย้ายยกกอง] เลือก %ls x%d (ช่อง %d) -> กด ALT+คลิก ช่องปลายทาง (ESC ยกเลิก)",
           L"[StackMove] Selected %ls x%d (slot %d) -> ALT+Click destination (ESC cancel)",
           L"[整组移动] 已选 %ls x%d (栏位 %d) -> ALT+点击 目标栏位 (ESC 取消)"),
        itemName_.c_str(), slot.count, slot.serverSlot + 1);
    PushClientChatMessage(buf, kChatColorSystem);
}

void StackMover::HandleIdleClick(const InvSlotInfo& clicked) {
    if (clicked.count <= 0) {
        PushClientChatMessage(Tr(
            L"[ย้ายยกกอง] ช่องนี้ว่างเปล่า — กด ALT+คลิก กองไอเท็มที่ต้องการย้ายก่อน",
            L"[StackMove] Empty slot — ALT+Click a stacked item first",
            L"[整组移动] 此栏位为空，请先 ALT+点击 要移动的物品堆"), kChatColorSystem);
        return;
    }
    if (clicked.count == 1) {
        PushClientChatMessage(Tr(
            L"[ย้ายยกกอง] ช่องนี้มี 1 ชิ้น (คลิกปกติเพื่อย้ายได้เลย)",
            L"[StackMove] Only 1 item here (use normal click to move)",
            L"[整组移动] 此处仅有 1 个物品（普通点击即可移动）"), kChatColorSystem);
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

    srcGrid_ = src.gridIdx;
    srcServerSlot_ = src.serverSlot;
    dstGrid_ = dst.gridIdx;
    dstServerSlot_ = dst.serverSlot;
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
        Tr(L"[ย้ายยกกอง] กำลังย้าย %ls %d ชิ้น (ช่อง %d -> ช่อง %d)... กด ESC เพื่อหยุด",
           L"[StackMove] Moving %ls x%d (slot %d -> slot %d)... ESC to stop",
           L"[整组移动] 正在移动 %ls x%d (栏位 %d -> 栏位 %d)... 按 ESC 停止"),
        itemName_.c_str(), plannedCount_, srcServerSlot_ + 1, dstServerSlot_ + 1);
    PushClientChatMessage(buf, kChatColorSystem);
    BotLog("StackMove START: item=%u tbl=%d src=%d(slot %d) dst=%d(slot %d) planned=%d",
        static_cast<unsigned>(src.itemId), src.tblIdx, srcGrid_, srcServerSlot_, dstGrid_, dstServerSlot_, plannedCount_);

    OnTimerTick(hwnd);
    return true;
}

bool StackMover::OnLButtonDown(HWND hwnd, int clientX, int clientY) {
    bool altDown = (GetKeyState(VK_MENU) & 0x8000) != 0;

    if (IsTransferring()) {
        swallowNextUp_ = true;
        if (altDown) {
            if (!cancelRequested_) {
                cancelRequested_ = true;
                PushClientChatMessage(Tr(
                    L"[ย้ายยกกอง] กำลังหยุดการย้าย...",
                    L"[StackMove] Stopping...",
                    L"[整组移动] 正在停止..."), kChatColorSystem);
            }
        } else {
            DWORD now = GetTickCount();
            if (lastBusyChatTick_ == 0 || (now - lastBusyChatTick_) >= 1500) {
                lastBusyChatTick_ = now;
                PushClientChatMessage(Tr(
                    L"[ย้ายยกกอง] กำลังย้ายของอยู่ กด ESC เพื่อหยุด",
                    L"[StackMove] Moving items... press ESC to stop",
                    L"[整组移动] 正在移动物品，按 ESC 停止"), kChatColorSystem);
            }
        }
        return true;
    }

    if (!altDown || !IsInWorld() || IsChatInputActive() || !IsInventoryOpen()) {
        return false;
    }

    int gx = 0, gy = 0;
    if (!ClientToGameCoords(hwnd, clientX, clientY, gx, gy)) {
        return false;
    }

    InvSlotInfo clicked;
    if (!HitTestInventorySlot(gx, gy, clicked)) {
        return false; // Let ALT+Drag native HUD or normal click work untouched
    }

    swallowNextUp_ = true;

    if (!IsInventoryTransferSafe(true)) {
        PushClientChatMessage(Tr(
            L"[ย้ายยกกอง] กรุณาปิดร้านค้า/แลกเปลี่ยนก่อนย้ายยกกอง",
            L"[StackMove] Close shop/trade before stack moving",
            L"[整组移动] 请先关闭商店或交易窗口"), kChatColorSystem);
        return true;
    }

    if (IsCursorHoldingItem()) {
        PushClientChatMessage(Tr(
            L"[ย้ายยกกอง] กรุณาวางไอเท็มที่ถืออยู่บนเมาส์ก่อน แล้วค่อยกด ALT+คลิก",
            L"[StackMove] Drop the item on cursor before ALT+Click",
            L"[整组移动] 请先放下鼠标上的物品再 ALT+点击"), kChatColorSystem);
        return true;
    }

    if (state_ == State::Idle) {
        HandleIdleClick(clicked);
        return true;
    }

    // state_ == State::Armed
    InvSlotInfo src;
    if (!ReadInventorySlot(srcGrid_, src) || src.count < 1 || src.tblIdx != srcTblIdx_) {
        ResetToIdle(hwnd);
        HandleIdleClick(clicked);
        return true;
    }

    if (clicked.gridIdx == srcGrid_) {
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[ย้ายยกกอง] ยกเลิกการเลือกแล้ว",
            L"[StackMove] Selection cancelled",
            L"[整组移动] 已取消选择"), kChatColorSystem);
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
                L"[ย้ายยกกอง] กำลังหยุดการย้าย...",
                L"[StackMove] Stopping...",
                L"[整组移动] 正在停止..."), kChatColorSystem);
        }
        return true;
    }
    if (state_ == State::Armed) {
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[ย้ายยกกอง] ยกเลิกการเลือกแล้ว",
            L"[StackMove] Selection cancelled",
            L"[整组移动] 已取消选择"), kChatColorSystem);
        return true;
    }
    return false;
}

bool StackMover::OnEscapeKey(HWND hwnd) {
    if (IsTransferring()) {
        if (!cancelRequested_) {
            cancelRequested_ = true;
            PushClientChatMessage(Tr(
                L"[ย้ายยกกอง] กำลังหยุดการย้าย...",
                L"[StackMove] Stopping...",
                L"[整组移动] 正在停止..."), kChatColorSystem);
        }
        return true;
    }
    if (state_ == State::Armed) {
        ResetToIdle(hwnd);
        PushClientChatMessage(Tr(
            L"[ย้ายยกกอง] ยกเลิกการเลือกแล้ว",
            L"[StackMove] Selection cancelled",
            L"[整组移动] 已取消选择"), kChatColorSystem);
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
        BotLog("StackMove STOP: left world (moved=%d/%d)", movedCount_, plannedCount_);
        ResetToIdle(hwnd);
        return;
    }

    PlayerState ps = ReadPlayerState();
    if (!ps.inWorld || ps.dead || ps.hp <= 0) {
        BotLog("StackMove STOP: player dead or invalid (moved=%d/%d)", movedCount_, plannedCount_);
        ResetToIdle(hwnd);
        return;
    }

    if (!IsInventoryOpen()) {
        if (state_ == State::SendingDetach && !IsCursorHoldingItem()) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ย้ายยกกอง] หยุดแล้วเพราะปิดกระเป๋า (ย้ายสำเร็จ %d/%d ชิ้น)",
                L"[StackMove] Stopped (inventory closed, moved %d/%d)",
                L"[整组移动] 背包已关闭，已停止 (已移动 %d/%d)"), movedCount_, plannedCount_);
            BotLog("StackMove STOP: inventory closed idle (moved=%d/%d)", movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        // Item may be in-flight or on cursor: finish the single putdown cleanly before stopping
        cancelRequested_ = true;
    }

    DWORD now = GetTickCount();

    switch (state_) {
    case State::SendingDetach: {
        if (cancelRequested_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ย้ายยกกอง] หยุดแล้ว (ย้ายสำเร็จ %d/%d ชิ้น)",
                L"[StackMove] Stopped (moved %d/%d)",
                L"[整组移动] 已停止 (已移动 %d/%d)"), movedCount_, plannedCount_);
            BotLog("StackMove CANCELLED: moved=%d/%d", movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        if (IsInvPacketPending()) {
            if ((now - stepStartTick_) > STACK_MOVE_ACK_TIMEOUT_MS) {
                wchar_t buf[256] = {};
                swprintf_s(buf, Tr(
                    L"[ย้ายยกกอง] หมดเวลารอเซิร์ฟเวอร์ (ย้ายแล้ว %d ชิ้น)",
                    L"[StackMove] Server timeout (moved %d)",
                    L"[整组移动] 等待服务器超时 (已移动 %d)"), movedCount_);
                BotLog("StackMove TIMEOUT waiting clear before detach (moved=%d/%d)", movedCount_, plannedCount_);
                FinishTransfer(hwnd, buf, kChatColorSystem);
            }
            return;
        }
        if (IsCursorHoldingItem()) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ย้ายยกกอง] หยุดการย้ายเพราะมีไอเท็มบนเมาส์ (ย้ายสำเร็จ %d ชิ้น)",
                L"[StackMove] Aborted: item on cursor (moved %d)",
                L"[整组移动] 鼠标上有物品，已中止 (已移动 %d)"), movedCount_);
            BotLog("StackMove ABORT: cursor occupied before detach (moved=%d/%d)", movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        InvSlotInfo src, dst;
        if (!ReadInventorySlot(srcGrid_, src) || !ReadInventorySlot(dstGrid_, dst) ||
            src.count <= 0 || src.tblIdx != srcTblIdx_ ||
            (dst.count > 0 && (dst.tblIdx != srcTblIdx_ || dst.count >= dst.maxCount))) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ย้ายยกกอง] ย้าย %ls สำเร็จ %d ชิ้น!",
                L"[StackMove] Moved %ls x%d successfully!",
                L"[整组移动] 成功移动 %ls x%d！"), itemName_.c_str(), movedCount_);
            BotLog("StackMove DONE (pre-detach check): moved=%d/%d", movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        if (!SendInventoryDetach(srcGrid_)) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ย้ายยกกอง] หยุดการย้าย (ย้ายสำเร็จ %d ชิ้น)",
                L"[StackMove] Stopped (moved %d)",
                L"[整组移动] 已停止移动 (已移动 %d)"), movedCount_);
            BotLog("StackMove ABORT: SendInventoryDetach failed (moved=%d/%d)", movedCount_, plannedCount_);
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
                    L"[ย้ายยกกอง] หมดเวลารอเซิร์ฟเวอร์ (ย้ายแล้ว %d ชิ้น)",
                    L"[StackMove] Server timeout (moved %d)",
                    L"[整组移动] 等待服务器超时 (已移动 %d)"), movedCount_);
                BotLog("StackMove TIMEOUT waiting detach ACK (moved=%d/%d)", movedCount_, plannedCount_);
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
            BotLog("StackMove STOP: detach rejected or mismatch heldTbl=%d expected=%d (moved=%d/%d)",
                heldTbl, srcTblIdx_, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
        state_ = State::SendingAttach;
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

        int targetGrid = dstGrid_;
        InvSlotInfo dst;
        bool dstValid = ReadInventorySlot(dstGrid_, dst) &&
                        (dst.count == 0 || (dst.tblIdx == srcTblIdx_ && dst.count < dst.maxCount));
        if (!dstValid) {
            targetGrid = srcGrid_;
            cancelRequested_ = true;
        }

        if (!SendInventoryAttach(targetGrid, /*requireInvOpen=*/false)) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ย้ายยกกอง] หยุดการย้าย (ย้ายสำเร็จ %d ชิ้น)",
                L"[StackMove] Stopped (moved %d)",
                L"[整组移动] 已停止移动 (已移动 %d)"), movedCount_);
            BotLog("StackMove ABORT: SendInventoryAttach(grid=%d) failed (moved=%d/%d)", targetGrid, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }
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
            if (lastAttachGrid_ == dstGrid_ && !attachRetriedToSrc_) {
                attachRetriedToSrc_ = true;
                cancelRequested_ = true;
                if (SendInventoryAttach(srcGrid_, /*requireInvOpen=*/false)) {
                    lastAttachGrid_ = srcGrid_;
                    stepStartTick_ = now;
                    return;
                }
            }
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ย้ายยกกอง] เซิร์ฟเวอร์ปฏิเสธการวางของ (ย้ายสำเร็จ %d ชิ้น)",
                L"[StackMove] Server rejected putdown (moved %d)",
                L"[整组移动] 服务器拒绝放置 (已移动 %d)"), movedCount_);
            BotLog("StackMove STOP: attach rejected (lastGrid=%d moved=%d/%d)", lastAttachGrid_, movedCount_, plannedCount_);
            FinishTransfer(hwnd, buf, kChatColorSystem);
            return;
        }

        if (lastAttachGrid_ == dstGrid_) {
            ++movedCount_;
        }

        InvSlotInfo src, dst;
        bool okSrc = ReadInventorySlot(srcGrid_, src);
        bool okDst = ReadInventorySlot(dstGrid_, dst);

        if (cancelRequested_) {
            wchar_t buf[256] = {};
            swprintf_s(buf, Tr(
                L"[ย้ายยกกอง] หยุดแล้ว (ย้ายสำเร็จ %d/%d ชิ้น)",
                L"[StackMove] Stopped (moved %d/%d)",
                L"[整组移动] 已停止 (已移动 %d/%d)"), movedCount_, plannedCount_);
            BotLog("StackMove STOPPED by user/inv close: moved=%d/%d", movedCount_, plannedCount_);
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
    if (state_ == State::Armed && (!IsInWorld() || !IsInventoryOpen())) {
        ResetToIdle(hwnd);
    }
}

void StackMover::Shutdown(HWND hwnd) {
    ResetToIdle(hwnd);
    swallowNextUp_ = false;
}

} // namespace nage
