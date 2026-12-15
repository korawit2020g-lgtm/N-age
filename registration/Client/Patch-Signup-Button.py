#!/usr/bin/env python3
"""Audit or build a COPY of the known Nage9-TH client with its signup action redirected.

This does not execute the game/helper. Default action is read-only audit.
The helper is a new, separate application, not a replacement game component.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct

SOURCE_SHA256 = "7d376d27349c54c5109ef9803f0a44c1e3c1b55349b49f588a8f6393f10b1630"
SOURCE_LENGTH = 47_157_760
IMAGE_BASE = 0x00400000
CALL_VA = 0x00545364
CAVE_VA = 0x006C5B00
WINEXEC_IAT = 0x006C6408
MODULE_FILENAME_IAT = 0x006C6614
OLD_CALL = bytes.fromhex("ff1508646c00")
HELPER_NAME = b'Nage9-Register.exe"\0'
ROOT = Path(__file__).resolve().parents[2]


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def report_target(source: Path, output: Path | None, report: Path | None) -> Path | None:
    if report is None:
        return None
    target = report.resolve()
    if target == source.resolve() or (output is not None and target == output.resolve()):
        raise ValueError("report must not replace the source or output binary")
    if target.suffix.lower() != ".json" or target.is_dir():
        raise ValueError("report path must name a JSON file")
    return target


def helper_bytes() -> bytes:
    """Explicit x86 byte emitter, with local branch and absolute data fixups.

    stdcall-compatible signature WinExec(oldCommand, show): ignores oldCommand,
    preserves EBX/ESI/EDI/EBP, returns WinExec's result and consumes both args.
    GetModuleFileNameA(NULL) selects this process's EXE, not CWD/PATH.
    A bounded 576-byte local buffer holds opening quote + <=511-byte module
    path + the 20-byte sibling filename/closing quote/NUL suffix.
    """
    code = bytearray()
    labels: dict[str, int] = {}
    fixups: list[tuple[int, str, str]] = []

    def emit(h: str) -> None:
        code.extend(bytes.fromhex(h))

    def label(name: str) -> None:
        labels[name] = len(code)

    def branch(opcode: int, target: str) -> None:
        code.extend((opcode, 0))
        fixups.append((len(code) - 1, target, "rel8"))

    emit("55 8bec 81ec40020000 53 56 57")  # frame, 576-byte buffer, nonvolatiles
    emit("8d9dc0fdffff c60322")            # EBX=buffer, opening quote
    emit("6800020000 8d4301 50 6a00 ff15")
    code.extend(struct.pack("<I", MODULE_FILENAME_IAT))
    emit("85c0")
    branch(0x74, "fail")
    emit("3d00020000")
    branch(0x73, "fail")                  # reject failure or truncation
    emit("8d7301 8d1406 33ff")            # ESI=path, EDX=end, EDI=last separator
    label("scan")
    emit("3bf2")
    branch(0x73, "scanned")
    emit("8a06 46 3c5c")
    branch(0x74, "separator")
    emit("3c2f")
    branch(0x75, "scan")
    label("separator")
    emit("8bfe")
    branch(0xEB, "scan")
    label("scanned")
    emit("85ff")
    branch(0x74, "fail")
    emit("be")
    fixups.append((len(code), "name", "abs32"))
    code.extend(bytes(4))
    emit("b9")
    code.extend(struct.pack("<I", len(HELPER_NAME)))
    emit("fc f3a4 ff750c 53 ff15")
    code.extend(struct.pack("<I", WINEXEC_IAT))
    branch(0xEB, "done")
    label("fail")
    emit("33c0")
    label("done")
    emit("5f 5e 5b 8be5 5d c20800")
    label("name")
    code.extend(HELPER_NAME)
    for at, target, kind in fixups:
        if kind == "abs32":
            struct.pack_into("<I", code, at, CAVE_VA + labels[target])
        else:
            delta = labels[target] - (at + 1)
            if not -128 <= delta <= 127:
                raise ValueError("branch outside rel8 range")
            code[at] = delta & 255
    return bytes(code)


def offset_for_va(data: bytes, va: int) -> int:
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[:2] != b"MZ" or data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("not a PE executable")
    machine, count = struct.unpack_from("<HH", data, pe + 4)
    opt_size = struct.unpack_from("<H", data, pe + 20)[0]
    if machine != 0x14C or struct.unpack_from("<H", data, pe + 24)[0] != 0x10B:
        raise ValueError("expected native PE32 x86")
    if struct.unpack_from("<I", data, pe + 24 + 28)[0] != IMAGE_BASE:
        raise ValueError("unexpected image base")
    rva = va - IMAGE_BASE
    for i in range(count):
        at = pe + 24 + opt_size + i * 40
        virtual_size, start, raw_size, raw_start = struct.unpack_from("<IIII", data, at + 8)
        if start <= rva < start + min(virtual_size, raw_size):
            return raw_start + rva - start
    raise ValueError(f"VA {va:08X} not in a raw-backed PE section")


def candidate(source: bytes) -> tuple[bytes, dict]:
    if len(source) != SOURCE_LENGTH or digest(source) != SOURCE_SHA256:
        raise ValueError("client version/hash does not match; no output produced")
    helper = helper_bytes()
    call_offset = offset_for_va(source, CALL_VA)
    cave_offset = offset_for_va(source, CAVE_VA)
    if source[call_offset:call_offset + 6] != OLD_CALL:
        raise ValueError("signup call-site bytes differ")
    if source[cave_offset:cave_offset + len(helper)] != bytes(len(helper)):
        raise ValueError("verified helper cave is not empty")
    new_call = b"\xE8" + struct.pack("<i", CAVE_VA - CALL_VA - 5) + b"\x90"
    output = bytearray(source)
    output[call_offset:call_offset + 6] = new_call
    output[cave_offset:cave_offset + len(helper)] = helper
    report = {
        "sourceSha256": SOURCE_SHA256,
        "sourceLength": SOURCE_LENGTH,
        "patchedSha256": digest(output),
        "patchedLength": len(output),
        "helperFile": "Nage9-Register.exe",
        "signupHandlerVa": "005450B0",
        "signupButtonObjectOffset": "1A58",
        "signupButtonBaseRect": {"x": 349, "y": 259, "width": 91, "height": 26},
        "callPatch": {"va": f"{CALL_VA:08X}", "offset": call_offset,
                      "before": OLD_CALL.hex(), "after": new_call.hex()},
        "helperPatch": {"va": f"{CAVE_VA:08X}", "offset": cave_offset,
                        "length": len(helper), "before": "all zero",
                        "after": helper.hex()},
        "importReferences": {"WinExec": f"{WINEXEC_IAT:08X}",
                             "GetModuleFileNameA": f"{MODULE_FILENAME_IAT:08X}"},
        "officialWebsiteCallVaPreserved": "00545449",
        "changes": "Only the signup call-site and empty helper cave. No section/import/layout/network changes.",
        "limits": ["Native game has not been run by this tool.",
                   "Helper filename must be beside the game EXE.",
                   "WinExec/GetModuleFileNameA retain legacy ANSI path limitations.",
                   "Registration helper/API must be separately configured and tested."],
    }
    return bytes(output), report


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, default=ROOT / "deliverables/Nage9-TH/Nage9-TH/N-Age-Play.exe")
    parser.add_argument("--mode", choices=("audit", "build", "restore"), default="audit")
    parser.add_argument("--output", type=Path, help="new file only; existing files are never overwritten")
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    source = args.input.resolve(strict=True)
    report_path = report_target(source, args.output, args.report)
    data = source.read_bytes()
    if args.mode == "restore":
        helper = helper_bytes()
        old = bytearray(data)
        call_offset = offset_for_va(data, CALL_VA)
        cave_offset = offset_for_va(data, CAVE_VA)
        old[call_offset:call_offset + 6] = OLD_CALL
        old[cave_offset:cave_offset + len(helper)] = bytes(len(helper))
        rebuilt, report = candidate(bytes(old))
        if rebuilt != data:
            raise ValueError("patched input differs from the exact supported patch")
        output = bytes(old)
    else:
        output, report = candidate(data)
    if args.mode != "audit":
        if args.output is None:
            parser.error("--output is required for build/restore")
        target = args.output.resolve()
        if target == source or target.exists():
            raise ValueError("output must be a new path distinct from the input")
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open("xb") as stream:
            stream.write(output)
        report["output"] = str(target)
    report["action"] = args.mode
    if report_path:
        report_path.parent.mkdir(parents=True, exist_ok=True)
        report_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({k: report[k] for k in ("action", "sourceSha256", "patchedSha256", "helperFile")}, indent=2))


if __name__ == "__main__":
    main()
