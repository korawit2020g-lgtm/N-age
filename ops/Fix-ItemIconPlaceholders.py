#!/usr/bin/env python3
"""
Replace the 8 unfinished placeholder tiles (W_213, CH_041, ...) in the item04 icon sheet.

The hero wand/gun tiles are copied from the finished tile of the same weapon line.
BioncHelm never had artwork, so it gets a recolored hero helmet from item02.
No ItemID, SQL or EXE change is needed: 233 items already point at these tiles.

Usage:
  python ops/Fix-ItemIconPlaceholders.py --item-dir C:/Nage9-TH/item \
      --png-dir web-admin/wwwroot/assets/item-sheets --out <new folder>

Reads the sources only; writes item04.ntt and item04.png to --out.
"""
import argparse
import colorsys
import hashlib
import os
import struct
import sys
import zlib

HEADER = 6            # .ntt: 6-byte header, then 256x256 pixels stored A,B,G,R
SIZE, TILE = 256, 32
SOURCE_SHA256 = "efc321d1f200d0c29da03e09011793f567bcc5ab3545ed45842a79a9fa5d45bb"

# (Inven_X, Inven_Y) = 1-based (row, column): placeholder -> finished tile
COPIES = {
    (3, 8): (3, 3),  # Lv115Wnd
    (4, 3): (3, 4),  # Lv130Wnd
    (4, 4): (3, 5),  # Lv131Wnd
    (6, 8): (5, 3),  # Lv104Gun
    (7, 4): (5, 4),  # 118LevelGun
    (7, 5): (5, 5),  # 125LevelGun
    (7, 6): (5, 6),  # 126LevelGun
}
HELM_TARGET = (7, 8)       # BioncHelm (M)/(W)
HELM_SOURCE = (8, 4)       # item02 RedyanHelmet
HELM_HUE = 0.50            # cyan


def read_ntt(path):
    raw = open(path, "rb").read()
    if len(raw) != HEADER + SIZE * SIZE * 4:
        raise ValueError(f"Not a 256x256 32bpp sheet: {path}")
    return raw[:HEADER], swap_channels(raw[HEADER:])


def swap_channels(b):
    """A,B,G,R <-> R,G,B,A (the same reversal both ways)."""
    out = bytearray(len(b))
    out[0::4], out[1::4], out[2::4], out[3::4] = b[3::4], b[2::4], b[1::4], b[0::4]
    return out


def write_ntt(path, header, rgba):
    with open(path, "wb") as f:
        f.write(header + swap_channels(rgba))


def read_png(path):
    """8-bit RGBA, non-interlaced 256x256 only (what the web sheets use)."""
    raw = open(path, "rb").read()
    if raw[16:29] != struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0):
        raise ValueError(f"Unsupported PNG format: {path}")
    pos, idat = 8, b""
    while pos < len(raw):
        length, kind = struct.unpack(">I4s", raw[pos:pos + 8])
        if kind == b"IDAT":
            idat += raw[pos + 8:pos + 8 + length]
        pos += 12 + length
    data, stride = zlib.decompress(idat), SIZE * 4
    out, prev = bytearray(), bytearray(stride)
    for y in range(SIZE):
        start = y * (stride + 1)
        mode, line = data[start], bytearray(data[start + 1:start + 1 + stride])
        for i in range(stride):
            left = line[i - 4] if i >= 4 else 0
            up = prev[i]
            corner = prev[i - 4] if i >= 4 else 0
            if mode == 0:
                add = 0
            elif mode == 1:
                add = left
            elif mode == 2:
                add = up
            elif mode == 3:
                add = (left + up) // 2
            elif mode == 4:
                est = left + up - corner
                add = min((left, up, corner), key=lambda v: abs(est - v))
            else:
                raise ValueError(f"Bad PNG filter in {path}")
            line[i] = (line[i] + add) & 255
        out += line
        prev = line
    return out


def write_png(path, rgba, width=SIZE):
    stride = width * 4
    rows = b"".join(b"\0" + bytes(rgba[i:i + stride]) for i in range(0, len(rgba), stride))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    head = struct.pack(">IIBBBBB", width, len(rgba) // stride, 8, 6, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", head)
                + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def tile_rows(cell):
    row, col = cell
    for y in range(TILE):
        start = (((row - 1) * TILE + y) * SIZE + (col - 1) * TILE) * 4
        yield slice(start, start + TILE * 4)


def tint(line):
    out = bytearray(line)
    for i in range(0, len(out), 4):
        _h, s, v = colorsys.rgb_to_hsv(*(c / 255 for c in out[i:i + 3]))
        out[i:i + 3] = bytes(round(c * 255) for c in colorsys.hsv_to_rgb(HELM_HUE, max(s, 0.65), v))
    return out


def patch(sheet, helm_sheet):
    out = bytearray(sheet)
    for dst, src in COPIES.items():
        for d, s in zip(tile_rows(dst), tile_rows(src)):
            out[d] = sheet[s]
    for d, s in zip(tile_rows(HELM_TARGET), tile_rows(HELM_SOURCE)):
        out[d] = tint(helm_sheet[s])
    return out


def find(folder, name):
    for f in os.listdir(folder):
        if f.lower() == name:
            return os.path.join(folder, f)
    raise FileNotFoundError(f"{name} not in {folder}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--item-dir", required=True)
    ap.add_argument("--png-dir", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()

    src = find(a.item_dir, "item04.ntt")
    sha = hashlib.sha256(open(src, "rb").read()).hexdigest()
    if sha != SOURCE_SHA256:
        sys.exit(f"item04.ntt is not the expected original ({sha}); nothing written")
    if os.path.abspath(a.out) in (os.path.abspath(a.item_dir), os.path.abspath(a.png_dir)):
        sys.exit("--out must not be a source folder")

    header, ntt = read_ntt(src)
    _h, helm_ntt = read_ntt(find(a.item_dir, "item02.ntt"))
    png = read_png(find(a.png_dir, "item04.png"))
    helm_png = read_png(find(a.png_dir, "item02.png"))

    os.makedirs(a.out, exist_ok=True)
    out_ntt, out_png = os.path.join(a.out, "item04.ntt"), os.path.join(a.out, "item04.png")
    write_ntt(out_ntt, header, patch(ntt, helm_ntt))
    write_png(out_png, patch(png, helm_png))
    for f in (out_ntt, out_png):
        print(hashlib.sha256(open(f, "rb").read()).hexdigest(), f)


if __name__ == "__main__":
    main()
