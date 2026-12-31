#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace nage {

// Verified fixed virtual addresses for N-Age-Play.exe & N-Age-Play.normal-192.exe (ImageBase 0x00400000)
namespace addr {
    constexpr uintptr_t GAME_STATE        = 0x027DB860; // int: 7 = In-World
    constexpr uintptr_t MAIN_HWND         = 0x027DB928; // HWND
    constexpr uintptr_t MODAL_DIALOG_OPEN = 0x028DD2F0; // uint8_t
    constexpr uintptr_t CHAT_OR_LOCK_FLAG = 0x00A77400; // uint8_t
    constexpr uintptr_t CHAT_INPUT_ACTIVE = 0x023DA828; // uint8_t: != 0 when typing in chat box
    constexpr uintptr_t AUTO_ATTACK_OPT   = 0x023FD13A; // uint8_t (Option -> Auto Attack)
    constexpr uintptr_t RUN_MODE_OPT      = 0x023FD132; // uint8_t (Option -> Run)
    constexpr uintptr_t FOG_OPT           = 0x023FD144; // uint32_t (Option -> Fog)
    constexpr uintptr_t WEATHER_OPT       = 0x023FD148; // uint32_t (Option -> Weather)
    constexpr uintptr_t EFFECT_OPT        = 0x023FD150; // uint8_t (Option -> Effects)
    constexpr uintptr_t BGM_OPT           = 0x023FD157; // uint8_t (Option -> Music/BGM)
    constexpr uintptr_t FPS_COUNTER       = 0x028DD858; // uint32_t (Native FPS counter)

    // Local Player Stats
    constexpr uintptr_t CUR_HP            = 0x023D1D0C; // int
    constexpr uintptr_t MAX_HP            = 0x023B9BB0; // int
    constexpr uintptr_t CUR_SP            = 0x023D1D10; // int
    constexpr uintptr_t MAX_SP            = 0x023B9BB4; // int
    constexpr uintptr_t CUR_STM           = 0x023D1D14; // int
    constexpr uintptr_t MAX_STM           = 0x023B9BB8; // int

