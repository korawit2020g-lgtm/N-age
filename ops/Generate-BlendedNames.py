#!/usr/bin/env python3
"""
Deterministic Phase 2 generator for N-Age 9.0:
  - Blended English Re-Branding for ALL 18,710 items (<=16 pure ASCII, preserves (M)/(W)/+N)
  - Blended English Re-Branding for ALL 268 NPCs/Monsters (<=16 pure ASCII, unique, k_name == e_name)
  - S-Hero 9.0 Gear Pack (13 real existing IDs, hero_flag=2, bAddClass=7)
  - Workbook fixes (Lizard Fist+6 24506..24510 bAddClass=6, zero-atk nfn 489..491/507..511, 13448..13459)
  - Gem stacking (45501..45516 maxcount=255)
  - BossDrop (dropid 4,5,6), CraftRecipes, and MallItems for S-Hero 9.0

Usage:
  python ops/Generate-BlendedNames.py \
      --items-csv scratch/p2_iteminfo_before.csv \
      --npcs-csv scratch/p2_npcinfo_before.csv \
      --bossdrop-csv scratch/p2_bossdrop_before.csv \
      --mall-csv scratch/p2_mall_before.csv \
      --craft-csv scratch/p2_craft_before.csv \
      --exe deliverables/.../N-Age-Play.exe \
      --out-dir scratch
"""
import argparse
import csv
import json
import os
import re
import struct
import sys

IMG_BASE = 0x00400000
COUNT_VA = 0x006F3D64
IDS_VA = 0x006F3D6C
NAMES_VA = 0x006FCF9C

ASCII_RX = re.compile(r"^[\x20-\x7E]{1,16}$")

# ---------------------------------------------------------------------------
# Explicit canonical names (highest priority)
# ---------------------------------------------------------------------------
EXACT_ITEM_NAMES = {
    # 4 S-Hero Pets (hero_flag=2)
    13402: "SH-Gantang Lion",
    13403: "SH-LilDevil Imp",
    13404: "SH-Twinkle Star",
    13405: "SH-DingtangDrop",
    # 4 Starter Pets (hero_flag=0)
    13406: "Gantang Lion",
    13407: "LilDevil Imp",
    13408: "Twinkle Star",
    13409: "Dingtang Drop",
    # 4 S-Hero Weapons (hero_flag=2)
    13471: "SH-WarGod Fist",
    13431: "SH-Judge Blade",
    13466: "SH-Pharaoh Wand",
    13439: "SH-Aegis Cannon",
    # 5 S-Hero Unisex Armor (hero_flag=2)
    26650: "SH-Aegis Helm",
    26590: "SH-Aegis Mask",
    26710: "SH-Aegis Armor",
    26830: "SH-Aegis Boots",
    26770: "SH-Aegis Pants",
    # Vehicle Bodies (41001..41018)
    41001: "Scooter Ride",
    41002: "Cyclone Ride",
    41003: "Harley Ride",
    41004: "RedMeteor Ride",
    41005: "BlueFlame Ride",
    41006: "FuturStar Ride",
    41007: "SilverArw Ride",
    41008: "RainBlue Ride",
    41009: "RainRed Ride",
    41010: "RainWhite Ride",
    41011: "RainBlack Ride",
    41012: "RainGreen Ride",
    41013: "RainPurp Ride",
    41014: "SpaceTime Ride",
    41015: "HenisBike Ride",
    41016: "WildCryst Ride",
    41017: "PolarStar Ride",
    41018: "HyperGlow Ride",
    # Vehicle Keys (41501..41519)
    41501: "Scooter Key",
    41502: "Cyclone Key",
    41503: "Harley Key",
    41504: "RedMeteor Key",
    41505: "BlueFlame Key",
    41506: "FuturStar Key",
    41507: "SilverArw Key",
    41508: "RainBlue Key",
    41509: "RainRed Key",
    41510: "RainWhite Key",
    41511: "RainBlack Key",
    41512: "RainGreen Key",
    41513: "RainPurp Key",
    41514: "SpaceTime Key",
    41515: "HenisBike Key",
    41516: "WildCryst Key",
    41517: "PolarStar Key",
    41518: "HyperGlow Key",
    41519: "HeavyBike Key",
    # Boxes & Event items
    43501: "Lucky GiftBox",
    43502: "Red XmasSock",
    43518: "Event Ticket A",
    43519: "Event Ticket B",
    43520: "EXP x2 Scroll",
    43521: "Megaphone Horn",
    43525: "Global Speaker",
    43529: "Hero Speaker",
    45001: "Zenni Pouch",
    # Gems (45501..45516)
    45501: "NanoGem A",
    45502: "NanoGem B",
    45503: "NanoGem C",
    45504: "NanoGem D",
    45505: "NanoGem E",
    45506: "NanoGem F",
    45507: "NanoGem G",
    45508: "NanoGem H",
    45509: "NanoGem I",
    45510: "NanoGem J",
    45511: "NanoGem K",
    45512: "NanoGem L",
    45513: "NanoGem M",
    45514: "NanoGem N",
    45515: "NanoGem O",
    45516: "AttoGold Gem",
    # Fancy toys (51001..51020)
    51001: "BabyBottle Toy",
    51002: "FlySwatter Toy",
    51003: "BackScratch Toy",
    51004: "NoseTweezer Toy",
    51005: "ShaverToy Rod",
    51006: "CigarToy Stick",
    51007: "BabySpoon Toy",
    51008: "KingUmbrel Toy",
    51009: "MetalRackt Toy",
    51010: "BroomToy Stick",
    51011: "MisaBroom Toy",
    51012: "ToiletBrsh Toy",
    51013: "GrannyBroom Toy",
    51014: "TeacherWip Toy",
    51015: "BrideBouqt Toy",
    51016: "MiniStool Toy",
    51017: "PartyToy A",
    51018: "PartyToy B",
    51019: "BlueGuitar Toy",
    51020: "PinkGuitar Toy",
    # Potions / Supply
    12027: "Ssu-01 Energy",
    12028: "Xtr-01 Energy",
}

