# โครงสร้าง Binary Codec ของ `NAGE.dbo.CharInfo` และแผนจับคู่ Legacy Gameplay

เอกสารนี้อ้างอิงตรงจาก `web-admin/PackedCodec.cs` และไบต์จริงของตัวละครทดสอบ `cid=400016` (`Lv=300`) ในฐานข้อมูลแยก **`NAGE_TEST`**

## 1. โครงสร้างสล็อตไอเท็ม (60 ไบต์ต่อช่อง)

| คอลัมน์ | ขนาดรวม | จำนวนช่อง |
| :--- | :---: | :---: |
| `hitem_` (Hand) | `60 B` | `1` ช่อง |
| `eitem_` (Equip) | `540 B` | `9` ช่อง |
| `iitem_` (Inventory) | `1,080 B` | `18` ช่อง |
| `titem_` (Warehouse) | `720 B` | `12` ช่อง |

| Offset | ชนิด | ฟิลด์ | หมายเหตุ |
| :---: | :--- | :--- | :--- |
| `+0..1` | `uint16 LE` | `item_id` | `0` = ช่องว่าง |
| `+2..5` | `uint32 LE` | `serial` | หมายเลขไอเท็มเฉพาะ |
| `+8..9` | `uint16 LE` | `durability` | ความทนทานปัจจุบัน |
| `+56..57` | `uint16 LE` | `count` | จำนวนซ้อน (0 ถือเป็น 1) |
| `+58..59` | `uint16 LE` | `max_durability` | ค่าสูงสุด |
| `+6..7`, `+10..55` | raw | *(reserved/flags)* | คงไว้ **lossless** ตอนเขียนกลับใน `EncodeLegacyItemSlot()` |

## 2. โครงสร้างบัฟ (`8` ช่องจริงใน `CharInfo`)

| คอลัมน์ | ขนาด | รูปแบบ | ตัวอย่างจริง (`cid=400016`) |
| :--- | :---: | :--- | :--- |
| `b_skill` | `8 B` | `uint8[8]` `skill_no` | `0, 0, ...` |
| `b_att` | `8 B` | `uint8[8]` `skill_type` | `2, 1, ...` |
| `b_effect` | `8 B` | `uint8[8]` `effect` | `10, 11, ...` |
| `b_value` | `32 B` | `float32 LE[8]` `value` | `10.0f, 10.0f, ...` |
| `b_spd` | `32 B` | `int32 LE[8]` `remain_ms` | `714000 ms, 717156 ms, ...` |

## 3. ตารางจับคู่ Legacy Opcodes ที่ยืนยันแล้ว (สำหรับระยะเชื่อมต่อ Client จริง)

- **Economy / Money:** `0x0C35` (deposit), `0x0C36` (withdraw), `0x0C3E` (buy item), `0x0C51` (buy fitem reject), `0x0C54` (sell fitem)
- **Portal / Warp:** `0x0C7E`, `0x0C7F`, `0x0C80`, `0x0C86`, `0x0D28`, `0x0D2B`, `0x0D2D`
- **Union / Store:** `0x0D6C` (union weapon store), `0x0E27` (union azit), `0x0E5A` (union battle)
- **Startup Handshake & Tables:** `0x0004`, `0x0CB2 -> 0x0BE0`, `0x0005`, `0x0006`, `0x0BFB`, `0x0EF0 + 0x0D5B×758 + 0x0EF1`, `0x0D5C`, `0x0D83..85`, `0x0E1A`, `0x0E85`, `0x0F62`
- **Native `n-age 64bit` Gameplay (`0xFE01..0xFE08`):** Move/AOI, AttackBoss + party EXP + drop `0x0C0A`, Gun Buff `0x2898`, Upgrade `+0..+10+`, Party, Atomic Trade (64-bit), Guild, Chat AOI