    // Local Player Object (&DAT_027a37d0)
    constexpr uintptr_t LOCAL_PLAYER      = 0x027A37D0;
    constexpr uintptr_t LP_ID             = 0x027A3AA4; // +0x2D4 (int)
    constexpr uintptr_t LP_POS_X          = 0x027A3AFC; // +0x32C (float)
    constexpr uintptr_t LP_POS_Y          = 0x027A3B00; // +0x330 (float)
    constexpr uintptr_t LP_POS_Z          = 0x027A3B04; // +0x334 (float)
    constexpr uintptr_t LP_ANIM_PTR       = 0x027A3B40; // +0x370 (int*)
    constexpr uintptr_t LP_NAME           = 0x027A5DF0; // +0x2620 (char[32])
    constexpr uintptr_t LP_WEAPON_TYPE    = 0x027A5E30; // +0x2660 (int): 0x19=1H Gun, 0x1A=2H Gun
    constexpr uintptr_t LP_SITTING        = 0x027A6924; // +0x3154 (int)
    constexpr uintptr_t LP_DEAD           = 0x027A6928; // +0x3158 (int)
    constexpr uintptr_t LP_MONEY          = 0x027AA8B0; // uint32_t
    constexpr uintptr_t LP_LEVEL          = 0x027AA8B4; // int
    constexpr uintptr_t LP_REM_EXP_LO     = 0x027AA8C0; // uint32_t (combat remaining EXP to next level)
    constexpr uintptr_t LP_REM_EXP_HI     = 0x027AA8C4; // uint32_t
    constexpr uintptr_t LP_SKILL_MARTIAL  = 0x027AA9D4; // +0x7204 (LP_WEAPON_TYPE < 0x0A, Martial)
    constexpr uintptr_t LP_SKILL_BRANDISH = 0x027AA9DC; // +0x720C (0x0B <= LP_WEAPON_TYPE < 0x14, Brandish)
    constexpr uintptr_t LP_SKILL_MELEE    = LP_SKILL_BRANDISH; // Legacy alias
    constexpr uintptr_t LP_SKILL_ESP      = 0x027AA9E0; // +0x7210
    constexpr uintptr_t LP_SKILL_GUN      = 0x027AA9E4; // +0x7214
    constexpr uintptr_t LP_SKILL_CUR      = 0x027AA9E8; // +0x7218
    constexpr uintptr_t LP_SKILL_SLOT     = 0x027AA9EC; // +0x721C
    constexpr uintptr_t LP_HAS_TARGET     = 0x027AAB48; // +0x7378 (int)
    constexpr uintptr_t LP_TARGET_ID      = 0x027AAC14; // +0x7444 (int)
    constexpr uintptr_t LP_MOVE_ACTIVE    = 0x027AAE74; // +0x76A4 (int)
    constexpr uintptr_t LP_RUN_ACTIVE     = 0x027AAE78; // +0x76A8 (int)
    constexpr uintptr_t LP_SKILL_TARGET   = 0x027AAF2C; // +0x775C (int)
    constexpr uintptr_t LP_SKILL_CAST     = 0x027AAF30; // +0x7760 (int)
    constexpr uintptr_t LP_LAST_WALK_PICK_X = 0x027AAF44; // +0x7774 (float[3]): ground the cursor pointed at on the last walk
    constexpr uintptr_t LP_AUTO_CHASE     = 0x027AAF54; // +0x7784 (int)
    constexpr uintptr_t LP_CHASE_FLAGS1   = 0x027AAF58; // +0x7788 (int)
    constexpr uintptr_t LP_CHASE_FLAGS2   = 0x027AAF5C; // +0x778C (int)
    constexpr uintptr_t LP_SHIFT_CAST     = 0x027AAF60; // +0x7790 (int)
    constexpr uintptr_t LP_LOCKED_TARGET  = 0x027AAF64; // +0x7794 (int)
    constexpr uintptr_t LP_SKILL_LOCK     = 0x027AAF6C; // +0x779C (int): blocks copying LP_SKILL_GUN -> +0x76F8 when non-zero
    constexpr uintptr_t LP_CAST_PENDING   = 0x027AAF88; // +0x77B8 (int): set when a skill starts, cleared once its packet is sent
    constexpr uintptr_t LP_COOLDOWN_ESP   = 0x027AAF8C; // +0x77BC (int[30])
    constexpr uintptr_t LP_ACTIVE_ESP_BUFFS = 0x027AB004; // +0x7834 (int[30])
    constexpr uintptr_t LP_COOLDOWN_GUN   = 0x027AB07C; // +0x78AC (int[30])
    constexpr uintptr_t LP_ACTIVE_GUN_BUFFS = 0x027AB0F4; // +0x7924 (int[30])

    // Gun and wand buffs on the local player (up to 10), as used by the icon loop 0x0049F6D0
    constexpr uintptr_t LP_RANGE_BUFF_COUNT   = 0x027A693C; // +0x316C (byte)
    constexpr uintptr_t LP_RANGE_BUFF_EFFECT  = 0x027A693D; // +0x316D (byte[10])
    constexpr uintptr_t LP_RANGE_BUFF_BASE5   = 0x027A6948; // +0x3178 (float)
    constexpr uintptr_t LP_RANGE_BUFF_BASE7   = 0x027A694C; // +0x317C (float)
    constexpr uintptr_t LP_RANGE_BUFF_VALUE   = 0x027A6970; // +0x31A0 (float[10])
    constexpr uintptr_t LP_RANGE_BUFF_END     = 0x027A69C0; // +0x31F0 (uint32[10]): GAME_CLOCK_MS when the buff ends
    constexpr uintptr_t RANGE_BUFF_MAP_BONUS  = 0x02EA74B4; // float returned by 0x00404FC0
    constexpr uintptr_t RANGE_BUFF_ICON       = 0x023FA884; // CUIImage[10], 0xFC apart
    constexpr uintptr_t GAME_CLOCK_MS         = 0x028DD7D0; // uint32
    constexpr uintptr_t KEY_STATE_SHIFT       = 0x02EA8DB4; // int: frames Shift has been held (key table 0x02EA8D68 + 0x0C + 0x10*4)

