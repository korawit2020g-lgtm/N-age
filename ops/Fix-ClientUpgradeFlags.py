#!/usr/bin/env python3
"""Lets players upgrade the DesertFC and SpecialFC sets.
The server already allows it (iteminfo.bCreate_Upgrade = 1 and an UpgradeInfo row for each item), but the client's
own item table had the flag off, so its upgrade window answered "This item cannot be upgraded." Same length, nothing else touched.
  python ops/Fix-ClientUpgradeFlags.py <in.exe> <out.exe>      (in == out is refused)"""
import importlib.util, os, struct, sys
here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("sync", os.path.join(here, "Sync-ClientItemStats.py"))
s = importlib.util.module_from_spec(spec); spec.loader.exec_module(s)
COUNT = 18710
SUCCESS_VA = 0x009E598C  # uint16: success_Prop
ITEMS = {33006: ("DesertFCTop", 7000), 33007: ("DesertFCPants", 7000), 33008: ("Armor008", 5000),  # 33008 is the SpecialFC top
         33009: ("SpecialFCTop", 5000), 36075: ("DesertFCHelmet", 3500), 36076: ("SpecialFCHelmet", 2000)}  # 33009 is the pants

src, dst = sys.argv[1:3]
if os.path.abspath(src) == os.path.abspath(dst): raise SystemExit("Write to a new file.")
d = bytearray(open(src, "rb").read()); size = len(d); o = lambda va: va - s.IMG_BASE
if struct.unpack_from("<I", d, o(s.COUNT_VA))[0] != COUNT: raise SystemExit("Unexpected client build.")
ids = struct.unpack_from("<%dH" % COUNT, d, o(s.IDS_VA))
for item, (name, success) in ITEMS.items():
    i = ids.index(item)
    have = bytes(d[o(s.NAMES_VA) + i * 31:][:31]).split(b"\0")[0].decode("latin1")
    if have != name: raise SystemExit(f"Item {item} is {have}, expected {name}.")
    d[o(s.BCREATE_UPG_VA) + i] = 1
    struct.pack_into("<H", d, o(SUCCESS_VA) + i * 2, success)
assert len(d) == size
open(dst, "wb").write(d); print("OK", dst)
