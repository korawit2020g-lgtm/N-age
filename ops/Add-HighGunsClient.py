#!/usr/bin/env python3
"""Writes new upgrade weapons into the item arrays of N-Age-Play*.exe: 126LevelGun +7..+10 (high_guns.json, default)
or the file given last, e.g. plus7_items.json. Each weapon is a copy of the client's own +6 with the changed fields
on top. Same length, nothing else touched.
  python ops/Add-HighGunsClient.py <in.exe> <out.exe> [definition.json]      (in == out is refused)"""
import importlib.util, json, os, struct, sys
here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("sync", os.path.join(here, "Sync-ClientItemStats.py"))
s = importlib.util.module_from_spec(spec); spec.loader.exec_module(s)
COUNT = 18710
WBASE_VA = 0x0094122C
# va -> stride of every item array that differs between items; EXTRA ones were matched against SQL column by column
ARRAYS = {s.NAMES_VA: 31, s.SHEET_VA: 31, s.NEWFILE_VA: 4, s.PUT_ON_VA: 4, s.INVEN_X_VA: 4, s.INVEN_Y_VA: 4,
          s.NEED_SKILL_VA: 4, s.CATAG_VA: 1, s.ITEM_PART_VA: 1, s.DURABILITY_VA: 2, s.BCREATE_UPG_VA: 1, s.UPG_LVL_VA: 1,
          s.HERO_FLAG_VA: 1, s.SELL_BUY_VA: 1, s.BUY_PRICE_VA: 4, s.MAXCOUNT_VA: 1, s.REPAIR_VA: 1, s.FOR_CHAR_VA: 1}
ARRAYS.update({va: stride for _c, va, _f, stride, _l, _h in s.FIELDS})
ARRAYS.update({0x0088EF8C: 1, 0x009012DC: 2, WBASE_VA: 2, 0x0094A45C: 2, 0x009935DC: 2, 0x009AEC6C: 1, 0x009B3584: 2, 0x009BC7B4: 1})
FIELD = {c: (va, f, stride) for c, va, f, stride, _l, _h in s.FIELDS}
FIELD.update(wBaseItemID=(WBASE_VA, "<H", 2), bAddClass=(s.UPG_LVL_VA, "<B", 1), bCreate_Upgrade=(s.BCREATE_UPG_VA, "<B", 1), hero_flag=(s.HERO_FLAG_VA, "<B", 1))

def main():
    src, dst = sys.argv[1:3]; definition = sys.argv[3] if len(sys.argv) > 3 else os.path.join(here, "high_guns.json")
    if os.path.abspath(src) == os.path.abspath(dst): raise SystemExit("Write to a new file.")
    d = bytearray(open(src, "rb").read()); size = len(d); o = lambda va: va - s.IMG_BASE
    if struct.unpack_from("<I", d, o(s.COUNT_VA))[0] != COUNT: raise SystemExit("Unexpected client build.")
    ids = struct.unpack_from("<%dH" % COUNT, d, o(s.IDS_VA)); spec_ = json.load(open(definition, encoding="utf-8"))
    name = lambda i: bytes(d[o(s.NAMES_VA) + i * 31:][:31]).split(b"\0")[0].decode("latin1")
    spare = ("Lv115Wnd+3", "Lv130Wnd+3", "Lv111Gun+3", "118LevelGun+3")
    def put(i, g):
        for k, v in g.items():
            if k in ("id", "ItemName", "new_name", "copy_from", "template", "base", "expect"): continue
            va, fmt, stride = FIELD[k]; struct.pack_into(fmt, d, o(va) + i * stride, v)
    for g in spec_.get("guns") or spec_.get("items") or []:
        i = ids.index(g["id"]); t = ids.index(g.get("template") or spec_["template"])
        if name(t) != g["ItemName"].split("+")[0] + "+6": raise SystemExit(f"The +6 template of {g['ItemName']} was not found.")
        if name(i) not in spare + (g["ItemName"],): raise SystemExit(f"Slot {g['id']} holds {name(i)}.")
        for va, stride in ARRAYS.items(): d[o(va) + i * stride:o(va) + (i + 1) * stride] = d[o(va) + t * stride:o(va) + (t + 1) * stride]
        d[o(s.NAMES_VA) + i * 31:o(s.NAMES_VA) + (i + 1) * 31] = g["ItemName"].encode().ljust(31, b"\0")
        put(i, g)
    for g in spec_.get("edits", []):
        i = ids.index(g["id"])
        if name(i) != g["expect"]: raise SystemExit(f"Item {g['id']} is {name(i)}, not {g['expect']}.")
        if "copy_from" in g:
            orig_name = bytes(d[o(s.NAMES_VA) + i * 31:o(s.NAMES_VA) + (i + 1) * 31])
            t = ids.index(g["copy_from"])
            for va, stride in ARRAYS.items():
                d[o(va) + i * stride:o(va) + (i + 1) * stride] = d[o(va) + t * stride:o(va) + (t + 1) * stride]
            d[o(s.NAMES_VA) + i * 31:o(s.NAMES_VA) + (i + 1) * 31] = orig_name
        if "new_name" in g:
            enc = g["new_name"].encode("ascii")
            if len(enc) >= 31: raise SystemExit(f"Name too long for {g['id']}: {g['new_name']}")
            d[o(s.NAMES_VA) + i * 31:o(s.NAMES_VA) + (i + 1) * 31] = enc.ljust(31, b"\0")
        put(i, g)
    assert len(d) == size
    open(dst, "wb").write(d); print("OK", dst)
main()