    // Managers & Frame Clock
    constexpr uintptr_t APP_PTR               = 0x029092D8; // CApp* -> *(CDisplay**)(pApp + 4)
    constexpr uintptr_t SCREEN_WIDTH          = 0x006EE95C; // int
    constexpr uintptr_t SCREEN_HEIGHT         = 0x006EE960; // int
    constexpr uintptr_t MAIN_HUD              = 0x023D1E7C; // Main HUD root (HP/SP + 1-4 + STM + top-right)
    constexpr uintptr_t GAME_CLOCK_DOUBLE     = 0x02EB0130; // double: exact frame clock passed to FUN_00516760 / FUN_005340A0 (prevents dt=uptime map-fall!)
    constexpr uintptr_t PING_CHALLENGE_ACTIVE = 0x0290A350; // uint32_t: 1 when replying to server 0x292F speed-hack challenge
    constexpr uintptr_t PING_CHALLENGE_DELAY  = 0x0290A354; // uint32_t: server requested delay D (1000..3000ms)
    constexpr uintptr_t PING_CHALLENGE_START  = 0x0290A358; // uint32_t: client timeGetTime() when challenge arrived
    constexpr uintptr_t ITEM_TABLE_COUNT      = 0x006F3D64; // uint32_t: embedded item table count (18710)
    constexpr uintptr_t ITEM_PAGE_TABLE       = 0x0265A052; // uint16_t[200]: page-to-index lookup table (0xFFFF = missing)
    constexpr uintptr_t MAP_MGR_PTR       = 0x030CDAF8; // *(void**) -> +0x100 MapId, +0x65E68 Indoor
    constexpr uintptr_t PATH_MGR_PTR      = 0x030E2140; // *(void**)
    constexpr uintptr_t ITEM_TABLE_PTR    = 0x027A376C; // *(uintptr_t*) -> stride 0x160 (+0x00 u16 id, +0x04 char* name, +0x60 int type, +0xA0 int price, +0xA8 u16 maxDur)
    constexpr uintptr_t INV_ROOT          = 0x023D89F4; // +0x04 uint8_t isInventoryOpen
    constexpr uintptr_t INV_WINDOW_OPEN   = 0x023D89F8; // uint8_t: != 0 when Inventory ('I') window is open
    constexpr uintptr_t INV_MGR           = 0x023D89FC; // +0x164 pendingUseIdx, +0x180 pendingPickupTblIdx
    constexpr uintptr_t INV_BOX_MGR       = 0x023D8EA8; // +0x910 -> BoxSlot[12] (stride 0x160: +0xC0 left, +0xC4 top, +0xD8 w, +0xDC h)
    constexpr uintptr_t EQUIP_MGR         = 0x023DA448; // *(uintptr_t*)(+0x360) -> 9 slots * 0x160 (+0x100 active, +0x108 tblIdx, +0x12C curDur)
    constexpr uintptr_t PARTY_MGR         = 0x024016F0; // +0x158 count (0..7); stride 0x54 (+0x08 name, +0x1C id, +0x24 lv, +0x28 dead, +0x38 x, +0x3C z)
    constexpr uintptr_t QUICKSLOT_MGR     = 0x02407060; // +0xB0 pendingSlot, +0xE00 + s*0x160 active, +0xE84 + s*0x160 tblIdx
    constexpr uintptr_t SKILL_MGR         = 0x023DA7AC; // +0x1C classId, +0x44+i*4 hotbarSkillIdx, +0x78 page(1/2), +0x9C curIdx, +0xA0 pageIdx
    constexpr uintptr_t CLASS_ID          = 0x023DA7C8; // 0=Martial, 2=Brandish, 6=ESP, 7=Gunner
    constexpr uintptr_t SKILL_HOTBAR_ARR  = 0x023DA7F0; // int[10]
    constexpr uintptr_t SKILL_CUR_HOTBAR  = 0x023DA848; // int
    constexpr uintptr_t SKILL_CUR_PAGE    = 0x023DA84C; // int (0 or 1)
    constexpr uintptr_t SKILL_PAGE_SEL    = 0x023DA850; // int[2]
    constexpr uintptr_t PICKUP_ITEM_PTR   = 0x024090BC; // void* GroundItem*
    constexpr uintptr_t WALK_DEST_X       = 0x02F56FF0; // float
    constexpr uintptr_t WALK_DEST_Y       = 0x02F56FF4; // float
    constexpr uintptr_t WALK_DEST_Z       = 0x02F56FF8; // float
    constexpr uintptr_t WALK_DEST_ACTIVE  = 0x02F57028; // int

