#!/usr/bin/env python3
"""
Patch map_server.exe (preserving existing whole-map same-map party EXP patches) so that
whenever a mob (CDropManager::RollDrop @ 0x0042AAAC) or boss (BossDrop @ 0x0040EAEE)
rolls a gendered armor/shoe/helm/goggle drop from the verified 51-pair (M)/(W) table,
the dropped item ID is automatically swapped to match the killer's gender:
  - Male   (charNo <= 1) -> maleId
  - Female (charNo >= 3) -> femaleId

Places 2 tiny hook stubs, SwapByGender(__stdcall), and TwinTable at VA 0x00552500
(inside .text slack space; bumps .text VirtualSize from 0x1514C0 to 0x152000 for loader cleanliness).

Usage:
  python ops/Patch-MapServerGenderDrop.py <path-to-map_server.exe>
"""
import hashlib
import os
import struct
import sys

IMG_BASE = 0x00400000
EXPECTED_PRE_SHA = "422968068533C96BD5A0A98494F68C785276B02E721C257E7E7A51D950120612"

HOOK1_VA = 0x0042AAAC  # CDropManager::RollDrop: 66 8B 44 08 01 (mov ax, [eax+ecx+1])
HOOK1_ORIG = bytes.fromhex("66 8B 44 08 01")

HOOK2_VA = 0x0040EAEE  # BossDrop:               66 8B 44 11 01 (mov ax, [ecx+edx+1])
HOOK2_ORIG = bytes.fromhex("66 8B 44 11 01")

STUB1_VA = 0x00552500
STUB2_VA = 0x00552520
SWAP_VA = 0x00552540
TABLE_VA = 0x005525A0
CAVE_END_VA = 0x00552700

# 51 SQL-verified (maleId, femaleId) drop pairs (dropped (33019,33021) since 33019 is diving suit)
TWIN_PAIRS = [
    # Auto-paired (M) <-> (W) (32 pairs)
    (16941, 17151), (16961, 17171), (16971, 17181), (16991, 17201),
    (17961, 18171), (17981, 18191), (17991, 18201), (18011, 18221),
    (18891, 19101), (18911, 19121), (18921, 19131), (18951, 19161),
    (18981, 19191), (19001, 19211), (19011, 19221), (19031, 19241),
    (26771, 26801), (26791, 26821), (31001, 31011), (31003, 31013),
    (31021, 31031), (31022, 31032), (31023, 31033), (35531, 35541),
    (35532, 35542), (35533, 35543), (36033, 36042), (36034, 36043),
    (36035, 36044), (36105, 36115), (36106, 36116), (36107, 36117),
    # Named-set pairs (19 pairs)
    (15951, 16161), (15971, 16181), (25201, 25361), (25221, 25381),
    (25561, 25881), (25581, 25901), (25601, 25921), (25621, 25941),
    (26161, 26321), (26181, 26341), (26241, 26401), (26261, 26421),
    (31002, 31012), (32501, 34501), (32502, 34502), (35512, 35516),
    (36010, 36014), (36065, 36069), (33020, 33022),
]


def rel32(src_next_va, dst_va):
    return struct.pack("<i", dst_va - src_next_va)


def build_stub1():
    # mov ax, [eax+ecx+1]; push dword ptr [ebp+8]; call SwapByGender; ret
    b = bytearray()
    b += bytes.fromhex("66 8B 44 08 01")
    b += bytes.fromhex("FF 75 08")
    b += b"\xE8" + rel32(STUB1_VA + len(b) + 5, SWAP_VA)
    b += b"\xC3"
    return bytes(b)


def build_stub2():
    # mov ax, [ecx+edx+1]; push dword ptr [ebp-4]; call SwapByGender; ret
    b = bytearray()
    b += bytes.fromhex("66 8B 44 11 01")
    b += bytes.fromhex("FF 75 FC")
    b += b"\xE8" + rel32(STUB2_VA + len(b) + 5, SWAP_VA)
    b += b"\xC3"
    return bytes(b)


