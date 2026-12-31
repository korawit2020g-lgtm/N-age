"""Print honest opcode coverage of n-age 64bit against docs/OPCODE-CATALOG.csv."""
from __future__ import annotations

import collections
import csv
import pathlib
import re

PROJ = pathlib.Path(__file__).resolve().parents[1]
CAT_CSV = PROJ / "docs/OPCODE-CATALOG.csv"
SRC_DIR = PROJ / "src"


def main() -> int:
    cat = list(csv.DictReader(CAT_CSV.open(encoding="utf-8")))
    src_blob = "\n".join(p.read_text(encoding="utf-8", errors="ignore") for p in SRC_DIR.glob("handlers_*.cpp"))
    reg_ops = set(int(m.group(1), 16) for m in re.finditer(r"0x([0-9A-Fa-f]{4})", src_blob))

    total = len(cat)
    done = 0
    by_cat_done: collections.Counter[str] = collections.Counter()
    by_cat_tot: collections.Counter[str] = collections.Counter()
    for r in cat:
        op = int(r["opcode_hex"], 16)
        c = r["category"]
        by_cat_tot[c] += 1
        if op in reg_ops:
            done += 1
            by_cat_done[c] += 1

    print(f"n-age 64bit Opcode Coverage: {done}/{total} ({done * 100.0 / total:.1f}%)")
    for c, tot in by_cat_tot.most_common():
        d = by_cat_done[c]
        print(f"  {c:24s}: {d:3d}/{tot:3d} ({d * 100.0 / tot:5.1f}%)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