    // Entity List (Players + NPCs + Monsters)
    constexpr uintptr_t ENTITY_COUNT      = 0x023B8DA0; // int
    constexpr uintptr_t ENTITY_BASE       = 0x00CF1BF0;
    constexpr uintptr_t ENTITY_STRIDE     = 0xBA98;

    // Ground Dropped Item List
    constexpr uintptr_t DROP_COUNT        = 0x027A3774; // int
    constexpr uintptr_t DROP_BASE         = 0x02467D90;
    constexpr uintptr_t DROP_STRIDE       = 0xCC;

    // Verified Client Functions
    constexpr uintptr_t FN_CAN_ACT            = 0x00454B50; // uint8_t __cdecl ()
    constexpr uintptr_t FN_QSLOT_RECALC       = 0x0045AA80; // void __thiscall (void* quickSlotMgr)
    constexpr uintptr_t FN_FIND_ITEM_TBL_IDX  = 0x00454DD0; // int __cdecl (uint32_t itemId)
    constexpr uintptr_t BOX_TOOLTIP_INNER_LOC = 0x004CC0DE; // call 0x00454DD0 .. mov edx,[ecx+eax+4] (24 bytes)
    constexpr uintptr_t FN_GET_SKILL_MELEE    = 0x004987C0; // int __thiscall (void* skillMgr, int slot0to9)
    constexpr uintptr_t FN_GET_SKILL_RANGE    = 0x00498840; // int __thiscall (void* skillMgr, int slot0to9)
    constexpr uintptr_t FN_INV_SLOT_BYTE      = 0x004C22D0; // uint8_t __thiscall (void* invMgr, int invIdx)
    constexpr uintptr_t FN_INV_FIND_ITEM      = 0x004C2A20; // int __thiscall (void* invMgr, int itemTblIdx)
    constexpr uintptr_t FN_INV_FIND_FREE      = 0x004C4AC0; // int __thiscall (void* invMgr, int itemTblIdx, int count)
    constexpr uintptr_t FN_START_CAST         = 0x0051CFC0; // int __thiscall (void* localPlayer, int cls, uint32_t tLo, uint32_t tHi)
    constexpr uintptr_t FN_START_AREA_CAST    = 0x0051EEF0; // int __thiscall (void* localPlayer, int cls, uint32_t tLo, uint32_t tHi): cls 3..7, 9
    constexpr uintptr_t FN_SKILL_REACH        = 0x0053F940; // int __thiscall (void* localPlayer, int skillId): cast distance in tiles
    constexpr uintptr_t FN_CLASSIFY_SKILL     = 0x00522A30; // int __thiscall (void* localPlayer, int skillId)
    constexpr uintptr_t FN_RANGE_SKILL_IDX    = 0x00532820; // int __thiscall (void* localPlayer, int skillId) -> 1..30 (idx = ret-1)
    constexpr uintptr_t FN_SET_MOVE_STATE     = 0x005340A0; // void __thiscall (void* player, int mode, int dirSign, uint32_t speedBits, uint32_t tLo, uint32_t tHi)
    constexpr uintptr_t FN_UPDATE_HEADING     = 0x00535AA0; // void __fastcall (void* player) -> recomputes +0x2D8 matrix & +0x318/+0x320 forward vec
    constexpr uintptr_t FN_PATH_NEXT          = 0x00540A50; // void* __fastcall (void* pathMgr)
    constexpr uintptr_t FN_PATH_GET_X         = 0x00540A80; // float __fastcall (void* pathMgr)
    constexpr uintptr_t FN_PATH_GET_Z         = 0x00540AA0; // float __fastcall (void* pathMgr)
    constexpr uintptr_t FN_FIND_ENTITY_BY_ID  = 0x005D1150; // int __cdecl (int entityId)
    constexpr uintptr_t FN_SEND_PICKUP_ITEM   = 0x00603510; // void __cdecl (uint16_t itemId, uint32_t extraParam, uint8_t freeInvSlot, uint32_t fieldSerial)
    constexpr uintptr_t FN_SEND_PICKUP_MONEY  = 0x00603580; // void __cdecl (uint32_t fieldSerial, uint32_t moneyAmt)
    constexpr uintptr_t FN_SEND_USE_QSLOT     = 0x00603810; // void __cdecl (uint8_t slot0to3)
    constexpr uintptr_t FN_SEND_USE_INVITEM   = 0x00603850; // void __cdecl (uint8_t invSlotByte)
    constexpr uintptr_t FN_SEND_MILEAGE_LIST  = 0x006073E0; // void __cdecl () -> 0x2A3B
    constexpr uintptr_t FN_SEND_MILEAGE_NPC   = 0x00607480; // void __cdecl () -> 0x2A38
    constexpr uintptr_t FN_SEND_DETACH_MILEAGE= 0x00607590; // void __cdecl (uint16_t itemId, uint32_t idx, uint8_t invenType, uint8_t slotIndex) -> 0x2A3E
    constexpr uintptr_t FN_CDISPLAY_SET_WINRECT= 0x005602C0; // void __thiscall (CDisplay*, int x, int y)
    constexpr uintptr_t FN_CDISPLAY_PRESENT    = 0x00560380; // HRESULT __thiscall (CDisplay*)
    constexpr uintptr_t CDISPLAY_PRESENT_CALLSITE = 0x0055C819; // E8 62 3B 00 00 -> call 0x00560380
    constexpr uintptr_t FN_PATHFIND           = 0x0060FFA0; // int __thiscall (void* pathMgr, float curX, float curZ, float dstX, float dstZ)