def build_swap():
    """
    SwapByGender(__stdcall(CPlayer* pKiller)), input/output itemId in AX.
    Preserves ECX, EDX, ESI (and all other regs except AX and EFLAGS).
    """
    b = bytearray()
    b += bytes.fromhex("51 52 56")              # push ecx; push edx; push esi
    b += bytes.fromhex("8B 74 24 10")           # mov esi, [esp+10h] (pKiller)
    b += bytes.fromhex("85 F6")                 # test esi, esi
    jz_done_1 = len(b)
    b += bytes.fromhex("74 00")                 # jz done
    b += bytes.fromhex("0F B6 96 91 00 00 00")  # movzx edx, byte ptr [esi+91h] (charNo)
    b += b"\xBE" + struct.pack("<I", TABLE_VA)  # mov esi, TABLE_VA

    loop_off = len(b)
    b += bytes.fromhex("66 8B 0E")              # mov cx, word ptr [esi] (maleId)
    b += bytes.fromhex("66 85 C9")              # test cx, cx
    jz_done_2 = len(b)
    b += bytes.fromhex("74 00")                 # jz done
    b += bytes.fromhex("80 FA 01")              # cmp dl, 1
    jbe_male = len(b)
    b += bytes.fromhex("76 00")                 # jbe is_male
    b += bytes.fromhex("80 FA 03")              # cmp dl, 3
    jb_done = len(b)
    b += bytes.fromhex("72 00")                 # jb done

    # Female (dl >= 3): if ax == maleId -> ax = femaleId
    b += bytes.fromhex("66 3B C1")              # cmp ax, cx
    jne_next_f = len(b)
    b += bytes.fromhex("75 00")                 # jne next
    b += bytes.fromhex("66 8B 46 02")           # mov ax, word ptr [esi+2]
    jmp_done_f = len(b)
    b += bytes.fromhex("EB 00")                 # jmp done

    # Male (dl <= 1): if ax == femaleId -> ax = maleId
    is_male_off = len(b)
    b += bytes.fromhex("66 3B 46 02")           # cmp ax, word ptr [esi+2]
    jne_next_m = len(b)
    b += bytes.fromhex("75 00")                 # jne next
    b += bytes.fromhex("66 8B C1")              # mov ax, cx
    jmp_done_m = len(b)
    b += bytes.fromhex("EB 00")                 # jmp done

    next_off = len(b)
    b += bytes.fromhex("83 C6 04")              # add esi, 4
    jmp_loop_rel = loop_off - (len(b) + 2)
    assert -128 <= jmp_loop_rel <= 127, f"loop rel out of range: {jmp_loop_rel}"
    b += bytes([0xEB, jmp_loop_rel & 0xFF])     # jmp loop

    done_off = len(b)
    b += bytes.fromhex("5E 5A 59 C2 04 00")     # pop esi; pop edx; pop ecx; ret 4

    # Patch relative branches
    def patch_rel8(pos, target):
        rel = target - (pos + 2)
        assert -128 <= rel <= 127, f"rel8 out of range at {pos}: {rel}"
        b[pos + 1] = rel & 0xFF

    patch_rel8(jz_done_1, done_off)
    patch_rel8(jz_done_2, done_off)
    patch_rel8(jbe_male, is_male_off)
    patch_rel8(jb_done, done_off)
    patch_rel8(jne_next_f, next_off)
    patch_rel8(jmp_done_f, done_off)
    patch_rel8(jne_next_m, next_off)
    patch_rel8(jmp_done_m, done_off)
    assert SWAP_VA + len(b) <= TABLE_VA, f"SwapByGender overlaps table ({len(b)} B)"
    return bytes(b)


def build_table():
    b = bytearray()
    for m, w in TWIN_PAIRS:
        b += struct.pack("<HH", m, w)
    b += struct.pack("<HH", 0, 0)
    assert TABLE_VA + len(b) <= CAVE_END_VA
    return bytes(b)


