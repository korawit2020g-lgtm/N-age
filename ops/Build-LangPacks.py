#!/usr/bin/env python3
"""
Extract, assemble, and strictly validate TH / EN / ZH-CN .msg language packs for N-Age 9.0.

Usage:
  python ops/Build-LangPacks.py --extract
  python ops/Build-LangPacks.py --build
"""
import argparse
import json
import os
import re
import sys

PATCH_FILES_DIR = r"C:\Users\admin\Documents\ChatGPT\N-age\deliverables\Nage9-VM-192.168.1.13\Web-Registration\patches\files"
FALLBACK_TH_DIR = r"C:\Nage9-TH"
LANG_DATA_DIR = r"C:\Users\admin\Documents\ChatGPT\N-age\ops\lang_data"
SCRATCH_CHUNKS_DIR = r"C:\Users\admin\.gemini\antigravity\brain\44c55e5a-977a-411d-940d-2be6321c763d\scratch\lang_chunks"

MSG_FILES = ["MSGFILE.msg", "message.msg", "LoadingTip.msg", "npcsp.msg", "npn.msg", "chatact.msg"]
MSGFILE_CHUNKS = 6

PRINTF_RE = re.compile(r"%[-+0 #]*\d*(?:\.\d+)?[hlL]?[diuoxXfFeEgGcsp%]")


# MSGFILE.msg is read by three fgets() loops in the client (0x005649C0), one per "@end" section.
# A line that does not fit is split in two and shifts every later message, so a skill tooltip
# ends up using "[Coords:%s]" with an integer argument and the client crashes.
MSGFILE_SECTION_BUFFERS = (25, 71, 151)
NPN_NAME_MAX = 19              # 20-byte field, read with scanf("%s"): no spaces allowed
CHATACT_MAX = 14               # 15-byte field
NPCSP_MAX = {"/-stonpc": 69, "/-mopnpc": 59}
NPCSP_ID_RE = re.compile(r"^//\d+ ")


def check_client_limits(fn, lines, lang, enc):
    """Errors for lines the client's fixed-size readers would split, truncate or overflow."""
    errors = []

    def too_long(idx, text, limit):
        size = len(text.encode(enc))
        if size > limit:
            errors.append(f"{fn}:{idx} [{lang}] {size} bytes, client limit {limit} | line={text!r}")

    section = 0
    npc_limit = None
    for idx, line in enumerate(lines):
        if fn == "MSGFILE.msg":
            if section == len(MSGFILE_SECTION_BUFFERS):
                break
            # fgets keeps the newline and a NUL inside the buffer
            too_long(idx, line, MSGFILE_SECTION_BUFFERS[section] - 2)
            if line.startswith("@e"):
                section += 1
        elif fn == "npn.msg" and "\t" in line:
            name = line.split("\t", 1)[1]
            too_long(idx, name, NPN_NAME_MAX)
            if len(name.split()) != 1 or name != name.strip():
                errors.append(f"{fn}:{idx} [{lang}] NPC name must be one word | line={line!r}")
        elif fn == "chatact.msg" and not line.startswith("//"):
            too_long(idx, line, CHATACT_MAX)
        elif fn == "npcsp.msg":
            npc_limit = NPCSP_MAX.get(line, npc_limit)
            for text in re.findall(r"\{(.*?)\}", line):
                too_long(idx, text, npc_limit)
    if fn == "MSGFILE.msg" and section != len(MSGFILE_SECTION_BUFFERS):
        errors.append(f"{fn} [{lang}] expected {len(MSGFILE_SECTION_BUFFERS)} @end markers, got {section}")
    return errors


def load_source_lines(fn):
    p = os.path.join(PATCH_FILES_DIR, fn)
    if not os.path.isfile(p):
        p = os.path.join(FALLBACK_TH_DIR, fn)
    raw = open(p, "rb").read()
    text = raw.decode("cp874", errors="strict")
    lines = text.splitlines()
    return raw, lines


def is_translatable(fn, line):
    s = line.strip()
    if not s:
        return False
    if s.startswith("//") or s.startswith("/*") or s.startswith("*/"):
        return False
    if s in ("@end", "end", "|", "/-stonpc"):
        return False
    if fn == "npn.msg" and "\t" in line:
        _id, nm = line.split("\t", 1)
        return any(0x0E00 <= ord(c) <= 0x0E7F or c.isalpha() for c in nm)
    return any(0x0E00 <= ord(c) <= 0x0E7F or c.isalpha() for c in s)