    // Inventory Stack Transfer & Native Chat Message
    constexpr uintptr_t INV_CELL_W            = 0x006EEC78; // int32_t: inventory cell width (game-space)
    constexpr uintptr_t INV_CELL_H            = 0x006EEC7C; // int32_t: inventory cell height (game-space)
    constexpr uintptr_t INV_ICON_SRC_W        = 0x006EEC80; // int32_t: inventory icon source width
    constexpr uintptr_t INV_ICON_SRC_H        = 0x006EEC84; // int32_t: inventory icon source height
    constexpr uintptr_t FN_CURSOR_ICON_CTOR   = 0x00459500; // void __thiscall (void* iconObj)
    constexpr uintptr_t FN_CURSOR_ICON_DRAW   = 0x004597F0; // void __thiscall (void* iconObj, void* display, float alpha)
    constexpr uintptr_t CURSOR_ITEM_RENDER_HOOK = 0x0046672F; // 6B epilogue: 5F 5E 5B 8B E5 5D (followed by C2 04 00)
    constexpr uintptr_t INV_CURSOR_MGR        = 0x023D1CEC; // +0x40 tradeActive, +0x3720C holdFlag, +0x37214 heldTblIdx
    constexpr uintptr_t INV_MODAL_MGR         = 0x02409CA4; // +0x04 uint8_t modalFlag
    constexpr uintptr_t INV_STALL_MGR         = 0x024016F0; // +0x15C uint8_t stallFlag
    constexpr uintptr_t UPGRADE_WND1_OPEN     = 0x023CC794; // uint8_t: != 0 when NPC Upgrade window #1 is open
    constexpr uintptr_t UPGRADE_WND2_OPEN     = 0x023CE9C4; // uint8_t: != 0 when NPC Upgrade/Craft window #2 is open
    constexpr uintptr_t INV_GLOBAL_LOCK       = 0x00A77400; // uint8_t global UI/packet lock
    constexpr uintptr_t INV_ATTACH_ACK_FLAG   = 0x006EEB90; // int32_t: 0 while 0x2726 (putdown) in-flight, -1 when ACKed
    constexpr uintptr_t INV_DETACH_ACK_FLAG   = 0x006EEB94; // int32_t: 0 while 0x2727 (pickup) in-flight, -1 when ACKed
    constexpr uintptr_t DROP_ACK_FLAG         = 0x006EEB9C; // int32_t: 0 while 0x2725 (ground drop) in-flight, -1 when ACKed
    constexpr uintptr_t QSLOT_ATTACH_ACK_FLAG = 0x006EEBA8; // int32_t: 0 while qslot attach in-flight, -1 when ACKed
    constexpr uintptr_t QSLOT_DETACH_ACK_FLAG = 0x006EEBAC; // int32_t: 0 while qslot detach in-flight, -1 when ACKed
    constexpr uintptr_t OFFICETEL_ACK_FLAG    = 0x006EEC18; // int32_t: 0 while officetel attach/detach in-flight, -1 when ACKed
    constexpr uintptr_t DROP_PENDING_UI_FLAG  = 0x024679F9; // uint8_t: set to 1 before sending 0x2725
    constexpr uintptr_t OFFICETEL_MGR         = 0x024188B8; // +0xEEC pendingSlot, +0xEF4 pages, +0xF28 rects(0x14), +0x18A0 gridBase
    constexpr uintptr_t OFFICETEL_OPEN_FLAG   = 0x024188BC; // uint8_t: != 0 when Officetel storage window is open
    constexpr uintptr_t FN_QSLOT_CAN_ATTACH   = 0x0045B1C0; // uint8_t __thiscall (void* qslotMgr, int tblIdx)
    constexpr uintptr_t FN_SEND_GROUND_DROP   = 0x00603380; // void __cdecl (float dropX, float dropZ) -> 0x2725
    constexpr uintptr_t FN_SEND_INV_ATTACH    = 0x00603450; // void __cdecl (uint8_t serverSlot0to17) -> 0x2726 (cursor -> slot)
    constexpr uintptr_t FN_SEND_INV_DETACH    = 0x006034B0; // void __cdecl (uint8_t serverSlot0to17) -> 0x2727 (slot -> cursor)
    constexpr uintptr_t FN_SEND_QSLOT_ATTACH  = 0x006035E0; // void __cdecl (uint8_t slot0to3)
    constexpr uintptr_t FN_SEND_QSLOT_DETACH  = 0x00603640; // void __cdecl (uint8_t slot0to3)
    constexpr uintptr_t FN_SEND_OFFI_ATTACH   = 0x006074D0; // void __cdecl (uint8_t slotIdx)
    constexpr uintptr_t FN_SEND_OFFI_DETACH   = 0x00607530; // void __cdecl (uint8_t slotIdx)
    constexpr uintptr_t FN_NET_SEND           = 0x00602750; // void __cdecl (const void* pkt, int len)
    constexpr uintptr_t DROP_REPLY_ERR_HOOK   = 0x00466E08; // 6B: 8B 45 0C 89 45 DC (intercept 0x272F bulk reply)
    constexpr uintptr_t FN_GET_SKILL_SP_COST  = 0x00498290; // int __thiscall (void* skillMgr, int curHotbarIdx)
    constexpr uintptr_t MONSTER_ATK_SKILL_HOOK= 0x005156CE; // 10B: 8B 4D FC 83 B9 60 77 00 00 00
    constexpr uintptr_t PVP_ATK_SKILL_HOOK    = 0x005161B1; // 10B: 8B 55 FC 83 BA 60 77 00 00 00
    constexpr uintptr_t CHAT_BOX_MGR          = 0x00CE8854; // CChatBox*
    constexpr uintptr_t FN_ADD_CHAT_MSG       = 0x00420950; // void __thiscall (void* thisPtr, const char* cp874Msg, int colorType, int extra)
}

