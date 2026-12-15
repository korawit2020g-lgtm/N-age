# Reconstructed Server item-drop kernel

This is a new standalone Lab C API. It is not a rebuilt Map server, a replacement DLL, or an ABI-compatible patch. No running server, database, original EXE, or original DLL is changed by these files.

## Native evidence

Input: `deliverables/Nage9-Ready/Server/GameServer/map/map1/[1]map_borbon.exe`.
SHA-256: `e9722a2f8a9db5c16e7112247474b0eba81300a008affd28d4c16c7ba5e979fa`.

| Component | Native address | Bytes | Body SHA-256 |
|---|---|---:|---|
| RNG method | `0042F740` | 112 | `6ca8a061bc5a2728d367af983086b99ff97efb693fca3eeb2a9ea27171ef67d0` |
| Group picker | `0042A990` | 326 | `aefeba1293c51af424fee1c14ed9294d8c7e5da3f8d2c1e06a2ee34fd42afe01` |
| Cumulative group receiver | `0042A7A0` | 390 | See original module bytes and decompiler listing |

RNG arithmetic is unsigned 32-bit, including multiplication overflow. Starting at `old`, it computes `first = old * 0x10DCD + 1`, then `next = first * 0x10DCD + 1`, and returns `(old & 0xFFFF0000) | (first >> 16)`. The stored state becomes `next`.

The picker calls the RNG once, then uses unsigned division with immediate `0x00989680` (10,000,000): `0042A9C4..0042A9CB` and `0042A9E0..0042A9E7`. This denominator is present in the instructions; it was not inferred from a database column name. It compares `roll` with unsigned cumulative thresholds at `0042AA80..0042AA84`. The first threshold **strictly greater** than the roll wins. The native item word is written at `0042AAB1`, and AL returns 1 at `0042AAB4`. No match returns AL=0 and leaves the caller's item word unchanged. The recovered Ghidra declaration incorrectly calls this method `void`.

Original groups are packed 310-byte (`0x136`) structures. Byte 0 is the item count. Up to 50 entries occupy six bytes each: a little-endian uint16 item ID, followed by an unaligned little-endian uint32 threshold. The receiver `0042A7A0` adds each raw weight to its preceding cumulative weight. Group addressing is an 8-bit one-based ID; ID 0 cannot match. The picker advances the RNG even if the group is empty or its ID is invalid. It can use either the RNG state at its `this` pointer or the state at a caller object plus `0x24F0`.

`nage9_server_drop_pick` reconstructs this selection kernel using a new host-layout structure and an explicit RNG state pointer. It accepts only nondecreasing cumulative thresholds up to 10,000,000 and at most 50 entries. Those validation/status rules are new Lab API contracts. It does not reconstruct packet receipt, NPC death handling, player lifetime, item spawning, database access, or original C++ classes.

## Confirmed normal-drop route and separate tables

System server `00434550` executes `GetNpcDrop`, reads six integer columns, validates each item through `004555E0`, then passes the item ID and the third column to `00434B70`. `00434B70` appends a packed six-byte row with a capacity of 50. The actual stored procedure/schema audit is separate from this native reconstruction.

System `00459D50` sends normal groups with packet types `0xD83` (group count), `0xD84` (groups), and `0xD85` (end). Native Map dispatcher switch entry for `0xD83` reaches `0047EC9A`, which calls the cumulative-group allocator through `0040323D`. Type `0xD84` reaches `0047ECBC`, calling `0042A7A0` through thunk `004016D1` at `0047ECD1`. This group data is stored at `00575420+8`.

The native Map gameplay caller `004608D0` reads a group byte from its first argument plus `0x160`, calls the picker at `00460A2E`, and checks AL. At `00460A69` it compares the selected item ID against `0xAFC9` (45001), then takes a separate money-creation path. Money amount calculation in `0042AB30` reads fields at group offsets `0x12D` and `0x131`; the x2 preparation code does not accept or change these fields.

The group byte is specifically `npcinfo.norm_drop`: `GetNpcInfoAll` column 32 is copied by System `00431D80` into byte `+0xA4` of its 200-byte NPC row, the System sender maps that byte to NPC-template `+0x47`, and Map spawn code maps template `+0x47` to runtime NPC `+0x160`. Column 33 `spec_drop` follows adjacent bytes `+0xA5` / `+0x48` / `+0x161`. Column 35 `Normal_YN` reaches template `+0x4A`; its name alone is not proof of a normal-monster classifier in this drop branch.

