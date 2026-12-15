"""Build the guarded native Map inactivity exception; never changes source executables."""
from pathlib import Path
import argparse
import hashlib
import json
import struct
import pefile

ROOT = Path(__file__).resolve().parent
WORKSPACE = ROOT.parents[1]
SOURCE_ROOT = WORKSPACE / 'deliverables/Nage9-WS2019-SQL2014/server-template'
ORIGINAL_SHA = 'e9722a2f8a9db5c16e7112247474b0eba81300a008affd28d4c16c7ba5e979fa'
HOOK = 0x4594AF  # After original ID/active/transfer checks, before 30-second inactivity check.
CAVE = 0x4E1000
RESUME = 0x4594B5
EPILOGUE = 0x459556

def sha(data):
    return hashlib.sha256(data).hexdigest()

def make_patch(original):
    if sha(original) != ORIGINAL_SHA:
        raise ValueError('Unrecognized original native Map SHA256')
    pe = pefile.PE(data=original)
    if pe.FILE_HEADER.Machine != 0x14C:
        raise ValueError('Unsupported PE architecture; expected x86 (0x14C)')
    if pe.OPTIONAL_HEADER.ImageBase != 0x400000:
        raise ValueError('Unexpected PE ImageBase; expected 0x400000')
    hook_offset = pe.get_offset_from_rva(HOOK - 0x400000)
    cave_offset = pe.get_offset_from_rva(CAVE - 0x400000)
    # mov edx,[ebp+8]; cmp byte [edx+1A0],10; je original_epilogue;
    # mov eax,[ebp+C]; jmp original_subtraction.
    guard = bytes.fromhex('8b550880baa00100000a0f84')
    guard += struct.pack('<i', EPILOGUE - (CAVE + 16))
    guard += bytes.fromhex('8b450ce9') + struct.pack('<i', RESUME - (CAVE + 24))
    if len(guard) != 24:
        raise ValueError('Unexpected guard payload length: ' + str(len(guard)))
    hook = b'\xE9' + struct.pack('<i', CAVE - (HOOK + 5)) + b'\x90'
    if original[hook_offset:hook_offset+6] != bytes.fromhex('8b55088b450c'):
        raise ValueError('Original bytes at HOOK offset do not match expected prologue')
    if original[cave_offset:cave_offset+24] != b'\xCC' * 24:
        raise ValueError('Expected 24 bytes of 0xCC padding at CAVE offset')
    section = pe.get_section_by_rva(CAVE - 0x400000)
    if section is None or section.Name.rstrip(b'\0') != b'.text':
        raise ValueError('CAVE RVA is not inside .text section')
    if not (section.Characteristics & 0x20000000):
        raise ValueError('.text section is not executable')
    if CAVE - 0x400000 + 24 > section.VirtualAddress + section.Misc_VirtualSize:
        raise ValueError('CAVE extends past .text virtual size')
    relocs = getattr(pe, 'DIRECTORY_ENTRY_BASERELOC', None) or []
    if any(
        (CAVE - 0x400000 <= e.rva < CAVE - 0x400000 + 24) or
        (HOOK - 0x400000 <= e.rva < HOOK - 0x400000 + 6)
        for block in relocs for e in block.entries
    ):
        raise ValueError('Base relocation overlaps HOOK or CAVE region')
    chunks = [dict(offset=hook_offset, originalHex=original[hook_offset:hook_offset+6].hex(),
                   patchedHex=hook.hex()),
              dict(offset=cave_offset, originalHex=(b'\xCC'*24).hex(), patchedHex=guard.hex())]
    patched = bytearray(original)
    for c in chunks:
        replacement = bytes.fromhex(c['patchedHex'])
        patched[c['offset']:c['offset']+len(replacement)] = replacement
    return bytes(patched), chunks

def main(source_root=SOURCE_ROOT, output_dir=ROOT):
    source_root = Path(source_root).resolve(strict=True)
    output_dir = Path(output_dir).resolve()
    if output_dir.is_relative_to(source_root):
        raise ValueError('Output directory must be outside the original game source directory')
    files = sorted((source_root / 'map').rglob('*.exe'))
    files = [p for p in files if 'map_' in p.name]
    if len(files) != 31:
        raise ValueError('Source root must contain exactly the 31 recognized original map executables under map/')
    original = files[0].read_bytes()
    for p in files:
        if sha(p.read_bytes()) != ORIGINAL_SHA:
            raise ValueError('Unrecognized or already-patched source executable: ' + str(p))
    patched, chunks = make_patch(original)
    outputs = [output_dir/'patch-manifest.json', output_dir/'candidate/map_server-state10.exe']
    source_paths = {p.resolve() for p in files}
    for path in outputs:
        resolved = path.resolve()
        if resolved in source_paths or resolved.is_relative_to(source_root):
            raise ValueError('Refusing to write an output through a link into the original source directory')
    manifest = dict(schemaVersion=1, patchId='Nage9-MapShopTimeout-state10-v1',
                    originalSha256=ORIGINAL_SHA, patchedSha256=sha(patched),
                    fileLength=len(original), hookVA=hex(HOOK), resumeVA=hex(RESUME),
                    epilogueVA=hex(EPILOGUE), caveVA=hex(CAVE), chunks=chunks,
                    mapPaths=[str(p.relative_to(source_root)) for p in files])
    (output_dir / 'candidate').mkdir(parents=True, exist_ok=True)
    (output_dir / 'patch-manifest.json').write_text(json.dumps(manifest, indent=2), encoding='utf8')
    (output_dir / 'candidate/map_server-state10.exe').write_bytes(patched)
    print(json.dumps(dict(mapsAudited=len(files), distinctOriginalSha256=1,
                         patchedSha256=sha(patched), hook=hex(HOOK), guardBytes=24)))

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source-root', type=Path, default=SOURCE_ROOT,
                        help='Original server-template/GameServer root containing map/; must be unpatched')
    parser.add_argument('--output-dir', type=Path, default=ROOT,
                        help='Build output directory outside source root; defaults to this script directory')
    args = parser.parse_args()
    main(args.source_root, args.output_dir)