enum class PickupResult {
    Ok = 0,
    InventoryFull = 1,
    Failed = 2
};

struct PlayerState {
    bool inWorld = false;
    bool modalOpen = false;
    bool chatInputActive = false;
    bool dead = false;
    bool sitting = false;
    bool indoor = false;
    int playerId = 0;
    int level = 0;
    int classId = 0;
    int mapId = -1;
    int hp = 0;
    int maxHp = 0;
    int sp = 0;
    int maxSp = 0;
    int stm = 0;
    int maxStm = 0;
    uint32_t money = 0;
    uint64_t remExp = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    int lockedTargetId = 0;
    int autoChaseActive = 0;
    int animState = 0;
    std::string name;
};

struct DurabilityInfo {
    bool hasEquipped = false;
    int lowestPct = 100;
    int curDur = 0;
    int maxDur = 0;
    int slotIndex = -1;
    int equippedCount = 0;
    std::string itemName;
};

struct MonsterInfo {
    int index = -1;
    int entityId = 0;
    int entityType = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float distFromPlayer = 0.0f;
    float distFromAnchor = 0.0f;
    std::string name;
};

struct OtherPlayerInfo {
    int index = -1;
    int entityId = 0;
    float x = 0.0f;
    float z = 0.0f;
    float distFromPlayer = 0.0f;
    std::string name;
};

