"""Extract the complete main packet dispatcher opcode table from N-Age 9.0 map_server.exe.

Parses the VC6 binary-search switch tree and all 11 jump tables found in
deliverables/Nage9-Recovered-Source/server/decompiled/map_server/failed-assembly/004679d0.asm
and resolves each jump-table entry directly from the PE binary bytes.
"""
from __future__ import annotations

import csv
import hashlib
import pathlib
import re
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
ASM_PATH = ROOT / "deliverables/Nage9-Recovered-Source/server/decompiled/map_server/failed-assembly/004679d0.asm"
CANDIDATE_EXES = [
    ROOT / "deliverables/Nage9-Recovered-Source/inputs/server/map_server.exe",
    ROOT / "server-ext/build/map_buff.exe",
]
OUT_CSV = pathlib.Path(__file__).resolve().parents[1] / "docs/OPCODE-TABLE.csv"
OUT_HPP = pathlib.Path(__file__).resolve().parents[1] / "include/nage64/opcodes_generated.hpp"
DEFAULT_VA = 0x0049D932

KNOWN_NAMES = {
    0x0C05: "INV_REMOVE_SYNC",
    0x0C0A: "INV_DROP_SYNC",
    0x0C0B: "INV_ATTACH_SYNC",
    0x0C0C: "INV_DETACH_SYNC",
    0x0C12: "MOVE_OR_DROP_ITEM_REQ",
    0x0E0B: "OFFI_ATTACH_SYNC",
    0x0E0D: "OFFI_DETACH_SYNC",
}


class PeImage:
    def __init__(self, data: bytes) -> None:
        self.data = data
        self.sha256 = hashlib.sha256(data).hexdigest()
        pe_off = struct.unpack_from("<I", data, 0x3C)[0]
        nsec = struct.unpack_from("<H", data, pe_off + 6)[0]
        opt_sz = struct.unpack_from("<H", data, pe_off + 20)[0]
        self.image_base = struct.unpack_from("<I", data, pe_off + 24 + 28)[0]
        sec_off = pe_off + 24 + opt_sz
        self.sections: list[tuple[str, int, int, int]] = []
        for i in range(nsec):
            o = sec_off + i * 40
            name = data[o : o + 8].rstrip(b"\x00").decode("ascii", "ignore")
            vsz, vaddr, rsz, raddr = struct.unpack_from("<IIII", data, o + 8)
            self.sections.append((name, self.image_base + vaddr, max(vsz, rsz), raddr))

    def va_to_off(self, va: int) -> int:
        for _, base, sz, raddr in self.sections:
            if base <= va < base + sz:
                return raddr + (va - base)
        raise ValueError(f"VA 0x{va:08X} outside PE sections")

    def u32(self, va: int) -> int:
        off = self.va_to_off(va)
        return struct.unpack_from("<I", self.data, off)[0]

    def u8(self, va: int) -> int:
        off = self.va_to_off(va)
        return self.data[off]


def extract_all(asm_lines: list[str], pe: PeImage) -> list[tuple[int, int, str]]:
    entries: dict[int, tuple[int, str]] = {}

    # 1. Direct CMP + JZ pairs
    cur_op: int | None = None
    for line in asm_lines:
        m = re.search(r"CMP dword ptr \[EBP \+ 0xffff30a0\],(0x[0-9a-fA-F]+)", line)
        if m:
            cur_op = int(m.group(1), 16)
            continue
        m2 = re.search(r"\bJZ (0x[0-9a-fA-F]+)", line)
        if m2 and cur_op is not None:
            va = int(m2.group(1), 16)
            entries[cur_op] = (va, "direct_cmp_jz")
            cur_op = None

    # 2. All indirect jump tables (both direct pointer table and byte-index table)
    for i, line in enumerate(asm_lines):
        mj = re.search(r"JMP dword ptr \[E[A-D]X\*0x4 \+ (0x[0-9a-fA-F]+)\]", line)
        if not mj:
            continue
        ptr_table_va = int(mj.group(1), 16)
        ctx = asm_lines[max(0, i - 10) : i]
        base_op = None
        max_idx = None
        idx_table_va = None
        for cl in ctx:
            ms = re.search(r"\b(?:SUB|ADD) E[A-D]X,(0x[0-9a-fA-F]+)", cl)
            if ms and "SUB" in cl:
                base_op = int(ms.group(1), 16)
            mc = re.search(r"CMP dword ptr \[EBP \+ 0xffff30a0\],(0x[0-9a-fA-F]+)", cl)
            if mc:
                max_idx = int(mc.group(1), 16)
            mi = re.search(r"MOV [A-D]L,byte ptr \[E[A-D]X \+ (0x[0-9a-fA-F]+)\]", cl)
            if mi:
                idx_table_va = int(mi.group(1), 16)
        if base_op is None or max_idx is None:
            raise RuntimeError(f"Failed to parse jump table context at line {i}: {line}")

        kind = "indirect_byte_table" if idx_table_va is not None else "direct_ptr_table"
        for idx in range(max_idx + 1):
            slot = pe.u8(idx_table_va + idx) if idx_table_va is not None else idx
            target_va = pe.u32(ptr_table_va + slot * 4)
            if target_va != DEFAULT_VA:
                entries[base_op + idx] = (target_va, kind)

    return [(op, va, src) for op, (va, src) in sorted(entries.items())]