# Blended base renames (applied to base name before (M)/(W) and +N suffixes)
# Preserves instant player recognition while giving a unique N-Age 9.0 remix flavor
BASE_REMIX = {
    "ShadowCleave": "ShadeCleav",
    "RavenSword": "RavensEdge",
    "PhantomCrush": "PhantoCrush",
    "Thunderbolt": "ThundrBolt",
    "SharkTeeth": "RazorTeeth",
    "HuntingSword": "HuntBlade",
    "BloodyLust": "BloodLust",
    "GunCannon": "IonCannon",
    "InfernalMach": "InfernoMac",
    "ScorpionFist": "ScorpioFst",
    "CounterBlade": "ContrBlade",
    "Hades": "HadesFang",
    "BloodyHelmet": "BloodHelm",
    "BionicHelmet": "BioncHelm",
    "MegaHelmet": "MegaHelm",
    "LargonHelmet": "LargnHelm",
    "SolidHelmet": "SolidHelm",
    "TeraHelmet": "TeraHelm",
    "TerraHelmet": "TeraHelm",
    "HexenHelmet": "HexenHelm",
    "GigaHelmet": "GigaHelm",
    "AngelBlessing": "AngelBles",
    "DragonSlayor": "DrgnSlayr",
    "DragonBlade": "DrgnBlade",
    "JusticeSavor": "JustSavor",
    "Destroyer": "DestroFst",
    "ShiningClaw": "ShineClaw",
    "PainKiller": "PainKilr",
    "KnuckleOfLolita": "LolitaKnc",
    "MagnumSteelGun": "MagSteelG",
    "Steel-BloodWand": "StlBldWnd",
    "Steel-IronWand": "StlIrnWnd",
    "OriharconWand": "OrihaWand",
    "BlackhawkGun": "BlkhwkGun",
    "SnipingShot": "SnipeShot",
    "104LevelGun": "Lv104Gun",
    "111levelGun": "Lv111Gun",
    "111LevelGun": "Lv111Gun",
    "118levelGun": "Lv118Gun",
    "125levelGun": "Lv125Gun",
    "126levelGun": "Lv126Gun",
    "115levelWand": "Lv115Wnd",
    "130levelWand": "Lv130Wnd",
    "131levelWand": "Lv131Wnd",
    "CuteyTest1": "NewbieFst",
    "CuteyTest2": "StartGear",
    "CuteyTest3": "NoviceWpn",
}

# Fallback word compressions to keep base + suffix <= 16 chars cleanly
WORD_COMPRESS = [
    ("Helmet", "Helm"),
    ("Gloves", "Glov"),
    ("Glove", "Glov"),
    ("Knuckle", "Kncl"),
    ("Boots", "Boot"),
    ("Shoes", "Shoe"),
    ("Pants", "Pant"),
    ("Jacket", "Jckt"),
    ("Uniform", "Unif"),
    ("Armor", "Armr"),
    ("Shield", "Shld"),
    ("Sword", "Swrd"),
    ("Blade", "Blde"),
    ("Hammer", "Hmmr"),
    ("Strike", "Strk"),
    ("Staff", "Staf"),
    ("Goggle", "Gogl"),
    ("Glasses", "Glas"),
    ("Blessing", "Bles"),
    ("Diamond", "Diam"),
    ("Emerald", "Emrl"),
    ("Silver", "Silv"),
    ("Golden", "Gold"),
    ("Dragon", "Drgn"),
    ("Justice", "Just"),
    ("Shadow", "Shad"),
    ("Phantom", "Phnt"),
    ("Burning", "Burn"),
    ("Psychic", "Psyc"),
    ("Crimson", "Crim"),
    ("Square", "Squr"),
    ("Wooden", "Wood"),
    ("Aluminum", "Alum"),
    ("Spiritual", "Spir"),
    ("Imitation", "Imit"),
    ("Chinese", "Chin"),
    ("Nippon", "Nipn"),
    ("level ", "Lv"),
    ("Level ", "Lv"),
    ("level", "Lv"),
    ("Level", "Lv"),
]

# Known GBK/Chinese SQL names -> readable English (used when EXE name is also non-ASCII)
SQL_CN_HINT = [
    ("命运权杖", "FateWand"),
    ("130", "Lv130Wnd"),
    ("131", "Lv131Wnd"),
    ("104", "Lv104Gun"),
    ("111", "Lv111Gun"),
    ("118", "Lv118Gun"),
    ("125", "Lv125Gun"),
    ("126", "Lv126Gun"),
    ("AK47", "AK47Rifl"),
    ("屠龙刀", "DrgnBlade"),
    ("夺魄", "DestroFst"),
    ("破空", "ShineClaw"),
    ("风采", "MayaFist"),
    ("波塞顿", "PainKilr"),
    ("拳皇", "KingFist"),
    ("极光", "Cyclops"),
    ("凤凰", "HolyShad"),
    ("天堂", "SpaceMan"),
    ("碎岩", "LizdFist"),
    ("暗夜之狼", "EmrlFist"),
    ("暴风", "StrmFist"),
    ("烈火", "WndgFist"),
    ("流光", "RingFist"),
    ("十字军", "KarcFist"),
    ("赤龙", "GoldFist"),
    ("龙鳞", "SilvFist"),
    ("钥匙", "BikeKey"),
    ("戒指", "HeroRing"),
    ("项链", "HeroNeck"),
    ("耳环", "HeroEarr"),
    ("手套", "Glove"),
    ("头盔", "Helm"),
    ("帽子", "Hat"),
    ("眼镜", "Goggle"),
    ("面具", "Mask"),
    ("衣服", "Top"),
    ("外套", "Coat"),
    ("上衣", "Top"),
    ("裤子", "Pants"),
    ("裙子", "Skirt"),
    ("鞋子", "Shoes"),
    ("靴子", "Boots"),
    ("盾", "Shield"),
    ("锤", "Hammer"),
    ("棍", "Stick"),
    ("杖", "Wand"),
    ("枪", "Gun"),
    ("剑", "Sword"),
    ("刀", "Blade"),
    ("药", "Potion"),
    ("宝石", "Gem"),
    ("水晶", "Cryst"),
    ("箱", "Box"),
    ("礼盒", "GiftBox"),
    ("卡", "Card"),
    ("卷", "Scroll"),
    ("币", "Coin"),
    ("票", "Ticket"),
    ("袜", "Sock"),
    ("花", "Flower"),
    ("圣诞", "Xmas"),
    ("婚礼", "Wed"),
    ("天使", "Angel"),
    ("恶魔", "Devil"),
    ("龙", "Dragon"),
    ("星", "Star"),
    ("火", "Fire"),
    ("冰", "Ice"),
    ("光", "Light"),
    ("暗", "Dark"),
    ("风", "Wind"),
    ("雷", "Volt"),
    ("血", "Blood"),
    ("黑", "Black"),
    ("白", "White"),
    ("红", "Red"),
    ("蓝", "Blue"),
    ("绿", "Green"),
    ("紫", "Purp"),
    ("黄", "Gold"),
]