def main():
    if len(sys.argv) != 2:
        print("Usage: python ops/Patch-MapServerGenderDrop.py <map_server.exe>")
        sys.exit(1)

    exe_path = sys.argv[1]
    if not os.path.isfile(exe_path):
        raise FileNotFoundError(exe_path)

    with open(exe_path, "rb") as f:
        buf = bytearray(f.read())

    sha = hashlib.sha256(buf).hexdigest().upper()
    print(f"Target: {exe_path}")
    print(f"Pre-SHA256: {sha}")

    # Check existing whole-map party EXP patches (must remain intact!)
    party_sites = [
        (0x0042D510, bytes.fromhex("90 90")),
        (0x0042D52F, bytes.fromhex("EB 05")),
        (0x0042D9B5, bytes.fromhex("90 90")),
        (0x0042D9D4, bytes.fromhex("EB 05")),
    ]
    for va, exp in party_sites:
        off = va - IMG_BASE
        assert bytes(buf[off : off + len(exp)]) == exp, f"Missing party EXP patch at 0x{va:08X}!"
    print("Party EXP 4/4 patches verified intact.")

    # Verify PE .text section header
    pe_off = struct.unpack_from("<I", buf, 0x3C)[0]
    opt_sz = struct.unpack_from("<H", buf, pe_off + 20)[0]
    text_sec_off = pe_off + 24 + opt_sz
    sec_name = bytes(buf[text_sec_off : text_sec_off + 8]).rstrip(b"\0")
    assert sec_name == b".text", f"Expected .text section, got {sec_name!r}"
    vsize = struct.unpack_from("<I", buf, text_sec_off + 8)[0]
    rsize = struct.unpack_from("<I", buf, text_sec_off + 16)[0]
    assert rsize == 0x152000, f"Unexpected .text RawSize: 0x{rsize:x}"

    hook1_new = b"\xE8" + rel32(HOOK1_VA + 5, STUB1_VA)
    hook2_new = b"\xE8" + rel32(HOOK2_VA + 5, STUB2_VA)
    stub1 = build_stub1()
    stub2 = build_stub2()
    swap = build_swap()
    table = build_table()

    # Check idempotency / expected pre-state
    cur1 = bytes(buf[HOOK1_VA - IMG_BASE : HOOK1_VA - IMG_BASE + 5])
    cur2 = bytes(buf[HOOK2_VA - IMG_BASE : HOOK2_VA - IMG_BASE + 5])
    if cur1 == hook1_new and cur2 == hook2_new:
        assert bytes(buf[STUB1_VA - IMG_BASE : STUB1_VA - IMG_BASE + len(stub1)]) == stub1
        assert bytes(buf[STUB2_VA - IMG_BASE : STUB2_VA - IMG_BASE + len(stub2)]) == stub2
        assert bytes(buf[SWAP_VA - IMG_BASE : SWAP_VA - IMG_BASE + len(swap)]) == swap
        assert bytes(buf[TABLE_VA - IMG_BASE : TABLE_VA - IMG_BASE + len(table)]) == table
        assert vsize == 0x152000
        print("ALREADY PATCHED identically. No changes needed.")
        return

    assert sha == EXPECTED_PRE_SHA, f"Unexpected pre-SHA256 {sha} (expected {EXPECTED_PRE_SHA})"
    assert cur1 == HOOK1_ORIG, f"Unexpected HOOK1 bytes: {cur1.hex(' ')}"
    assert cur2 == HOOK2_ORIG, f"Unexpected HOOK2 bytes: {cur2.hex(' ')}"
    assert vsize == 0x1514C0, f"Unexpected .text VirtualSize: 0x{vsize:x}"

    cave_off = STUB1_VA - IMG_BASE
    cave_end_off = CAVE_END_VA - IMG_BASE
    assert all(x == 0 for x in buf[cave_off:cave_end_off]), "Code cave is not all zeros!"

    # Apply patches
    struct.pack_into("<I", buf, text_sec_off + 8, 0x152000)
    buf[HOOK1_VA - IMG_BASE : HOOK1_VA - IMG_BASE + 5] = hook1_new
    buf[HOOK2_VA - IMG_BASE : HOOK2_VA - IMG_BASE + 5] = hook2_new
    buf[STUB1_VA - IMG_BASE : STUB1_VA - IMG_BASE + len(stub1)] = stub1
    buf[STUB2_VA - IMG_BASE : STUB2_VA - IMG_BASE + len(stub2)] = stub2
    buf[SWAP_VA - IMG_BASE : SWAP_VA - IMG_BASE + len(swap)] = swap
    buf[TABLE_VA - IMG_BASE : TABLE_VA - IMG_BASE + len(table)] = table

    with open(exe_path, "wb") as f:
        f.write(buf)

    post_sha = hashlib.sha256(buf).hexdigest().upper()
    print(f"PATCHED OK:")
    print(f"  .text VirtualSize: 0x1514C0 -> 0x152000")
    print(f"  HOOK1 @ 0x{HOOK1_VA:08X} -> call 0x{STUB1_VA:08X} ({len(stub1)} B)")
    print(f"  HOOK2 @ 0x{HOOK2_VA:08X} -> call 0x{STUB2_VA:08X} ({len(stub2)} B)")
    print(f"  SwapByGender @ 0x{SWAP_VA:08X} ({len(swap)} B)")
    print(f"  TwinTable    @ 0x{TABLE_VA:08X} ({len(TWIN_PAIRS)} pairs, {len(table)} B)")
    print(f"  Post-SHA256: {post_sha}")


if __name__ == "__main__":
    main()