def main() -> int:
    exe_path = next((p for p in CANDIDATE_EXES if p.exists()), None)
    if exe_path is None:
        print("ERROR: No map_server.exe binary found.", file=sys.stderr)
        return 1
    pe = PeImage(exe_path.read_bytes())
    asm_lines = ASM_PATH.read_text(encoding="utf-8", errors="replace").splitlines()
    rows = extract_all(asm_lines, pe)

    OUT_CSV.parent.mkdir(parents=True, exist_ok=True)
    with OUT_CSV.open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["opcode_hex", "opcode_dec", "group_hex", "handler_va", "dispatch_kind", "known_name"])
        for op, va, kind in rows:
            w.writerow([
                f"0x{op:04X}",
                op,
                f"0x{(op >> 8):02X}",
                f"0x{va:08X}",
                kind,
                KNOWN_NAMES.get(op, ""),
            ])

    OUT_HPP.parent.mkdir(parents=True, exist_ok=True)
    with OUT_HPP.open("w", newline="\n", encoding="utf-8") as f:
        f.write("// Auto-generated by tools/extract_opcodes.py from N-Age 9.0 map_server.exe\n")
        f.write(f"// Binary: {exe_path.name} (sha256={pe.sha256})\n")
        f.write("// DO NOT EDIT BY HAND.\n")
        f.write("#pragma once\n\n#include <array>\n#include <cstddef>\n#include <cstdint>\n\n")
        f.write("namespace nage64::registry {\n\n")
        f.write("struct OpcodeMeta {\n")
        f.write("    uint16_t    opcode;\n")
        f.write("    uint32_t    legacy_handler_va;\n")
        f.write("    const char* name;\n")
        f.write("};\n\n")
        f.write(f"inline constexpr size_t kLegacyOpcodeCount = {len(rows)};\n")
        f.write("inline constexpr std::array<OpcodeMeta, kLegacyOpcodeCount> kLegacyOpcodes = {{\n")
        for op, va, _ in rows:
            name = KNOWN_NAMES.get(op, "")
            f.write(f'    {{0x{op:04X}u, 0x{va:08X}u, "{name}"}},\n')
        f.write("}};\n\n")
        f.write("inline constexpr const OpcodeMeta* FindLegacyOpcode(uint16_t op) noexcept {\n")
        f.write("    size_t lo = 0, hi = kLegacyOpcodes.size();\n")
        f.write("    while (lo < hi) {\n")
        f.write("        const size_t mid = lo + (hi - lo) / 2;\n")
        f.write("        if (kLegacyOpcodes[mid].opcode == op) return &kLegacyOpcodes[mid];\n")
        f.write("        if (kLegacyOpcodes[mid].opcode < op) lo = mid + 1;\n")
        f.write("        else hi = mid;\n")
        f.write("    }\n")
        f.write("    return nullptr;\n")
        f.write("}\n\n} // namespace nage64::registry\n")

    groups: dict[int, int] = {}
    for op, _, _ in rows:
        g = op >> 8
        groups[g] = groups.get(g, 0) + 1

    print(f"Binary: {exe_path.name} (sha256={pe.sha256[:16]}...)")
    print(f"Total REAL non-default opcodes extracted: {len(rows)}")
    print("By high-byte group:", ", ".join(f"0x{g:02X}:{c}" for g, c in sorted(groups.items())))
    c12 = [r for r in rows if r[0] == 0x0C12]
    print("Sanity check 0x0C12:", [(f"0x{o:04X}", f"0x{v:08X}", k) for o, v, k in c12])
    print(f"Wrote: {OUT_CSV}")
    print(f"Wrote: {OUT_HPP}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
