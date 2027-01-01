"""N-age 64bit world editor: place NPCs and monsters on the map in a browser.

Serves on 127.0.0.1 only. Reads the map and model tables from a client folder (never writes there)
and edits one file, dist/data/world_spawns.tsv. A running nage64_peer_hub --spawns reloads it on save.
"""
import argparse
import http.server
import json
import math
import os
import shutil
import struct
import sys
import time
import urllib.request
import webbrowser
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
COLUMNS = ["kind", "map", "model", "name", "hp", "x", "z", "dir", "count", "radius", "speed"]
LIMITS = {"hp": (1, 2_000_000_000), "x": (0, 3276), "z": (0, 3276), "dir": (0, 31), "count": (1, 50),
          "radius": (0, 50), "speed": (0.1, 20)}
INTEGERS = {"map", "model", "hp", "dir", "count"}
MAP_NO, MAP_FILE, MAP_ROW = 1, "borbon", 1  # the 64bit server supports Borbon so far
MODEL_NAMES = {5: "มอนสเตอร์ n001", 6: "บัคเลอร์", 7: "โปรเฟสเซอร์", 10: "ฮันนีมูน", 11: "แคลลี่", 12: "สไลเซอร์",
               13: "พนักงานร้านสะดวกซื้อ", 14: "เจ้าของร้านอาวุธ", 15: "พยาบาล", 22: "ข้อมูลที่พัก", 30: "ป้าร้านขายยา",
               32: "แองเจลิกา", 40: "พนักงานธนาคาร", 41: "ตำรวจ", 43: "เจ้าของร้านเสื้อผ้า", 44: "ร้านมอเตอร์ไซค์",
               45: "พ่อบ้าน", 48: "เคน", 177: "ผีฮาโลวีน", 211: "หม้อบริจาค"}


def read_table(path):
    data = path.read_bytes()
    columns, _rows = struct.unpack_from("<II", data)
    cells, at = [], 8
    while at < len(data):
        n = data[at]
        cells.append(bytes((b - 0x64) & 0xFF for b in data[at + 1:at + 1 + n]).decode("cp949", "replace"))
        at += 1 + n
    return [cells[i:i + columns] for i in range(columns, len(cells), columns)]


def load_models(client):
    names = read_table(client / "CharacterData.tbl")
    rows = sorted({int(v) for v in read_table(client / "CharacterInfobyMap.tbl")[MAP_ROW][2:] if int(v) >= 0})
    return [{"id": r, "name": MODEL_NAMES.get(r, names[r][0]), "file": names[r][1][:-4]} for r in rows]


def png(width, height, rows):
    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    raw = b"".join(b"\0" + bytes(r) for r in rows)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def render_map(client):
    """Top view of the terrain, 1 pixel per world unit. x goes right, z goes down."""
    terrain = (client / "map" / f"{MAP_FILE}.MAP").read_bytes()
    w, h = struct.unpack_from("<HH", terrain, 0x80)
    size = int(struct.unpack_from("<f", terrain, 0x84)[0])
    if len(terrain) != 0x134 + w * h * 192:
        raise ValueError("unexpected .MAP size")
    bmp = (client / "map" / f"{MAP_FILE}.bmp").read_bytes()
    pixels = struct.unpack_from("<I", bmp, 10)[0]
    tw, th = struct.unpack_from("<ii", bmp, 18)
    if struct.unpack_from("<H", bmp, 28)[0] != 24 or th <= 0:
        raise ValueError("unexpected .bmp format")
    stride = (tw * 3 + 3) & ~3
    rows = [bytearray(w * size * 3) for _ in range(h * size)]
    for gz in range(h):
        for gx in range(w):
            base = 0x134 + (gz * w + gx) * 144
            uv = [struct.unpack_from("<2f", terrain, base + 24 * k + 16) for k in range(6)]
            for pz in range(size):
                fz = (pz + .5) / size
                for px in range(size):
                    fx = (px + .5) / size
                    # triangles (0,0)(0,1)(1,1) and (1,1)(1,0)(0,0)
                    if fz >= fx:
                        a, b, c = uv[0], uv[1], uv[2]
                        u, v = (a[i] + (b[i] - a[i]) * fz + (c[i] - b[i]) * fx for i in (0, 1))
                    else:
                        c, b, a = uv[3], uv[4], uv[5]
                        u, v = (a[i] + (b[i] - a[i]) * fx + (c[i] - b[i]) * fz for i in (0, 1))
                    tx = int(u * tw) % tw
                    ty = th - 1 - int(v * th) % th
                    o = pixels + ty * stride + tx * 3
                    p = (gx * size + px) * 3
                    rows[gz * size + pz][p:p + 3] = bytes((bmp[o + 2], bmp[o + 1], bmp[o]))
    return w * size, h * size, png(w * size, h * size, rows)


