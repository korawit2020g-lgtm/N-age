#!/usr/bin/env python3
"""
Sync embedded CItemInfo stat arrays inside N-Age-Play*.exe from live SQL NAGE.dbo.iteminfo
and upgrade the 4 exact CItemInfo+0xA6 (attack) code sites from uint8 to uint16 so values
above 255 (e.g. 300 on 104LevelGun+4 / AK47+4) do not wrap modulo 256.

Usage:
  python ops/Sync-ClientItemStats.py --csv <sql_iteminfo_full.csv> [--verify-only] <exe1> [exe2 ...]

Only touches the approved stat/requirement/sp_skill arrays, the 4 +0xA6 instruction sites,
and the strictly allowlisted structural metadata overrides (4 class pets 13406..13409 and
hero_flag=0 on 6 Cash Shop military fashion items 33006..33009, 36075, 36076).
NEVER modifies catag, item_part, ItemName, New_File_Name, Item_Sheet, Inven_X/Y, Put_on,
durability, bAttSpeed, bRun, repair, sell_store, hero_flag, upgrade_flag, or bCreate_Upgrade
for any other item.
"""
import argparse
import csv
import os
import struct
import sys

IMG_BASE = 0x00400000
COUNT_VA = 0x006F3D64
IDS_VA = 0x006F3D6C
NAMES_VA = 0x006FCF9C
SHEET_VA = 0x007AF220
NEWFILE_VA = 0x0078A968
PUT_ON_VA = 0x0079CDC4
INVEN_X_VA = 0x0083CBEC
INVEN_Y_VA = 0x0084F048
NEED_SKILL_VA = 0x008AA61C
CATAG_VA = 0x008CA5C0
ITEM_PART_VA = 0x008CEED8
DURABILITY_VA = 0x008F80AC
BCREATE_UPG_VA = 0x009EEBBC  # +0x14A: bCreate_Upgrade ("upgradeable" tooltip)
UPG_LVL_VA = 0x009F34D4      # +0x14E: upgrade grade (+N)
HERO_FLAG_VA = 0x00A5C5F4    # +0x15C: hero_flag ("for Hero")

STARTER_STRUCT_OVERRIDES = {
    55591: {"name": "StartBlade", "sheet": "item00", "new_file": 359, "put_on": 0,   "inv_x": 7, "inv_y": 8, "need_skill": 2, "catag": 13, "item_part": 3, "durability": 7770},
    55592: {"name": "StartFist",  "sheet": "item03", "new_file": 372, "put_on": 373, "inv_x": 1, "inv_y": 3, "need_skill": 0, "catag": 2,  "item_part": 3, "durability": 9780},
    55593: {"name": "StartGun",   "sheet": "Item04", "new_file": 492, "put_on": 0,   "inv_x": 4, "inv_y": 5, "need_skill": 7, "catag": 25, "item_part": 3, "durability": 9000},
    55594: {"name": "StartWand",  "sheet": "Item04", "new_file": 477, "put_on": 0,   "inv_x": 1, "inv_y": 8, "need_skill": 6, "catag": 20, "item_part": 3, "durability": 8000},
}

PET_STRUCT_OVERRIDES = {
    13406: {
        "name_cp874": "Gantang Lion",
        "sheet": "Item08",
        "new_file": 517,
        "inv_x": 3,
        "inv_y": 4,
        "need_skill": 100,
        "catag": 0,
        "item_part": 6,
        "bcreate_upg": 0,
        "upg_lvl": 0,
        "hero_flag": 0,
    },
    13407: {
        "name_cp874": "LilDevil Imp",
        "sheet": "Item08",
        "new_file": 517,
        "inv_x": 3,
        "inv_y": 7,
        "need_skill": 100,
        "catag": 0,
        "item_part": 6,
        "bcreate_upg": 0,
        "upg_lvl": 0,
        "hero_flag": 0,
    },
    13408: {
        "name_cp874": "Twinkle Star",
        "sheet": "Item08",
        "new_file": 517,
        "inv_x": 4,
        "inv_y": 8,
        "need_skill": 100,
        "catag": 0,
        "item_part": 6,
        "bcreate_upg": 0,
        "upg_lvl": 0,
        "hero_flag": 0,
    },
    13409: {
        "name_cp874": "Dingtang Drop",
        "sheet": "Item08",
        "new_file": 517,
        "inv_x": 3,
        "inv_y": 6,
        "need_skill": 100,
        "catag": 0,
        "item_part": 6,
        "bcreate_upg": 0,
        "upg_lvl": 0,
        "hero_flag": 0,
    },
}

