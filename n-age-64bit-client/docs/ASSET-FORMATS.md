# N-Age 9.0 Client Asset Format Specification

Verified read-only against `C:\Nage9-Test64\` (`2027-01-02`). All multi-byte integers and IEEE-754 floats are little-endian unless noted otherwise.

---

## Summary of Real Asset Verification (`C:\Nage9-Test64\`)

| Asset Type | Total Files | Parsed / Verified | Skipped | Parse Errors | Notes |
| :--- | ---: | ---: | ---: | ---: | :--- |
| String `.tbl` (root) | 7 | 7 | 0 | 0 | `BinFileList`, `CharacterData`, `CharacterInfobyMap`, `espcesact`, `esppesact`, `LookList`, `WeaponSkinList` |
| `ItemTable/*.tbl` | 88 | 88 | 0 | 0 | `ITCnt.tbl` (`27277`), `TblFileNameCount.tbl` (`84`), `TblFileNameList.tbl` (`336B`), 85 × `ItemDevide*.tbl` (`27,283` records) |
| `.MAP` Terrain | 34 | 34 | 0 | 0 | `0x134 + w * h * 192` exact byte match on all 34 maps |
| `.fif` Field / Floor | 38 | 38 | 0 | 0 | 35 Legacy path-headed + 3 `CDFF` (`cv_f03.fif`, `cv_f04.fif`, `twallb3.fif`) |
| `.ntb` Textures | 2,213 | 2,213 | 0 | 0 | 69 × 8bpp, 2,141 × 24bpp, 3 × 32bpp |
| `.ntt` Textures | 1,130 | 1,130 | 0 | 0 | 1,121 × 32bpp (4B/px), 6 × 24bpp (4B/px RGBA), 3 × 24bpp (3B/px RGB) |
| `.bin` Meshes & Non-Mesh | 2,049 | 2,043 | 6 | 0 | Mesh dirs: `map/` (774), `char/` (62), `itme/` (2), `item/` (1,205); 6 non-mesh files skipped |

---

## 1. String Table Files (`.tbl` — Root Directory)

Applies to the 7 root string tables:
`BinFileList.tbl`, `CharacterData.tbl`, `CharacterInfobyMap.tbl`, `espcesact.tbl`, `esppesact.tbl`, `LookList.tbl`, `WeaponSkinList.tbl`.

- **Header (`8 bytes`)**:
  - `+0x00` `int32 cols`
  - `+0x04` `int32 rows` (number of **data** rows; row `0` in the file is the column header row)
- **Body**:
  - Total cells = `cols * (rows + 1)` in row-major order.
  - Each cell:
    - `uint8 len`
    - `uint8 encoded[len]`
  - **Decoding rule**: `decoded[i] = static_cast<uint8_t>(encoded[i] - 0x64)` (wrapping modulo 256). Decoded bytes are CP949/EUC-KR or ASCII text.

Example (`WeaponSkinList.tbl`): `cols = 3, rows = 8` -> `27` cells (`191 bytes` total), header row `ViewID | ItemID | SkinName`.

---

## 2. Item Tables (`ItemTable/*.tbl`)

`ItemTable/` uses a distinct binary layout (NOT `-0x64` encoded string cells):

- **`ITCnt.tbl` (`4 bytes`)**: `uint32 total_item_count` (`27277`).
- **`TblFileNameCount.tbl` (`4 bytes`)**: `uint32 file_count` (`84`).
- **`TblFileNameList.tbl` (`336 bytes`)**: `84 × uint32` item-category IDs (`file_count * 4`).
- **`ItemDevide<N>.tbl` (85 files)**:
  - Packed array of fixed **`376`-byte** item records (`file_size % 376 == 0`, `file_size > 0`).
  - Record count = `file_size / 376` (e.g. `ItemDevide102.tbl` = `7,520B` = `20` records; `ItemDevide103.tbl` = `187,624B` = `499` records).
  - Across all 85 `ItemDevide*.tbl` files: `27,283` records total.

---

## 3. Terrain Map Files (`.MAP`)

- **Header (`0x134 = 308 bytes`)**:
  - `+0x00..0x7F` (`128 bytes`): map metadata/padding (zeroed in inspected maps)
  - `+0x80` `uint16 width` (tile columns, e.g. `110` for `borbon.MAP`)
  - `+0x82` `uint16 height` (tile rows, e.g. `90` for `borbon.MAP`)
  - `+0x84` `float tile_size` (world units per tile, e.g. `8.0f`)
  - `+0x88` `float` secondary scale / tile_size copy
  - `+0x8C..0x133`: remaining header block
- **Tile Geometry (`width * height * 144 bytes`, starting at `0x134`)**:
  - Each tile has `6` vertices (2 triangles) × `24` bytes = `144` bytes:
    - `+0x00` `float nx, ny, nz` (surface normal)
    - `+0x0C` `uint32 pad`
    - `+0x10` `float u, v` (texture coordinates)
- **Tile Attributes (`width * height * 48 bytes`, starting at `0x134 + width * height * 144`)**:
  - `48` bytes per tile (walkability flags, height/collision attributes, texture/layer indices).
- **Exact size formula**:
  $$\text{file\_size} = \text{0x134} + \text{width} \times \text{height} \times 192$$
  Verified with `0` mismatches across all `34` `.MAP` files in `C:\Nage9-Test64\map\`.

---

## 4. Field / Floor Collision Files (`.fif`)

Two verified format variants exist in `C:\Nage9-Test64\map\`:

1. **Legacy Path-Headed Variant (35 files)**:
   - `+0x00..0x7F` (`128 bytes`): null-terminated source path string (some tools/older exports zero-pad or occupy up to `260` bytes; real `C:\Nage9-Test64\map\*.fif` place `count_a` at `+0x80` = `128`).
   - `+0x80` `uint32 count_a`
   - `+0x84` `count_a × 32`-byte entity/area placement records (`[u8 flag][3B pad][7 × float/u32]`).
   - Followed by floor polygon (`56B` per triangle) and spatial-grid sections through EOF.
2. **`CDFF` Compressed/Structured Variant (3 files: `cv_f03.fif`, `cv_f04.fif`, `twallb3.fif`)**:
   - `+0x00..0x03`: 4-byte ASCII magic `"CDFF"` (`0x46464443` LE).
   - `+0x04` `uint32 field_a` (e.g. `0x00040000` / `0x00080000`).
   - `+0x08` `uint32 field_b` (e.g. `0x1000000C`).
   - `+0x0C..EOF`: structured/packed field payload.

---

## 5. Texture Files (`.ntb` & `.ntt`)

Both `.ntb` and `.ntt` share the same **6-byte header**:
- `+0x00` `uint8 flag`
- `+0x01` `uint16 width`
- `+0x03` `uint16 height`
- `+0x05` `uint8 bpp`

### `.ntb` Layout (2,213 files verified, 0 errors)
- `bpp == 8` (69 files): `6 + 1024 (256 × 4B BGRA palette) + width * height` bytes.
- `bpp == 24` (2,141 files): `6 + width * height * 3` bytes (BGR24 pixel rows).
- `bpp == 32` (3 files): `6 + width * height * 4` bytes (BGRA32 pixel rows).

### `.ntt` Layout (1,130 files verified, 0 errors)
- `bpp == 32` (1,121 files): `6 + width * height * 4` bytes. **Byte order verified against `spring01.tga` vs `spring01.ntt`**: pixels are stored in **`ABGR`** (`[A, B, G, R]`, alpha first!), NOT `BGRA`. (`ParseNttFile` swizzles to `BGRA32` for D3D11.)
- `bpp == 24` (9 files):
  - `6` files store `32`-bit `ABGR` payload (`6 + width * height * 4` bytes) despite `bpp == 24` in header.
  - `3` files store `24`-bit `BGR` payload (`6 + width * height * 3` bytes).

---

## 7. World Placement Files (`.bif` & `.imp`)

Verified on Central City (`borbon`):
- **`map/bif/<map>.bif` (`BULIDING_INFORMATION`)**:
  - `+0x00` `int32 version` (`200`)
  - `+0x04..+0x21`: `"BULIDING_INFORMATION\0..."`
  - `+0x22` `int32 count` (`169` for `borbon.bif`)
  - `+0x26..`: `count × 82B` (`[uint16 id][char eif_name[80]]`; exact size `0x26 + count * 82`).
- **`map/imp/<map>.imp` (`IMPORT_INFORMATION`)**:
  - Plain-text CSV: line 1 = version (`200`), line 2 = `IMPORT_INFORMATION`, lines 3+ = `index, x, y, z, rot_y_rad, building_id, ...` (`2,438` placements for `borbon.imp`).
- **`map/eif/*.eif` (`EDIT_INFORMATION`)**: Exact binary layout verified on **84/84** `borbon.bif` `.eif` files (**2,302/2,303** non-empty nodes):
  - `+0x00` `int32 version` (`200`), `+0x04..+0x13` `"EDIT_INFORMATION"`
  - `+0x50` `int32 mat_count`, `+0x54` `int32 node_count`
  - `+0x5C..`: `mat_count × 0x14C` material entries (`+0x04` texture filename `char[256]`, `+0x104` diffuse `RGBA` floats, `+0x114` ambient `RGBA`, `+0x124` specular `RGBA`)
  - Each node has a variable-length header (commonly `0xF4` for node 0 and `0xF8` for nodes 1..N-1) ending with `16 × 0xCD` (VC6 debug pad), immediately followed by the mesh block:
    - `+0x00` `u32 nv`, `+0x04` `u32 nf`, `+0x08` `u32 nf_uv` (`== nf`), `+0x0C` `u32 mat_id`, `+0x10` `u32 group_count` (`u1 >= 1`)
    - `+0x14`: `u32 group_face_counts[u1]` + `u32 face_group[nf]`
    - `i_off = blk + 0x14 + 4 * u1 + 4 * nf`: `u16 idx[3 * nf]`
    - `p_off = i_off + 6 * nf`: `float pos[3 * nv]` (N-Age Z-up → D3D11 Y-up swap `y, z`)
    - `n_off = p_off + 12 * nv`: `float norm[3 * nv]`
    - `uv_off = n_off + 12 * nv`: `float uv[2 * nv]`
    - `tail = uv_off + 8 * nv`: `4 * nv` bytes (`0x7A7A7A7A` uninitialized diffuse color)
  - Dummy nodes with `nv == 0 || nf == 0` (e.g. `_030b00.eif` node 0) are skipped.
  - **Texture sources**: `map/eif/source/` (`1,163` `.bmp`, `268` `.tga`, `115` `.ntb`, `27` `.ntt`) and `map/obj/source/` (`316` `.bmp`, `141` `.tga`, `52` `.ntb`, `33` `.ntt`). `LoadMeshTextures` searches `.ntb`, `.ntt`, `.bmp`, and `.tga` across sibling/shared `source/` directories. Blank placeholder material names (e.g. `".bmp"`, `".tga"`) render with a neutral tinted glass/concrete shade.

---

## 6. Mesh & Non-Mesh `.bin` Files

### Non-Mesh `.bin` Files (6 files, skipped by mesh parser)
- `data.bin` (`12B` config/flag)
- `nagesys.bin` (`4B` system flag)
- `char/filter.bin` (`4,000B` chat/name filter table)
- `char/nfilter.bin` (`4,000B` extended filter table)
- `char/rj.bin` (`0B` empty placeholder)
- `char/skell.bin` (`12B` skeleton config)

### Mesh `.bin` Files (2,043 files verified across `map/`, `char/`, `itme/`, `item/`, 0 errors)
- **Header (`16 bytes`)**:
  - `+0x00` `int32 submesh_count` (verified range `1..4095`)
  - `+0x04` `int32 part_or_frame_count` (verified range `0..65535`)
  - `+0x08` `int32 reserved`
  - `+0x0C` `int32 version` (`> 0`)
- **Observed valid `version` values in `C:\Nage9-Test64\`**:
  `6`, `8`, `13`, `17`, `18`, `21`, `23`, `31`, `37`, `41`, `51`, `61`, `81`, `93`, `101` (1,955 files), `105`, `108`, `128`, `1001`, `3001`, `3096`, `3117`, `3201`, `3301`.

### Multi-Material / Legacy `.bin` Geometry Block (`v13`, `v17`, `v18`, `v41`, multi-mat `v101`)
Verified on `73/85` `borbon.bif` `.bin` props (raising loaded Central City `unique_meshes` from `118` → **`156`**, `placed_instances` from `1,522` → **`2,108`**):
- Material table may begin at `+0x48` with `0x144` or `0x14C` stride (when `+0x44` holds sub-material count `> 1`).
- Mesh block header: `[u32 nv1][u32 nf][u32 nv2][u32 nf2 == nf][u32 gc (1..64)][u32 grps[gc] (sum == nf)][pad 0/4/8B]`
- Immediately followed by `D3DVERTEX[nv1]`, `D3DVERTEX[nv2]`, `u32 idx[3 * nf]`.

---

## 8. Character / NPC / Monster Mesh Files (`char/*.mes`, `.phy`, `.hel`)

Verified across `CharacterData.tbl` (`212` entries) and `11` unique live NPC/monster models in Central City (`1.44m–2.28m`):
- **`.phy` descriptor (plain text)**: lists `<HelperName>` (`.hel`), `<HighQualityMesh>` (`<Face>`/`<Body>` `.mes` files). Note the original file typo **`<MideumQualityMesh>`** (and lowercase `<lowQualityMesh>`) — stop parsing high-LOD meshes upon reaching either tag or `<SuitableTexture>`.
- **`.hel` skeleton & animation**:
  - `+0x00` `u32 bone_count`, `+0x04` `u32 global_frames`
  - Bone `0` (`lowertorso`) starts at `0x2C`, bone stride = `280 + bframes * 92` (root bone carries extra `12 * bframes` root-motion track).
  - Subsequent bones (`1..N-1`) use stride = `280 + bframes * 80` (`bframes` at `+0x44`, local parent-relative 4×4 matrix at `+0x48`, `name[16]` at `+0x00`, `parent[16]` at `+0x10`).
  - World rest-pose matrix: `M_world[b] = M_local[b] * M_world[parent[b]]`.
  - **Keyframe matrices (`frame_mats`)**: located at `(bone_end - 16) - bframes * 64 + f * 64` (4×4 row-major rotation matrices; keep `rest_local[12..14]` for parent-relative bone offsets). `n00100h.sqb` holds `211 × 28B` animation sequence ranges (`start_frame`, `end_frame`).
- **`.mes` mesh (`4,128` files)**:
  - Header (`0x20` bytes): `u32 nv, u32 nf, u32 n2, u32 nf2, u32 u1, u32 n3, u32 u2, u32 u3`
  - `v1` at `0x20` (`nv × 32B` bone-local `D3DVERTEX`), `v2` at `0x20 + nv * 32` (`n2 × 32B` with clean `[0..1]` UVs), `idx` at `0x20 + (nv + n2) * 32` (`u32[3 * nf]`, referencing `0..nv-1`).
  - **Material texture**: scanned case-insensitively near EOF (`.bmp`/`.BMP`/`.tga`/`.TGA`/`.ntb`/`.ntt`), resolved in `char/source/`.
  - **Exact bone indices**: `u32 bone_ids[nv]` ending exactly at `tex_start - 8`. Transforming `v1[i]` pos/norm by `M_world[bone_ids[i]]` while keeping clean `[0..1]` UVs from `v2[i]` recovers **100% full-body head-to-toe characters** with zero missing legs/hands (`0.000m` error vs non-zero `v2` vertices).
- **Mapping**: `CharacterData.tbl` row `model + 1` maps `0x0BE5` byte `12` (`model`) → `{phy_name, hel_name}`.

---

## 9. Live Client-to-Server Commands (`n-age-64bit-client`)

Verified wire formats matching `n-age-64bit`:
- **Walk** (`0x28C2`, `14B`): `[op u16][0 u16][x*20 u16][z*20 u16][tx*20 u16][tz*20 u16][0 u16]`
- **Stop** (`0x0BF5`, `7B`): `[op u16][dir u8][x*20 u16][z*20 u16]`
- **Local Chat** (`0x0BF9`, `3+N B`): C2S `[op u16][len u8][text]`; S2C `[op u16][id u32][len u8][text]`
- **Attack** (`0x291B`, `19B`): `[op u16][target_id u32][act_no u16][0 u32][0 u32][0 u16][0 u8]`
  - S2C `0x291C` (`26B`): `u32 rem_hp` at `+17`, `u8 critical` at `+25`; `0x291D` (`11B`): miss.
- **Built-in Launcher**: `nage64_client.exe --ui <dir>` opens a native Win32 Login & Character Select form before launching the live D3D11 window.