def extract_chunks():
    os.makedirs(SCRATCH_CHUNKS_DIR, exist_ok=True)
    os.makedirs(LANG_DATA_DIR, exist_ok=True)

    # MSGFILE.msg -> 6 chunks
    _, msg_lines = load_source_lines("MSGFILE.msg")
    trans = [{"line": idx, "th": line} for idx, line in enumerate(msg_lines) if is_translatable("MSGFILE.msg", line)]
    chunk_size = (len(trans) + MSGFILE_CHUNKS - 1) // MSGFILE_CHUNKS
    for ci in range(MSGFILE_CHUNKS):
        sub = trans[ci * chunk_size : (ci + 1) * chunk_size]
        out = os.path.join(SCRATCH_CHUNKS_DIR, f"msgfile_{ci + 1}.json")
        with open(out, "w", encoding="utf-8") as f:
            json.dump({"file": "MSGFILE.msg", "chunk": ci + 1, "entries": sub}, f, ensure_ascii=False, indent=1)
        print(f"EXTRACTED msgfile_{ci + 1}.json: {len(sub)} lines (line {sub[0]['line']}..{sub[-1]['line']})")

    # Remaining 5 files -> 1 combined chunk
    other = {}
    total_other = 0
    for fn in MSG_FILES[1:]:
        _, lines = load_source_lines(fn)
        entries = [{"line": idx, "th": line} for idx, line in enumerate(lines) if is_translatable(fn, line)]
        other[fn] = entries
        total_other += len(entries)
        print(f"EXTRACTED other[{fn}]: {len(entries)} lines")
    out_other = os.path.join(SCRATCH_CHUNKS_DIR, "other_msgs.json")
    with open(out_other, "w", encoding="utf-8") as f:
        json.dump(other, f, ensure_ascii=False, indent=1)
    print(f"TOTAL_TRANSLATABLE: MSGFILE={len(trans)}, OTHER={total_other}, ALL={len(trans) + total_other}")


def sanitize_ascii(s):
    rep = {
        "\u2018": "'", "\u2019": "'", "\u201c": '"', "\u201d": '"',
        "\u2013": "-", "\u2014": "-", "\u2026": "...", "\u00a0": " ",
        "\u2192": "->", "\u2190": "<-", "\u00d7": "x", "\u2022": "-",
        "\uff1a": ":", "\uff0c": ",", "\uff01": "!", "\uff1f": "?",
        "\uff08": "(", "\uff09": ")", "\u3002": ".", "\u3001": ",",
        "\u2605": "*", "\u2606": "*", "\u25b6": ">",
    }
    for k, v in rep.items():
        s = s.replace(k, v)
    return s


def sanitize_gbk(s):
    rep = {
        "\u00a0": " ", "\u2026": "...", "\u2013": "-", "\u2014": "-",
        "\u2192": "->", "\u2190": "<-", "\u2022": "-", "\ufffd": "?",
    }
    for k, v in rep.items():
        s = s.replace(k, v)
    return s


def printf_specs(line):
    return PRINTF_RE.findall(line)


def brace_count(line):
    return (line.count("{"), line.count("}"))


def load_translations():
    trans_map = {fn: {} for fn in MSG_FILES}
    # Load msgfile chunks 1..6
    for ci in range(1, MSGFILE_CHUNKS + 1):
        p = os.path.join(LANG_DATA_DIR, f"msgfile_{ci}.json")
        if not os.path.isfile(p):
            raise FileNotFoundError(f"Missing translation file: {p}")
        data = json.load(open(p, "r", encoding="utf-8"))
        entries = data["entries"] if isinstance(data, dict) else data
        for e in entries:
            trans_map["MSGFILE.msg"][int(e["line"])] = (e["en"], e["zh"])

    p_other = os.path.join(LANG_DATA_DIR, "other_msgs.json")
    if not os.path.isfile(p_other):
        raise FileNotFoundError(f"Missing translation file: {p_other}")
    other = json.load(open(p_other, "r", encoding="utf-8"))
    for fn in MSG_FILES[1:]:
        for e in other.get(fn, []):
            trans_map[fn][int(e["line"])] = (e["en"], e["zh"])
    return trans_map


