"""Analyze all 676 map_server.exe packet handlers from dumpbin disassembly.

Maps each opcode in docs/OPCODE-TABLE.csv to its instruction span, resolved call
targets (unwrapping 5-byte thunks using Ghidra functions.csv), packet-size hints,
and likely subsystem category.
"""
from __future__ import annotations

import collections
import csv
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[2]
PROJ = pathlib.Path(__file__).resolve().parents[1]
OPCODES_CSV = PROJ / "docs/OPCODE-TABLE.csv"
DISASM_PATH = PROJ / "build/map_dispatcher.asm"
FUNCS_CSV = ROOT / "deliverables/Nage9-Recovered-Source/server/decompiled/map_server/functions.csv"
OUT_CSV = PROJ / "docs/OPCODE-SUBSYSTEMS.csv"

# Verified symbols from server-ext/nage_buff.cpp + native-rebuild
KNOWN_CALLEES = {
    0x00407970: "FIND_ACT_SKILL",
    0x0040CB70: "HAS_HAND_ITEM",
    0x0040CCC0: "GET_CHAR_POS",
    0x0040CEA0: "GET_INV",
    0x0040F6B0: "GET_INDOOR",
    0x00419C20: "INV_ATTACH",
    0x00419E30: "INV_DETACH",
    0x0042A990: "DROP_PICK",
    0x0042B8D0: "OFFI_ATTACH",
    0x0042BAC0: "OFFI_DETACH",
    0x0042F740: "DROP_RNG",
    0x0043B880: "SEND_AREA",
    0x0043BDF0: "SEND_ONE",
    0x0043CB70: "FIND_CHAR",
    0x0043E600: "WORLD_ADD_DROP",
    0x0044B450: "BUFF_TICK",
    0x0045CC30: "APPLY_BUFF",
    0x00462020: "CAN_ENTER_MAP",
    0x004CC860: "FIND_SYSSRV",
    0x004D1590: "ADD_BUFF_SLOT",
}


def load_thunk_map() -> dict[int, int]:
    thunks: dict[int, int] = {}
    if not FUNCS_CSV.exists():
        return thunks
    with FUNCS_CSV.open(encoding="utf-8-sig", errors="replace") as f:
        for r in csv.DictReader(f):
            if r.get("is_thunk") == "true":
                m = re.match(r"thunk_FUN_([0-9a-fA-F]+)", r.get("name", ""))
                if m:
                    src = int(r["entry"], 16)
                    dst = int(m.group(1), 16)
                    thunks[src] = dst
    return thunks


def load_opcodes() -> list[tuple[int, int, str]]:
    out = []
    with OPCODES_CSV.open(encoding="utf-8") as f:
        for r in csv.DictReader(f):
            out.append((int(r["opcode_hex"], 16), int(r["handler_va"], 16), r.get("known_name", "")))
    return out


def classify(op: int, named_calls: set[str], body_lines: int) -> str:
    if body_lines <= 3:
        return "noop_or_tiny"
    if any(c in named_calls for c in ("INV_ATTACH", "INV_DETACH", "OFFI_ATTACH", "OFFI_DETACH", "WORLD_ADD_DROP", "HAS_HAND_ITEM", "GET_INV")):
        return "inventory_item"
    if any(c in named_calls for c in ("APPLY_BUFF", "ADD_BUFF_SLOT", "BUFF_TICK", "FIND_ACT_SKILL")):
        return "buff_skill"
    if "CAN_ENTER_MAP" in named_calls:
        return "map_transition"
    if any(c in named_calls for c in ("DROP_PICK", "DROP_RNG")):
        return "drop_loot"
    if "FIND_SYSSRV" in named_calls and "SEND_ONE" not in named_calls and "SEND_AREA" not in named_calls:
        return "db_or_peer_relay"
    if "SEND_AREA" in named_calls:
        return "world_broadcast"
    if "SEND_ONE" in named_calls:
        return "direct_reply"
    if op == 0x4E21:
        return "special_4e21"
    grp = op >> 8
    if grp == 0x0B:
        return "group_0B_sys"
    if grp == 0x0C:
        return "group_0C_client"
    if grp == 0x0D:
        return "group_0D_game"
    if grp == 0x0E:
        return "group_0E_misc"
    if grp == 0x0F:
        return "group_0F_admin_or_ext"
    return "other"


def main() -> int:
    thunks = load_thunk_map()
    opcodes = load_opcodes()
    va_to_ops: dict[int, list[int]] = collections.defaultdict(list)
    for op, va, _ in opcodes:
        va_to_ops[va].append(op)
    sorted_vas = sorted(va_to_ops.keys())

    # Index disassembly lines by VA
    insns: list[tuple[int, str]] = []
    line_re = re.compile(r"^\s*([0-9A-Fa-f]{8}):\s*(.*)$")
    for line in DISASM_PATH.read_text(encoding="utf-8", errors="replace").splitlines():
        m = line_re.match(line)
        if m:
            insns.append((int(m.group(1), 16), m.group(2).strip()))

    # Build VA -> index
    va_idx = {va: i for i, (va, _) in enumerate(insns)}
    end_switch_va = 0x0049D932
    end_idx = va_idx.get(end_switch_va, len(insns))

    callee_freq: collections.Counter[int] = collections.Counter()
    cat_freq: collections.Counter[str] = collections.Counter()
    rows = []

    call_re = re.compile(r"\bcall\s+([0-9A-Fa-f]+)h?\b")
    jmp_re = re.compile(r"\bjmp\s+([0-9A-Fa-f]+)h?\b")

    for vi, start_va in enumerate(sorted_vas):
        if start_va not in va_idx:
            continue
        i0 = va_idx[start_va]
        next_va = sorted_vas[vi + 1] if vi + 1 < len(sorted_vas) else end_switch_va
        i1 = va_idx.get(next_va, end_idx)
        if i1 < i0:
            i1 = end_idx
        span = insns[i0:i1]

        calls: list[int] = []
        named: set[str] = set()
        for _, text in span:
            mc = call_re.match(text)
            if mc:
                target = int(mc.group(1), 16)
                resolved = thunks.get(target, target)
                calls.append(resolved)
                callee_freq[resolved] += 1
                if resolved in KNOWN_CALLEES:
                    named.add(KNOWN_CALLEES[resolved])
            if text.lower().startswith("jmp") and "0049d932" in text.lower():
                break

        uniq_calls = sorted(set(calls))
        byte_len = (span[-1][0] - span[0][0]) if span else 0
        for op in va_to_ops[start_va]:
            cat = classify(op, named, len(span))
            cat_freq[cat] += 1
            rows.append([
                f"0x{op:04X}",
                f"0x{start_va:08X}",
                len(span),
                byte_len,
                cat,
                " ".join(sorted(named)),
                " ".join(f"0x{c:08X}" for c in uniq_calls[:12]),
            ])

    rows.sort(key=lambda r: int(r[0], 16))
    with OUT_CSV.open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["opcode_hex", "handler_va", "insn_count", "byte_len", "category", "known_calls", "resolved_calls_sample"])
        w.writerows(rows)

    print(f"Analyzed {len(rows)} opcodes across {len(sorted_vas)} unique handler VAs ({len(thunks)} thunks mapped)")
    print("Categories:")
    for k, v in cat_freq.most_common():
        print(f"  {k:24s}: {v}")
    print("Top 20 called functions inside packet dispatcher:")
    for addr, cnt in callee_freq.most_common(20):
        lbl = KNOWN_CALLEES.get(addr, "")
        print(f"  0x{addr:08X}  {cnt:4d}x  {lbl}")
    print(f"Wrote: {OUT_CSV}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
