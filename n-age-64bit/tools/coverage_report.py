"""Accurate opcode coverage report for n-age 64bit against docs/OPCODE-CATALOG.csv."""
from __future__ import annotations

import collections
import csv
import pathlib
import re
import sys

PROJ = pathlib.Path(__file__).resolve().parents[1]
CAT_CSV = PROJ / "docs/OPCODE-CATALOG.csv"
SRC_DIR = PROJ / "src"

EXCLUDE_CONST_NAMES = (
    "kErr", "kBulkReply", "kBuffSync", "kInvDrop", "kInvDetach", "kInvAttach", "kInvRemove",
    "kOffiDetach", "kOffiAttach", "kPingEcho",
)


def registered_legacy_opcodes() -> set[int]:
    ops: set[int] = set()
    for p in SRC_DIR.glob("handlers_*.cpp"):
        txt = p.read_text(encoding="utf-8", errors="ignore")
        # 1. Direct RegisterHandler(0xXXXX, ...)
        for m in re.finditer(r"RegisterHandler\(\s*0x([0-9A-Fa-f]{4})\b", txt):
            ops.add(int(m.group(1), 16))
        # 2. wire::opcode::kMoveDropReq -> 0x0C12
        if "wire::opcode::kMoveDropReq" in txt:
            ops.add(0x0C12)
        # 3. constexpr std::array<uint16_t, N> k... = { ... }
        for m in re.finditer(r"std::array<uint16_t,\s*\d+>\s*(?:\w+\s*=\s*)?\{([^}]*)\}", txt):
            for om in re.finditer(r"0x([0-9A-Fa-f]{4})\b", m.group(1)):
                ops.add(int(om.group(1), 16))
        # 4. TableAckSpec arrays: {0xXXXX, "..."}
        for m in re.finditer(r"\{\s*0x([0-9A-Fa-f]{4})\s*,\s*\"[^\"]+\"\s*\}", txt):
            ops.add(int(m.group(1), 16))
    return ops


def main() -> int:
    cat = list(csv.DictReader(CAT_CSV.open(encoding="utf-8")))
    reg_ops = registered_legacy_opcodes()
    cat_ops = {int(r["opcode_hex"], 16) for r in cat}
    matched = reg_ops & cat_ops

    by_cat_done: collections.Counter[str] = collections.Counter()
    by_cat_tot: collections.Counter[str] = collections.Counter()
    missing_by_cat: dict[str, list[str]] = collections.defaultdict(list)
    for r in cat:
        op = int(r["opcode_hex"], 16)
        c = r["category"]
        by_cat_tot[c] += 1
        if op in matched:
            by_cat_done[c] += 1
        else:
            missing_by_cat[c].append(r["opcode_hex"])

    print(f"n-age 64bit Exact Legacy Opcode Coverage: {len(matched)}/{len(cat)} ({len(matched) * 100.0 / len(cat):.1f}%)")
    for c, tot in by_cat_tot.most_common():
        d = by_cat_done[c]
        print(f"  {c:24s}: {d:3d}/{tot:3d} ({d * 100.0 / tot:5.1f}%)")

    if "--missing" in sys.argv:
        for c in ("world_broadcast", "group_0B_sys", "db_or_peer_relay", "other", "special_4e21"):
            if missing_by_cat[c]:
                print(f"  MISSING {c}: {', '.join(missing_by_cat[c])}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
