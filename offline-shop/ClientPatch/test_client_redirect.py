"""Execute the actual generated x86 wrapper in Unicorn, never the native game."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import random
import struct
import sys
import patch_client_redirect as patch
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE, UC_PROT_READ
from unicorn.x86_const import (UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX,
                              UC_X86_REG_EDX, UC_X86_REG_ESI, UC_X86_REG_EDI,
                              UC_X86_REG_EBP, UC_X86_REG_ESP)


def run_native(candidate: bytes, address: bytes | None, length: int, result: int,
               last_error: int) -> dict:
    uc = Uc(UC_ARCH_X86, UC_MODE_32)
    uc.mem_map(0x600000, 0x10000)
    uc.mem_map(0x6C5000, 0x2000)
    uc.mem_map(0x800000, 0x1000)
    uc.mem_map(0x900000, 0x1000)
    uc.mem_map(0xA00000, 0x1000)
    uc.mem_map(0xF00000, 0x10000)
    call = patch.raw_offset(candidate, patch.CALL_VA, 6)
    cave = patch.raw_offset(candidate, patch.CAVE_VA, patch.MAX_CAVE)
    uc.mem_write(patch.CALL_VA, candidate[call:call + 6])
    uc.mem_write(patch.CAVE_VA, candidate[cave:cave + patch.MAX_CAVE])
    real_connect = 0x800100
    uc.mem_write(real_connect, bytes.fromhex("c20c00"))
    uc.mem_write(patch.CONNECT_IAT, struct.pack("<I", real_connect))
    pointer = 0x900100 if address is not None else 0
    if address is not None:
        uc.mem_write(pointer, address)
    uc.mem_protect(0x900000, 0x1000, UC_PROT_READ)
    initial_sp = 0xF0F000
    socket = 0xA1B2C3D4
    uc.mem_write(initial_sp, struct.pack("<III", socket, pointer, length))
    initial_regs = {UC_X86_REG_EBX: 0x12345678, UC_X86_REG_ESI: 0x24681357,
                    UC_X86_REG_EDI: 0xABCDEF01, UC_X86_REG_EBP: 0xF0F800}
    for reg, value in initial_regs.items():
        uc.reg_write(reg, value)
    uc.reg_write(UC_X86_REG_ECX, 0xFEED1234)
    uc.reg_write(UC_X86_REG_EDX, 0x76543210)
    uc.reg_write(UC_X86_REG_ESP, initial_sp)
    calls = []

    def on_code(engine, va, size, _):
        if va == patch.CALL_VA + 6:
            engine.emu_stop()
        elif va == real_connect:
            sp = engine.reg_read(UC_X86_REG_ESP)
            sock, name, namelen = struct.unpack("<III", bytes(engine.mem_read(sp + 4, 12)))
            payload = bytes(engine.mem_read(name, 16)) if name else None
            calls.append(dict(socket=sock, pointer=name, length=namelen,
                              bytes=payload.hex() if payload else None))
            # Fake only the external WinSock call, not the helper's native logic.
            engine.reg_write(UC_X86_REG_EAX, result & 0xFFFFFFFF)
            engine.mem_write(0xA00000, struct.pack("<I", last_error))

    uc.hook_add(UC_HOOK_CODE, on_code)
    uc.emu_start(patch.CALL_VA, patch.CALL_VA + 6, count=150)
    return dict(calls=calls, result=uc.reg_read(UC_X86_REG_EAX),
                stackAfter=uc.reg_read(UC_X86_REG_ESP), stackExpected=initial_sp + 12,
                preserved=all(uc.reg_read(reg) == value for reg, value in initial_regs.items()),
                sourceUnchanged=(address is None or bytes(uc.mem_read(pointer, len(address))) == address),
                errorAfter=struct.unpack("<I", bytes(uc.mem_read(0xA00000, 4)))[0])


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path, nargs="+", help="Stable and/or signup candidate")
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    checks, cases, inputs = 0, [], []

    def check(condition: bool, message: str) -> None:
        nonlocal checks
        checks += 1
        if not condition:
            raise AssertionError(message)

    for source in args.input:
        original = source.read_bytes()
        candidate, audit = patch.build_candidate(original)
        inputs.append(dict(path=str(source.resolve()), audit=audit))
        check(len(candidate) == len(original), "Image size changed")
        check(candidate[patch.raw_offset(candidate, 0x6C5B00, 0x100):
                        patch.raw_offset(candidate, 0x6C5B00, 0x100) + 0x100] ==
              original[patch.raw_offset(original, 0x6C5B00, 0x100):
                       patch.raw_offset(original, 0x6C5B00, 0x100) + 0x100], "Signup cave changed")
        check(sum(a != b for a, b in zip(original, candidate)) <= audit["helperSize"] + 6,
              "Unexpected mutation count")
        # Built wrapper input/output oracle uses sockaddr byte layout, not x86 logic mirrored in C.
        def sockaddr(host="140.99.98.145", port=100, family=2, padding=bytes(range(8))):
            import ipaddress
            return struct.pack("<H", family) + struct.pack(">H", port) + ipaddress.IPv4Address(host).packed + padding
        matrix = [
            ("exact Agent public endpoint", sockaddr(), 16, True),
            ("login port preserved", sockaddr(port=6001), 16, False),
            ("board-agent port preserved", sockaddr(port=7999), 16, False),
            ("internal Agent port preserved", sockaddr(port=7001), 16, False),
            ("foreign IPv4 preserved", sockaddr(host="140.99.98.146"), 16, False),
            ("loopback unchanged", sockaddr(host="127.0.0.1"), 16, False),
            ("AF_INET6 unchanged", sockaddr(family=23), 16, False),
            ("short name unchanged", sockaddr(), 8, False),
            ("oversized name unchanged", sockaddr(), 20, False),
            ("null name unchanged", None, 16, False),
        ]
        rng = random.Random(0x4E414745)
        for i in range(80):
            # Include target cases with arbitrary nonzero sin_zero to prove exact copying.
            hit = i % 4 == 0
            matrix.append((f"deterministic sockaddr {i}",
                           sockaddr(port=100 if hit else rng.choice([1, 99, 101, 6001, 7001, 7999, 65535]),
                                    padding=bytes(rng.randrange(256) for _ in range(8))), 16, hit))
        for name, address, length, redirect in matrix:
            for result, error in [(0, 0xCAFEBABE), (-1, 10035), (-1, 10061)]:
                observed = run_native(candidate, address, length, result, error)
                prefix = f"{source.name}: {name},result={result},error={error}"
                check(len(observed["calls"]) == 1, prefix + ": original connect called once")
                call = observed["calls"][0]
                check(call["socket"] == 0xA1B2C3D4 and call["length"] == length, prefix + ": argument preservation")
                expected = bytearray(address) if address is not None else None
                if redirect:
                    expected[2:4] = struct.pack(">H", 17001)
                    expected[4:8] = bytes([127, 0, 0, 1])
                check(call["bytes"] == (expected.hex() if expected is not None else None), prefix + ": sockaddr bytes")
                check((call["pointer"] != 0x900100) if redirect else
                      call["pointer"] == (0x900100 if address is not None else 0), prefix + ": local-copy pointer")
                check(observed["preserved"] and observed["sourceUnchanged"], prefix + ": nonvolatile registers/caller buffer")
                check(observed["stackAfter"] == observed["stackExpected"], prefix + ": stdcall RET12/stack balance")
                check(observed["result"] == result & 0xFFFFFFFF and observed["errorAfter"] == error,
                      prefix + ": WinSock return/last-error preservation")
            cases.append(dict(inputSHA256=audit["inputSHA256"], name=name, length=length, redirected=redirect))
        try:
            patch.build_candidate(candidate)
            check(False, "An already-patched candidate must be rejected")
        except ValueError:
            check(True, "Already patched SHA rejected")
        corrupted = bytearray(original)
        corrupted[patch.raw_offset(original, patch.CALL_VA, 6)] ^= 1
        try:
            patch.build_candidate(bytes(corrupted))
            check(False, "Modified source must be rejected")
        except ValueError:
            check(True, "Modified source rejected")
    report = dict(status="PASS", checks=checks, nativeCases=len(cases) * 3,
                  inputs=inputs, cases=cases,
                  scope="Actual generated x86 call/cave executed in Unicorn; only imported WinSock connect is simulated. No game, socket or production runtime was executed.",
                  limitations="Does not establish compatibility of offline shop session protocol, server, crash behavior or player login.")
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"PASS: {checks} checks, {len(cases) * 3} native wrapper cases, {len(inputs)} guarded input images")


if __name__ == "__main__":
    main()