struct PartyMemberInfo {
    int entityId = 0;
    int level = 0;
    bool dead = false;
    float x = 0.0f;
    float z = 0.0f;
    std::string name;
};

struct GroundDropInfo {
    int index = -1;
    uintptr_t rawPtr = 0;
    int tblIdx = -1;
    uint16_t itemId = 0;
    int itemType = 0;
    int itemPrice = 0;
    uint16_t maxDur = 0;
    uint32_t serial = 0;
    uint32_t moneyAmt = 0;
    uint32_t extraParam = 0;
    bool isMoney = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float distFromPlayer = 0.0f;
    std::string name;
};

bool IsClientSupported();
bool IsInWorld();
bool IsChatInputActive();
HWND GetGameHwnd();
bool CanActNow();
PlayerState ReadPlayerState();
DurabilityInfo ReadDurabilityStatus();
std::vector<PartyMemberInfo> ReadPartyMembers();
std::string GetQuickSlotItemName(int slot0to3);
bool UseQuickSlot(int slot0to3);
int GetHotbarSkillId(int slot0to9);
int GetCurrentSkillPage();
int GetWeaponType();
bool IsLocalPlayerSkillAnimBusy();
bool IsSkillCastPending();
bool IsRangeSkillOnCooldown(int skillId);
bool IsGunnerBuffActive(int skillId);
bool IsWandBuffActive(int skillId);
void SetSkillPage(int page0or1);
int ClassifySkill(int skillId);
bool TriggerSkillSlot(int slot0to9);
// Who a gunner skill may be cast on (client 0x0053FF30).
enum class GunSkillTarget {
    Default,    // attack skills and party-area buffs: the normal cast path is right
    Self,       // self (or another player)
    OtherPlayer,// another living player only
    Unsupported // revive, or skills the client cannot cast on self
};
GunSkillTarget GetGunSkillTarget(int skillId);
int GetLocalPlayerId();
double GetClientGameTimeDouble();
// Casts a support skill on self / a player without ever using the locked monster. False if the client refused it.
bool CastSupportSkill(int slot0to9, int targetId);
// Wand and gun buffs that always land on the caster (class 8).
bool CastSelfBuff(int slot0to9);
// Wand attack skills. The player must be idle and within WandSkillReach of the target.
int WandSkillReach(int skillId);
int TileDistance(float x1, float z1, float x2, float z2);
bool CastWandAttack(int slot0to9, int targetId);
bool CastDirectAttackSkill(int slot0to9, int targetId, int* outCls = nullptr);
void PauseAutoAttack();
bool IsSupportCastPending();
void HoldSupportTarget(int targetId);
std::vector<MonsterInfo> ScanMonsters(float playerX, float playerZ, float anchorX, float anchorZ, float maxAnchorRadius);
std::vector<OtherPlayerInfo> ScanNearbyPlayers(float playerX, float playerZ, float maxDist);
bool FindEntityById(int entityId, MonsterInfo& outInfo);
void LockAndAttackMonster(int entityId);
void ClearAttackLock();
void StopMoving();
bool WalkStepToward(float curX, float curZ, float destX, float destZ, bool preferRun);
std::vector<GroundDropInfo> ScanGroundDrops(float playerX, float playerZ, float maxDist);
PickupResult PickupGroundDropEx(const GroundDropInfo& drop);
bool PickupGroundDrop(const GroundDropInfo& drop);
void StabilizeServerPingChallenge();
void InstallClientStabilityPatches();
void RemoveClientStabilityPatches();
void SetBotRunningForHoverBypass(bool running);
void SetContinuousSkillMode(bool enabled);
bool IsContinuousSkillMode();
void SetBotManagesSkillRotation(bool managed);
int GetCurrentSkillSpCost();
void SetStackCursorPreview(int tblIdx);
void ClearStackCursorPreview();
struct MileageClaimItem {
    uint32_t idx = 0;
    uint16_t itemId = 0;
    bool isBox = false;
};

