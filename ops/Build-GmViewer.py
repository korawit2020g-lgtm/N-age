#!/usr/bin/env python3
"""
Build a standalone, self-contained GM-ONLY HTML Item, Drop, Monster & Store Viewer
from post-fix live SQL exports + live N-Age-Play.exe.

SECURITY: Output MUST remain GM-only (NEVER place inside Web-Registration or public routes).
Usage:
  python ops/Build-GmViewer.py --data-dir <dir_with_csv_and_tsvs> --exe <N-Age-Play.exe> --out <Nage9-GM-Viewer.html>
"""
import argparse
import csv
import datetime
import json
import os
import struct
from collections import defaultdict

IMG_BASE = 0x00400000
COUNT_VA = 0x006F3D64
IDS_VA = 0x006F3D6C
NAMES_VA = 0x006FCF9C
SELL_BUY_VA = 0x00885D5C
FOR_CHAR_VA = 0x0088A674
NEED_SKILL_VA = 0x008AA61C
ITEM_PART_VA = 0x008CEED8
BCREATE_UPG_VA = 0x009EEBBC
HERO_FLAG_VA = 0x00A5C5F4

MAP_NAMES = {
    1: "Borbon", 2: "Ruined City", 3: "Liberty", 4: "Big Bear Valley",
    5: "Lost City 1", 6: "Lost City 2", 8: "Lotto", 9: "Forgotten Forest",
    10: "Crystal Cave 1", 11: "Crystal Cave 2", 12: "Sodom 1", 13: "Sodom 2",
    14: "Sodom 3", 15: "Desert", 16: "Desert Fort 1", 17: "Desert Fort 2",
    18: "Union Battle", 19: "Desert Fort 3", 20: "Boss Room",
    21: "Research Lab 1", 22: "Research Lab 2", 29: "Central City",
    30: "Central Park", 31: "Central F02",
}


def read_tsv(path):
    rows = []
    with open(path, "r", encoding="utf-8-sig") as f:
        header = None
        for line in f:
            line = line.rstrip("\r\n")
            if not line:
                continue
            parts = line.split("\t")
            if header is None:
                header = parts
            else:
                rows.append({header[i]: (parts[i] if i < len(parts) else "") for i in range(len(header))})
    return rows


def to_int(v, default=0):
    try:
        return int(str(v).strip())
    except Exception:
        return default