def validate(rows, allowed):
    """Same rules as ParseSpawnTable in src/spawn_world.cpp."""
    if not isinstance(rows, list):
        raise ValueError("ข้อมูลผิดรูปแบบ")
    out, total = [], 0
    for i, row in enumerate(rows, 1):
        try:
            clean = {"kind": row["kind"], "name": str(row["name"]).strip()}
            for key in COLUMNS:
                if key in clean:
                    continue
                number = float(row[key])
                if not math.isfinite(number) or (key in INTEGERS and number != int(number)):
                    raise ValueError
                clean[key] = int(number) if key in INTEGERS else round(number, 2)
        except (KeyError, TypeError, ValueError):
            raise ValueError(f"แถวที่ {i}: ค่าบางช่องไม่ใช่ตัวเลขที่ใช้ได้") from None
        if clean["kind"] not in ("npc", "monster"):
            raise ValueError(f"แถวที่ {i}: ชนิดต้องเป็น npc หรือ monster")
        if clean["map"] != MAP_NO or clean["model"] not in allowed:
            raise ValueError(f"แถวที่ {i}: แมพนี้ไม่มีโมเดลหมายเลข {clean['model']} (เกมจะเด้ง)")
        name = clean["name"]
        if not name or any(ord(c) < 32 for c in name):
            raise ValueError(f"แถวที่ {i}: ต้องมีชื่อ")
        try:
            encoded = name.encode("cp874")
        except UnicodeEncodeError:
            raise ValueError(f"แถวที่ {i}: ชื่อใช้ได้เฉพาะไทย/อังกฤษ/ตัวเลข") from None
        if len(encoded) > 16:
            raise ValueError(f"แถวที่ {i}: ชื่อยาวเกิน 16 ตัว")
        for key, (low, high) in LIMITS.items():
            if not low <= clean[key] <= high:
                raise ValueError(f"แถวที่ {i}: {key} ต้องอยู่ระหว่าง {low} ถึง {high}")
        total += clean["count"]
        out.append(clean)
    if total > 500:
        raise ValueError("รวมทุกแถวได้ไม่เกิน 500 ตัว")
    return out


def load_rows(path):
    lines = [x for x in path.read_text("utf-8-sig").splitlines() if x and not x.startswith("#")]
    if not lines or lines[0].split("\t") != COLUMNS:
        raise ValueError(f"{path} ไม่มีหัวตารางที่ถูกต้อง")
    return [dict(zip(COLUMNS, x.split("\t"), strict=True)) for x in lines[1:]]


def save_rows(path, rows):
    backups = path.parent / "backups"
    if path.exists():
        backups.mkdir(exist_ok=True)
        shutil.copy2(path, backups / f"{path.stem}-{time.strftime('%Y%m%d-%H%M%S')}{path.suffix}")
    text = "\t".join(COLUMNS) + "\n" + "".join("\t".join(f"{r[c]:g}" if isinstance(r[c], float) else str(r[c])
                                                         for c in COLUMNS) + "\n" for r in rows)
    temp = path.with_suffix(".tmp")
    temp.write_text(text, "utf-8", newline="\n")
    os.replace(temp, path)


def make_handler(state):
    class Handler(http.server.BaseHTTPRequestHandler):
        def reply(self, code, body, kind="application/json; charset=utf-8"):
            if not isinstance(body, bytes):
                body = json.dumps(body, ensure_ascii=False).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", kind)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def local(self):
            # Other web sites must not be able to reach this through DNS rebinding.
            if self.headers.get("Host") in (f"127.0.0.1:{state['port']}", f"localhost:{state['port']}"):
                return True
            self.reply(403, {"error": "forbidden"})
            return False

        def do_GET(self):
            if not self.local():
                return
            if self.path == "/":
                self.reply(200, (HERE / "index.html").read_bytes(), "text/html; charset=utf-8")
            elif self.path == "/map.png":
                self.reply(200, state["png"], "image/png")
            elif self.path == "/api/world":
                try:
                    rows = load_rows(state["file"]) if state["file"].exists() else []
                except (ValueError, OSError) as e:
                    self.reply(500, {"error": str(e)})
                    return
                self.reply(200, {"rows": rows, "models": state["models"], "width": state["w"], "height": state["h"],
                                 "map": MAP_NO, "file": str(state["file"])})
            else:
                self.reply(404, {"error": "not found"})

        def do_POST(self):
            if not self.local():
                return
            # A cross-site form cannot send this header without a CORS preflight, which is never granted.
            if self.path != "/api/world" or self.headers.get("X-World-Editor") != "1":
                self.reply(403, {"error": "forbidden"})
                return
            try:
                length = int(self.headers.get("Content-Length", 0))
                if not 0 < length <= 1_000_000:
                    raise ValueError("ข้อมูลใหญ่เกินไป")
                rows = validate(json.loads(self.rfile.read(length)), {m["id"] for m in state["models"]})
                save_rows(state["file"], rows)
            except (ValueError, OSError) as e:
                self.reply(400, {"error": str(e)})
                return
            self.reply(200, {"saved": len(rows), "entities": sum(r["count"] for r in rows)})

        def log_message(self, *args):
            pass

    return Handler


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--client", type=Path, default=Path(r"C:\Nage9-Test64"))
    ap.add_argument("--file", type=Path, default=ROOT / "dist" / "data" / "world_spawns.tsv")
    ap.add_argument("--port", type=int, default=18964)
    ap.add_argument("--no-browser", action="store_true")
    a = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    url = f"http://127.0.0.1:{a.port}/"
    try:
        with urllib.request.urlopen(url, timeout=2) as r:
            running = b"N-age World Editor" in r.read(2000)
    except OSError:
        running = False
    if running:
        print("เครื่องมือเปิดอยู่แล้ว")
        if not a.no_browser:
            webbrowser.open(url)
        return
    print("กำลังอ่านแผนที่ รอสักครู่...", flush=True)
    w, h, image = render_map(a.client)
    state = {"png": image, "w": w, "h": h, "models": load_models(a.client), "file": a.file.resolve(), "port": a.port}
    http.server.ThreadingHTTPServer.allow_reuse_address = False
    server = http.server.ThreadingHTTPServer(("127.0.0.1", a.port), make_handler(state))
    print(f"เปิดแล้วที่ {url}\nไฟล์ข้อมูล: {state['file']}\nปิดหน้าต่างนี้เพื่อหยุดเครื่องมือ", flush=True)
    if not a.no_browser:
        webbrowser.open(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