Boss groups use packet types `0xED6/0xED7/0xED8` and a separate raw-group receiver `0042A6D0`, writing at `00575420+0x10`. Its third SQL field is `maxTerm`, so this reconstruction provides **no basis for multiplying BossDrop or RoundDrop columns by two**. Boss/Round logic is outside this change.

## Normal-monster-only scope

The native death dispatcher at `00460608` loads manager `00570D50`, calls `00466DD0` (returns its `+8` field), and compares this ID to the runtime NPC `+0x154` field. Equal IDs take special method `0040E7B0`; other IDs take the normal picker through `004608D0`. This branch does not check `Normal_YN`.

The manager ID comes from `BossQuest.npcpropid`. System's BossQuest SQL query reads that as its first column; `00461854` reads field 0 from the resulting row and `00461857` writes it into packet `+2`. Constructor `00463580` labels the packet `0xED5`. Map's native opcode switch sends `0xED5` to `0046F24B`, which calls `0040D300`; at `0040D340..0040D343` it copies packet `+2` into manager `+8`. This proves the BossQuest ID relationship without guessing a class name from a symbol.

Leaving the BossDrop table unchanged is therefore insufficient to prove that every entity described as a boss is unaffected by NpcDrop edits. At minimum, protect all `npcinfo.propid` values referenced by `BossQuest.npcpropid` and all normal-drop groups referenced by those NPCs, including shared groups. A stronger normal-monsters-only promise requires a reviewed NPC allowlist and rejection/exclusion of any group shared with a non-allowlisted NPC. The C builder has no entity table or classification input and cannot enforce that scope itself. It must not be deployed as if it did.

## Cached loading

System `004B5280` constructs the global drop manager at `DAT_005B22AC` and calls its loader `004594D0` through thunk `00402B94` at `004B5BA9`. This is the only statically found direct call site for that loader. The loader reads SQL rows into heap-backed groups, and `00459D50` later serializes those cached groups for Map. No polling or supported hot-reload command was established in this audit. Consequently, changing SQL rows alone is not evidence that running Map processes now use new weights. A planned game-process reload/restart and receipt verification is needed; this does not require restarting the SQL Server service. This package does not perform either action.

## New x2 preparation policy

`nage9_server_drop_prepare_x2` doubles each ordinary item weight, preserves original order, and emits cumulative thresholds. IDs 45000..45499 (item class 90 by integer division by 500) retain their weight. This is a conservative new policy based on the System loader's class-90 metadata branch. It is not a claim that every ID in that range takes the specific Map money branch for ID 45001.

The whole proposed group is preflighted. If its proposed sum exceeds 10,000,000, the API returns `NAGE9_DROP_WEIGHT_OVERFLOW` and writes no output entries. It never clips or rescales weights. Groups already over 50% ordinary-item nominal weight can therefore require a separate, explicit design decision before a valid x2 configuration exists. No such decision or live change is made here. The denominator describes native roll units; the RNG and modulo operation are retained exactly rather than replaced by a claim of a perfectly uniform independent draw.

## Verification and limits

`drop_oracle.py` reads the verified original bytes and emulates only the RNG and picker with synthetic buffers in Unicorn. It also emulates the actual three-byte success path of the imported Microsoft CRT `_chkesp` routine. It does not load a native DLL, execute the game, contact SQL, or open a socket.

`tests/server-drop-oracle.json` contains 20 native RNG vectors and 68 native picker vectors, covering zero/full/equal thresholds, no match, 50 entries, both native state-source branches, wraparound seeds, and deterministic randomized groups. Twelve separately labelled x2-policy cases cover class boundaries, exact capacity, count limits, and overflow rejection. The policy cases are not claimed as original-game oracle results. The actual x86 Lab DLLs passed the DLL-linked oracle/guard checks in both Release and Debug; the complete Lab harness reports 3,108 checks and zero failures in each configuration. These are bounded reconstruction tests, not a running-game or player-login test.

Oracle regeneration requires Python with `pefile` and `unicorn`. The original input files are read only. For a relocated Lab copy, pass explicit paths:

```text
python src/server/drop_oracle.py --source "C:\path\to\[1]map_borbon.exe" --crt "C:\path\to\MSVCRTD.DLL" --output tests/server-drop-oracle.json
python src/server/framing_oracle.py --source "C:\path\to\INetwork.dll" --output tests/server-framing-oracle.json
```

Each generator requires the verified original SHA-256. It will reject a different input rather than report vectors for an unreviewed build.

Whole-game rebuild blockers remain: inferred types and C++ object ownership, original packet/database contracts, compiler/runtime machinery, assembly/exception handling, and unrecovered or ambiguous functions. These small native slices do not remove those blockers.