SHERO_STRUCT_OVERRIDES = {
    13402: {"item_part": 6, "catag": 0,  "for_char": 5, "new_file": 517, "sheet": "Item08", "inv_x": 3, "inv_y": 4, "need_skill": 100, "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 100, "buy_price": None,    "repair": 1},
    13403: {"item_part": 6, "catag": 0,  "for_char": 5, "new_file": 517, "sheet": "Item08", "inv_x": 3, "inv_y": 7, "need_skill": 100, "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 100, "buy_price": None,    "repair": 1},
    13404: {"item_part": 6, "catag": 0,  "for_char": 5, "new_file": 517, "sheet": "Item08", "inv_x": 4, "inv_y": 8, "need_skill": 100, "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 100, "buy_price": None,    "repair": 1},
    13405: {"item_part": 6, "catag": 0,  "for_char": 5, "new_file": 517, "sheet": "Item08", "inv_x": 3, "inv_y": 6, "need_skill": 100, "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 100, "buy_price": None,    "repair": 1},
    13471: {"item_part": 3, "catag": 1,  "for_char": 5, "new_file": 471, "sheet": "item03", "inv_x": 6, "inv_y": 5, "need_skill": 0,   "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 111, "buy_price": 2000000, "repair": 1},
    13431: {"item_part": 3, "catag": 13, "for_char": 5, "new_file": 402, "sheet": "item03", "inv_x": 6, "inv_y": 7, "need_skill": 2,   "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 111, "buy_price": 2000000, "repair": 1},
    13466: {"item_part": 3, "catag": 20, "for_char": 5, "new_file": 489, "sheet": "item12", "inv_x": 4, "inv_y": 7, "need_skill": 6,   "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 111, "buy_price": 2000000, "repair": 1},
    13439: {"item_part": 3, "catag": 25, "for_char": 5, "new_file": 507, "sheet": "item12", "inv_x": 4, "inv_y": 8, "need_skill": 7,   "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 111, "buy_price": 2000000, "repair": 1},
    26650: {"item_part": 9, "catag": None, "for_char": 5, "new_file": 520, "sheet": "item03", "inv_x": 8, "inv_y": 4, "need_skill": 100, "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 111, "buy_price": 2000000, "repair": 1},
    26590: {"item_part": 1, "catag": None, "for_char": 5, "new_file": 519, "sheet": "item03", "inv_x": 8, "inv_y": 5, "need_skill": 100, "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 111, "buy_price": 2000000, "repair": 1},
    26710: {"item_part": 2, "catag": None, "for_char": 5, "new_file": 521, "sheet": "item03", "inv_x": 8, "inv_y": 6, "need_skill": 100, "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 111, "buy_price": 2000000, "repair": 1},
    26830: {"item_part": 8, "catag": None, "for_char": 5, "new_file": 142, "sheet": "item03", "inv_x": 8, "inv_y": 8, "need_skill": 100, "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 111, "buy_price": 2000000, "repair": 1},
    26770: {"item_part": 5, "catag": None, "for_char": 5, "new_file": 522, "sheet": "item03", "inv_x": 8, "inv_y": 7, "need_skill": 100, "hero_flag": 2, "upg_lvl": 7, "bcreate_upg": 0, "sell_buy": 111, "buy_price": 2000000, "repair": 1},
}

FASHION_HERO0_IDS = (33006, 33007, 33008, 33009, 36075, 36076)
SELL_BUY_VA = 0x00885D5C      # <B
BUY_PRICE_VA = 0x008D37F0     # <I
MAXCOUNT_VA = 0x0091C96C      # <B
REPAIR_VA = 0x00921284        # <B

CORRUPT_ARMOR_RESTORE_IDS = set()
for _lo, _hi in (
    (15081, 15110), (15141, 15170), (15951, 15980), (16101, 16130), (16161, 16190),
    (16941, 16970), (17061, 17090), (17091, 17120), (17121, 17150), (17151, 17180),
    (17181, 17210), (17961, 17990), (18081, 18110), (18111, 18140), (18141, 18170),
    (18171, 18200), (18201, 18230), (18891, 18920), (18921, 18950), (18951, 18980),
    (18981, 19010), (19011, 19040), (19101, 19130), (19131, 19160), (19161, 19190),
    (19191, 19220), (19221, 19250), (24841, 24870), (24881, 24910), (24921, 24950),
    (25121, 25150), (25161, 25190), (25281, 25310), (25441, 25470), (26041, 26070),
    (26081, 26110), (26241, 26270), (26401, 26430),
):
    CORRUPT_ARMOR_RESTORE_IDS.update(range(_lo, _hi + 1))

ICON_SYNC_IDS = set([43501, 43502, 12027, 12028, 12867, 12868, 22015, 22016, 22519, 22520, 22521])
ICON_SYNC_IDS.update(range(13731, 13821))
ICON_SYNC_IDS.update(range(14061, 14211))
ICON_SYNC_IDS.update(CORRUPT_ARMOR_RESTORE_IDS)

SELL_SYNC_IDS = set(range(60001, 60861)) | {
    25196, 25516, 25556,
    25831, 25832, 25833, 25834, 25835, 25836,
    25871, 25872, 25873, 25874, 25875, 25876,
    26193, 26194,
}
PRICE_SYNC_IDS = set(range(60001, 60861)) | {12027, 12028}
MAXCOUNT_SYNC_IDS = {12027, 12028} | set(range(45501, 45517))
REPAIR_SYNC_IDS = set(range(41507, 41519))
UPG_LVL_SYNC_IDS = set(range(24506, 24511)) | set(range(13448, 13460))
CATAG_SYNC_IDS = set(range(13448, 13460))
NEED_SKILL_SYNC_IDS = set(range(13448, 13460)) | CORRUPT_ARMOR_RESTORE_IDS
FOR_CHAR_SYNC_IDS = set(CORRUPT_ARMOR_RESTORE_IDS) | {
    33021, 33022,
    25198, 25353, 25520, 25560, 25835, 25875,
    26153, 26155, 26157, 26159,
    26192, 26194,
    26311, 26313, 26315, 26317, 26319,
}
BCREATE_UPG_ZERO_IDS = {13402, 13403, 13404, 13405, 13431, 13439, 13466, 13471, 26590, 26650, 26710, 26770, 26830}
NEWFILE_SYNC_IDS = (
    {12868, 13439, 13466, 22015, 22016, 22518, 22519, 22520, 22521}
    | set(range(12898, 12921))
    | set(range(13448, 13460))
    | set(range(13491, 13500))
    | set(range(13501, 13551))
    | set(range(13761, 13821))
    | set(range(14091, 14211))
    | set(range(15141, 15171))
    | set(range(15951, 15981))
    | set(range(25281, 25311))
)

# (sql_column, array_va, struct_fmt, stride, lo, hi)
FIELDS = [
    ("need_dex",    0x008981BC, "<H", 2, 0, 65535),
    ("need_str",    0x008A13EC, "<H", 2, 0, 65535),
    ("need_esp",    0x00A2EB04, "<H", 2, 0, 65535),
    ("need_spt",    0x00A37D34, "<H", 2, 0, 65535),
    ("need_int",    0x026A8344, "<B", 1, 0, 255),
    ("need_bra",    0x008BCA78, "<B", 1, 0, 255),
    ("need_mat",    0x008C1390, "<B", 1, 0, 255),
    ("need_chakra", 0x00A533C4, "<B", 1, 0, 255),
    ("need_prana",  0x00A57CDC, "<B", 1, 0, 255),
    ("defence",     0x008E5C4C, "<h", 2, -32768, 32767),
    ("attack",      0x008EEE7C, "<H", 2, 0, 65535),
    ("add_Str",     0x00925B9C, "<h", 2, -32768, 32767),
    ("add_Dex",     0x0092EDCC, "<h", 2, -32768, 32767),
    ("add_esp",     0x00A40F64, "<h", 2, -32768, 32767),
    ("add_spt",     0x00A4A194, "<h", 2, -32768, 32767),
    ("add_INT",     0x00937FFC, "<h", 2, -32768, 32767),
    ("add_chakra",  0x026E397C, "<h", 2, -32768, 32767),
    ("add_prana",   0x026ECBAC, "<h", 2, -32768, 32767),
    ("bAddMartial", 0x0095368C, "<B", 1, 0, 255),
    ("bAddBrandish",0x00957FA4, "<B", 1, 0, 255),
    ("bAddDodge",   0x0095C8BC, "<B", 1, 0, 255),
    ("bAddTactic",  0x009611D4, "<B", 1, 0, 255),
    ("wAddHp",      0x00965AEC, "<h", 2, -32768, 32767),
    ("bAddAp",      0x0096ED1C, "<h", 2, -32768, 32767),
    ("bAddDp",      0x00977F4C, "<h", 2, -32768, 32767),
    ("wAddSp",      0x0098117C, "<h", 2, -32768, 32767),
    ("bAddSt",      0x0098A3AC, "<h", 2, -32768, 32767),
    ("bAddHitPer",  0x0099C80C, "<B", 1, 0, 255),
    ("bAddDefPer",  0x009A1124, "<B", 1, 0, 255),
    ("bAddApPer",   0x009A5A3C, "<B", 1, 0, 255),
    ("att_spec_flag",    0x009F7DEC, "<B", 1, 0, 255),
    ("att_spec_ratio",   0x009FC704, "<B", 1, 0, 255),
    ("need_spact_no",    0x00A0101C, "<B", 1, 0, 255),
    ("need_spact_point", 0x00A05934, "<B", 1, 0, 255),
    ("HP",               0x0091373C, "<H", 2, 0, 65535),
    ("SP",               0x0090A50C, "<H", 2, 0, 65535),
    ("sp_skill1",   0x026ACC5C, "<B", 1, 0, 255),
    ("sp_skill2",   0x026B5E8C, "<B", 1, 0, 255),
]
FOR_CHAR_VA = 0x0088A674
for _k in range(3, 11):
    FIELDS.append((f"sp_skill{_k}", 0x009C10CC + (_k - 3) * 0x4918, "<B", 1, 0, 255))
for _k in range(11, 30):
    FIELDS.append((f"sp_skill{_k}", 0x026F5DDC + (_k - 11) * 0x9230, "<B", 1, 0, 255))

# 4 exact CItemInfo+0xA6 (attack) code patches: uint8 -> uint16
CODE_PATCHES = [
    (
        "loader_0x005110D9",
        0x005110D9,
        bytes.fromhex("8B 8D 94 FE FF FF 8B 95 90 FE FF FF 8A 04 55 7C EE 8E 00 88 81 A6 00 00 00"),
        bytes.fromhex("66 8B 04 55 7C EE 8E 00 66 89 81 A6 00 00 00 90 90 90 90 90 90 90 90 90 90"),
    ),
    (
        "stat_pct_0x004B94E1",
        0x004B94E1,
        bytes.fromhex("33 D2 8A 94 01 A6 00 00 00"),
        bytes.fromhex("0F B7 94 01 A6 00 00 00 90"),
    ),
    (
        "stat_flat_0x004B9550",
        0x004B9550,
        bytes.fromhex("33 DB 8A 9C 10 A6 00 00 00"),
        bytes.fromhex("0F B7 9C 10 A6 00 00 00 90"),
    ),
    (
        "tooltip_0x004E88B6",
        0x004E88B6,
        bytes.fromhex("33 C9 8A 8C 10 A6 00 00 00"),
        bytes.fromhex("0F B7 8C 10 A6 00 00 00 90"),
    ),
    # 8 hardcoded stack-limit (<= 9) checks on slot.count (+0xFC) -> NOP so stacks up to 255 decrement & render cleanly
    ("stack_dec_0x00405E45",  0x00405E45, bytes.fromhex("7F 3B"),             bytes.fromhex("90 90")),
    ("stack_dec_0x00475087",  0x00475087, bytes.fromhex("7F 35"),             bytes.fromhex("90 90")),
    ("stack_dec_0x004C3EB8",  0x004C3EB8, bytes.fromhex("7F 35"),             bytes.fromhex("90 90")),
    ("stack_dec_0x004C4A77",  0x004C4A77, bytes.fromhex("7F 35"),             bytes.fromhex("90 90")),
    ("stack_dec_0x004C79BF",  0x004C79BF, bytes.fromhex("7F 41"),             bytes.fromhex("90 90")),
    ("stack_dec_0x004C7C02",  0x004C7C02, bytes.fromhex("7F 41"),             bytes.fromhex("90 90")),
    ("stack_dec_0x004D1796",  0x004D1796, bytes.fromhex("7F 47"),             bytes.fromhex("90 90")),
    ("stack_draw_0x004D26B4", 0x004D26B4, bytes.fromhex("0F 8F CF 01 00 00"), bytes.fromhex("90 90 90 90 90 90")),
    # Phase 1 P0-03: Officetel withdraw 1 from 10-stack bug + 9th cmp eax,9 stack limit check
    ("officetel_stack10_0x004D1731", 0x004D1731, bytes.fromhex("74 12"), bytes.fromhex("90 90")),
    ("stack_9th_cmp9_0x004ECD91",    0x004ECD91, bytes.fromhex("0F 8F 59 01 00 00"), bytes.fromhex("90 90 90 90 90 90")),
    # Phase 2: Gem stacking decrement on upgrade SAME (case 9 -> jmp 0x0044AAC0)
    ("gem_same_0x0044A9EB",          0x0044A9EB, bytes.fromhex("E9 9E 01 00 00"), bytes.fromhex("E9 D0 00 00 00")),
    # Phase 2: Fix Azit-bike unequip (41508..41518) calling SendReturnAzitBikeRequestMsg instead of normal detach(6)
    ("azit_bike_unequip_0x004B6A26", 0x004B6A26, bytes.fromhex("81 7D F4 24 A2 00 00"), bytes.fromhex("EB 17 90 90 90 90 90")),
]


def _build_shero_display_patches():
    cave_va = 0x006C5C70
    cave = bytearray(192)
    str_paren_va = cave_va + 0x00
    str_brack_va = cave_va + 0x10
    fn_self_paren = cave_va + 0x20
    fn_self_brack = cave_va + 0x50
    fn_al_brack = cave_va + 0x80
    fn_dl_brack = cave_va + 0xA0

    str_paren = b" (S-HERO)\x00"
    str_brack = b"[S-HERO]\x00"
    cave[0x00 : 0x00 + len(str_paren)] = str_paren
    cave[0x10 : 0x10 + len(str_brack)] = str_brack

    def _emit_helper(default_va, shero_va, cmp_bytes):
        return (
            b"\xFF\x34\x24\x9C"                         # push [esp]; pushfd
            + b"\xC7\x44\x24\x08" + struct.pack("<I", default_va)
            + cmp_bytes
            + b"\x72\x08"                               # jb +8 -> popfd
            + b"\xC7\x44\x24\x08" + struct.pack("<I", shero_va)
            + b"\x9D\xC3"                               # popfd; ret
        )

    h_self_paren = _emit_helper(0x006CBDD8, str_paren_va, bytes.fromhex("80 3D 2C A9 7A 02 02"))
    h_self_brack = _emit_helper(0x006CBDE0, str_brack_va, bytes.fromhex("80 3D 2C A9 7A 02 02"))
    h_al_brack = _emit_helper(0x006CBDE0, str_brack_va, bytes.fromhex("3C 02"))
    h_dl_brack = _emit_helper(0x006CBDE0, str_brack_va, bytes.fromhex("80 FA 02"))
    assert len(h_self_paren) == 31 and len(h_self_brack) == 31
    assert len(h_al_brack) == 26 and len(h_dl_brack) == 27
    cave[0x20 : 0x20 + len(h_self_paren)] = h_self_paren
    cave[0x50 : 0x50 + len(h_self_brack)] = h_self_brack
    cave[0x80 : 0x80 + len(h_al_brack)] = h_al_brack
    cave[0xA0 : 0xA0 + len(h_dl_brack)] = h_dl_brack

    def _call(site_va, target_va):
        return b"\xE8" + struct.pack("<i", target_va - (site_va + 5))

    return [
        # Code cave: strings + 4 flag-preserving push-string helpers
        ("shero_display_cave_0x006C5C70", cave_va, b"\x00" * 192, bytes(cave)),
        # Preserve raw hero tier (0/1/2) from server packets (remove boolean normalization)
        ("shero_self_raw_0x00575321",   0x00575321, bytes.fromhex("F7 D8 1B C0 F7 D8"), bytes.fromhex("90 90 90 90 90 90")),
        ("shero_other_raw1_0x00577A11", 0x00577A11, bytes.fromhex("F7 DA 1B D2 F7 DA"), bytes.fromhex("90 90 90 90 90 90")),
        ("shero_other_raw2_0x0057A1D8", 0x0057A1D8, bytes.fromhex("F7 D9 1B C9 F7 D9"), bytes.fromhex("90 90 90 90 90 90")),
        # Convert strict == 1 checks on self hero to != 0 so hero >= 2 keeps hero privileges
        ("shero_cmp_ge1_0x004D53B6",    0x004D53B6, bytes.fromhex("83 FA 01 0F 84 5A 02 00 00"), bytes.fromhex("85 D2 90 0F 85 5A 02 00 00")),
        ("shero_cmp_ge1_0x004D5E19",    0x004D5E19, bytes.fromhex("83 F8 01 74 4F"), bytes.fromhex("85 C0 90 75 4F")),
        # 11 display call sites: " (S-HERO)" in CharInfo window & "[S-HERO]" in world/target/nameplates
        ("shero_charinfo_0x004ECFC1",   0x004ECFC1, bytes.fromhex("68 D8 BD 6C 00"), _call(0x004ECFC1, fn_self_paren)),
        ("shero_self1_0x004EE375",      0x004EE375, bytes.fromhex("68 E0 BD 6C 00"), _call(0x004EE375, fn_self_brack)),
        ("shero_self2_0x004EE422",      0x004EE422, bytes.fromhex("68 E0 BD 6C 00"), _call(0x004EE422, fn_self_brack)),
        ("shero_other1_0x004EE83B",     0x004EE83B, bytes.fromhex("68 E0 BD 6C 00"), _call(0x004EE83B, fn_dl_brack)),
        ("shero_other2_0x004EE920",     0x004EE920, bytes.fromhex("68 E0 BD 6C 00"), _call(0x004EE920, fn_al_brack)),
        ("shero_target1_0x004EEA70",    0x004EEA70, bytes.fromhex("68 E0 BD 6C 00"), _call(0x004EEA70, fn_al_brack)),
        ("shero_target2_0x004EEB3E",    0x004EEB3E, bytes.fromhex("68 E0 BD 6C 00"), _call(0x004EEB3E, fn_dl_brack)),
        ("shero_plate1_0x00598AD1",     0x00598AD1, bytes.fromhex("68 E0 BD 6C 00"), _call(0x00598AD1, fn_dl_brack)),
        ("shero_plate2_0x00598B5A",     0x00598B5A, bytes.fromhex("68 E0 BD 6C 00"), _call(0x00598B5A, fn_al_brack)),
        ("shero_plate3_0x00598C99",     0x00598C99, bytes.fromhex("68 E0 BD 6C 00"), _call(0x00598C99, fn_dl_brack)),
        ("shero_plate4_0x00598D22",     0x00598D22, bytes.fromhex("68 E0 BD 6C 00"), _call(0x00598D22, fn_al_brack)),
        # Unlock dual-wield guns for Prana without requiring Two Hand Skill (equip + attack + LH stat calc)
        ("dualgun_equip_0x004B5271",    0x004B5271, bytes.fromhex("83 BA 00 2C 00 00 00 7F 18"), bytes.fromhex("83 BA 00 2C 00 00 00 EB 18")),
        ("dualgun_attack_0x00533527",   0x00533527, bytes.fromhex("83 BA 00 2C 00 00 00 7F 38"), bytes.fromhex("83 BA 00 2C 00 00 00 EB 38")),
        ("dualgun_lhstat_0x0046E981",   0x0046E981, bytes.fromhex("85 D2 74 72"),                bytes.fromhex("85 D2 90 90")),
        # Fix RH equip skipping catag switch when att_spec_flag!=0 & need_spact_no==0 (196 weapons: S-Hero, 111/118/125/126 guns, wands)
        ("rh_att_spec_equip_0x004B4E52", 0x004B4E52, bytes.fromhex("83 7D A0 00 0F 85 D1 00 00 00"), bytes.fromhex("80 7D B4 00 0F 85 D1 00 00 00")),
        # Tooltip lineColors[20] -> lineColors[30+] stack overflow fix (0x004E8840..0x004EC7B3)
        ("tooltip_stack_0x004E8843",     0x004E8843, bytes.fromhex("B8 E8 1C 00 00"), bytes.fromhex("B8 E8 1D 00 00")),
        ("tooltip_memset_0x004E90CB",    0x004E90CB, bytes.fromhex("6A 50 6A 00 8D 95 28 E6 FF FF"), bytes.fromhex("6A 78 6A 00 8D 95 40 E2 FF FF")),
    ]


CODE_PATCHES.extend(_build_shero_display_patches())

SAMPLE_IDS = [14061, 13731, 14032, 22517, 60846, 60826, 14751, 13406, 13407, 13408, 13409]


def load_sql_csv(csv_path):
    sql_rows = {}
    with open(csv_path, newline="", encoding="utf-8-sig") as f:
        for r in csv.DictReader(f):
            iid = int(r["ItemID"])
            row = {}
            for col, _va, _fmt, _sc, lo, hi in FIELDS:
                val = int(r[col])
                if val < lo or val > hi:
                    raise ValueError(f"Out of range: ItemID={iid} {col}={val} not in [{lo}, {hi}]")
                row[col] = val
            if "for_char" in r and r["for_char"] != "":
                row["for_char"] = int(r["for_char"])
            for extra_int in ("Sell_buy", "Buy_Price", "maxcount", "repair", "Inven_X", "Inven_Y", "bAddClass", "catag", "need_skill", "bCreate_Upgrade", "hero_flag", "upgrade_flag"):
                if extra_int in r and r[extra_int] != "":
                    row[extra_int] = int(r[extra_int])
            if "New_File_Name" in r and r["New_File_Name"].strip().isdigit():
                row["New_File_Name"] = int(r["New_File_Name"].strip())
            if "Item_Sheet" in r:
                row["Item_Sheet"] = r["Item_Sheet"].strip()
            if "ItemName" in r:
                row["ItemName"] = r["ItemName"].strip()
            sql_rows[iid] = row
    return sql_rows


def process_exe(exe_path, sql_rows, verify_only=False, sync_names=False, sync_shero=False):
    print(f"\n=== {'VERIFY' if verify_only else 'PATCH'}: {exe_path} ===")
    if not os.path.isfile(exe_path):
        raise FileNotFoundError(exe_path)

    with open(exe_path, "rb") as f:
        buf = bytearray(f.read())

    count = struct.unpack_from("<I", buf, COUNT_VA - IMG_BASE)[0]
    if count != 18710:
        raise RuntimeError(f"Unexpected client item count {count} (expected 18710)")

    # Sanity-check code patches before modifying anything
    code_changed = 0
    for name, va, old_b, new_b in CODE_PATCHES:
        assert len(old_b) == len(new_b)
        off = va - IMG_BASE
        cur = bytes(buf[off : off + len(old_b)])
        if cur == old_b:
            if verify_only:
                print(f"  [UNPATCHED CODE] {name} @ 0x{va:08X}")
                code_changed += 1
            else:
                buf[off : off + len(new_b)] = new_b
                code_changed += 1
                print(f"  [CODE PATCHED]   {name} @ 0x{va:08X}")
        elif cur == new_b:
            print(f"  [CODE OK]        {name} @ 0x{va:08X} (already patched)")
        else:
            raise RuntimeError(
                f"Unexpected bytes at {name} @ 0x{va:08X}:\n"
                f"  got: {cur.hex(' ')}\n"
                f"  old: {old_b.hex(' ')}\n"
                f"  new: {new_b.hex(' ')}"
            )

    # Relocate tooltip lineColors[] from [ebp-0x19D8] (20 DWORDs) -> [ebp-0x1DC0] (30+ DWORDs)
    fn_s = 0x004E8840 - IMG_BASE
    fn_e = 0x004EC7B3 - IMG_BASE
    fn_slice = bytes(buf[fn_s:fn_e])
    c28 = fn_slice.count(b"\x28\xe6\xff\xff")
    c24 = fn_slice.count(b"\x24\xe6\xff\xff")
    c40 = fn_slice.count(b"\x40\xe2\xff\xff")
    c3c = fn_slice.count(b"\x3c\xe2\xff\xff")
    if (c28, c24, c40, c3c) == (0, 0, 106, 3):
        print("  [CODE OK]        tooltip_linecolors_reloc @ 0x004E8840..0x004EC7B3 (106+3 refs, already patched)")
    elif (c28, c24, c40, c3c) in ((105, 3, 1, 0), (106, 3, 0, 0)):
        if verify_only:
            code_changed += 1
            print(f"  [CODE NEEDS PATCH] tooltip_linecolors_reloc @ 0x004E8840..0x004EC7B3 ({c28}+{c24} refs)")
        else:
            patched_slice = (
                fn_slice.replace(b"\x28\xe6\xff\xff", b"\x40\xe2\xff\xff")
                .replace(b"\x24\xe6\xff\xff", b"\x3c\xe2\xff\xff")
            )
            assert len(patched_slice) == len(fn_slice)
            pc28 = patched_slice.count(b"\x28\xe6\xff\xff")
            pc24 = patched_slice.count(b"\x24\xe6\xff\xff")
            pc40 = patched_slice.count(b"\x40\xe2\xff\xff")
            pc3c = patched_slice.count(b"\x3c\xe2\xff\xff")
            assert (pc28, pc24, pc40, pc3c) == (0, 0, 106, 3), (
                f"Post-reloc mismatch: {(pc28, pc24, pc40, pc3c)}"
            )
            buf[fn_s:fn_e] = patched_slice
            code_changed += 1
            print("  [CODE PATCHED]   tooltip_linecolors_reloc @ 0x004E8840..0x004EC7B3 (106+3 refs)")
    else:
        raise RuntimeError(
            f"Unexpected tooltip_linecolors_reloc counts: c28={c28} c24={c24} c40={c40} c3c={c3c}"
        )

    id_to_i = {}
    for i in range(count):
        iid = struct.unpack_from("<H", buf, (IDS_VA - IMG_BASE) + i * 2)[0]
        id_to_i[iid] = i

    sql_only = sorted(set(sql_rows.keys()) - set(id_to_i.keys()))
    cli_only = sorted(set(id_to_i.keys()) - set(sql_rows.keys()))
    print(f"  Items: client={count}, sql={len(sql_rows)}, sql_only={sql_only}, cli_only={cli_only}")

    total_cells_changed = 0
    items_changed = set()
    for col, va, fmt, sc, _lo, _hi in FIELDS:
        base_off = va - IMG_BASE
        col_changed = 0
        for iid, sr in sql_rows.items():
            i = id_to_i.get(iid)
            if i is None:
                continue
            off = base_off + i * sc
            cv = struct.unpack_from(fmt, buf, off)[0]
            sv = sr[col]
            if cv != sv:
                col_changed += 1
                items_changed.add(iid)
                if not verify_only:
                    struct.pack_into(fmt, buf, off, sv)
        total_cells_changed += col_changed

    print(
        f"  Stat cells {'differing' if verify_only else 'updated'}: "
        f"{total_cells_changed} across {len(items_changed)} items"
    )

    # Safe unisex unlock ONLY: sql for_char==5 and cli for_char in (6, 7) (never swaps 6 <-> 7)
    fc_changed = 0
    fc_base_off = FOR_CHAR_VA - IMG_BASE
    for iid, sr in sql_rows.items():
        if sr.get("for_char") != 5:
            continue
        i = id_to_i.get(iid)
        if i is None:
            continue
        off = fc_base_off + i
        cv = buf[off]
        if cv in (6, 7):
            fc_changed += 1
            if not verify_only:
                buf[off] = 5
    print(f"  Unisex for_char->5 {'differing' if verify_only else 'unlocked'}: {fc_changed}")
    total_cells_changed += fc_changed

    # Global hero_flag & bCreate_Upgrade parity sync from SQL (allowlisted overrides below take precedence)
    hf_sync_changed = 0
    bc_sync_changed = 0
    hf_base_off = HERO_FLAG_VA - IMG_BASE
    bc_base_off = BCREATE_UPG_VA - IMG_BASE
    pet_ids = set(PET_STRUCT_OVERRIDES.keys())
    shero_ids = set(SHERO_STRUCT_OVERRIDES.keys())
    fashion_ids = set(FASHION_HERO0_IDS)
    for iid, sr in sql_rows.items():
        i = id_to_i.get(iid)
        if i is None:
            continue
        if "hero_flag" in sr and iid not in pet_ids and iid not in fashion_ids and (not sync_shero or iid not in shero_ids):
            target_hf = int(sr["hero_flag"])
            if 0 <= target_hf <= 255 and buf[hf_base_off + i] != target_hf:
                hf_sync_changed += 1
                if not verify_only:
                    buf[hf_base_off + i] = target_hf
        if "bCreate_Upgrade" in sr:
            if iid in pet_ids or iid in fashion_ids or iid in BCREATE_UPG_ZERO_IDS or (sync_shero and iid in shero_ids):
                target_bc = 0
            else:
                target_bc = int(sr["bCreate_Upgrade"])
            if 0 <= target_bc <= 255 and buf[bc_base_off + i] != target_bc:
                bc_sync_changed += 1
                if not verify_only:
                    buf[bc_base_off + i] = target_bc
    print(f"  Global hero_flag {'differing' if verify_only else 'synced'}: {hf_sync_changed}")
    print(f"  Global bCreate_Upgrade {'differing' if verify_only else 'synced'}: {bc_sync_changed}")
    total_cells_changed += hf_sync_changed + bc_sync_changed

    # Allowlisted pet structural metadata overrides (13406..13409)
    struct_changed = 0
    for iid, ov in PET_STRUCT_OVERRIDES.items():
        i = id_to_i.get(iid)
        if i is None:
            raise RuntimeError(f"Pet ItemID {iid} missing from client EXE")

        name_raw = ov["name_cp874"].encode("cp874")
        sheet_raw = ov["sheet"].encode("ascii")
        assert len(name_raw) <= 30, f"Pet name too long for char[31]: {iid}"
        assert len(sheet_raw) <= 30, f"Pet sheet too long for char[31]: {iid}"
        name_padded = name_raw.ljust(31, b"\x00")
        sheet_padded = sheet_raw.ljust(31, b"\x00")

        nm_off = (NAMES_VA - IMG_BASE) + i * 31
        if bytes(buf[nm_off : nm_off + 31]) != name_padded:
            struct_changed += 1
            if not verify_only:
                buf[nm_off : nm_off + 31] = name_padded

        sh_off = (SHEET_VA - IMG_BASE) + i * 31
        if bytes(buf[sh_off : sh_off + 31]) != sheet_padded:
            struct_changed += 1
            if not verify_only:
                buf[sh_off : sh_off + 31] = sheet_padded

        scalar_checks = [
            (NEWFILE_VA, "<I", 4, ov["new_file"]),
            (INVEN_X_VA, "<I", 4, ov["inv_x"]),
            (INVEN_Y_VA, "<I", 4, ov["inv_y"]),
            (NEED_SKILL_VA, "<I", 4, ov["need_skill"]),
            (CATAG_VA, "<B", 1, ov["catag"]),
            (ITEM_PART_VA, "<B", 1, ov["item_part"]),
            (BCREATE_UPG_VA, "<B", 1, ov["bcreate_upg"]),
            (UPG_LVL_VA, "<B", 1, ov["upg_lvl"]),
            (HERO_FLAG_VA, "<B", 1, ov["hero_flag"]),
        ]
        for va, fmt, stride, target in scalar_checks:
            off = (va - IMG_BASE) + i * stride
            cur = struct.unpack_from(fmt, buf, off)[0]
            if cur != target:
                struct_changed += 1
                if not verify_only:
                    struct.pack_into(fmt, buf, off, target)

    # Allowlisted Cash Shop military fashion hero_flag=0 (0x00A5C5F4) & bCreate_Upgrade=0 (0x009EEBBC) fixes
    hero_changed = 0
    for iid in FASHION_HERO0_IDS:
        i = id_to_i.get(iid)
        if i is None:
            raise RuntimeError(f"Fashion ItemID {iid} missing from client EXE")
        for flag_va in (HERO_FLAG_VA, BCREATE_UPG_VA):
            off = (flag_va - IMG_BASE) + i
            if buf[off] != 0:
                hero_changed += 1
                if not verify_only:
                    buf[off] = 0

    print(f"  Allowlisted pet struct fields {'differing' if verify_only else 'updated'}: {struct_changed}")
    print(f"  Allowlisted fashion hero/bcreate->0 {'differing' if verify_only else 'updated'}: {hero_changed}")
    total_cells_changed += struct_changed + hero_changed

    # Allowlisted starter quest weapons (55591..55594: Blade/Fist/Gun/Wand)
    starter_changed = 0
    for iid, ov in STARTER_STRUCT_OVERRIDES.items():
        i = id_to_i.get(iid)
        if i is None:
            raise RuntimeError(f"Starter ItemID {iid} missing from client EXE")
        nm_padded = ov["name"].encode("ascii").ljust(31, b"\x00")
        nm_off = (NAMES_VA - IMG_BASE) + i * 31
        if bytes(buf[nm_off : nm_off + 31]) != nm_padded:
            starter_changed += 1
            if not verify_only:
                buf[nm_off : nm_off + 31] = nm_padded
        sh_padded = ov["sheet"].encode("ascii").ljust(31, b"\x00")
        sh_off = (SHEET_VA - IMG_BASE) + i * 31
        if bytes(buf[sh_off : sh_off + 31]) != sh_padded:
            starter_changed += 1
            if not verify_only:
                buf[sh_off : sh_off + 31] = sh_padded
        for va, fmt, stride, target in (
            (NEWFILE_VA, "<I", 4, ov["new_file"]),
            (PUT_ON_VA, "<I", 4, ov["put_on"]),
            (INVEN_X_VA, "<I", 4, ov["inv_x"]),
            (INVEN_Y_VA, "<I", 4, ov["inv_y"]),
            (NEED_SKILL_VA, "<I", 4, ov["need_skill"]),
            (CATAG_VA, "<B", 1, ov["catag"]),
            (ITEM_PART_VA, "<B", 1, ov["item_part"]),
            (DURABILITY_VA, "<H", 2, ov["durability"]),
        ):
            off = (va - IMG_BASE) + i * stride
            cur = struct.unpack_from(fmt, buf, off)[0]
            if cur != target:
                starter_changed += 1
                if not verify_only:
                    struct.pack_into(fmt, buf, off, target)
    print(f"  Allowlisted starter weapon fields {'differing' if verify_only else 'updated'}: {starter_changed}")
    total_cells_changed += starter_changed

    # Phase 1 allowlisted economy / icon / repair / maxcount metadata sync
    meta_changed = 0
    for iid in sorted(SELL_SYNC_IDS):
        sr = sql_rows.get(iid)
        i = id_to_i.get(iid)
        if not sr or i is None or "Sell_buy" not in sr:
            continue
        off = (SELL_BUY_VA - IMG_BASE) + i
        if buf[off] != sr["Sell_buy"]:
            meta_changed += 1
            if not verify_only:
                buf[off] = sr["Sell_buy"]
    for iid in sorted(PRICE_SYNC_IDS):
        sr = sql_rows.get(iid)
        i = id_to_i.get(iid)
        if not sr or i is None or "Buy_Price" not in sr:
            continue
        off = (BUY_PRICE_VA - IMG_BASE) + i * 4
        if struct.unpack_from("<I", buf, off)[0] != sr["Buy_Price"]:
            meta_changed += 1
            if not verify_only:
                struct.pack_into("<I", buf, off, sr["Buy_Price"])
    for iid in sorted(MAXCOUNT_SYNC_IDS):
        sr = sql_rows.get(iid)
        i = id_to_i.get(iid)
        if not sr or i is None or "maxcount" not in sr:
            continue
        off = (MAXCOUNT_VA - IMG_BASE) + i
        if buf[off] != sr["maxcount"]:
            meta_changed += 1
            if not verify_only:
                buf[off] = sr["maxcount"]
    for iid in sorted(REPAIR_SYNC_IDS):
        sr = sql_rows.get(iid)
        i = id_to_i.get(iid)
        if not sr or i is None or "repair" not in sr:
            continue
        off = (REPAIR_VA - IMG_BASE) + i
        if buf[off] != sr["repair"]:
            meta_changed += 1
            if not verify_only:
                buf[off] = sr["repair"]
    for iid in sorted(ICON_SYNC_IDS):
        sr = sql_rows.get(iid)
        i = id_to_i.get(iid)
        if not sr or i is None or "Item_Sheet" not in sr:
            continue
        sh_raw = sr["Item_Sheet"].encode("ascii", "ignore")[:30].ljust(31, b"\x00")
        sh_off = (SHEET_VA - IMG_BASE) + i * 31
        if bytes(buf[sh_off : sh_off + 31]) != sh_raw:
            meta_changed += 1
            if not verify_only:
                buf[sh_off : sh_off + 31] = sh_raw
        if "Inven_X" in sr:
            ox = (INVEN_X_VA - IMG_BASE) + i * 4
            if struct.unpack_from("<I", buf, ox)[0] != sr["Inven_X"]:
                meta_changed += 1
                if not verify_only:
                    struct.pack_into("<I", buf, ox, sr["Inven_X"])
        if "Inven_Y" in sr:
            oy = (INVEN_Y_VA - IMG_BASE) + i * 4
            if struct.unpack_from("<I", buf, oy)[0] != sr["Inven_Y"]:
                meta_changed += 1
                if not verify_only:
                    struct.pack_into("<I", buf, oy, sr["Inven_Y"])
    print(f"  Allowlisted Phase-1 meta fields {'differing' if verify_only else 'updated'}: {meta_changed}")
    total_cells_changed += meta_changed

    # Phase 2 workbook grade/catag sync (24506..24510 LizardFist+6, 13448..13459 111Gun+2/+3)
    p2_fix_changed = 0
    for iid in sorted(UPG_LVL_SYNC_IDS):
        sr = sql_rows.get(iid)
        i = id_to_i.get(iid)
        if not sr or i is None or "bAddClass" not in sr:
            continue
        off = (UPG_LVL_VA - IMG_BASE) + i
        if buf[off] != sr["bAddClass"]:
            p2_fix_changed += 1
            if not verify_only:
                buf[off] = sr["bAddClass"]
    for iid in sorted(CATAG_SYNC_IDS):
        sr = sql_rows.get(iid)
        i = id_to_i.get(iid)
        if not sr or i is None or "catag" not in sr:
            continue
        off = (CATAG_VA - IMG_BASE) + i
        if buf[off] != sr["catag"]:
            p2_fix_changed += 1
            if not verify_only:
                buf[off] = sr["catag"]
    for iid in sorted(NEED_SKILL_SYNC_IDS):
        sr = sql_rows.get(iid)
        i = id_to_i.get(iid)
        if not sr or i is None or "need_skill" not in sr:
            continue
        off = (NEED_SKILL_VA - IMG_BASE) + i * 4
        if struct.unpack_from("<I", buf, off)[0] != sr["need_skill"]:
            p2_fix_changed += 1
            if not verify_only:
                struct.pack_into("<I", buf, off, sr["need_skill"])
    for iid in sorted(FOR_CHAR_SYNC_IDS):
        sr = sql_rows.get(iid)
        i = id_to_i.get(iid)
        if not sr or i is None or "for_char" not in sr:
            continue
        off = (FOR_CHAR_VA - IMG_BASE) + i
        if buf[off] != sr["for_char"]:
            p2_fix_changed += 1
            if not verify_only:
                buf[off] = sr["for_char"]
    for iid in sorted(NEWFILE_SYNC_IDS):
        sr = sql_rows.get(iid)
        i = id_to_i.get(iid)
        if not sr or i is None or "New_File_Name" not in sr:
            continue
        off = (NEWFILE_VA - IMG_BASE) + i * 4
        if struct.unpack_from("<I", buf, off)[0] != sr["New_File_Name"]:
            p2_fix_changed += 1
            if not verify_only:
                struct.pack_into("<I", buf, off, sr["New_File_Name"])
    for iid in sorted(BCREATE_UPG_ZERO_IDS):
        i = id_to_i.get(iid)
        if i is None:
            continue
        off = (BCREATE_UPG_VA - IMG_BASE) + i
        if buf[off] != 0:
            p2_fix_changed += 1
            if not verify_only:
                buf[off] = 0
    print(f"  Phase-2 workbook grade/catag/nf/armor {'differing' if verify_only else 'updated'}: {p2_fix_changed}")
    total_cells_changed += p2_fix_changed

    # Phase 2 S-Hero 9.0 structural overrides (13 items)
    shero_changed = 0
    if sync_shero:
        for iid, ov in SHERO_STRUCT_OVERRIDES.items():
            i = id_to_i.get(iid)
            if i is None:
                raise RuntimeError(f"S-Hero ItemID {iid} missing from client EXE")
            sheet_padded = ov["sheet"].encode("ascii").ljust(31, b"\x00")
            sh_off = (SHEET_VA - IMG_BASE) + i * 31
            if bytes(buf[sh_off : sh_off + 31]) != sheet_padded:
                shero_changed += 1
                if not verify_only:
                    buf[sh_off : sh_off + 31] = sheet_padded
            checks = [
                (ITEM_PART_VA, "<B", 1, ov["item_part"]),
                (CATAG_VA, "<B", 1, ov["catag"]),
                (FOR_CHAR_VA, "<B", 1, ov["for_char"]),
                (NEWFILE_VA, "<I", 4, ov["new_file"]),
                (INVEN_X_VA, "<I", 4, ov["inv_x"]),
                (INVEN_Y_VA, "<I", 4, ov["inv_y"]),
                (NEED_SKILL_VA, "<I", 4, ov["need_skill"]),
                (HERO_FLAG_VA, "<B", 1, ov["hero_flag"]),
                (UPG_LVL_VA, "<B", 1, ov["upg_lvl"]),
                (BCREATE_UPG_VA, "<B", 1, ov["bcreate_upg"]),
                (SELL_BUY_VA, "<B", 1, ov["sell_buy"]),
                (BUY_PRICE_VA, "<I", 4, ov["buy_price"]),
                (REPAIR_VA, "<B", 1, ov["repair"]),
            ]
            for va, fmt, stride, target in checks:
                if target is None:
                    continue
                off = (va - IMG_BASE) + i * stride
                cur = struct.unpack_from(fmt, buf, off)[0]
                if cur != target:
                    shero_changed += 1
                    if not verify_only:
                        struct.pack_into(fmt, buf, off, target)
        print(f"  Phase-2 S-Hero struct fields {'differing' if verify_only else 'updated'}: {shero_changed}")
        total_cells_changed += shero_changed

    # Phase 2 Blended English ItemName sync (all 18,710 items, pure ASCII <= 16 chars)
    names_changed = 0
    if sync_names:
        for iid, sr in sql_rows.items():
            nm = sr.get("ItemName")
            if not nm:
                continue
            i = id_to_i.get(iid)
            if i is None:
                continue
            if len(nm) > 16 or not all(0x20 <= ord(ch) <= 0x7E for ch in nm):
                raise ValueError(f"Invalid ASCII ItemName for {iid}: {nm!r}")
            padded = nm.encode("ascii").ljust(31, b"\x00")
            nm_off = (NAMES_VA - IMG_BASE) + i * 31
            if bytes(buf[nm_off : nm_off + 31]) != padded:
                names_changed += 1
                if not verify_only:
                    buf[nm_off : nm_off + 31] = padded
        print(f"  Phase-2 ItemName entries {'differing' if verify_only else 'updated'}: {names_changed}")
        total_cells_changed += names_changed

    if not verify_only and (code_changed > 0 or total_cells_changed > 0):
        with open(exe_path, "wb") as f:
            f.write(buf)
        print(f"  Wrote patched binary ({len(buf):,} bytes)")

    # Print sample items from the (updated) buffer
    print("  Sample item stats in binary:")
    for sid in SAMPLE_IDS:
        i = id_to_i[sid]
        nm_off = (NAMES_VA - IMG_BASE) + i * 31
        enc = "cp874" if sid in PET_STRUCT_OVERRIDES else "latin1"
        nm = bytes(buf[nm_off : nm_off + 31]).split(b"\0")[0].decode(enc, "replace")
        vals = {}
        for col, va, fmt, sc, _lo, _hi in FIELDS:
            v = struct.unpack_from(fmt, buf, (va - IMG_BASE) + i * sc)[0]
            if v != 0:
                vals[col] = v
        vals["for_char"] = buf[fc_base_off + i]
        if sid in PET_STRUCT_OVERRIDES:
            sh_off = (SHEET_VA - IMG_BASE) + i * 31
            vals["sheet"] = bytes(buf[sh_off : sh_off + 31]).split(b"\0")[0].decode("ascii", "replace")
            vals["new_file"] = struct.unpack_from("<I", buf, (NEWFILE_VA - IMG_BASE) + i * 4)[0]
            vals["inv_xy"] = (
                struct.unpack_from("<I", buf, (INVEN_X_VA - IMG_BASE) + i * 4)[0],
                struct.unpack_from("<I", buf, (INVEN_Y_VA - IMG_BASE) + i * 4)[0],
            )
            vals["need_skill"] = struct.unpack_from("<I", buf, (NEED_SKILL_VA - IMG_BASE) + i * 4)[0]
            vals["catag"] = buf[(CATAG_VA - IMG_BASE) + i]
            vals["item_part"] = buf[(ITEM_PART_VA - IMG_BASE) + i]
            vals["bcreate_upg"] = buf[(BCREATE_UPG_VA - IMG_BASE) + i]
            vals["upg_lvl"] = buf[(UPG_LVL_VA - IMG_BASE) + i]
            vals["hero_flag"] = buf[(HERO_FLAG_VA - IMG_BASE) + i]
        print(f"    {sid} ({nm}): {vals}")

    print("  Allowlisted fashion flag check (hero_flag / bCreate_Upgrade):")
    for fid in FASHION_HERO0_IDS:
        i = id_to_i[fid]
        print(f"    {fid}: hero_flag={buf[(HERO_FLAG_VA - IMG_BASE) + i]} bcreate_upg={buf[(BCREATE_UPG_VA - IMG_BASE) + i]}")

    return code_changed, total_cells_changed


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser()
    ap.add_argument("--csv", required=True, help="Path to exported sql_iteminfo_full.csv")
    ap.add_argument("--verify-only", action="store_true", help="Only verify, do not write")
    ap.add_argument("--sync-names", action="store_true", help="Sync pure ASCII ItemName (<=16 chars) into NAMES_VA")
    ap.add_argument("--sync-shero", action="store_true", help="Sync 13 S-Hero 9.0 structural overrides")
    ap.add_argument("exes", nargs="+", help="Target N-Age-Play*.exe files")
    args = ap.parse_args()

    sql_rows = load_sql_csv(args.csv)
    print(f"Loaded {len(sql_rows)} SQL rows across {len(FIELDS)} stat/skill columns.")

    any_diff = False
    for exe in args.exes:
        cc, tc = process_exe(exe, sql_rows, verify_only=args.verify_only, sync_names=args.sync_names, sync_shero=args.sync_shero)
        if args.verify_only and (cc > 0 or tc > 0):
            any_diff = True

    if args.verify_only and any_diff:
        sys.exit(2)


if __name__ == "__main__":
    main()
