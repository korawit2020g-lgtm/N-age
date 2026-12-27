#!/usr/bin/env python3
"""
Reusable Client <-> Server item parity audit for all obtainable items in N-Age 9.0.

Checks every obtainable ItemID across NAGE drop/gift/store tables and NageWebAdmin
(MallItems, CraftRecipes, Missions, LevelRewards, TopupTiers, RedeemCodes) for:
  1. Missing in client EXE or SQL iteminfo
  2. item_part mismatch
  3. catag mismatch
  4. Class need_skill mismatch (ignoring harmless armor >=100 differences)
  5. Impossible requirement stats (>= 2000) in SQL
  6. Missing .ntt texture sheet in --item-dir

Exit code:
  0 if 0 critical issues are found
  2 if 1+ critical issues are found
"""
import argparse
import csv
import os
import re
import struct
import sys
from collections import defaultdict

IMG_BASE = 0x00400000
COUNT_VA = 0x006F3D64
IDS_VA = 0x006F3D6C
NAMES_VA = 0x006FCF9C
SHEET_VA = 0x007AF220
NEWFILE_VA = 0x0078A968
INVEN_X_VA = 0x0083CBEC
INVEN_Y_VA = 0x0084F048
NEED_SKILL_VA = 0x008AA61C
CATAG_VA = 0x008CA5C0
ITEM_PART_VA = 0x008CEED8
BCREATE_UPG_VA = 0x009EEBBC  # +0x14A: tooltip "upgradeable" flag
UPG_LVL_VA = 0x009F34D4      # +0x14E: +N upgrade level
HERO_FLAG_VA = 0x00A5C5F4    # +0x15C: hero_flag ("for Hero")