void SyncStackableItemMaxCount();
bool ReadInventoryBoxAnchor(int& outBox0Left, int& outBox0Top, int& outBox0Height);
void QueueOpenNativeMileageBox();
bool ProcessPendingMileageBoxOpen();
void RequestNativeMileageList();

// Container stack-transfer, ground drop & native chat helpers (Ctrl+Click/Drag full stack, ALT+Click split stack)
enum class SlotContainer {
    Inventory = 0,
    QuickSlot = 1,
    Officetel = 2
};

struct InvSlotInfo {
    SlotContainer container = SlotContainer::Inventory;
    int gridIdx = -1;
    int serverSlot = -1;
    int tblIdx = -999;
    int count = 0;
    int maxCount = 1;
    uint16_t itemId = 0;
    std::string name;
};

bool IsInventoryOpen();
bool IsOfficetelOpen();
bool IsInventoryTransferSafe(bool requireInvOpen = true, std::string* outReason = nullptr);
bool IsCursorHoldingItem(int* outHeldTblIdx = nullptr);
bool IsInvPacketPending();
bool CanDropItemTableIdx(int tblIdx, std::string* outReason = nullptr);
bool CanAttachToQuickSlot(int tblIdx);
int GridIdxToInvServerSlot(int gridIdx);
bool ReadInventorySlot(int gridIdx, InvSlotInfo& outInfo);
int CountInventoryItemByTblIdx(int tblIdx);
bool HitTestInventorySlot(int gameX, int gameY, InvSlotInfo& outInfo);
bool ReadContainerSlot(SlotContainer container, int slotIndex, InvSlotInfo& outInfo);
bool HitTestAnyStackSlot(int gameX, int gameY, InvSlotInfo& outInfo);
bool IsPointInsideAnyStackContainerBounds(int gameX, int gameY);
bool FindBestStackTransferTarget(SlotContainer dstContainer, int srcTblIdx, InvSlotInfo& outDst);
bool SendInventoryDetach(int gridIdx);
bool SendInventoryAttach(int gridIdx, bool requireInvOpen = true);
bool SendContainerDetach(SlotContainer container, int slotIndex);
bool SendContainerAttach(SlotContainer container, int slotIndex, bool requireOpen = true);
bool SendGroundDropAtPlayer();
bool ConsumeBulkStackReply(uint8_t expectedSeq, int& outMoved);
bool SendBulkStackMove(uint8_t seq, SlotContainer srcC, int srcSlot, SlotContainer dstC, int dstSlot, int want);
bool SendBulkStackDrop(uint8_t seq, SlotContainer srcC, int srcSlot, int want);
bool AdjustContainerSlotCount(SlotContainer container, int gridIdx, int delta);
void PushClientChatMessage(const std::wstring& wideMsg, int colorType = 1);

// Native Game HUD direct repositioning (HP/SP + 1-4 + STM & F1-F5 skill hotbar)
enum class NativeHudGroup {
    None = 0,
    MainHpQuick = 1,
    SkillHotbar = 2
};

bool GetNativeHudRenderSize(int& outW, int& outH);
bool GetNativeHudRect(NativeHudGroup group, RECT& outRect);
bool ApplyNativeHudOffsets(int mainDx, int mainDy, int skillDx, int skillDy);
void ResetNativeHudTracking();

// Lag reduction, client nage.ini application, FPS & map name helpers (v3.0.0)
void ApplyLagReduction(bool enable);
void RestoreLagReduction();
void ApplyClientNageIni(HWND gameHwnd, bool applyWindowLayout);
void SyncDisplayWindowRect(HWND hwnd);
bool ScaleClientPointToGame(HWND hwnd, int mx, int my, int& outX, int& outY);
void EnforceClientNageIniAudio();
int ReadNativeFps();
void UpdateMapNameCache(int mapId, const std::wstring& name);
std::wstring GetMapDisplayName(int mapId);

void BotLog(const char* fmt, ...);
std::string GetGameDir();
std::wstring AnsiToWideCP874(const std::string& s);
std::string WideToAnsiCP874(const std::wstring& s);

} // namespace nage