def load_client_meta(exe_path):
    raw = open(exe_path, "rb").read()
    cnt = struct.unpack_from("<I", raw, COUNT_VA - IMG_BASE)[0]

    def rd(va, fmt, stride):
        off = va - IMG_BASE
        return [struct.unpack_from(fmt, raw, off + i * stride)[0] for i in range(cnt)]

    def rd_str(va, stride):
        off = va - IMG_BASE
        out = []
        for i in range(cnt):
            b = raw[off + i * stride : off + (i + 1) * stride]
            z = b.find(b"\x00")
            if z >= 0:
                b = b[:z]
            out.append(b.decode("cp874", errors="replace").strip())
        return out

    ids = rd(IDS_VA, "<H", 2)
    names = rd_str(NAMES_VA, 31)
    sell = rd(SELL_BUY_VA, "<B", 1)
    fc = rd(FOR_CHAR_VA, "<B", 1)
    ns = rd(NEED_SKILL_VA, "<I", 4)
    part = rd(ITEM_PART_VA, "<B", 1)
    bc = rd(BCREATE_UPG_VA, "<B", 1)
    hero = rd(HERO_FLAG_VA, "<B", 1)

    meta = {}
    for i, iid in enumerate(ids):
        meta[iid] = (names[i], part[i], fc[i], ns[i], sell[i], hero[i], bc[i])
    return meta


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data-dir", required=True)
    ap.add_argument("--exe", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--patch-version", default="")
    args = ap.parse_args()

    cli = load_client_meta(args.exe)

    # Load NPCs & spawns
    npc_rows = read_tsv(os.path.join(args.data_dir, "gm_npcinfo.tsv"))
    pos_rows = read_tsv(os.path.join(args.data_dir, "gm_npcpos.tsv"))
    nd_rows = read_tsv(os.path.join(args.data_dir, "gm_npcdrop.tsv"))
    bd_rows = read_tsv(os.path.join(args.data_dir, "gm_bossdrop.tsv"))
    rd_rows = read_tsv(os.path.join(args.data_dir, "gm_rounddrop.tsv"))
    st_rows = read_tsv(os.path.join(args.data_dir, "gm_storeitem.tsv"))

    npc_maps = defaultdict(lambda: defaultdict(int))
    for p in pos_rows:
        m = to_int(p.get("map"))
        for k in range(1, 11):
            nid = to_int(p.get(f"npc_id{k}"))
            ncnt = to_int(p.get(f"npc_n{k}"))
            if nid > 0:
                npc_maps[nid][m] += max(1, ncnt)

    # [propid, enName, krName, attr, lv, hp, ap, dp, exp, normDrop, specDrop, store, maps[[mid,cnt]...]]
    npcs = []
    drop_group_npcs = defaultdict(list)
    boss_group_npcs = defaultdict(list)
    for r in npc_rows:
        pid = to_int(r["propid"])
        en = r["e_name"].strip()
        kr = r["k_name"].strip()
        attr = to_int(r["attribute"])
        lv = to_int(r["level"])
        hp = to_int(r["hp"])
        ap = to_int(r["ap"])
        dp = to_int(r["dp"])
        exp = to_int(r["exp"])
        nd = to_int(r["norm_drop"])
        sd = to_int(r["spec_drop"])
        st = to_int(r["store"])
        mlist = sorted([[m, c] for m, c in npc_maps.get(pid, {}).items()])
        npcs.append([pid, en, kr, attr, lv, hp, ap, dp, exp, nd, sd, st, mlist])
        if nd > 0:
            drop_group_npcs[nd].append(pid)
        if sd > 0:
            boss_group_npcs[sd].append(pid)

    # Load drops
    # [kind('N'|'B'|'R'), groupOrMapId, label, itemId, rateOrTerm, minM, maxM]
    drops = []
    drop_ids = set()
    for r in nd_rows:
        iid = to_int(r["itemid"])
        if iid > 0:
            drop_ids.add(iid)
        drops.append(["N", to_int(r["dropid"]), r["npcName"].strip(), iid, to_int(r["prob"]), to_int(r["minMoney"]), to_int(r["maxMoney"])])
    for r in bd_rows:
        iid = to_int(r["itemid"])
        if iid > 0:
            drop_ids.add(iid)
        drops.append(["B", to_int(r["dropid"]), r["npcName"].strip(), iid, to_int(r["maxTerm"]), to_int(r["minMoney"]), to_int(r["maxMoney"])])
    for r in rd_rows:
        iid = to_int(r["itemid"])
        if iid > 0:
            drop_ids.add(iid)
        drops.append(["R", to_int(r["mapid"]), r["mapName"].strip(), iid, to_int(r["maxTerm"]), to_int(r["minMoney"]), to_int(r["maxMoney"])])

    # Load stores
    stores = []
    store_ids = set()
    for r in st_rows:
        iid = to_int(r["itemid"])
        if iid > 0:
            store_ids.add(iid)
        stores.append([to_int(r["storeid"]), iid, to_int(r["maxstored"]), to_int(r["stored"])])

    # Load items (post-fix SQL CSV) + compute parity flags against N-Age-Play.exe
    # Compact array per item:
    # 0:id, 1:name, 2:part, 3:for_char, 4:need_skill, 5:catag, 6:hero_flag, 7:upg_lvl,
    # 8:bCreate_Upg, 9:sell_buy, 10:price, 11:atk, 12:def, 13:bAddAp, 14:bAddDp, 15:bAttSpeed,
    # 16:addStr, 17:addDex, 18:addEsp, 19:addSpt, 20:wAddHp, 21:wAddSp, 22:bAddSt, 23:bAddApPer,
    # 24:needStr, 25:needDex, 26:needEsp, 27:needSpt, 28:maxcount, 29:inDrop, 30:inStore, 31:diffMask
    items = []
    diff_count = 0
    drop_diff_count = 0
    with open(os.path.join(args.data_dir, "sql_iteminfo_full.csv"), "r", encoding="utf-8-sig", newline="") as f:
        for r in csv.DictReader(f):
            iid = to_int(r["ItemID"])
            nm = (r.get("ItemName") or "").strip()
            part = to_int(r["item_part"])
            fc = to_int(r["for_char"])
            ns = to_int(r["need_skill"])
            cat = to_int(r["catag"])
            hf = to_int(r["hero_flag"])
            upg_flag = to_int(r["upgrade_flag"])
            bc = to_int(r["bCreate_Upgrade"])
            upg_lvl = to_int(r.get("bAddClass", 0))
            sb = to_int(r["Sell_buy"])
            price = to_int(r["Buy_Price"])
            atk = to_int(r["attack"])
            df = to_int(r["defence"])
            bap = to_int(r["bAddAp"])
            bdp = to_int(r["bAddDp"])
            bspd = to_int(r["bAttSpeed"])
            astr = to_int(r["add_Str"])
            adex = to_int(r["add_Dex"])
            aesp = to_int(r["add_esp"])
            aspt = to_int(r["add_spt"])
            ahp = to_int(r["wAddHp"])
            asp = to_int(r["wAddSp"])
            ast = to_int(r["bAddSt"])
            apper = to_int(r["bAddApPer"])
            nstr = to_int(r["need_str"])
            ndex = to_int(r["need_dex"])
            nesp = to_int(r["need_esp"])
            nspt = to_int(r["need_spt"])
            mc = to_int(r["maxcount"])
            in_d = 1 if iid in drop_ids else 0
            in_s = 1 if iid in store_ids else 0

            # Compute parity bitmask vs client EXE:
            # 1=part, 2=for_char, 4=need_skill, 8=sell_buy, 16=hero_flag, 32=bCreate_Upg, 64=missing_in_cli
            dm = 0
            cm = cli.get(iid)
            if cm is None:
                dm |= 64
            else:
                _cn, cp, cf, cns, csb, chf, cbc = cm
                if part != cp:
                    dm |= 1
                if fc != cf:
                    dm |= 2
                if ns != cns:
                    dm |= 4
                if sb != csb:
                    dm |= 8
                if hf != chf:
                    dm |= 16
                target_bc = 1 if (upg_flag == 1 and bc == 1) else 0
                if target_bc != cbc and hf != 2:
                    dm |= 32
                if not nm and _cn:
                    nm = _cn
            if dm:
                diff_count += 1
                if in_d:
                    drop_diff_count += 1

            items.append([
                iid, nm, part, fc, ns, cat, hf, upg_lvl, bc, sb, price, atk, df, bap, bdp, bspd,
                astr, adex, aesp, aspt, ahp, asp, ast, apper, nstr, ndex, nesp, nspt, mc, in_d, in_s, dm,
            ])

    built_at = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    payload = {
        "meta": {
            "builtAt": built_at,
            "patchVersion": args.patch_version or "live",
            "itemCount": len(items),
            "npcCount": len(npcs),
            "dropRows": len(drops),
            "storeRows": len(stores),
            "diffCount": diff_count,
            "dropDiffCount": drop_diff_count,
        },
        "maps": MAP_NAMES,
        "items": items,
        "npcs": npcs,
        "drops": drops,
        "stores": stores,
    }
    data_json = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).replace("</", "<\\/")

    html = """<!doctype html>
<html lang="th">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>N-Age 9.0 · GM Item, Drop &amp; Monster Viewer (INTERNAL GM ONLY)</title>
<style>
:root{--bg:#0d1318;--panel:#131c24;--panel2:#1a2630;--line:#2a3a47;--text:#e6eef4;--muted:#93a6b5;--acc:#4bd1b0;--warn:#f5b942;--bad:#f06c6c;--shero:#d694ff}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--text);font:13px/1.45 "Segoe UI","Tahoma",sans-serif}
header{background:linear-gradient(180deg,#192b36,#101920);border-bottom:1px solid var(--line);padding:12px 18px;display:flex;align-items:center;justify-content:space-between;flex-wrap:wrap;gap:10px}
header h1{margin:0;font-size:17px;letter-spacing:.2px}
.badge-gm{background:#472025;color:#ff9e9e;border:1px solid #8a3a42;border-radius:4px;padding:2px 8px;font-size:11px;font-weight:700;margin-left:8px}
.stats{display:flex;gap:12px;flex-wrap:wrap;color:var(--muted);font-size:12px}
.stats b{color:var(--text)}
nav{display:flex;gap:6px;padding:10px 18px;border-bottom:1px solid var(--line);background:#10171d;flex-wrap:wrap}
nav button{background:var(--panel2);color:var(--text);border:1px solid var(--line);padding:7px 14px;border-radius:5px;cursor:pointer;font-weight:600}
nav button.active{background:#1d4741;border-color:var(--acc);color:#effffb}
main{padding:14px 18px}
.filters{display:flex;gap:8px;flex-wrap:wrap;margin-bottom:12px;background:var(--panel);padding:10px;border:1px solid var(--line);border-radius:6px;align-items:center}
input,select{background:#0b1116;color:var(--text);border:1px solid var(--line);border-radius:4px;padding:6px 8px;font-size:13px}
input[type=text]{min-width:210px}
.grid{display:grid;grid-template-columns:1fr 340px;gap:12px}
@media(max-width:1050px){.grid{grid-template-columns:1fr}}
.tbl-wrap{background:var(--panel);border:1px solid var(--line);border-radius:6px;overflow:auto;max-height:72vh}
table{width:100%;border-collapse:collapse;font-size:12.5px}
th{position:sticky;top:0;background:#1a2832;color:#b8cbd8;text-align:left;padding:7px 8px;border-bottom:1px solid var(--line);white-space:nowrap}
td{padding:6px 8px;border-bottom:1px solid #1f2d38;vertical-align:top}
tr:hover td{background:#192530;cursor:pointer}
tr.sel td{background:#1d3a37}
.detail{background:var(--panel);border:1px solid var(--line);border-radius:6px;padding:12px;height:fit-content;position:sticky;top:12px}
.detail h3{margin:0 0 8px;font-size:15px;color:var(--acc)}
.kv{display:grid;grid-template-columns:110px 1fr;gap:4px 8px;font-size:12.5px;margin-bottom:10px}
.kv div:nth-child(odd){color:var(--muted)}
.tag{display:inline-block;font-size:10.5px;padding:1px 6px;border-radius:3px;font-weight:700;margin-right:4px;border:1px solid transparent}
.t-ok{background:#16382f;color:#72e6c0;border-color:#2c6e5b}
.t-bad{background:#431e22;color:#ff9494;border-color:#80373f}
.t-warn{background:#403215;color:#ffd06b;border-color:#7d6229}
.t-shero{background:#341c45;color:var(--shero);border-color:#724096}
.t-hero{background:#1d2e47;color:#8cc0ff;border-color:#3a5e94}
.t-drop{background:#1f3320;color:#9ee896;border-color:#3c6940}
.t-store{background:#2d2b1a;color:#e6dc87;border-color:#635e34}
.more{margin-top:8px;text-align:center}
.more button{background:var(--panel2);color:var(--text);border:1px solid var(--line);padding:6px 16px;border-radius:4px;cursor:pointer}
.sub{color:var(--muted);font-size:11.5px;margin-bottom:8px}
.list-sm{max-height:240px;overflow:auto;border-top:1px solid var(--line);padding-top:6px;margin-top:6px;font-size:12px}
.list-sm div{padding:3px 0;border-bottom:1px dashed #22303c}
.mono{font-family:Consolas,monospace}
</style>
</head>
<body>
<header>
  <div>
    <h1>N-Age 9.0 · GM Item, Drop &amp; Monster Viewer <span class="badge-gm">INTERNAL GM ONLY — ห้ามเผยแพร่</span></h1>
  </div>
  <div class="stats" id="hdrStats"></div>
</header>
<nav id="tabs">
  <button data-tab="drops" class="active">ของดรอป (Drops)</button>
  <button data-tab="items">คลังไอเท็มทั้งหมด (18,710)</button>
  <button data-tab="npcs">มอนสเตอร์ &amp; จุดเกิด</button>
  <button data-tab="stores">ร้านค้า NPC</button>
</nav>
<main>
  <section id="tab-drops">
    <div class="filters">
      <select id="dKind"><option value="">ทั้งหมด (Npc+Boss+Round)</option><option value="N">มอนปกติ (NpcDrop)</option><option value="B">บอส (BossDrop)</option><option value="R">รอบ/กิจกรรม (RoundDrop)</option></select>
      <select id="dMap"><option value="">ทุกแผนที่</option></select>
      <select id="dGroup"><option value="">ทุกกลุ่มดรอป</option></select>
      <input type="text" id="dSearch" placeholder="ค้นหา ID / ชื่อไอเท็ม / ชื่อมอน...">
      <label><input type="checkbox" id="dDiffOnly"> เฉพาะที่ SQL≠Client</label>
    </div>
    <div class="sub" id="dCount"></div>
    <div class="grid">
      <div><div class="tbl-wrap"><table><thead><tr><th>ประเภท</th><th>กลุ่ม/แมพ</th><th>ItemID</th><th>ชื่อไอเท็ม</th><th>ช่อง</th><th>อาชีพ/เพศ</th><th>อัตรา/Term</th><th>Parity</th></tr></thead><tbody id="dBody"></tbody></table></div><div class="more" id="dMore"></div></div>
      <div class="detail" id="dDetail"><h3>เลือกรายการเพื่อดูรายละเอียด</h3><div class="sub">แสดงค่าจริงจาก SQL หลังแก้ไขล่าสุด</div></div>
    </div>
  </section>

  <section id="tab-items" hidden>
    <div class="filters">
      <input type="text" id="iSearch" placeholder="ค้นหา ItemID / ชื่อไอเท็ม...">
      <select id="iPart"><option value="">ทุกช่องสวมใส่</option></select>
      <select id="iSkill"><option value="">ทุกสายอาชีพ</option></select>
      <select id="iHero"><option value="">ทุกระดับ</option><option value="0">ปกติ (0)</option><option value="1">Hero (1)</option><option value="2">S-Hero (2)</option></select>
      <select id="iSource"><option value="">ทุกแหล่งที่มา</option><option value="drop">ดรอปจากมอน/บอส</option><option value="store">ขายในร้านค้า NPC</option><option value="diff">เฉพาะ SQL≠Client</option></select>
    </div>
    <div class="sub" id="iCount"></div>
    <div class="grid">
      <div><div class="tbl-wrap"><table><thead><tr><th>ItemID</th><th>ชื่อไอเท็ม</th><th>ช่อง</th><th>อาชีพ</th><th>เพศ</th><th>ระดับ</th><th>ATK/DEF</th><th>Parity</th></tr></thead><tbody id="iBody"></tbody></table></div><div class="more" id="iMore"></div></div>
      <div class="detail" id="iDetail"><h3>เลือกไอเท็มเพื่อดูรายละเอียด</h3></div>
    </div>
  </section>

  <section id="tab-npcs" hidden>
    <div class="filters">
      <input type="text" id="nSearch" placeholder="ค้นหา PropID / ชื่อมอนสเตอร์ / NPC...">
      <select id="nMap"><option value="">ทุกแผนที่</option></select>
      <select id="nType"><option value="">ทุกประเภท</option><option value="drop">มีกลุ่มดรอป (norm/spec)</option><option value="boss">มี BossDrop</option><option value="store">เป็นร้านค้า NPC</option></select>
    </div>
    <div class="sub" id="nCount"></div>
    <div class="grid">
      <div><div class="tbl-wrap"><table><thead><tr><th>PropID</th><th>ชื่อ (EN)</th><th>Lv</th><th>HP</th><th>AP/DP</th><th>EXP</th><th>จุดเกิด (Map)</th><th>Drop/Store</th></tr></thead><tbody id="nBody"></tbody></table></div><div class="more" id="nMore"></div></div>
      <div class="detail" id="nDetail"><h3>เลือกมอนสเตอร์เพื่อดูดรอปและจุดเกิด</h3></div>
    </div>
  </section>

  <section id="tab-stores" hidden>
    <div class="filters">
      <select id="sStore"><option value="">ทุกร้านค้า (StoreID)</option></select>
      <input type="text" id="sSearch" placeholder="ค้นหา ItemID / ชื่อไอเท็ม...">
    </div>
    <div class="sub" id="sCount"></div>
    <div class="grid">
      <div><div class="tbl-wrap"><table><thead><tr><th>StoreID</th><th>ItemID</th><th>ชื่อไอเท็ม</th><th>ราคา</th><th>ช่อง</th><th>ระดับ</th><th>สต็อก</th><th>Parity</th></tr></thead><tbody id="sBody"></tbody></table></div><div class="more" id="sMore"></div></div>
      <div class="detail" id="sDetail"><h3>เลือกสินค้าเพื่อดูรายละเอียด</h3></div>
    </div>
  </section>
</main>
<script>
const DATA = __DATA_JSON__;
const $=id=>document.getElementById(id);
const PARTS={0:'อื่นๆ/ใช้',1:'หน้า/แว่น',2:'เสื้อ',3:'อาวุธ',4:'นาฬิกา/ข้อมือ',5:'กางเกง',6:'พิเศษ/สัตว์เลี้ยง',8:'รองเท้า',9:'หมวก'};
const SEX={0:'-',5:'ร่วม (M/W)',6:'ชาย (M)',7:'หญิง (W)'};
const JOBS={0:'Martial',2:'Brandish',6:'Chakra',7:'Prana',100:'Shared',101:'M+B',102:'C+P'};
const DIFF_NAMES={1:'part',2:'for_char',4:'need_skill',8:'Sell_buy',16:'hero_flag',32:'bCreate_Upg',64:'missing_cli'};
const mapName=m=>DATA.maps[m]||('Map '+m);
const esc=s=>String(s??'').replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));

const itemMap=new Map(DATA.items.map(r=>[r[0],r]));
const dropsByItem=new Map();
for(const d of DATA.drops){if(!dropsByItem.has(d[3]))dropsByItem.set(d[3],[]);dropsByItem.get(d[3]).push(d);}
const storesByItem=new Map();
for(const s of DATA.stores){if(!storesByItem.has(s[1]))storesByItem.set(s[1],[]);storesByItem.get(s[1]).push(s);}
const dropsByGroupN=new Map(), dropsByGroupB=new Map();
for(const d of DATA.drops){
  const m=d[0]==='N'?dropsByGroupN:d[0]==='B'?dropsByGroupB:null;
  if(m){if(!m.has(d[1]))m.set(d[1],[]);m.get(d[1]).push(d);}
}
const npcsByNormDrop=new Map(), npcsBySpecDrop=new Map();
for(const n of DATA.npcs){
  if(n[9]>0){if(!npcsByNormDrop.has(n[9]))npcsByNormDrop.set(n[9],[]);npcsByNormDrop.get(n[9]).push(n);}
  if(n[10]>0){if(!npcsBySpecDrop.has(n[10]))npcsBySpecDrop.set(n[10],[]);npcsBySpecDrop.get(n[10]).push(n);}
}

const M=DATA.meta;
$('hdrStats').innerHTML=`<span>Patch: <b>${esc(M.patchVersion)}</b></span><span>สร้างเมื่อ: <b>${esc(M.builtAt)}</b></span><span>Items: <b>${M.itemCount.toLocaleString()}</b></span><span>Drops: <b>${M.dropRows}</b></span><span>NPC/Mob: <b>${M.npcCount}</b></span><span>Stores: <b>${M.storeRows}</b></span><span>Drop Diff: <b style="color:${M.dropDiffCount?'var(--bad)':'var(--acc)'}">${M.dropDiffCount}</b></span>`;

function diffBadge(dm){
  if(!dm)return '<span class="tag t-ok">OK</span>';
  const tags=[];
  for(const [bit,nm] of Object.entries(DIFF_NAMES))if(dm&Number(bit))tags.push(nm);
  return `<span class="tag t-bad" title="${esc(tags.join(', '))}">DIFF: ${esc(tags.join(','))}</span>`;
}
function heroBadge(hf){
  if(hf===2)return '<span class="tag t-shero">S-HERO</span>';
  if(hf===1)return '<span class="tag t-hero">HERO</span>';
  return '<span style="color:var(--muted)">-</span>';
}
function renderItemDetail(el, it){
  if(!it){el.innerHTML='<h3>ไม่พบข้อมูลไอเท็ม</h3>';return;}
  const tags=[];
  if(it[6]===2)tags.push('<span class="tag t-shero">S-HERO</span>');
  else if(it[6]===1)tags.push('<span class="tag t-hero">HERO</span>');
  if(it[29])tags.push('<span class="tag t-drop">DROP</span>');
  if(it[30])tags.push('<span class="tag t-store">STORE</span>');
  const dList=(dropsByItem.get(it[0])||[]).map(d=>`<div>${d[0]==='N'?'NpcDrop':d[0]==='B'?'BossDrop':'RoundDrop'} #${d[1]} (${esc(d[2])}) — ${d[0]==='N'?'prob '+d[4]:'term '+d[4]}</div>`).join('');
  const sList=(storesByItem.get(it[0])||[]).map(s=>`<div>StoreID #${s[0]} (stock ${s[3]}/${s[2]})</div>`).join('');
  el.innerHTML=`<h3>#${it[0]} · ${esc(it[1])}</h3>
  <div style="margin-bottom:8px">${tags.join('')} ${diffBadge(it[31])}</div>
  <div class="kv">
    <div>ช่องสวมใส่</div><div>${PARTS[it[2]]||it[2]} (part=${it[2]}, catag=${it[5]})</div>
    <div>สายอาชีพ</div><div>${JOBS[it[4]]||it[4]} (need_skill=${it[4]})</div>
    <div>เพศ</div><div>${SEX[it[3]]||it[3]} (for_char=${it[3]})</div>
    <div>ตีบวก/Sell</div><div>grade=+${it[7]}, bCreate=${it[8]}, Sell_buy=${it[9]}, maxCount=${it[28]}</div>
    <div>ราคาซื้อ</div><div class="mono">${it[10].toLocaleString()}</div>
    <div>ATK / DEF</div><div class="mono">${it[11]} / ${it[12]}</div>
    <div>Add AP / DP / SPD</div><div class="mono">+${it[13]} / +${it[14]} / +${it[15]} (AP% +${it[23]}%)</div>
    <div>Add Stats</div><div class="mono">STR+${it[16]} DEX+${it[17]} ESP+${it[18]} SPT+${it[19]}</div>
    <div>Add HP/SP/ST</div><div class="mono">HP+${it[20]} SP+${it[21]} ST+${it[22]}</div>
    <div>ต้องการสเตตัส</div><div class="mono">STR ${it[24]} DEX ${it[25]} ESP ${it[26]} SPT ${it[27]}</div>
  </div>
  ${dList?`<div><b>แหล่งดรอป (${(dropsByItem.get(it[0])||[]).length})</b><div class="list-sm">${dList}</div></div>`:''}
  ${sList?`<div style="margin-top:8px"><b>ร้านค้าที่ขาย (${(storesByItem.get(it[0])||[]).length})</b><div class="list-sm">${sList}</div></div>`:''}`;
}

// Tabs
document.querySelectorAll('#tabs button').forEach(b=>{
  b.onclick=()=>{
    document.querySelectorAll('#tabs button').forEach(x=>x.classList.remove('active'));
    b.classList.add('active');
    ['drops','items','npcs','stores'].forEach(t=>$('tab-'+t).hidden=(t!==b.dataset.tab));
  };
});

// Populate dropdowns
for(const [k,v] of Object.entries(PARTS))$('iPart').add(new Option(`${k} · ${v}`,k));
for(const [k,v] of Object.entries(JOBS))$('iSkill').add(new Option(`${k} · ${v}`,k));
const allMaps=[...new Set(DATA.npcs.flatMap(n=>n[12].map(x=>x[0])))].sort((a,b)=>a-b);
for(const m of allMaps){$('dMap').add(new Option(`${m} · ${mapName(m)}`,m));$('nMap').add(new Option(`${m} · ${mapName(m)}`,m));}
const allGroups=[...new Set(DATA.drops.map(d=>d[0]+':'+d[1]))].sort();
for(const g of allGroups){
  const [k,id]=g.split(':');
  $('dGroup').add(new Option(`${k==='N'?'NpcDrop':k==='B'?'BossDrop':'RoundDrop'} #${id}`,g));
}
const allStores=[...new Set(DATA.stores.map(s=>s[0]))].sort((a,b)=>a-b);
for(const st of allStores)$('sStore').add(new Option(`Store #${st}`,st));

let dLim=150, iLim=150, nLim=150, sLim=150;
function renderDrops(){
  const kind=$('dKind').value, mp=$('dMap').value, grp=$('dGroup').value, q=$('dSearch').value.trim().toLowerCase(), diffOnly=$('dDiffOnly').checked;
  const rows=DATA.drops.filter(d=>{
    if(kind && d[0]!==kind)return false;
    if(grp && (d[0]+':'+d[1])!==grp)return false;
    if(mp){
      const mid=Number(mp);
      if(d[0]==='R'){if(d[1]!==mid)return false;}
      else{
        const nlist=(d[0]==='N'?npcsByNormDrop:npcsBySpecDrop).get(d[1])||[];
        if(!nlist.some(n=>n[12].some(x=>x[0]===mid)))return false;
      }
    }
    const it=itemMap.get(d[3]);
    if(diffOnly && (!it || !it[31]))return false;
    if(q){
      const hay=`${d[3]} ${it?it[1]:''} ${d[2]} ${d[1]}`.toLowerCase();
      if(!hay.includes(q))return false;
    }
    return true;
  });
  $('dCount').textContent=`พบ ${rows.length.toLocaleString()} รายการดรอป (แสดง ${Math.min(dLim,rows.length)})`;
  $('dBody').innerHTML=rows.slice(0,dLim).map((d,idx)=>{
    const it=itemMap.get(d[3]);
    const lbl=d[0]==='N'?'NpcDrop':d[0]==='B'?'BossDrop':'RoundDrop';
    const rate=d[0]==='N'?`prob ${d[4]}`:`term ${d[4]}`;
    return `<tr data-idx="${idx}"><td>${lbl}</td><td>#${d[1]} <span style="color:var(--muted)">${esc(d[2])}</span></td><td class="mono">${d[3]}</td><td>${it?esc(it[1]):'<span style="color:var(--bad)">MISSING</span>'} ${it&&it[6]===2?'<span class="tag t-shero">S</span>':''}</td><td>${it?(PARTS[it[2]]||it[2]):'-'}</td><td>${it?`${JOBS[it[4]]||it[4]} / ${SEX[it[3]]||it[3]}`:'-'}</td><td class="mono">${rate}</td><td>${it?diffBadge(it[31]):'<span class="tag t-bad">NO SQL</span>'}</td></tr>`;
  }).join('');
  $('dBody').querySelectorAll('tr').forEach((tr,k)=>tr.onclick=()=>{
    $('dBody').querySelectorAll('tr').forEach(x=>x.classList.remove('sel'));tr.classList.add('sel');
    renderItemDetail($('dDetail'),itemMap.get(rows[k][3]));
  });
  $('dMore').innerHTML=rows.length>dLim?`<button id="dMoreBtn">แสดงเพิ่ม (${rows.length-dLim})</button>`:'';
  if($('dMoreBtn'))$('dMoreBtn').onclick=()=>{dLim+=200;renderDrops();};
}

function renderItems(){
  const q=$('iSearch').value.trim().toLowerCase(), part=$('iPart').value, sk=$('iSkill').value, hr=$('iHero').value, src=$('iSource').value;
  const rows=DATA.items.filter(it=>{
    if(part!=='' && it[2]!==Number(part))return false;
    if(sk!=='' && it[4]!==Number(sk))return false;
    if(hr!=='' && it[6]!==Number(hr))return false;
    if(src==='drop' && !it[29])return false;
    if(src==='store' && !it[30])return false;
    if(src==='diff' && !it[31])return false;
    if(q && !(`${it[0]} ${it[1]}`.toLowerCase().includes(q)))return false;
    return true;
  });
  $('iCount').textContent=`พบ ${rows.length.toLocaleString()} รายการ (แสดง ${Math.min(iLim,rows.length)})`;
  $('iBody').innerHTML=rows.slice(0,iLim).map(it=>`<tr><td class="mono">${it[0]}</td><td>${esc(it[1])} ${it[29]?'<span class="tag t-drop">D</span>':''}${it[30]?'<span class="tag t-store">S</span>':''}</td><td>${PARTS[it[2]]||it[2]}</td><td>${JOBS[it[4]]||it[4]}</td><td>${SEX[it[3]]||it[3]}</td><td>${heroBadge(it[6])}</td><td class="mono">${it[11]}/${it[12]}</td><td>${diffBadge(it[31])}</td></tr>`).join('');
  $('iBody').querySelectorAll('tr').forEach((tr,k)=>tr.onclick=()=>{
    $('iBody').querySelectorAll('tr').forEach(x=>x.classList.remove('sel'));tr.classList.add('sel');
    renderItemDetail($('iDetail'),rows[k]);
  });
  $('iMore').innerHTML=rows.length>iLim?`<button id="iMoreBtn">แสดงเพิ่ม (${rows.length-iLim})</button>`:'';
  if($('iMoreBtn'))$('iMoreBtn').onclick=()=>{iLim+=200;renderItems();};
}

function renderNpcs(){
  const q=$('nSearch').value.trim().toLowerCase(), mp=$('nMap').value, tp=$('nType').value;
  const rows=DATA.npcs.filter(n=>{
    if(mp && !n[12].some(x=>x[0]===Number(mp)))return false;
    if(tp==='drop' && !(n[9]>0||n[10]>0))return false;
    if(tp==='boss' && !(n[10]>0))return false;
    if(tp==='store' && !(n[11]>0))return false;
    if(q && !(`${n[0]} ${n[1]} ${n[2]}`.toLowerCase().includes(q)))return false;
    return true;
  });
  $('nCount').textContent=`พบ ${rows.length.toLocaleString()} รายการ (แสดง ${Math.min(nLim,rows.length)})`;
  $('nBody').innerHTML=rows.slice(0,nLim).map(n=>{
    const mtxt=n[12].map(x=>`${mapName(x[0])}(${x[1]})`).join(', ')||'-';
    const ds=[n[9]>0?'N#'+n[9]:'',n[10]>0?'B#'+n[10]:'',n[11]>0?'S#'+n[11]:''].filter(Boolean).join(' ')||'-';
    return `<tr><td class="mono">${n[0]}</td><td>${esc(n[1])}</td><td class="mono">${n[4]}</td><td class="mono">${n[5].toLocaleString()}</td><td class="mono">${n[6]}/${n[7]}</td><td class="mono">${n[8].toLocaleString()}</td><td>${esc(mtxt)}</td><td class="mono">${ds}</td></tr>`;
  }).join('');
  $('nBody').querySelectorAll('tr').forEach((tr,k)=>tr.onclick=()=>{
    $('nBody').querySelectorAll('tr').forEach(x=>x.classList.remove('sel'));tr.classList.add('sel');
    const n=rows[k];
    const nd=n[9]>0?(dropsByGroupN.get(n[9])||[]).map(d=>{const it=itemMap.get(d[3]);return `<div>[N#${n[9]}] #${d[3]} ${esc(it?it[1]:'MISSING')} (prob ${d[4]})</div>`;}).join(''):'';
    const bd=n[10]>0?(dropsByGroupB.get(n[10])||[]).map(d=>{const it=itemMap.get(d[3]);return `<div>[B#${n[10]}] #${d[3]} ${esc(it?it[1]:'MISSING')} (term ${d[4]})</div>`;}).join(''):'';
    $('nDetail').innerHTML=`<h3>#${n[0]} · ${esc(n[1])}</h3><div class="kv"><div>Level</div><div class="mono">${n[4]}</div><div>HP / EXP</div><div class="mono">${n[5].toLocaleString()} / ${n[8].toLocaleString()}</div><div>AP / DP</div><div class="mono">${n[6]} / ${n[7]}</div><div>Drop / Store</div><div class="mono">norm=${n[9]} spec=${n[10]} store=${n[11]}</div><div>จุดเกิด</div><div>${n[12].map(x=>`${mapName(x[0])} (${x[1]} ตัว)`).join('<br>')||'ไม่พบใน NpcPos'}</div></div>${nd||bd?`<div><b>รายการดรอป</b><div class="list-sm">${nd}${bd}</div></div>`:''}`;
  });
  $('nMore').innerHTML=rows.length>nLim?`<button id="nMoreBtn">แสดงเพิ่ม (${rows.length-nLim})</button>`:'';
  if($('nMoreBtn'))$('nMoreBtn').onclick=()=>{nLim+=200;renderNpcs();};
}

function renderStores(){
  const st=$('sStore').value, q=$('sSearch').value.trim().toLowerCase();
  const rows=DATA.stores.filter(s=>{
    if(st && s[0]!==Number(st))return false;
    const it=itemMap.get(s[1]);
    if(q && !(`${s[1]} ${it?it[1]:''} ${s[0]}`.toLowerCase().includes(q)))return false;
    return true;
  });
  $('sCount').textContent=`พบ ${rows.length.toLocaleString()} รายการสินค้า (แสดง ${Math.min(sLim,rows.length)})`;
  $('sBody').innerHTML=rows.slice(0,sLim).map(s=>{
    const it=itemMap.get(s[1]);
    return `<tr><td class="mono">#${s[0]}</td><td class="mono">${s[1]}</td><td>${it?esc(it[1]):'MISSING'}</td><td class="mono">${it?it[10].toLocaleString():'-'}</td><td>${it?(PARTS[it[2]]||it[2]):'-'}</td><td>${it?heroBadge(it[6]):'-'}</td><td class="mono">${s[3]}/${s[2]}</td><td>${it?diffBadge(it[31]):'-'}</td></tr>`;
  }).join('');
  $('sBody').querySelectorAll('tr').forEach((tr,k)=>tr.onclick=()=>{
    $('sBody').querySelectorAll('tr').forEach(x=>x.classList.remove('sel'));tr.classList.add('sel');
    renderItemDetail($('sDetail'),itemMap.get(rows[k][1]));
  });
  $('sMore').innerHTML=rows.length>sLim?`<button id="sMoreBtn">แสดงเพิ่ม (${rows.length-sLim})</button>`:'';
  if($('sMoreBtn'))$('sMoreBtn').onclick=()=>{sLim+=200;renderStores();};
}

['dKind','dMap','dGroup','dDiffOnly'].forEach(id=>$(id).onchange=()=>{dLim=150;renderDrops();});
$('dSearch').oninput=()=>{dLim=150;renderDrops();};
['iPart','iSkill','iHero','iSource'].forEach(id=>$(id).onchange=()=>{iLim=150;renderItems();});
$('iSearch').oninput=()=>{iLim=150;renderItems();};
['nMap','nType'].forEach(id=>$(id).onchange=()=>{nLim=150;renderNpcs();});
$('nSearch').oninput=()=>{nLim=150;renderNpcs();};
$('sStore').onchange=()=>{sLim=150;renderStores();};
$('sSearch').oninput=()=>{sLim=150;renderStores();};

renderDrops(); renderItems(); renderNpcs(); renderStores();
</script>
</body>
</html>
"""
    final_html = html.replace("__DATA_JSON__", data_json)
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        f.write(final_html)
    print(f"WROTE_GM_VIEWER: {args.out} ({len(final_html.encode('utf-8')):,} bytes) items={len(items)} drops={len(drops)} npcs={len(npcs)} stores={len(stores)} diff={diff_count} dropDiff={drop_diff_count}")


if __name__ == "__main__":
    main()
