#!/usr/bin/env python3
"""
Make a copy of the N-Age 9.0 map server that also loads NageBuff.dll (source: server-ext/).

Only the import table changes: it is copied to the unused end of .idata with one more entry.
No game code in the file is touched; the DLL checks and hooks the code in memory when it starts.
NageBuff.dll must lie next to the .exe before the patched server is started.

  python ops/Patch-MapServerBuff.py <original map server .exe> <new .exe>     write the patched copy
  python ops/Patch-MapServerBuff.py --check <.exe>                            original | patched | unknown
"""
import hashlib
import os
import struct
import sys

ORIGINAL_SHA = "55bd45f7681019f0ebfd3e0e7a43db7ad4129efaf3ca6373290c32f996931f25"
DLL, FUNC = b"NageBuff.dll\0", b"NageBuffInstalled\0"


def headers(d):
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    if d[pe:pe + 4] != b"PE\0\0":
        raise SystemExit("not a Windows program")
    count, opt = struct.unpack_from("<H", d, pe + 6)[0], struct.unpack_from("<H", d, pe + 20)[0]
    return pe, pe + 24 + opt, count


def patch(src):
    if hashlib.sha256(src).hexdigest() != ORIGINAL_SHA:
        raise SystemExit("this is not the expected map server; nothing written")
    d = bytearray(src)
    pe, table, count = headers(d)
    sec = next(table + 40 * i for i in range(count) if d[table + 40 * i:table + 40 * i + 6] == b".idata")
    vsize, va, rsize, raw = struct.unpack_from("<4I", d, sec + 8)
    imp_dir = pe + 24 + 96 + 8
    imp_va = struct.unpack_from("<I", d, imp_dir)[0]
    old = raw + imp_va - va
    n = 0
    while struct.unpack_from("<I", d, old + 20 * n + 12)[0]:
        n += 1
    at = (vsize + 15) & ~15                         # offset inside .idata
    desc_len = 20 * (n + 2)
    ilt, iat = at + desc_len, at + desc_len + 8
    hint = iat + 8
    name = hint + 2 + len(FUNC) + (len(FUNC) & 1)
    end = name + len(DLL)
    if end > rsize or any(d[raw + vsize:raw + end]):
        raise SystemExit("no free space at the end of .idata; nothing written")
    d[raw + at:raw + at + 20 * n] = d[old:old + 20 * n]
    struct.pack_into("<5I", d, raw + at + 20 * n, va + ilt, 0, 0, va + name, va + iat)
    struct.pack_into("<I", d, raw + ilt, va + hint)
    struct.pack_into("<I", d, raw + iat, va + hint)
    d[raw + hint + 2:raw + hint + 2 + len(FUNC)] = FUNC
    d[raw + name:raw + name + len(DLL)] = DLL
    struct.pack_into("<I", d, sec + 8, end)
    struct.pack_into("<2I", d, imp_dir, va + at, desc_len)
    return bytes(d)


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    if sys.argv[1] == "--check":
        d = open(sys.argv[2], "rb").read()
        print("original" if hashlib.sha256(d).hexdigest() == ORIGINAL_SHA else "patched" if DLL in d else "unknown")
        return
    out = patch(open(sys.argv[1], "rb").read())
    if os.path.exists(sys.argv[2]):
        raise SystemExit("target exists already; nothing written")
    with open(sys.argv[2], "wb") as f:
        f.write(out)
    print("written", sys.argv[2], len(out), "bytes, SHA-256", hashlib.sha256(out).hexdigest())


if __name__ == "__main__":
    main()
