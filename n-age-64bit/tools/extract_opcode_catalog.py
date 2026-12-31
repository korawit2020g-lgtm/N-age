"""Build complete docs/OPCODE-CATALOG.csv combining handler VAs, calls, categories, and embedded debug strings."""
from __future__ import annotations

import csv
import pathlib
import re
import struct

ROOT = pathlib.Path(__file__).resolve().parents[2]
PROJ = pathlib.Path(__file__).resolve().parents[1]
EXE_PATH = ROOT / "server-ext/build/map_buff.exe"
DISASM_PATH = PROJ / "build/map_dispatcher.asm"
SUB_CSV = PROJ / "docs/OPCODE-SUBSYSTEMS.csv"
OUT_CSV = PROJ / "docs/OPCODE-CATALOG.csv"


def load_sections(exe: bytes) -> list[tuple[int, int, int]]:
    pe_off = struct.unpack_from("<I", exe, 0x3C)[0]
    nsec = struct.unpack_from("<H", exe, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", exe, pe_off + 20)[0]
    img_base = struct.unpack_from("<I", exe, pe_off + 24 + 28)[0]
    secs = []
    for i in range(nsec):
        o = pe_off + 24 + opt_sz + i * 40
        vsz, vaddr, rsz, raddr = struct.unpack_from("<IIII", exe, o + 8)
        secs.append((img_base + vaddr, max(vsz, rsz), raddr))
    return secs


def read_cstr(exe: bytes, secs: list[tuple[int, int, int]], va: int) -> str:
    for base, sz, raddr in secs:
        if base <= va < base + sz:
            off = raddr + (va - base)
            end = exe.find(b"\x00", off, min(len(exe), off + 140))
            if end != -1:
                raw = exe[off:end]
                if len(raw) >= 3 and all(32 <= b < 127 or b in (9, 10, 13) for b in raw):
                    s = raw.decode("ascii", "ignore").replace("\n", " ").replace("\r", "").strip()
                    if "recvmsg.cpp" not in s.lower():
                        return s
    return ""


def main() -> int:
    exe = EXE_PATH.read_bytes()
    secs = load_sections(exe)
    sub_rows = list(csv.DictReader(SUB_CSV.open(encoding="utf-8")))

    va_to_ops: dict[int, list[int]] = {}
    for r in sub_rows:
        va_to_ops.setdefault(int(r["handler_va"], 16), []).append(int(r["opcode_hex"], 16))
    sorted_vas = sorted(va_to_ops.keys())

    line_re = re.compile(r"^\s*([0-9A-Fa-f]{8}):\s*(.*)$")
    insns = []
    for line in DISASM_PATH.read_text(encoding="utf-8", errors="replace").splitlines():
        m = line_re.match(line)
        if m:
            insns.append((int(m.group(1), 16), m.group(2).strip()))
    va_idx = {va: i for i, (va, _) in enumerate(insns)}
    end_idx = va_idx.get(0x0049D932, len(insns))

    va_hints: dict[int, str] = {}
    for vi, sva in enumerate(sorted_vas):
        if sva not in va_idx:
            continue
        i0 = va_idx[sva]
        nva = sorted_vas[vi + 1] if vi + 1 < len(sorted_vas) else 0x0049D932
        i1 = va_idx.get(nva, end_idx)
        if i1 < i0:
            i1 = end_idx
        strs: list[str] = []
        for k in range(i0, min(i1, i0 + 160)):
            t = insns[k][1]
            if t.lower().startswith("jmp") and "0049d932" in t.lower():
                break
            mp = re.match(r"push\s+([0-9A-Fa-f]{6,8})h", t)
            if mp:
                s = read_cstr(exe, secs, int(mp.group(1), 16))
                if s and s not in strs:
                    strs.append(s)
        va_hints[sva] = " | ".join(strs[:3])

    out_rows = []
    for r in sub_rows:
        va = int(r["handler_va"], 16)
        out_rows.append([
            r["opcode_hex"],
            r["handler_va"],
            r["insn_count"],
            r["byte_len"],
            r["category"],
            r["known_calls"],
            va_hints.get(va, ""),
        ])

    with OUT_CSV.open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["opcode_hex", "handler_va", "insn_count", "byte_len", "category", "known_calls", "debug_strings"])
        w.writerows(out_rows)

    with_hints = sum(1 for r in out_rows if r[6])
    print(f"Wrote {len(out_rows)} opcodes to {OUT_CSV} ({with_hints} with embedded debug strings)")
    print("--- KEY HANDLER HINTS (0x00xx, 0x04xx, 0x0Bxx, 0x0C00..0x0C30) ---")
    for r in out_rows:
        op = int(r[0], 16)
        if (op <= 0x0C30) and r[6]:
            print(f"  {r[0]} ({r[1]}, {r[4]}): {r[6][:100]}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
