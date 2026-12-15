#!/usr/bin/env python3
"""Isolated x86 emulation tests; Win32 imports are stubbed, never executed."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import struct

from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import (UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX,
    UC_X86_REG_EDX, UC_X86_REG_ESI, UC_X86_REG_EDI, UC_X86_REG_EBP,
    UC_X86_REG_ESP, UC_X86_REG_EIP)

SCRIPT = Path(__file__).with_name("Patch-Signup-Button.py")
spec = importlib.util.spec_from_file_location("signup_patch", SCRIPT)
patcher = importlib.util.module_from_spec(spec)
spec.loader.exec_module(patcher)


def run_case(case):
    uc = Uc(UC_ARCH_X86, UC_MODE_32)
    uc.mem_map(0x00400000, 0x00300000)
    uc.mem_map(0x01000000, 0x1000)
    uc.mem_map(0x02000000, 0x4000)
    code = patcher.helper_bytes()
    call = b"\xe8" + struct.pack("<i", patcher.CAVE_VA - patcher.CALL_VA - 5) + b"\x90"
    uc.mem_write(patcher.CAVE_VA, code)
    uc.mem_write(patcher.CALL_VA, call)
    uc.mem_write(patcher.MODULE_FILENAME_IAT, struct.pack("<I", 0x01000000))
    uc.mem_write(patcher.WINEXEC_IAT, struct.pack("<I", 0x01000010))
    uc.mem_write(0x02000000, b"\xa5" * 0x4000)
    before_sp = 0x02003000
    old_pointer = 0x02003F00
    uc.mem_write(old_pointer, b"obsolete IE command must be ignored\0")
    uc.mem_write(before_sp, struct.pack("<II", old_pointer, 1))
    uc.reg_write(UC_X86_REG_ESP, before_sp)
    saved = {UC_X86_REG_EBX: 0xA1B2C3D4, UC_X86_REG_ESI: 0x55667788,
             UC_X86_REG_EDI: 0x99AABBCC, UC_X86_REG_EBP: 0x11223344}
    for reg, value in saved.items():
        uc.reg_write(reg, value)
    captured = []
    api_calls = []

    def read32(at):
        return struct.unpack("<I", bytes(uc.mem_read(at, 4)))[0]

    def finish_api(argbytes, result):
        sp = uc.reg_read(UC_X86_REG_ESP)
        ret = read32(sp)
        uc.reg_write(UC_X86_REG_EAX, result)
        uc.reg_write(UC_X86_REG_ECX, 0xDEADBEEF)
        uc.reg_write(UC_X86_REG_EDX, 0xBADF00D)
        uc.reg_write(UC_X86_REG_ESP, sp + 4 + argbytes)
        uc.reg_write(UC_X86_REG_EIP, ret)

    def hook(_uc, address, _size, _user):
        sp = uc.reg_read(UC_X86_REG_ESP)
        if address == 0x01000000:
            api_calls.append("GetModuleFileNameA")
            assert read32(sp + 4) == 0
            dest, capacity = read32(sp + 8), read32(sp + 12)
            assert capacity == 512
            path = case["path"].encode("ascii")
            if case.get("failure"):
                result = 0
            elif len(path) >= capacity:
                uc.mem_write(dest, path[:capacity])
                result = capacity
            else:
                uc.mem_write(dest, path + b"\0")
                result = len(path)
            finish_api(12, result)
        elif address == 0x01000010:
            api_calls.append("WinExec")
            ptr, show = read32(sp + 4), read32(sp + 8)
            assert show == 1
            command = bytes(uc.mem_read(ptr, 576)).split(b"\0", 1)[0].decode("ascii")
            captured.append(command)
            finish_api(8, case.get("winExecResult", 33))

    uc.hook_add(UC_HOOK_CODE, hook)
    uc.emu_start(patcher.CALL_VA, patcher.CALL_VA + 6, count=20000)
    assert uc.reg_read(UC_X86_REG_ESP) == before_sp + 8, "stdcall stack imbalance"
    for reg, value in saved.items():
        assert uc.reg_read(reg) == value, "nonvolatile register was not preserved"
    expected = case.get("command")
    assert captured == ([] if expected is None else [expected]), (case["name"], captured, expected)
    expected_return = 0 if expected is None else case.get("winExecResult", 33)
    assert uc.reg_read(UC_X86_REG_EAX) == expected_return
    # Guard below the allocated helper frame must remain untouched.
    assert bytes(uc.mem_read(before_sp - 0x300, 0x80)) == b"\xa5" * 0x80
    return {"name": case["name"], "passed": True, "apiCalls": api_calls,
            "capturedCommand": captured, "eax": expected_return,
            "stackBytesConsumed": 8, "preservedNonvolatileRegisters": True}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, default=patcher.ROOT / "deliverables/Nage9-TH/Nage9-TH/N-Age-Play.exe")
    ap.add_argument("--report", type=Path, default=Path(__file__).with_name("signup-patch-qa.json"))
    args = ap.parse_args()
    cases = [
        {"name": "normal sibling", "path": r"C:\N-age\N-Age-Play.exe", "command": '"C:\\N-age\\Nage9-Register.exe"'},
        {"name": "spaces stay quoted", "path": r"C:\Program Files\Nage9 TH\N-Age-Play.exe", "command": '"C:\\Program Files\\Nage9 TH\\Nage9-Register.exe"'},
        {"name": "UNC sibling", "path": r"\\server\share\game\Nage.exe", "command": '"\\\\server\\share\\game\\Nage9-Register.exe"'},
        {"name": "slash separator", "path": "D:/games/Nage.exe", "command": '"D:/games/Nage9-Register.exe"'},
        {"name": "root directory", "path": r"D:\Nage.exe", "command": '"D:\\Nage9-Register.exe"'},
        {"name": "GetModuleFileName failure", "path": "", "failure": True},
        {"name": "unexpected no directory", "path": "Nage.exe"},
        {"name": "truncated path rejected", "path": "C:\\" + "x" * 509},
        {"name": "longer than buffer rejected", "path": "C:\\" + "x" * 600},
        {"name": "WinExec error preserved", "path": r"C:\Game\Nage.exe", "command": '"C:\\Game\\Nage9-Register.exe"', "winExecResult": 2},
    ]
    for length in (32, 128, 259, 260, 500, 511):
        path = "C:\\" + "d" * (length - 12) + "\\Nage.exe"
        assert len(path) == length
        directory = path.rsplit("\\", 1)[0] + "\\"
        cases.append({"name": f"bounded path length {length}", "path": path,
                      "command": '"' + directory + 'Nage9-Register.exe"'})
    results = [run_case(case) for case in cases]
    original = args.source.read_bytes()
    patched, audit = patcher.candidate(original)
    allowed = [(audit["callPatch"]["offset"], 6),
               (audit["helperPatch"]["offset"], audit["helperPatch"]["length"])]
    assert len(patched) == len(original)
    assert all(any(start <= i < start + length for start, length in allowed)
               for i, (a, b) in enumerate(zip(original, patched)) if a != b)
    damaged = bytearray(original)
    damaged[0x1000] ^= 1
    try:
        patcher.candidate(bytes(damaged))
    except ValueError:
        pass
    else:
        raise AssertionError("wrong-source guard failed")
    restored = bytearray(patched)
    for start, length in allowed:
        restored[start:start + length] = original[start:start + length]
    assert bytes(restored) == original
    for report_path, output in ((args.source, None), (Path("candidate.exe"), Path("candidate.exe")),
                                (Path("unrelated.exe"), None)):
        try:
            patcher.report_target(args.source, output, report_path)
        except ValueError:
            pass
        else:
            raise AssertionError("unsafe report path accepted")
    assert patcher.report_target(args.source, None, Path("qa-report.json")).suffix == ".json"
    report = {"passed": True, "checks": len(results) + 8, "emulatedCases": results,
              "sourceSha256": hashlib.sha256(original).hexdigest(),
              "patchedSha256": audit["patchedSha256"],
              "limitedToTwoPatchSpans": True, "sourceHashGuard": True,
              "reversibleByteForByte": True, "noNativeProcessExecuted": True,
              "reportCannotOverwriteInputOrOutputBinary": True,
              "limits": "Only own helper/call-site emulated with fake Win32 APIs. No claim of live game/signup API integration."}
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"passed": True, "checks": report["checks"], "report": str(args.report)}))


if __name__ == "__main__":
    main()