def validate_line(fn, idx, th_line, tr_line, lang):
    errors = []
    if printf_specs(th_line) != printf_specs(tr_line):
        errors.append(f"{fn}:{idx} [{lang}] printf mismatch: th={printf_specs(th_line)} got={printf_specs(tr_line)} | line={tr_line!r}")
    if fn == "npcsp.msg" and brace_count(th_line) != brace_count(tr_line):
        errors.append(f"{fn}:{idx} [{lang}] brace mismatch: th={brace_count(th_line)} got={brace_count(tr_line)} | line={tr_line!r}")
    if fn == "npn.msg" and "\t" in th_line:
        th_id = th_line.split("\t", 1)[0]
        if not tr_line.startswith(th_id + "\t"):
            errors.append(f"{fn}:{idx} [{lang}] npn id prefix mismatch: expected '{th_id}\\t' got={tr_line!r}")
    enc = "ascii" if lang == "en" else ("gbk" if lang == "zh" else "cp874")
    try:
        tr_line.encode(enc, errors="strict")
    except UnicodeEncodeError as ex:
        errors.append(f"{fn}:{idx} [{lang}] {enc} encode error: {ex} | line={tr_line!r}")
    return errors


def build_packs():
    trans_map = load_translations()
    all_errors = []
    out_count = 0

    for lang in ("th", "en", "zh"):
        lang_dir = os.path.join(PATCH_FILES_DIR, "lang", lang)
        os.makedirs(lang_dir, exist_ok=True)
        enc = "cp874" if lang == "th" else ("ascii" if lang == "en" else "gbk")

        for fn in MSG_FILES:
            raw_th, th_lines = load_source_lines(fn)
            out_path = os.path.join(lang_dir, fn)

            if lang == "th":
                with open(out_path, "wb") as f:
                    f.write(raw_th)
                out_count += 1
                continue

            out_lines = []
            for idx, th_line in enumerate(th_lines):
                if is_translatable(fn, th_line):
                    pair = trans_map[fn].get(idx)
                    if pair is None:
                        all_errors.append(f"{fn}:{idx} [{lang}] MISSING translation for: {th_line!r}")
                        tr_line = th_line
                    else:
                        tr_line = pair[0] if lang == "en" else pair[1]
                        tr_line = tr_line.replace("\r", " ").replace("\n", " ")
                        if lang == "en":
                            tr_line = sanitize_ascii(tr_line)
                        else:
                            tr_line = sanitize_gbk(tr_line)
                        if fn == "npn.msg" and "\t" in tr_line:
                            npc_id, name = tr_line.split("\t", 1)
                            tr_line = npc_id + "\t" + "_".join(name.split())
                    errs = validate_line(fn, idx, th_line, tr_line, lang)
                    all_errors.extend(errs)
                    out_lines.append(tr_line)
                else:
                    # Keep comments/structural lines ASCII-safe for EN/ZH so encodings never fail
                    if th_line.strip().startswith("//"):
                        try:
                            th_line.encode(enc, errors="strict")
                            out_lines.append(th_line)
                        except UnicodeEncodeError:
                            # npcsp.msg: the client parses the NPC number out of "//13 name"
                            m = NPCSP_ID_RE.match(th_line) if fn == "npcsp.msg" else None
                            out_lines.append(m.group(0) + "npc" if m else "//")
                    else:
                        out_lines.append(th_line)

            if len(out_lines) != len(th_lines):
                all_errors.append(f"{fn} [{lang}] line count mismatch: {len(out_lines)} != {len(th_lines)}")

            all_errors.extend(check_client_limits(fn, out_lines, lang, enc))

            if not all_errors:
                payload = ("\r\n".join(out_lines) + ("\r\n" if raw_th.endswith(b"\r\n") else "")).encode(enc, errors="strict")
                with open(out_path, "wb") as f:
                    f.write(payload)
                out_count += 1

    if all_errors:
        print(f"VALIDATION FAILED: {len(all_errors)} errors")
        for err in all_errors[:60]:
            print("  ERROR:", err)
        if len(all_errors) > 60:
            print(f"  ... ({len(all_errors) - 60} more errors)")
        sys.exit(1)

    print(f"LANG_PACKS_BUILT: {out_count}/18 VALIDATED PASS (0 errors)")


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser()
    ap.add_argument("--extract", action="store_true")
    ap.add_argument("--build", action="store_true")
    args = ap.parse_args()
    if args.extract:
        extract_chunks()
    elif args.build:
        build_packs()
    else:
        ap.print_help()


if __name__ == "__main__":
    main()
