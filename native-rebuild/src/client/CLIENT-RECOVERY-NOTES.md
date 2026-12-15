# Client logic that can be built independently

This source reconstructs three small, verified logic slices from the current Client. It does not rebuild the N-age game executable, and its DLL must not replace or be injected into the game. The new API names and validation wrappers are laboratory interfaces, not recovered original declarations.

Evidence image: `N-Age-Play.exe`, SHA-256 `7d376d27349c54c5109ef9803f0a44c1e3c1b55349b49f588a8f6393f10b1630`.

| Source VA | Reconstructed behavior | Interface differences |
| --- | --- | --- |
| `00456B50` | Signed inclusive rectangle hit test; sprite origin at C0/C4, extents D8/DC, hover byte F9; mouse coordinates104/108. Extent addition wraps32. | Pure scalar function, explicit byte-buffer adapters, and an optional raw x86 method-ABI bridge. No full game class is invented. |
| `006C5940` | Sign-extends signed16-bit globals at `028DC2FC` and `028DC2FE`, adds to left/top with wrap32, then tail-jumps through `006C6A08` to Win32 SetRect. | The laboratory function takes offsets explicitly, writes a16-byte RECT value, and returns1. It does not read live absolute addresses. |
| `006C5980` | Adds240 to left; adds60 to signed original top<500, otherwise120; tail-jumps to SetRect. | Portable C-callable function writes the RECT value directly. |

The latter two helpers were injected during this workspace's widescreen work. They are not original vendor game functions. Their small machine-code sequences are recoverable, but they do not establish that the entire original UI can be rebuilt.

## Exact arithmetic and memory scope

- All reconstructed arithmetic is integer-only; these three functions perform no floating-point operations.
- Wrapping addition uses unsigned32-bit arithmetic and an explicit two's-complement bit-pattern conversion. It avoids C signed-overflow undefined behavior and out-of-range signed casts.
- The original hit test does not normalize negative dimensions. Comparisons use the wrapped endpoint values even for extreme coordinates.
- The original sprite adapter assumes valid memory. The new checked adapter rejects null or short buffers before mutation. It changes only sprite byte F9 on a valid call. Unaligned reads use explicit little-endian bytes.
- `Nage9Lab_Rect32` describes the known four-field Win32 RECT value. The helpers preserve `right` and `bottom` exactly as the original SetRect arguments; they do not calculate them from left/top or rename them width/height.
- No global pointer, asset table, class vtable, socket state, SQL setting, or live game process is accessed by these functions.

## ABI bridge

`nage9_client_original_abi_x86.c` is optional and requires the MSVC x86 target. Its raw exported entry consumes sprite in ECX and one mouse-pointer stack argument, returns the0/1 result in AL, and executes `ret4`. The C header intentionally does not pretend that this is a normal C-callable function. Exercise it using an assembly harness that establishes the observed method inputs. Never call the raw entry using its zero-argument C declaration.

All other public functions are ordinary C/cdecl functions. Define `NAGE9LAB_CLIENT_EXPORTS` when building the laboratory DLL. The header declares minimum buffer sizes and checked-API statuses.

## Verification required before claiming the slice works

The build owner should compile with C17, warnings as errors, and the Win32 target. Meaningful checks are:

1. Hit-test interior, all four inclusive edges, adjacent misses, zero and negative extents, negative coordinates, and signed32-bit endpoint wrapping.
2. Compare scalar, checked-buffer, and unchecked-buffer results; confirm only F9 changes, including clearing a previous hover value on a miss. Exercise unaligned valid byte buffers and null/short-buffer failures without writes.
3. Login offset sign extension at -32768/-1/0/32767 and signed32-bit wrapping; Character top499/500, negative top, and wrapped left/top. Check right/bottom are copied unchanged.
4. For the raw ABI entry, check ECX input, AL result, one-argument stack cleanup, and preservation of EBX/ESI/EDI/EBP. Compare against original machine-code behavior on synthetic buffers rather than launching the game.

## Representative blockers to rebuilding the whole Client

- Ghidra emits inferred C-like fragments, with undefined types, DAT globals, synthetic FUN names and duplicated local types. They are analysis output rather than compilable translation units.
- The four-method refinement already exposed missing ECX/this inputs. It repairs only selected signatures; many downstream methods and virtual-call prototypes remain unresolved.
- Original C++ class layouts, ownership, vtables, exception handling, constructors, destructors and declarations are missing. A byte-buffer view proves only the offsets actually accessed by a selected function.
- Text code represents stack arrays as scalar locals followed by overlapping stores. Compiling those declarations literally would not reconstruct the original buffers safely.
- DirectDraw/Direct3D-era rendering, Win32 resources, import glue, assets, compiler/runtime dependencies, original linker configuration and startup code must be reconstructed consistently.
- At least one large packet dispatcher has incomplete recognized switch/body coverage. A successful decompile is not proof that all switch cases or input formats were recovered.

The whole Client therefore needs substantial manual reconstruction and testing before a replacement game EXE could be claimed. This slice provides actual source that can be built and exercised independently without making that claim.