# Town NPC role prefixes (matched by propid)
NPC_EXACT = {
    1101: "Chef YoungAe",
    1102: "Cour MiAe",
    1111: "Smith Anderson",
    1112: "Cour Jim",
    1121: "Doc YoungRan",
    1131: "Clerk Nina",
    1132: "Club Luna",
    1141: "Doc YoungSoon",
    1142: "Med MinSoon",
    1151: "Banker MiDal",
    1161: "BlackMkt Dealer",
    1171: "Tailor Anna",
    1172: "Cour Ria",
    1181: "AutoMkt Andy",
    1191: "Gate Railman",
}

PART_FALLBACK = {
    0: "Helm",
    1: "Mask",
    2: "Armor",
    3: "Weapon",
    4: "Pants",
    5: "Boots",
    6: "Charm",
    7: "Gear",
    8: "Pants",
    9: "Helm",
}


def sanitize_ascii(s: str) -> str:
    return "".join(ch for ch in s if 0x20 <= ord(ch) <= 0x7E and ch != "?").strip()


def split_suffix(name: str):
    """Extract trailing +N and (M)/(W) suffixes cleanly."""
    s = name.strip()
    plus = ""
    gender = ""
    m = re.search(r"(\+\d{1,2})\s*$", s)
    if m:
        plus = m.group(1)
        s = s[: m.start()].rstrip()
    gm = re.search(r"\(([MWmw])\)\s*$", s)
    if gm:
        gender = f"({gm.group(1).upper()})"
        s = s[: gm.start()].rstrip()
    # Also handle dangling truncated "+" like "BloodyHelmet(M)+"
    if s.endswith("+"):
        s = s[:-1].rstrip()
        gm2 = re.search(r"\(([MWmw])\)\s*$", s)
        if gm2 and not gender:
            gender = f"({gm2.group(1).upper()})"
            s = s[: gm2.start()].rstrip()
    return s, gender, plus


def remix_base(base: str, max_len: int) -> str:
    if not base:
        return "Item"
    # Direct remix lookup (space-stripped key too)
    key_ns = re.sub(r"\s+", "", base)
    if base in BASE_REMIX:
        b = BASE_REMIX[base]
    elif key_ns in BASE_REMIX:
        b = BASE_REMIX[key_ns]
    else:
        b = re.sub(r"\s+", " ", base).strip()
    # Clean odd chars
    b = b.replace("'", "").replace('"', "").replace("`", "")
    b = sanitize_ascii(b)
    if len(b) > max_len:
        for old, new in WORD_COMPRESS:
            if len(b) <= max_len:
                break
            b = b.replace(old, new)
    if len(b) > max_len:
        b = b.replace(" ", "")
    if len(b) > max_len:
        b = b.replace("-", "")
    if len(b) > max_len:
        # Remove inner vowels from right to left while keeping first char
        chars = list(b)
        idx = len(chars) - 1
        while len(chars) > max_len and idx > 1:
            if chars[idx].lower() in "aeiou":
                chars.pop(idx)
            idx -= 1
        b = "".join(chars)
    if len(b) > max_len:
        b = b[:max_len].rstrip(" -_.")
    return b or "Itm"


def hint_from_sql(sql_name: str, item_part: int, iid: int) -> str:
    parts = []
    for cn, en in SQL_CN_HINT:
        if cn in sql_name and en not in parts:
            parts.append(en)
            if len("".join(parts)) >= 11:
                break
    if parts:
        return "".join(parts)
    fb = PART_FALLBACK.get(item_part, "Item")
    return f"{fb}{iid % 1000:03d}"


def build_item_name(iid: int, sql_row: dict, exe_raw_name: bytes) -> str:
    if iid in EXACT_ITEM_NAMES:
        nm = EXACT_ITEM_NAMES[iid]
        assert ASCII_RX.match(nm), f"Invalid exact name for {iid}: {nm!r}"
        return nm

    sql_name = (sql_row.get("ItemName") or "").strip()
    item_part = int(sql_row.get("item_part") or 0)
    b_add_class = int(sql_row.get("bAddClass") or 0)

    exe_ok = bool(exe_raw_name) and all(0x20 <= b <= 0x7E for b in exe_raw_name)
    src = exe_raw_name.decode("ascii").strip() if exe_ok else ""
    if not src or "?" in src or src.lower() in ("<extra>", "none", "null"):
        src = sanitize_ascii(sql_name) if sql_name and all(0x20 <= ord(c) <= 0x7E for c in sql_name) else ""
    if not src or "?" in src:
        # Derive clean English hint from SQL Chinese name
        src = hint_from_sql(sql_name, item_part, iid)
        # Preserve +N grade from SQL or bAddClass
        m_plus = re.search(r"\+(\d{1,2})\s*$", sql_name)
        if m_plus:
            src += m_plus.group(0)
        elif 1 <= b_add_class <= 10 and item_part in (0, 1, 2, 3, 4, 5, 8, 9):
            src += f"+{b_add_class}"

    base, gender, plus = split_suffix(src)
    # If SQL was truncated right at "+" and we know bAddClass, restore grade!
    if not plus and sql_name.endswith("+") and 1 <= b_add_class <= 10:
        plus = f"+{b_add_class}"
    # Preserve (M)/(W) from for_char if missing on armor with explicit gender in SQL
    if not gender and ("(M)" in sql_name or "(男)" in sql_name):
        gender = "(M)"
    elif not gender and ("(W)" in sql_name or "(女)" in sql_name):
        gender = "(W)"

    suffix = f"{gender}{plus}"
    max_base = max(2, 16 - len(suffix))
    remixed = remix_base(base, max_base)
    out = (remixed + suffix)[:16].strip()
    if not ASCII_RX.match(out):
        out = f"Item{iid}"[:16]
    return out


def remix_npc_name(propid: int, e_name: str) -> str:
    if propid in NPC_EXACT:
        return NPC_EXACT[propid]
    s = sanitize_ascii(e_name)
    if not s:
        return f"Unit{propid}"
    # Fix classic typos & make crisp blended names
    repl = [
        ("BIG-JUSTRICE", "BigJustice"),
        ("Stealth Comando", "StealthCmdo"),
        ("Cloaking Justice", "CloakJust"),
        ("rong Ireland.dem", "IreDemon"),
        ("fiying.demon", "FlyDemon"),
        ("standing.demon", "StandDemon"),
        ("magic.demon", "MageDemon"),
        ("skeleton.boos", "SkelBoss"),
        ("skeleton.archer", "SkelArch"),
        ("skeleton", "SkelUnit"),
        ("hammer pair ogre", "HmrPrOgre"),
        ("pair ogre", "PairOgre"),
        ("hammer ogre", "HmrOgre"),
        ("stick ogre", "StkOgre"),
        ("stone.golem", "StoneGlm"),
        ("poison.golem", "VenomGlm"),
        ("fire.golem", "FireGlm"),
        ("Angry big bear", "RageBear"),
        ("Crying-baby", "CryBaby"),
        ("Professer", "Professor"),
        ("Hell Bermann", "HellBerman"),
        ("Shark", "RazorShark"),
        ("black-marketeer", "BlackMkt"),
        ("new.Chiranga", "NeoChirng"),
        ("new.Teburu", "NeoTeburu"),
        ("new.kein", "NeoKein"),
        ("Egg Cutter", "EggCuttr"),
        ("Egg Police", "EggPolic"),
        ("Egg Crane", "EggCrane"),
        ("Silver Hawk", "SilvHawk"),
        ("Dark Blue", "DarkBlue"),
    ]
    for old, new in repl:
        if s.lower() == old.lower():
            s = new
            break
    s = re.sub(r"\s+", " ", s).strip()
    if len(s) > 16:
        s = s.replace(" ", "")
    if len(s) > 16:
        s = s[:16].rstrip(" .-_")
    return s or f"Unit{propid}"


