#!/usr/bin/env python3
"""Shadow-test packet capture proxy & summary tool for N-Age 9.0 -> n-age 64bit.

Sits transparently between a TEST N-Age 9.0 client and a TEST map_server,
decodes exact INetwork.dll LE uint16 length-prefixed frames (preserving the
`remaining > 2` framing contract), writes JSONL records enriched with metadata
from docs/OPCODE-CATALOG.csv, and ranks live opcodes so we know which baseline
handlers to deepen into full gameplay formulas first.

Usage:
  python tools/shadow_proxy.py --listen 127.0.0.1:17002 --target 127.0.0.1:17001 --out shadow.jsonl
  python tools/shadow_proxy.py --summary shadow.jsonl
  python tools/shadow_proxy.py --selftest
"""

from __future__ import annotations

import argparse
import asyncio
import csv
import json
import os
import struct
import sys
import tempfile
import time
from collections import Counter
from pathlib import Path
from typing import Dict, List, Tuple

ROOT = Path(__file__).resolve().parent.parent
CATALOG_PATH = ROOT / "docs" / "OPCODE-CATALOG.csv"
DIRECT_REPLY_CPP = ROOT / "src" / "handlers_direct_reply.cpp"


def load_catalog() -> Dict[int, Dict[str, str]]:
    catalog: Dict[int, Dict[str, str]] = {}
    if not CATALOG_PATH.exists():
        return catalog
    with CATALOG_PATH.open("r", encoding="utf-8-sig", errors="replace") as f:
        for row in csv.DictReader(f):
            raw_op = row.get("opcode_hex", row.get("opcode", "")).strip()
            if not raw_op:
                continue
            try:
                op = int(raw_op, 16) if raw_op.lower().startswith("0x") else int(raw_op)
            except ValueError:
                continue
            catalog[op] = row
    return catalog


def load_baseline_direct_reply_opcodes() -> set[int]:
    ops: set[int] = set()
    if not DIRECT_REPLY_CPP.exists():
        return ops
    text = DIRECT_REPLY_CPP.read_text(encoding="utf-8", errors="replace")
    import re
    for m in re.finditer(r"0x([0-9A-Fa-f]{4})", text):
        ops.add(int(m.group(1), 16))
    return ops


class FrameDecoder:
    """Exact INetwork.dll LE uint16 frame decoder (remaining > 2 quirk)."""

    def __init__(self) -> None:
        self._buf = bytearray()

    def feed(self, chunk: bytes) -> List[bytes]:
        self._buf.extend(chunk)
        frames: List[bytes] = []
        while len(self._buf) > 2:
            body_len = struct.unpack_from("<H", self._buf, 0)[0]
            total = 2 + body_len
            if len(self._buf) < total:
                break
            frames.append(bytes(self._buf[2:total]))
            del self._buf[:total]
        return frames


def encode_frame(payload: bytes) -> bytes:
    if len(payload) > 0xFFFF:
        raise ValueError(f"Frame payload too large: {len(payload)}")
    return struct.pack("<H", len(payload)) + payload