def load_sources(drop_ids_path, web_items_path):
    sources = defaultdict(set)
    if drop_ids_path:
        with open(drop_ids_path, encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("IDS|"):
                    _, tbl, rest = line.strip().split("|", 2)
                    for tok in rest.split(","):
                        tok = tok.strip()
                        if tok.isdigit():
                            sources[int(tok)].add(tbl)
    if web_items_path:
        with open(web_items_path, encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("WEB|"):
                    parts = line.strip().split("|", 2)
                    if len(parts) < 3:
                        continue
                    _, src, payload = parts
                    for m in re.findall(r'itemId["\x27:\s]+(\d+)', payload):
                        sources[int(m)].add("web:" + src)
                    if payload.strip().isdigit():
                        sources[int(payload.strip())].add("web:" + src)
    return sources


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")

    ap = argparse.ArgumentParser(description="Audit obtainable N-Age items for SQL <-> EXE parity.")
    ap.add_argument("--struct-csv", required=True, help="CSV exported from NAGE.dbo.iteminfo")
    ap.add_argument("--drop-ids", default="", help="Text file with IDS|<table>|<id,id,...> lines")
    ap.add_argument("--web-items", default="", help="Text file with WEB|<src>|<json-or-id> lines")
    ap.add_argument("--exe", required=True, help="Path to N-Age-Play.exe")
    ap.add_argument("--item-dir", default=r"C:\Nage9-TH\item", help="Client item/*.ntt directory (optional)")
    ap.add_argument("--check-ids", default="", help="Optional comma-separated extra ItemIDs (e.g. upgrade chains)")
    ap.add_argument("--req-csv", default="", help="Optional full iteminfo CSV containing need_str/dex/esp/spt")
    args = ap.parse_args()

    with open(args.exe, "rb") as f:
        buf = f.read()

    count = struct.unpack_from("<I", buf, COUNT_VA - IMG_BASE)[0]
    id_to_i = {
        struct.unpack_from("<H", buf, (IDS_VA - IMG_BASE) + i * 2)[0]: i
        for i in range(count)
    }

    sql = {}
    with open(args.struct_csv, encoding="ascii") as f:
        for r in csv.DictReader(f):
            sql[int(r["ItemID"])] = r

    req_map = {}
    if args.req_csv and os.path.isfile(args.req_csv):
        with open(args.req_csv, encoding="ascii") as f:
            for r in csv.DictReader(f):
                req_map[int(r["ItemID"])] = (
                    int(r.get("need_str", 0) or 0),
                    int(r.get("need_dex", 0) or 0),
                    int(r.get("need_esp", 0) or 0),
                    int(r.get("need_spt", 0) or 0),
                )

    sources = load_sources(args.drop_ids, args.web_items)
    if args.check_ids:
        for tok in args.check_ids.split(","):
            tok = tok.strip()
            if tok.isdigit():
                sources[int(tok)].add("extra_check")

    if not sources:
        print("No obtainable ItemIDs provided (check --drop-ids / --web-items / --check-ids).")
        sys.exit(1)

    existing_sheets = set()
    check_sheets = bool(args.item_dir and os.path.isdir(args.item_dir))
    if check_sheets:
        existing_sheets = {
            fn[:-4].lower()
            for fn in os.listdir(args.item_dir)
            if fn.lower().endswith(".ntt")
        }

    critical = []
    impossible_req = []
    missing_sheet = []
    hero_warnings = []

    for iid in sorted(sources):
        srcs = sorted(sources[iid])
        i = id_to_i.get(iid)
        sr = sql.get(iid)
        if i is None or sr is None:
            critical.append((iid, "MISSING", srcs, f"exe={i is not None} sql={sr is not None}"))
            continue

        cnm = bytes(buf[(NAMES_VA - IMG_BASE) + i * 31 : (NAMES_VA - IMG_BASE) + (i + 1) * 31]).split(b"\0")[0].decode("cp874", "replace")
        csh = bytes(buf[(SHEET_VA - IMG_BASE) + i * 31 : (SHEET_VA - IMG_BASE) + (i + 1) * 31]).split(b"\0")[0].decode("ascii", "replace")
        cns = struct.unpack_from("<I", buf, (NEED_SKILL_VA - IMG_BASE) + i * 4)[0]
        cp = buf[(ITEM_PART_VA - IMG_BASE) + i]
        cc = buf[(CATAG_VA - IMG_BASE) + i]
        ch = buf[(HERO_FLAG_VA - IMG_BASE) + i]

        sp = int(sr["item_part"])
        sc = int(sr["catag"])
        sns = int(sr["need_skill"])
        sh = int(sr["hero_flag"])
        ssh = sr.get("Item_Sheet", "").strip()

        nsk_bad = (cns != sns) and not (sns >= 100 and cns >= 100)
        if cp != sp or cc != sc or nsk_bad:
            critical.append((iid, cnm, srcs, f"part={sp}/{cp} cat={sc}/{cc} nsk={sns}/{cns}"))

        # Check impossible req stats (>= 2000)
        reqs = req_map.get(iid)
        if reqs is None and "need_str" in sr:
            reqs = (
                int(sr.get("need_str", 0) or 0),
                int(sr.get("need_dex", 0) or 0),
                int(sr.get("need_esp", 0) or 0),
                int(sr.get("need_spt", 0) or 0),
            )
        if reqs and max(reqs) >= 2000:
            impossible_req.append((iid, cnm, srcs, f"req(S/D/E/P)={reqs}"))

        if check_sheets:
            for tag, sh_val in (("exe", csh), ("sql", ssh)):
                if sh_val and sh_val != "<extra>" and sh_val.lower() not in existing_sheets:
                    missing_sheet.append((iid, cnm, tag, sh_val, srcs))

        if ch != sh:
            hero_warnings.append((iid, cnm, srcs, f"hero_flag sql={sh}/exe={ch}"))

    print(f"Audited {len(sources)} unique obtainable ItemIDs against EXE ({count} items) and SQL ({len(sql)} items).")
    print(f"  CRITICAL (missing / item_part / catag / class need_skill): {len(critical)}")
    for x in critical:
        print("    [CRIT]", x)
    print(f"  IMPOSSIBLE REQ (>=2000): {len(impossible_req)}")
    for x in impossible_req:
        print("    [REQ] ", x)
    print(f"  MISSING .ntt SHEET: {len(missing_sheet)}")
    for x in missing_sheet[:30]:
        print("    [NTT] ", x)
    print(f"  HERO_FLAG DIFF (informational): {len(hero_warnings)}")

    total_fail = len(critical) + len(impossible_req) + len(missing_sheet)
    if total_fail > 0:
        print(f"\nAUDIT FAILED: {total_fail} critical issue(s) found.")
        sys.exit(2)

    print("\nAUDIT PASSED: 0 critical mismatches, 0 impossible req stats, 0 missing .ntt sheets.")
    sys.exit(0)


if __name__ == "__main__":
    main()
