"""Guarded PE32 connect-call redirect for the offline-shop laboratory.

Default mode only audits. --output writes a NEW candidate; never overwrites input.
The game is not executed. No external Python packages are required by this tool.
"""
from __future__ import annotations
import argparse
import hashlib
import ipaddress
import json
from pathlib import Path
import struct

ALLOWED = {
    "7d376d27349c54c5109ef9803f0a44c1e3c1b55349b49f588a8f6393f10b1630": "stable Thai/HUD client",
    "9ae24e65def43c2d1d0f6fafe3dc692b70c5213891afb85aa0e6ee97db2791ba": "signup candidate composed from stable client",
}
CALL_VA = 0x00601F53
CAVE_VA = 0x006C5C00
CONNECT_IAT = 0x006C6A80
BEFORE_CALL = bytes.fromhex("ff15806a6c00")
MAX_CAVE = 0x100


def pe_info(data: bytes) -> tuple[int, list[dict]]:
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError("Not a DOS/PE image")
    nt = struct.unpack_from("<I", data, 0x3C)[0]
    if nt > len(data) - 24 or data[nt:nt + 4] != b"PE\0\0":
        raise ValueError("Missing PE signature")
    machine, count = struct.unpack_from("<HH", data, nt + 4)
    optsize, characteristics = struct.unpack_from("<HH", data, nt + 20)
    opt = nt + 24
    if optsize < 72 or opt + optsize > len(data):
        raise ValueError("Truncated PE optional header")
    if machine != 0x14C or struct.unpack_from("<H", data, opt)[0] != 0x10B:
        raise ValueError("Only the verified x86 PE32 image is supported")
    imagebase = struct.unpack_from("<I", data, opt + 28)[0]
    dllflags = struct.unpack_from("<H", data, opt + 70)[0]
    if imagebase != 0x400000 or dllflags & 0x40:
        raise ValueError("Expected fixed image base 00400000 without ASLR")
    sections = []
    start = opt + optsize
    if start + count * 40 > len(data):
        raise ValueError("Truncated PE section table")
    for index in range(count):
        offset = start + index * 40
        name = data[offset:offset + 8].split(b"\0", 1)[0].decode("ascii", "replace")
        virtual_size, rva, raw_size, raw_offset = struct.unpack_from("<IIII", data, offset + 8)
        flags = struct.unpack_from("<I", data, offset + 36)[0]
        sections.append(dict(name=name, rva=rva, virtualSize=virtual_size,
                             rawSize=raw_size, rawOffset=raw_offset, flags=flags))
    return imagebase, sections


def raw_offset(data: bytes, va: int, size: int, executable: bool = False) -> int:
    base, sections = pe_info(data)
    rva = va - base
    for section in sections:
        relative = rva - section["rva"]
        if relative >= 0 and relative + size <= section["rawSize"]:
            offset = section["rawOffset"] + relative
            if offset + size > len(data) or relative + size > section["virtualSize"]:
                raise ValueError("Requested range is outside backed image bytes")
            if executable and not section["flags"] & 0x20000000:
                raise ValueError("Requested code range is not executable")
            return offset
    raise ValueError(f"VA {va:08X}+{size} is not backed by one PE section")


def helper_bytes(server_ip: str = "140.99.98.145", server_port: int = 100,
                 proxy_port: int = 17001) -> bytes:
    """x86 stdcall connect(s, sockaddr*, len); calls original connect last.

    EBP/EBX/ESI/EDI preserved. EAX/ECX/EDX and flags are volatile, as with WinSock.
    Nonmatching arguments use the original pointer. Matching 16-byte sockaddr is
    copied locally; the caller buffer is never changed. No API follows connect,
    so its SOCKET_ERROR / WSA last-error semantics remain intact.
    """
    if not 1 <= server_port <= 65535 or not 1 <= proxy_port <= 65535:
        raise ValueError("Ports must be 1..65535")
    host = ipaddress.IPv4Address(server_ip).packed
    port = struct.pack(">H", server_port)
    proxy = struct.pack(">H", proxy_port)
    code = bytearray()
    labels: dict[str, int] = {}
    branches: list[tuple[int, str]] = []

    def emit(value: str | bytes) -> None:
        code.extend(bytes.fromhex(value) if isinstance(value, str) else value)

    def jump(opcode: int, label: str) -> None:
        emit(bytes([opcode, 0]))
        branches.append((len(code) - 1, label))

    emit("55 8bec 83ec10 8b450c")  # frame; 16-byte private sockaddr; original pointer
    emit("837d1010")              # only exact sockaddr_in length 16
    jump(0x75, "invoke")
    emit("85c0")                  # null: preserve original WinSock validation
    jump(0x74, "invoke")
    emit("66833802")              # AF_INET
    jump(0x75, "invoke")
    emit("66817802" + port.hex())  # network-order destination port
    jump(0x75, "invoke")
    emit("817804" + host.hex())    # exact public server IPv4
    jump(0x75, "invoke")
    # Copy 16 bytes without touching nonvolatile registers or caller memory.
    emit("8b10 8955f0 8b5004 8955f4 8b5008 8955f8 8b500c 8955fc")
    emit("66c745f2" + proxy.hex())
    emit("c745f4 7f000001")        # 127.0.0.1 in network byte order
    emit("8d45f0")
    labels["invoke"] = len(code)
    emit("ff7510 50 ff7508 ff15" + struct.pack("<I", CONNECT_IAT).hex())
    emit("8be5 5d c20c00")         # original connect already popped its 3 args
    for offset, label in branches:
        delta = labels[label] - offset - 1
        if not -128 <= delta <= 127:
            raise ValueError("Short branch out of range")
        code[offset] = delta & 255
    if len(code) > MAX_CAVE:
        raise ValueError("Helper exceeds audited cave capacity")
    return bytes(code)