def summarize_capture(path: Path) -> int:
    if not path.exists():
        print(f"Capture file not found: {path}", file=sys.stderr)
        return 1
    catalog = load_catalog()
    baseline = load_baseline_direct_reply_opcodes()
    c2s_counts: Counter[int] = Counter()
    s2c_counts: Counter[int] = Counter()
    total = 0

    with path.open("r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            rec = json.loads(line)
            total += 1
            op = int(rec["opcode"], 16)
            if rec.get("dir") == "C2S":
                c2s_counts[op] += 1
            else:
                s2c_counts[op] += 1

    print(f"Shadow capture summary: {path}")
    print(f"Total frames: {total} (C2S={sum(c2s_counts.values())}, S2C={sum(s2c_counts.values())})")
    print("\nTop C2S opcodes (prioritize baseline_stub entries first):")
    for op, cnt in c2s_counts.most_common(30):
        meta = catalog.get(op, {})
        cat = meta.get("category", "?")
        dbg = meta.get("debug_strings", "") or meta.get("known_calls", "")
        tier = "baseline_stub" if op in baseline else "implemented"
        print(f"  0x{op:04X}  x{cnt:<5}  [{tier:<13}]  cat={cat:<20}  {dbg}")
    if s2c_counts:
        print("\nTop S2C opcodes:")
        for op, cnt in s2c_counts.most_common(15):
            meta = catalog.get(op, {})
            cat = meta.get("category", "?")
            print(f"  0x{op:04X}  x{cnt:<5}  cat={cat}")
    return 0


def parse_host_port(spec: str) -> Tuple[str, int]:
    host, sep, port_s = spec.rpartition(":")
    if not sep:
        raise ValueError(f"Expected host:port, got {spec!r}")
    return host or "127.0.0.1", int(port_s)


async def run_proxy(listen_host: str, listen_port: int, target_host: str, target_port: int, out_path: Path) -> None:
    catalog = load_catalog()
    baseline = load_baseline_direct_reply_opcodes()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    log_lock = asyncio.Lock()
    conn_seq = 0

    async def write_record(rec: dict) -> None:
        line = json.dumps(rec, ensure_ascii=False) + "\n"
        async with log_lock:
            with out_path.open("a", encoding="utf-8") as f:
                f.write(line)

    async def pipe(direction: str, conn_id: int, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        dec = FrameDecoder()
        try:
            while True:
                data = await reader.read(8192)
                if not data:
                    break
                writer.write(data)
                await writer.drain()
                for frame in dec.feed(data):
                    if len(frame) < 2:
                        continue
                    op = struct.unpack_from("<H", frame, 0)[0]
                    meta = catalog.get(op, {})
                    await write_record({
                        "ts": round(time.time(), 4),
                        "conn": conn_id,
                        "dir": direction,
                        "opcode": f"0x{op:04X}",
                        "len": len(frame),
                        "cat": meta.get("category", "unknown"),
                        "tier": "baseline_stub" if op in baseline else "implemented",
                        "va": meta.get("handler_va", ""),
                        "hex": frame[:256].hex(),
                        "truncated": len(frame) > 256,
                    })
        except (ConnectionError, asyncio.CancelledError):
            pass
        finally:
            try:
                writer.close()
                await writer.wait_closed()
            except Exception:
                pass

    async def handle_client(c_reader: asyncio.StreamReader, c_writer: asyncio.StreamWriter) -> None:
        nonlocal conn_seq
        conn_seq += 1
        cid = conn_seq
        try:
            s_reader, s_writer = await asyncio.open_connection(target_host, target_port)
        except OSError as exc:
            print(f"[shadow] conn={cid} failed to connect target {target_host}:{target_port}: {exc}")
            c_writer.close()
            await c_writer.wait_closed()
            return
        print(f"[shadow] conn={cid} opened -> {target_host}:{target_port}")
        await asyncio.gather(
            pipe("C2S", cid, c_reader, s_writer),
            pipe("S2C", cid, s_reader, c_writer),
        )
        print(f"[shadow] conn={cid} closed")

    server = await asyncio.start_server(handle_client, listen_host, listen_port)
    print(f"[shadow] listening on {listen_host}:{listen_port} -> {target_host}:{target_port} (out={out_path})")
    async with server:
        await server.serve_forever()


async def run_selftest() -> int:
    # 1. Framing decoder test (including remaining > 2 boundary quirk)
    dec = FrameDecoder()
    f1 = encode_frame(struct.pack("<HI", 0x0C12, 12345))
    f2 = encode_frame(struct.pack("<H", 0xFF01))
    assert dec.feed(b"\x02\x00") == [], "remaining==2 must wait for next byte"
    out = dec.feed(b"\x01\xFF" + f1[:3])
    assert out == [b"\x01\xFF"]
    out = dec.feed(f1[3:] + f2)
    assert len(out) == 2
    assert struct.unpack_from("<H", out[0], 0)[0] == 0x0C12
    assert struct.unpack_from("<H", out[1], 0)[0] == 0xFF01

    # 2. Loopback end-to-end capture & summary test
    async def echo_handler(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        while data := await reader.read(1024):
            writer.write(data)
            await writer.drain()
        writer.close()

    with tempfile.TemporaryDirectory() as td:
        out_file = Path(td) / "test.jsonl"
        backend = await asyncio.start_server(echo_handler, "127.0.0.1", 0)
        b_port = backend.sockets[0].getsockname()[1]

        proxy_sock_probe = asyncio.start_server
        # Bind proxy to an ephemeral port by spawning the same coroutine logic
        import socket
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        p_port = s.getsockname()[1]
        s.close()

        proxy_task = asyncio.create_task(run_proxy("127.0.0.1", p_port, "127.0.0.1", b_port, out_file))
        await asyncio.sleep(0.1)

        reader, writer = await asyncio.open_connection("127.0.0.1", p_port)
        for op in (0x0C12, 0x0C12, 0x0001):
            pkt = encode_frame(struct.pack("<HH", op, 0x1234))
            writer.write(pkt)
            await writer.drain()
            echoed = await reader.readexactly(len(pkt))
            assert echoed == pkt
        writer.close()
        await writer.wait_closed()
        await asyncio.sleep(0.05)

        proxy_task.cancel()
        try:
            await proxy_task
        except asyncio.CancelledError:
            pass
        backend.close()
        await backend.wait_closed()

        lines = [json.loads(x) for x in out_file.read_text(encoding="utf-8").splitlines() if x.strip()]
        assert len(lines) == 6, f"Expected 6 captured frames (3 C2S + 3 S2C), got {len(lines)}"
        assert summarize_capture(out_file) == 0

    print("[SHADOW-PROXY SELFTEST] PASS (framing + loopback proxy + JSONL summary)")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="N-Age 9.0 shadow packet capture proxy")
    parser.add_argument("--listen", help="Listen host:port (e.g. 127.0.0.1:17002)")
    parser.add_argument("--target", help="Target test server host:port (e.g. 127.0.0.1:17001)")
    parser.add_argument("--out", default="logs/shadow_capture.jsonl", help="Output JSONL path")
    parser.add_argument("--summary", help="Summarize an existing capture JSONL file")
    parser.add_argument("--selftest", action="store_true", help="Run offline loopback self-test")
    args = parser.parse_args()

    if args.selftest:
        return asyncio.run(run_selftest())
    if args.summary:
        return summarize_capture(Path(args.summary))
    if not args.listen or not args.target:
        parser.error("Provide --listen and --target, or --summary, or --selftest")
    l_host, l_port = parse_host_port(args.listen)
    t_host, t_port = parse_host_port(args.target)
    try:
        asyncio.run(run_proxy(l_host, l_port, t_host, t_port, Path(args.out)))
    except KeyboardInterrupt:
        print("\n[shadow] stopped")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
