import pathlib, re, sys

asm = pathlib.Path(__file__).resolve().parents[1].joinpath("build/map_dispatcher.asm").read_text(encoding="utf-8", errors="replace").splitlines()
va_idx = {l.strip()[:8].upper(): i for i, l in enumerate(asm) if re.match(r"^\s+[0-9A-Fa-f]{8}:", l)}

for va in sys.argv[1:]:
    v = va.upper().replace("0X", "").zfill(8)
    if v not in va_idx:
        print(f"MISSING 0x{v}")
        continue
    i0 = va_idx[v]
    start = i0
    for k in range(i0, min(len(asm), i0 + 18)):
        m = re.search(r"\bjne\s+([0-9A-Fa-f]+)", asm[k])
        if m and m.group(1).upper().zfill(8) in va_idx:
            start = va_idx[m.group(1).upper().zfill(8)]
            break
    print(f"=== 0x{v} (body @ {asm[start].strip()[:8]}) ===")
    for k in range(start, min(len(asm), start + 22)):
        print(" ", asm[k])
        if "0049DA54" in asm[k]:
            break