def sql_str(s: str) -> str:
    return "'" + s.replace("'", "''") + "'"


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")

    ap = argparse.ArgumentParser()
    ap.add_argument("--items-csv", required=True)
    ap.add_argument("--npcs-csv", required=True)
    ap.add_argument("--bossdrop-csv", required=True)
    ap.add_argument("--mall-csv", required=True)
    ap.add_argument("--craft-csv", required=True)
    ap.add_argument("--exe", required=True)
    ap.add_argument("--out-dir", required=True)
    args = ap.parse_args()

    items = list(csv.DictReader(open(args.items_csv, encoding="utf-8-sig")))
    npcs = list(csv.DictReader(open(args.npcs_csv, encoding="utf-8-sig")))
    bdrops = list(csv.DictReader(open(args.bossdrop_csv, encoding="utf-8-sig")))
    malls = list(csv.DictReader(open(args.mall_csv, encoding="utf-8-sig")))
    crafts = list(csv.DictReader(open(args.craft_csv, encoding="utf-8-sig")))

    by_id = {int(r["ItemID"]): r for r in items}

    # Read EXE NAMES_VA
    with open(args.exe, "rb") as f:
        exe = f.read()
    cnt = struct.unpack_from("<I", exe, COUNT_VA - IMG_BASE)[0]
    exe_names = {}
    for i in range(cnt):
        iid = struct.unpack_from("<H", exe, (IDS_VA - IMG_BASE) + i * 2)[0]
        raw = exe[(NAMES_VA - IMG_BASE) + i * 31 : (NAMES_VA - IMG_BASE) + (i + 1) * 31].split(b"\0")[0]
        exe_names[iid] = raw

    # 1. Generate blended item names for all 18,710 items
    item_map = []
    for r in items:
        iid = int(r["ItemID"])
        old_sql = (r.get("ItemName") or "").strip()
        old_exe = exe_names.get(iid, b"").decode("latin1", "replace")
        new_nm = build_item_name(iid, r, exe_names.get(iid, b""))
        assert ASCII_RX.match(new_nm), f"Item {iid} bad name: {new_nm!r}"
        item_map.append((iid, old_sql, old_exe, new_nm))

    # Verify zero non-ASCII, zero '?', all 1..16
    assert len(item_map) == len(items)

    # 2. Generate unique blended NPC/Monster names for all 268 entries
    raw_npcs = []
    for n in npcs:
        pid = int(n["propid"])
        old_e = (n.get("e_name") or "").strip()
        old_k = (n.get("k_name") or "").strip()
        base = remix_npc_name(pid, old_e)
        raw_npcs.append((pid, old_k, old_e, base))

    from collections import Counter, defaultdict
    base_cnt = Counter(b.lower() for _, _, _, b in raw_npcs)
    seen = defaultdict(int)
    used_lower = set()
    npc_map = []
    for pid, old_k, old_e, base in raw_npcs:
        if base_cnt[base.lower()] == 1 and base.lower() not in used_lower:
            new_nm = base
        else:
            seen[base.lower()] += 1
            idx = seen[base.lower()]
            suf = f" {idx}" if base_cnt[base.lower()] >= 3 else (" I" if idx == 1 else " II")
            cand = base[: 16 - len(suf)].rstrip(" -_.") + suf
            while cand.lower() in used_lower:
                idx += 1
                suf = f"{idx}"
                cand = base[: 16 - len(suf)].rstrip(" -_.") + suf
            new_nm = cand
        assert ASCII_RX.match(new_nm), f"NPC {pid} bad name: {new_nm!r}"
        assert new_nm.lower() not in used_lower, f"Duplicate NPC name: {new_nm!r}"
        used_lower.add(new_nm.lower())
        npc_map.append((pid, old_k, old_e, new_nm))

    # Write CSV mappings
    os.makedirs(args.out_dir, exist_ok=True)
    items_out = os.path.join(args.out_dir, "p2_blended_items.csv")
    npcs_out = os.path.join(args.out_dir, "p2_blended_npcs.csv")
    with open(items_out, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["ItemID", "OldSQL", "OldEXE", "NewName"])
        w.writerows(item_map)
    with open(npcs_out, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["PropID", "OldK", "OldE", "NewName"])
        w.writerows(npc_map)

    # Gather sp_skills for S-Hero weapons
    def get_sp_skills(iid):
        r = by_id[iid]
        return {k: int(r[k] or 0) for k in r if k.startswith("sp_skill") and int(r[k] or 0) != 0}

    # Find best Martial & Brandish 60xxx weapon sp_skills
    martial_60 = [r for r in items if 60001 <= int(r["ItemID"]) <= 60860 and int(r["catag"] or 0) == 1 and int(r["bAddClass"] or 0) == 7]
    brandish_60 = [r for r in items if 60001 <= int(r["ItemID"]) <= 60860 and int(r["catag"] or 0) in (11, 12, 13) and int(r["bAddClass"] or 0) == 7]
    m_sk = get_sp_skills(int(martial_60[0]["ItemID"])) if martial_60 else {"sp_skill4": 20, "sp_skill5": 20}
    b_sk = get_sp_skills(int(brandish_60[0]["ItemID"])) if brandish_60 else {"sp_skill3": 15}
    c_sk = get_sp_skills(13751)
    p_sk = get_sp_skills(14061)

    def sk_set_clause(sk_dict):
        if not sk_dict:
            return ""
        return ", " + ", ".join(f"{k}={v}" for k, v in sorted(sk_dict.items()))

    # Reference icons for S-Hero weapons
    i_21544 = by_id[21544]
    i_21044 = by_id[21044]
    i_22014 = by_id[22014]
    i_22517 = by_id[22517]

    # Build Phase 2 SQL
    sql = []
    sql.append("-- ============================================================================")
    sql.append("-- N-Age 9.0 Phase 2 SQL Fixes (Generated by ops/Generate-BlendedNames.py)")
    sql.append("-- ============================================================================")
    sql.append("SET XACT_ABORT ON;")
    sql.append("SET NOCOUNT ON;")
    sql.append("")
    sql.append("-- 1. Backups (idempotent: only create if missing)")
    sql.append("IF OBJECT_ID('NAGE.dbo.iteminfo_bak_20261227_p2','U') IS NULL SELECT * INTO NAGE.dbo.iteminfo_bak_20261227_p2 FROM NAGE.dbo.iteminfo;")
    sql.append("IF OBJECT_ID('NAGE.dbo.npcinfo_bak_20261227_p2','U') IS NULL SELECT * INTO NAGE.dbo.npcinfo_bak_20261227_p2 FROM NAGE.dbo.npcinfo;")
    sql.append("IF OBJECT_ID('NAGE.dbo.BossDrop_bak_20261227_p2','U') IS NULL SELECT * INTO NAGE.dbo.BossDrop_bak_20261227_p2 FROM NAGE.dbo.BossDrop;")
    sql.append("IF OBJECT_ID('NageWebAdmin.dbo.MallItems_bak_20261227_p2','U') IS NULL SELECT * INTO NageWebAdmin.dbo.MallItems_bak_20261227_p2 FROM NageWebAdmin.dbo.MallItems;")
    sql.append("IF OBJECT_ID('NageWebAdmin.dbo.CraftRecipes_bak_20261227_p2','U') IS NULL SELECT * INTO NageWebAdmin.dbo.CraftRecipes_bak_20261227_p2 FROM NageWebAdmin.dbo.CraftRecipes;")
    sql.append("GO")
    sql.append("")
    sql.append("BEGIN TRAN;")
    sql.append("")
    sql.append("-- 2. Workbook bug fixes: Lizard Fist+6 bAddClass=6 + 13448..13459 + zero-atk nfn 489..491,507..511")
    sql.append("UPDATE NAGE.dbo.iteminfo SET bAddClass = 6 WHERE ItemID BETWEEN 24506 AND 24510;")
    sql.append("UPDATE NAGE.dbo.iteminfo SET catag = 25, bAddClass = 2, need_skill = 7, attack = 225, bAddAp = CASE WHEN bAddAp < 100 THEN 100 ELSE bAddAp END WHERE ItemID BETWEEN 13448 AND 13450;")
    sql.append("UPDATE NAGE.dbo.iteminfo SET catag = 25, bAddClass = 3, need_skill = 7, attack = 245, bAddAp = CASE WHEN bAddAp < 120 THEN 120 ELSE bAddAp END WHERE ItemID BETWEEN 13451 AND 13459;")
    sql.append("UPDATE NAGE.dbo.iteminfo SET attack = 195 WHERE RTRIM(New_File_Name) IN ('489','490','491') AND attack = 0;")
    sql.append("UPDATE NAGE.dbo.iteminfo SET attack = 215 WHERE RTRIM(New_File_Name) IN ('507','508','509','510','511') AND attack = 0;")
    sql.append("")
    sql.append("-- 3. Gem stacking (45501..45516 -> maxcount = 255)")
    sql.append("UPDATE NAGE.dbo.iteminfo SET maxcount = 255 WHERE ItemID BETWEEN 45501 AND 45516;")
    sql.append("")
    sql.append("-- 4. S-Hero 9.0 Gear Pack (13 items, hero_flag=2, bAddClass=7, repair=1, durability=9000/10200)")
    sql.append("UPDATE NAGE.dbo.iteminfo SET item_part=6, catag=0, New_File_Name='517', Item_Sheet='Item08', Inven_X=3, Inven_Y=4, for_char=5, need_skill=100, need_mat=30, need_bra=0, need_chakra=0, need_prana=0, need_str=0, need_dex=0, need_esp=0, need_spt=0, attack=0, defence=0, bAddAp=180, bAddDp=160, wAddHp=1200, bAddApPer=15, bAddDefPer=12, add_Str=25, add_Dex=20, add_esp=0, add_spt=0, hero_flag=2, bAddClass=7, bCreate_Upgrade=0, repair=1, durability=9000, Sell_buy=100 WHERE ItemID=13402;")
    sql.append("UPDATE NAGE.dbo.iteminfo SET item_part=6, catag=0, New_File_Name='517', Item_Sheet='Item08', Inven_X=3, Inven_Y=7, for_char=5, need_skill=100, need_mat=0, need_bra=30, need_chakra=0, need_prana=0, need_str=0, need_dex=0, need_esp=0, need_spt=0, attack=0, defence=0, bAddAp=190, bAddDp=140, wAddHp=1100, bAddApPer=15, bAddDefPer=10, add_Str=25, add_Dex=20, add_esp=0, add_spt=0, hero_flag=2, bAddClass=7, bCreate_Upgrade=0, repair=1, durability=9000, Sell_buy=100 WHERE ItemID=13403;")
    sql.append("UPDATE NAGE.dbo.iteminfo SET item_part=6, catag=0, New_File_Name='517', Item_Sheet='Item08', Inven_X=4, Inven_Y=8, for_char=5, need_skill=100, need_mat=0, need_bra=0, need_chakra=30, need_prana=0, need_str=0, need_dex=0, need_esp=0, need_spt=0, attack=0, defence=0, bAddAp=190, bAddDp=140, wAddHp=1100, bAddApPer=15, bAddDefPer=10, add_Str=0, add_Dex=0, add_esp=25, add_spt=20, hero_flag=2, bAddClass=7, bCreate_Upgrade=0, repair=1, durability=9000, Sell_buy=100 WHERE ItemID=13404;")
    sql.append("UPDATE NAGE.dbo.iteminfo SET item_part=6, catag=0, New_File_Name='517', Item_Sheet='Item08', Inven_X=3, Inven_Y=6, for_char=5, need_skill=100, need_mat=0, need_bra=0, need_chakra=0, need_prana=30, need_str=0, need_dex=0, need_esp=0, need_spt=0, attack=0, defence=0, bAddAp=185, bAddDp=150, wAddHp=1150, bAddApPer=15, bAddDefPer=11, add_Str=0, add_Dex=0, add_esp=25, add_spt=20, hero_flag=2, bAddClass=7, bCreate_Upgrade=0, repair=1, durability=9000, Sell_buy=100 WHERE ItemID=13405;")
    # Weapons
    sql.append(f"UPDATE NAGE.dbo.iteminfo SET item_part=3, catag=1, New_File_Name='471', Item_Sheet={sql_str(i_21544['Item_Sheet'].strip())}, Inven_X={i_21544['Inven_X']}, Inven_Y={i_21544['Inven_Y']}, for_char=5, need_skill=0, need_str=160, need_dex=140, need_esp=0, need_spt=0, need_mat=30, need_bra=0, need_chakra=0, need_prana=0, attack=370, defence=0, bAddAp=240, bAddApPer=55, bAddHitPer=20, wAddHp=900, add_Str=35, add_Dex=30, add_esp=0, add_spt=0, hero_flag=2, bAddClass=7, repair=1, durability=9000, Sell_buy=111, Buy_Price=2000000{sk_set_clause(m_sk)} WHERE ItemID=13471;")
    sql.append(f"UPDATE NAGE.dbo.iteminfo SET item_part=3, catag=13, New_File_Name='402', Item_Sheet={sql_str(i_21044['Item_Sheet'].strip())}, Inven_X={i_21044['Inven_X']}, Inven_Y={i_21044['Inven_Y']}, for_char=5, need_skill=2, need_str=160, need_dex=140, need_esp=0, need_spt=0, need_mat=0, need_bra=30, need_chakra=0, need_prana=0, attack=380, defence=0, bAddAp=250, bAddApPer=55, bAddHitPer=20, wAddHp=900, add_Str=35, add_Dex=30, add_esp=0, add_spt=0, hero_flag=2, bAddClass=7, repair=1, durability=9000, Sell_buy=111, Buy_Price=2000000{sk_set_clause(b_sk)} WHERE ItemID=13431;")
    sql.append(f"UPDATE NAGE.dbo.iteminfo SET item_part=3, catag=20, New_File_Name='491', Item_Sheet={sql_str(i_22014['Item_Sheet'].strip())}, Inven_X={i_22014['Inven_X']}, Inven_Y={i_22014['Inven_Y']}, for_char=5, need_skill=6, need_str=0, need_dex=0, need_esp=160, need_spt=140, need_mat=0, need_bra=0, need_chakra=30, need_prana=0, attack=375, defence=0, bAddAp=240, bAddApPer=55, bAddHitPer=20, wAddHp=850, wAddSp=500, add_Str=0, add_Dex=0, add_esp=35, add_spt=30, hero_flag=2, bAddClass=7, repair=1, durability=9000, Sell_buy=111, Buy_Price=2000000{sk_set_clause(c_sk)} WHERE ItemID=13466;")
    sql.append(f"UPDATE NAGE.dbo.iteminfo SET item_part=3, catag=25, New_File_Name='511', Item_Sheet={sql_str(i_22517['Item_Sheet'].strip())}, Inven_X={i_22517['Inven_X']}, Inven_Y={i_22517['Inven_Y']}, for_char=5, need_skill=7, need_str=0, need_dex=0, need_esp=160, need_spt=140, need_mat=0, need_bra=0, need_chakra=0, need_prana=30, attack=375, defence=0, bAddAp=240, bAddApPer=55, bAddHitPer=20, wAddHp=850, wAddSp=500, add_Str=0, add_Dex=0, add_esp=35, add_spt=30, hero_flag=2, bAddClass=7, repair=1, durability=9000, Sell_buy=111, Buy_Price=2000000{sk_set_clause(p_sk)} WHERE ItemID=13439;")
    # 5-piece unisex armor (need_skill=100, str/dex + esp/spt so all 4 classes can equip)
    sql.append("UPDATE NAGE.dbo.iteminfo SET item_part=9, for_char=5, need_skill=100, need_esp=160, need_spt=140, New_File_Name='520', Item_Sheet='item03', Inven_X=8, Inven_Y=4, defence=180, bAddDp=70, bAddDefPer=10, wAddHp=1000, add_Str=15, add_Dex=15, add_esp=15, add_spt=15, hero_flag=2, bAddClass=7, repair=1, durability=10200, Sell_buy=111, Buy_Price=2000000 WHERE ItemID=26650;")
    sql.append("UPDATE NAGE.dbo.iteminfo SET item_part=1, for_char=5, need_skill=100, need_esp=160, need_spt=140, New_File_Name='519', Item_Sheet='item03', Inven_X=8, Inven_Y=5, defence=90, attack=60, bAddAp=50, bAddDp=45, bAddDefPer=8, wAddHp=900, add_Str=15, add_Dex=15, add_esp=15, add_spt=15, hero_flag=2, bAddClass=7, repair=1, durability=10200, Sell_buy=111, Buy_Price=2000000 WHERE ItemID=26590;")
    sql.append("UPDATE NAGE.dbo.iteminfo SET item_part=2, for_char=5, need_skill=100, need_esp=160, need_spt=140, New_File_Name='521', Item_Sheet='item03', Inven_X=8, Inven_Y=6, defence=420, bAddDp=140, bAddDefPer=15, wAddHp=1500, add_Str=20, add_Dex=20, add_esp=20, add_spt=20, hero_flag=2, bAddClass=7, repair=1, durability=10200, Sell_buy=111, Buy_Price=2000000 WHERE ItemID=26710;")
    sql.append("UPDATE NAGE.dbo.iteminfo SET item_part=8, for_char=5, need_skill=100, need_esp=160, need_spt=140, New_File_Name='142', Item_Sheet='item03', Inven_X=8, Inven_Y=8, defence=300, bAddDp=110, bAddDefPer=10, wAddHp=1000, bRun=12, add_Str=15, add_Dex=15, add_esp=15, add_spt=15, hero_flag=2, bAddClass=7, repair=1, durability=10200, Sell_buy=111, Buy_Price=2000000 WHERE ItemID=26830;")
    sql.append("UPDATE NAGE.dbo.iteminfo SET item_part=5, for_char=5, need_skill=100, need_esp=160, need_spt=140, New_File_Name='522', Item_Sheet='item03', Inven_X=8, Inven_Y=7, defence=340, bAddDp=120, bAddDefPer=12, wAddHp=1200, bRun=5, add_Str=15, add_Dex=15, add_esp=15, add_spt=15, hero_flag=2, bAddClass=7, repair=1, durability=10200, Sell_buy=111, Buy_Price=2000000 WHERE ItemID=26770;")
    sql.append("")
    sql.append("-- 5. Blended English Item Names (all 18,710 items)")
    # Group by identical new name for compact fast SQL (still exact per ItemID)
    from collections import defaultdict as dd
    by_new = dd(list)
    for iid, _, _, new_nm in item_map:
        by_new[new_nm].append(iid)
    for new_nm in sorted(by_new):
        ids = sorted(by_new[new_nm])
        # Chunk IN lists to 200 ids
        for k in range(0, len(ids), 200):
            chunk = ",".join(str(x) for x in ids[k : k + 200])
            sql.append(f"UPDATE NAGE.dbo.iteminfo SET ItemName={sql_str(new_nm)} WHERE ItemID IN ({chunk});")
    sql.append("")
    sql.append("-- 6. Blended English NPC & Monster Names (all 268 entries, k_name = e_name)")
    for pid, _, _, new_nm in npc_map:
        sql.append(f"UPDATE NAGE.dbo.npcinfo SET k_name={sql_str(new_nm)}, e_name={sql_str(new_nm)} WHERE propid={pid};")
    sql.append("")

    # 7. BossDrop (dropid 4, 5, 6)
    sql.append("-- 7. S-Hero BossDrop entries (dropid 4, 5, 6)")
    existing_bd = {(int(b["dropid"]), int(b["itemid"])) for b in bdrops}
    max_di = max(int(b["di"]) for b in bdrops)
    npc_name_by_drop = {4: bdrops[0]["npcName"], 5: "", 6: ""}
    for b in bdrops:
        did = int(b["dropid"])
        if did in (4, 5, 6):
            npc_name_by_drop[did] = b["npcName"]
    shero_ids = [13471, 13431, 13466, 13439, 26650, 26590, 26710, 26830, 26770, 13402, 13403, 13404, 13405]
    # Distribute across top 3 bosses so all 13 drop cleanly
    boss_assignments = [
        (4, 13471, 15), (4, 13431, 15), (4, 26650, 20), (4, 26590, 20), (4, 13402, 10),
        (5, 13466, 15), (5, 13439, 15), (5, 26710, 20), (5, 26830, 20), (5, 13403, 10),
        (6, 26770, 20), (6, 13404, 10), (6, 13405, 10),
        (6, 13471, 10), (6, 13431, 10), (6, 13466, 10), (6, 13439, 10),
    ]
    next_di = max_di + 1
    for did, iid, mterm in boss_assignments:
        if (did, iid) in existing_bd:
            continue
        nm_raw = npc_name_by_drop[did].replace("'", "''")
        sql.append(
            f"IF NOT EXISTS (SELECT 1 FROM NAGE.dbo.BossDrop WHERE dropid={did} AND itemid={iid}) "
            f"INSERT INTO NAGE.dbo.BossDrop (dropid, npcName, itemid, maxTerm, minMoney, maxMoney, gop) "
            f"VALUES ({did}, '{nm_raw}', {iid}, {mterm}, 0, 0, 0);"
        )
        next_di += 1
    sql.append("")

    # 8. CraftRecipes (S-Hero crafting)
    sql.append("-- 8. S-Hero CraftRecipes")
    shero_crafts = [
        ("weapon", "SH-WarGod Fist", "Craft S-Hero Martial Fist (AttoGold Gem x5 + 150 OP + 80 EP)", 13471, 1, '[{"itemId":45516,"count":5,"label":"AttoGold Gem"}]', 0, 150, 80, 65, 1, 101),
        ("weapon", "SH-Judge Blade", "Craft S-Hero Brandish Blade (AttoGold Gem x5 + 150 OP + 80 EP)", 13431, 1, '[{"itemId":45516,"count":5,"label":"AttoGold Gem"}]', 0, 150, 80, 65, 1, 102),
        ("weapon", "SH-Pharaoh Wand", "Craft S-Hero Chakra Wand (AttoGold Gem x5 + 150 OP + 80 EP)", 13466, 1, '[{"itemId":45516,"count":5,"label":"AttoGold Gem"}]', 0, 150, 80, 65, 1, 103),
        ("weapon", "SH-Aegis Cannon", "Craft S-Hero Prana Cannon (AttoGold Gem x5 + 150 OP + 80 EP)", 13439, 1, '[{"itemId":45516,"count":5,"label":"AttoGold Gem"}]', 0, 150, 80, 65, 1, 104),
        ("costume", "SH-Aegis Armor", "Craft S-Hero Unisex Armor (AttoGold Gem x3 + 100 OP + 50 EP)", 26710, 1, '[{"itemId":45516,"count":3,"label":"AttoGold Gem"}]', 0, 100, 50, 75, 1, 105),
        ("costume", "SH-Aegis Helm", "Craft S-Hero Unisex Helm (AttoGold Gem x2 + 80 OP + 40 EP)", 26650, 1, '[{"itemId":45516,"count":2,"label":"AttoGold Gem"}]', 0, 80, 40, 80, 1, 106),
        ("costume", "SH-Aegis Mask", "Craft S-Hero Unisex Mask (AttoGold Gem x2 + 80 OP + 40 EP)", 26590, 1, '[{"itemId":45516,"count":2,"label":"AttoGold Gem"}]', 0, 80, 40, 80, 1, 107),
        ("costume", "SH-Aegis Pants", "Craft S-Hero Unisex Pants (AttoGold Gem x3 + 90 OP + 45 EP)", 26770, 1, '[{"itemId":45516,"count":3,"label":"AttoGold Gem"}]', 0, 90, 45, 75, 1, 108),
        ("costume", "SH-Aegis Boots", "Craft S-Hero Unisex Boots (AttoGold Gem x2 + 80 OP + 40 EP)", 26830, 1, '[{"itemId":45516,"count":2,"label":"AttoGold Gem"}]', 0, 80, 40, 80, 1, 109),
    ]
    for cat, title, desc, out_id, out_cnt, mat_json, cp, cop, cep, rate, keep, sorder in shero_crafts:
        sql.append(
            f"IF NOT EXISTS (SELECT 1 FROM NageWebAdmin.dbo.CraftRecipes WHERE ResultItemId={out_id}) "
            f"INSERT INTO NageWebAdmin.dbo.CraftRecipes (Category, Title, Description, ResultItemId, ResultCount, MaterialsJson, CostPoints, CostOnlinePoints, CostEventPoints, SuccessRatePct, KeepMaterialsOnFail, Enabled, SortOrder, CreatedUtc) "
            f"VALUES ({sql_str(cat)}, N{sql_str(title)}, N{sql_str(desc)}, {out_id}, {out_cnt}, N{sql_str(mat_json)}, {cp}, {cop}, {cep}, {rate}, {keep}, 1, {sorder}, GETUTCDATE());"
        )
    sql.append("")

    # 9. MallItems (13 S-Hero items, high-tier Point pricing)
    sql.append("-- 9. S-Hero MallItems (high-tier Point pricing)")
    shero_mall = [
        ("rare", "SH-WarGod Fist", "S-Hero Martial weapon (Hero Tier 2 required)", 3500, 13471, 201),
        ("rare", "SH-Judge Blade", "S-Hero Brandish weapon (Hero Tier 2 required)", 3500, 13431, 202),
        ("rare", "SH-Pharaoh Wand", "S-Hero Chakra weapon (Hero Tier 2 required)", 3500, 13466, 203),
        ("rare", "SH-Aegis Cannon", "S-Hero Prana weapon (Hero Tier 2 required)", 3500, 13439, 204),
        ("rare", "SH-Aegis Helm", "S-Hero Unisex Helm (Hero Tier 2 required)", 2200, 26650, 205),
        ("rare", "SH-Aegis Mask", "S-Hero Unisex Mask (Hero Tier 2 required)", 2200, 26590, 206),
        ("rare", "SH-Aegis Armor", "S-Hero Unisex Armor (Hero Tier 2 required)", 2200, 26710, 207),
        ("rare", "SH-Aegis Pants", "S-Hero Unisex Pants (Hero Tier 2 required)", 2200, 26770, 208),
        ("rare", "SH-Aegis Boots", "S-Hero Unisex Boots (Hero Tier 2 required)", 2200, 26830, 209),
        ("rare", "SH-Gantang Lion", "S-Hero Martial Pet (Hero Tier 2 required)", 2500, 13402, 210),
        ("rare", "SH-LilDevil Imp", "S-Hero Brandish Pet (Hero Tier 2 required)", 2500, 13403, 211),
        ("rare", "SH-Twinkle Star", "S-Hero Chakra Pet (Hero Tier 2 required)", 2500, 13404, 212),
        ("rare", "SH-DingtangDrop", "S-Hero Prana Pet (Hero Tier 2 required)", 2500, 13405, 213),
    ]
    for cat, title, desc, price, iid, sorder in shero_mall:
        ij = json.dumps([{"itemId": iid, "count": 1, "label": title}], ensure_ascii=False)
        sql.append(
            f"IF NOT EXISTS (SELECT 1 FROM NageWebAdmin.dbo.MallItems WHERE ItemsJson LIKE '%\"itemId\":{iid}%') "
            f"INSERT INTO NageWebAdmin.dbo.MallItems (Category, Title, Description, Badge, PricePoints, ItemsJson, StockLimit, SoldCount, Enabled, SortOrder, CreatedUtc, CurrencyType) "
            f"VALUES ({sql_str(cat)}, N{sql_str(title)}, N{sql_str(desc)}, N'S-HERO', {price}, N{sql_str(ij)}, NULL, 0, 1, {sorder}, GETUTCDATE(), 'points');"
        )
    sql.append("")
    sql.append("COMMIT TRAN;")
    sql.append("")
    sql.append("-- 10. Post-fix Assertions")
    sql.append("SELECT 'non_ascii_items' AS chk, COUNT(*) AS cnt FROM NAGE.dbo.iteminfo WHERE CAST(RTRIM(ItemName) AS varchar(16)) COLLATE Latin1_General_BIN LIKE '%[^ -~]%';")
    sql.append("SELECT 'qmark_items' AS chk, COUNT(*) AS cnt FROM NAGE.dbo.iteminfo WHERE ItemName LIKE '%?%';")
    sql.append("SELECT 'non_ascii_npcs' AS chk, COUNT(*) AS cnt FROM NAGE.dbo.npcinfo WHERE CAST(RTRIM(e_name) AS varchar(16)) COLLATE Latin1_General_BIN LIKE '%[^ -~]%';")
    sql.append("SELECT 'qmark_npcs' AS chk, COUNT(*) AS cnt FROM NAGE.dbo.npcinfo WHERE e_name LIKE '%?%' OR k_name LIKE '%?%';")
    sql.append("SELECT 'k_neq_e_npcs' AS chk, COUNT(*) AS cnt FROM NAGE.dbo.npcinfo WHERE RTRIM(k_name) <> RTRIM(e_name);")
    sql.append("SELECT 'lizard_fist_bad_cls' AS chk, COUNT(*) AS cnt FROM NAGE.dbo.iteminfo WHERE ItemID BETWEEN 24506 AND 24510 AND bAddClass <> 6;")
    sql.append("SELECT 'high_tier_zero_atk' AS chk, COUNT(*) AS cnt FROM NAGE.dbo.iteminfo WHERE RTRIM(New_File_Name) IN ('489','490','491','507','508','509','510','511') AND attack = 0;")
    sql.append("SELECT 'gems_not_255' AS chk, COUNT(*) AS cnt FROM NAGE.dbo.iteminfo WHERE ItemID BETWEEN 45501 AND 45516 AND maxcount <> 255;")
    sql.append("SELECT 'shero_items' AS chk, COUNT(*) AS cnt FROM NAGE.dbo.iteminfo WHERE ItemID IN (13402,13403,13404,13405,13431,13439,13466,13471,26590,26650,26710,26770,26830) AND hero_flag = 2;")
    sql.append("SELECT 'shero_boss_drops' AS chk, COUNT(*) AS cnt FROM NAGE.dbo.BossDrop WHERE itemid IN (13402,13403,13404,13405,13431,13439,13466,13471,26590,26650,26710,26770,26830);")
    sql.append("SELECT 'shero_craft' AS chk, COUNT(*) AS cnt FROM NageWebAdmin.dbo.CraftRecipes WHERE ResultItemId IN (13431,13439,13466,13471,26590,26650,26710,26770,26830);")
    sql.append("SELECT 'shero_mall' AS chk, COUNT(*) AS cnt FROM NageWebAdmin.dbo.MallItems WHERE Badge = N'S-HERO';")

    sql_out = os.path.join(args.out_dir, "phase2_sql_fixes.sql")
    with open(sql_out, "w", encoding="utf-8") as f:
        f.write("\n".join(sql) + "\n")

    print(f"WROTE {items_out} ({len(item_map)} rows)")
    print(f"WROTE {npcs_out} ({len(npc_map)} rows, {len(used_lower)} unique)")
    print(f"WROTE {sql_out} ({len(sql)} lines)")
    print("Martial S-Hero skills:", m_sk)
    print("Brandish S-Hero skills:", b_sk)
    print("Chakra S-Hero skills:", c_sk)
    print("Prana S-Hero skills:", p_sk)

    # Print sample blended names
    print("\n=== Sample Items ===")
    sample_ids = [13402, 13406, 13431, 13471, 21544, 24506, 26590, 26710, 41506, 41518, 43501, 45501, 45516, 51019, 60001, 60081]
    imap = {r[0]: r for r in item_map}
    for sid in sample_ids:
        if sid in imap:
            print(" ", imap[sid])
    print("\n=== Sample NPCs ===")
    for n in npc_map[:16]:
        print(" ", n)
    print("  ...")
    for n in npc_map[-10:]:
        print(" ", n)


if __name__ == "__main__":
    main()