def build_candidate(data: bytes, server_ip: str = "140.99.98.145", server_port: int = 100,
                    proxy_port: int = 17001) -> tuple[bytes, dict]:
    digest = hashlib.sha256(data).hexdigest()
    if digest not in ALLOWED:
        raise ValueError(f"Unrecognized input SHA256: {digest}")
    call_offset = raw_offset(data, CALL_VA, 6, True)
    cave_offset = raw_offset(data, CAVE_VA, MAX_CAVE, True)
    if data[call_offset:call_offset + 6] != BEFORE_CALL:
        raise ValueError("Original connect-call bytes did not match")
    if data[cave_offset:cave_offset + MAX_CAVE] != bytes(MAX_CAVE):
        raise ValueError("Code cave is not the exact expected zero padding")
    # Existing signup helper ends before 006C5B88; never writes its region.
    helper = helper_bytes(server_ip, server_port, proxy_port)
    replacement = b"\xe8" + struct.pack("<i", CAVE_VA - CALL_VA - 5) + b"\x90"
    candidate = bytearray(data)
    candidate[call_offset:call_offset + 6] = replacement
    candidate[cave_offset:cave_offset + len(helper)] = helper
    changes = [(call_offset, call_offset + 6), (cave_offset, cave_offset + len(helper))]
    if any(a != b and not any(lo <= i < hi for lo, hi in changes)
           for i, (a, b) in enumerate(zip(data, candidate))):
        raise AssertionError("Unexpected mutation outside the two allowed ranges")
    report = dict(inputSHA256=digest, inputDescription=ALLOWED[digest],
                  outputSHA256=hashlib.sha256(candidate).hexdigest(), size=len(data),
                  callVA=f"{CALL_VA:08X}", caveVA=f"{CAVE_VA:08X}",
                  callBefore=BEFORE_CALL.hex(), callAfter=replacement.hex(),
                  helperSize=len(helper), helperHex=helper.hex(),
                  match=f"{server_ip}:{server_port}", redirect=f"127.0.0.1:{proxy_port}",
                  originalConnectIAT=f"{CONNECT_IAT:08X}", executableSectionVerified=True,
                  modifiesOnlyTwoAuditedRanges=True,
                  status="Laboratory candidate only; no game/network execution or deployment")
    return bytes(candidate), report


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("--output", type=Path, help="Write a new, previously absent candidate")
    parser.add_argument("--report", type=Path, help="Write audit JSON to a previously absent file")
    parser.add_argument("--server-ip", default="140.99.98.145")
    parser.add_argument("--server-port", type=int, default=100)
    parser.add_argument("--proxy-port", type=int, default=17001)
    args = parser.parse_args()
    candidate, report = build_candidate(args.input.read_bytes(), args.server_ip,
                                         args.server_port, args.proxy_port)
    if args.output:
        if args.output.resolve() == args.input.resolve():
            raise ValueError("Input must never be overwritten")
        with args.output.open("xb") as handle:
            handle.write(candidate)
        report["writtenCandidate"] = str(args.output.resolve())
    else:
        report["mode"] = "audit-only; no executable written"
    text = json.dumps(report, ensure_ascii=False, indent=2)
    if args.report:
        with args.report.open("x", encoding="utf-8") as handle:
            handle.write(text + "\n")
    print(text)


if __name__ == "__main__":
    main()
