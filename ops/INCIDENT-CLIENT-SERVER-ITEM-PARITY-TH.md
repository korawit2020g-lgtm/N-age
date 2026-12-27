# รายงานปัญหาและแนวทางป้องกัน: ข้อมูลไอเท็ม Client ↔ Server ไม่ตรงกัน (`CItemInfo` Parity)

**วันที่บันทึก:** 2026-12-27  
**สภาพแวดล้อม:** เซิร์ฟเวอร์จริง `AFK-98-179` (`140.99.98.179`, DB `NAGE.dbo.iteminfo`) ↔ Client (`N-Age-Play.exe`, `N-Age-Play.normal-192.exe`)

---

## 1. สาเหตุหลักของปัญหาสัตว์เลี้ยง (`13406–13409`)

1. ในการเปิดระบบสัตว์เลี้ยงประจำสาย (`13406` สือก่านตัง, `13407` ปีศาจน้อย, `13408` ดาวดวงน้อย, `13409` สุ่ยติงตัง) รอบก่อนหน้า เราอัปเดตเฉพาะข้อมูลฝั่ง **SQL** (`item_part=6`, `catag=0`, `need_skill=100`, `Item_Sheet='Item08'`, `New_File_Name=517`, ชื่อไทย) และซิงก์เฉพาะอาร์เรย์ **stat** ลง EXE ผ่าน `ops/Sync-ClientItemStats.py`
2. แต่ **structural arrays** ใน `N-Age-Play.exe` ยังค้างโครงสร้างเดิมของ **`104LevelGun+1`**:
   - ชื่อ (`0x006FCF9C`): `104LevelGun+1`
   - ชีตไอคอน (`0x007AF220`): `Item04` ช่อง `(6,8)` (จึงไม่แสดงไอคอนสัตว์เลี้ยง)
   - ช่องสวมใส่ (`0x008CEED8`): `item_part=3` (มือขวา/อาวุธ) แทน `6` (ช่องพิเศษ)
   - ประเภท (`0x008CA5C0`): `catag=25` (ปืน) แทน `0`
   - ทักษะที่ต้องการ (`0x008AA61C`): `need_skill=7` (สายปืน) แทน `100`
   - ไฟล์โมเดล (`0x0078A968`): `507` (`W_316`) แทน `517` (`E_096`)
3. ส่งผลให้ผู้เล่นสายหมัด/สายอื่นเห็นสัตว์เลี้ยงเป็นชื่อ **`104LevelGun+1`**, ไอคอนว่าง, และลากใส่ช่องพิเศษไม่ได้

---

## 2. แผนที่ Virtual Address ของ `CItemInfo` ที่ยืนยันแล้ว (เทียบ 18,709 แถวกับ SQL)

> **ข้อควรระวังสำคัญ (พบจากการขยายผล):** ก่อนหน้านี้สลับความหมายระหว่าง `+0x14A` กับ `+0x15C` ไว้ — ตารางด้านล่างคือค่าที่ยืนยันตรงกับฐานข้อมูลและ Tooltip ในเกมแล้ว:

| Field | Offset | Virtual Address | ชนิดข้อมูล | หมายเหตุ |
| :--- | :--- | :--- | :--- | :--- |
| `ItemName` | - | `0x006FCF9C` | `char[31]` | CP874 (ห้ามเกิน 30 ไบต์ + null) |
| `Item_Sheet` | - | `0x007AF220` | `char[31]` | ASCII; ไคลเอนต์มีเฉพาะ `item00.ntt`–`item18.ntt` |
| `NewFileIdx` | `+0x2C` | `0x0078A968` | `uint32` | ดัชนีโมเดล 3D (`517` = `E_096`) |
| `Inven_X` | `+0x54` | `0x0083CBEC` | `uint32` | พิกัดคอลัมน์ไอคอน 1-based |
| `Inven_Y` | `+0x58` | `0x0084F048` | `uint32` | พิกัดแถวไอคอน 1-based |
| `for_char` | `+0x6A` | `0x0088A674` | `uint8` | `5`=ใส่ได้ทุกเพศ, `6`=ชาย, `7`=หญิง |
| `need_skill` | `+0x84` | `0x008AA61C` | `uint32` | `0`=หมัด, `2`=ดาบ, `6`=ESP, `7`=ปืน, `>=100`=ทั่วไป/ชุด |
| `catag` | `+0x9B` | `0x008CA5C0` | `uint8` | ประเภทอาวุธ (`20`=Wand, `25`=Gun, `0`=ชุด/พิเศษ) |
| `item_part` | `+0x9C` | `0x008CEED8` | `uint8` | ช่องสวมใส่ (`1`=หน้า, `2`=เสื้อ, `3`=มือขวา, `4`=นาฬิกา, `5`=กางเกง, `6`=พิเศษ, `8`=รองเท้า, `9`=หมวก) |
| **`bCreate_Upgrade`** | **`+0x14A`** | **`0x009EEBBC`** | `uint8` | **ธงแสดงข้อความ `"อัปเกรดได้"`** (ไม่ใช่ `hero_flag`!) |
| `upgrade_grade` | `+0x14E` | `0x009F34D4` | `uint8` | ระดับตีบวก (`0` = ไม่ตีบวก, `1..7` = `+1..+7`) |
| **`hero_flag`** | **`+0x15C`** | **`0x00A5C5F4`** | `uint8` | **ธง `"สำหรับฮีโร่"`** (ไม่ใช่ `bCreate_Upgrade`!) |

*หลักฐานยืนยัน:* `13406` SQL `(hero_flag=1, upgrade_flag=1, bCreate_Upgrade=0)` ต้องได้ EXE `(+0x14A=0, +0x14E=0, +0x15C=1)`; `60846 (Hades+6)` SQL `bCreate_Upgrade=1` ได้ `+0x15C=1, +0x14E=6`; `33006` (`DesertFCTop`) มี `hero_flag=0` → `+0x15C=0`.

---

## 3. ผลตรวจขยายผลทั้งเกม (561 ไอเท็มที่ได้จริงจาก 14 แหล่ง)

ตรวจครอบคลุม `BossDrop`, `NpcDrop`, `RoundDrop`, `SnowBall`, `StoreItem`, `giftitem`, `proditem`, `MallItems`, `CraftRecipes`, `Missions`, `LevelRewards`, `TopupTiers`, `RedeemCodes` พบปัญหาสำคัญและแก้ไขพร้อมกันทั้ง SQL และ Client:

### ก. อาวุธที่ค่า `catag` / `need_skill` ฝั่ง SQL เพี้ยน (ใส่ไม่ได้ / สเตตัสเป็น 0) — 180 แถว
| ช่วง ItemID | ชื่อไอเท็ม | แหล่งที่ได้จริง | บัคเดิมใน SQL | การแก้ไข |
| :--- | :--- | :--- | :--- | :--- |
| `13551–13580` | `OriharconWand+4/+5/+6` | `giftitem` (`13551`) | `catag=13 (Sword)`, `need_skill=2 (Brandish)`, `Item20.ntt` ไม่มีใน Client | แก้เป็น Wand (`catag=20`, `need_skill=6`, `Item04 (2,8)`, `nf=483`), สเตตัสครบ `+4..+6` |
| `13581–13610` | `SoulWand+4/+5/+6` | `giftitem` (`13581`) | `catag=13 (Sword)`, `need_skill=2 (Brandish)`, `Item20.ntt` ไม่มีใน Client | แก้เป็น Wand (`catag=20`, `need_skill=6`, `Item04 (3,3)`, `nf=484`), สเตตัสครบ `+4..+6` |
| `13791–13820` | `131levelWand+4/+5/+6` | `NpcDrop`, `BossDrop`, `giftitem` | `catag=1 (Fist)`, `need_skill=0 (Martial)`, `attack=0` | แก้เป็น Hero Wand (`catag=20`, `need_skill=6`, `attack=300`, `Item04 (4,4)`, `nf=491`) + คัดลอกสกิล ESP จาก `13761–13790` |
| `14121–14150` | `118LevelGun+4/+5/+6` | `NpcDrop`, `BossDrop` | `catag=13`, `need_skill=2`, `attack=0` | แก้เป็น Hero Gun สายยิง (`catag=25`, `need_skill=7`, `attack=300`, `sp3/sp6 = 14/18/24`, `Item04 (7,4)`, `nf=509`) |
| `14151–14180` | `125LevelGun+4/+5/+6` | `NpcDrop`, `BossDrop` | `catag=13`, `need_skill=2`, `attack=0` | แก้เป็น Hero Gun สายบัพอาวุธปืน+เร็ว (`sp7/sp8/sp9 = 12/17/22`, `sp12 = 6/9/13`, `Item04 (7,5)`, `nf=510`) |
| `14181–14210` | `126LevelGun+4/+5/+6` | `NpcDrop`, `BossDrop`, `giftitem` | `catag=13`, `need_skill=2`, `attack=0` | แก้เป็น Hero Gun สายบัพโจมตี-ป้องกัน (`sp14/sp16/sp9 = 12/17/22`, `Item04 (7,6)`, `nf=511`) |

### ข. ไอเท็มขยะในกล่องของขวัญ (`giftitem`) — 1 แถว
- `36007`: ใน Client เป็น `<ไม่มี>` (`item_part=0`, ไม่มีไอคอน) — ลบออกจาก `dbo.giftitem` (สำรองไว้ใน `NageOps_Backup_GiftItem_Parity_20261227`)

### ค. ชุดสายตีบวก (`UpgradeInfo`) พัง — 123 แถว
| ช่วง ItemID | ชื่อไอเท็ม | บัคเดิมใน SQL | การแก้ไข |
| :--- | :--- | :--- | :--- |
| `57360`, `24961–24990` | `TerraPick-Up+3..+6` | `item_part=6`, req `10000` | แก้เป็น `item_part=1`, `need_str=162`, `need_dex=162`, `Item02 (5,2)`, `nf=19` |
| `54930`, `25041–25070` | `Largon Pick-Up+3..+6` | `item_part=6`, req `10000` | แก้เป็น `item_part=1`, `need_str=112`, `need_dex=113`, `Item02 (4,3)`, `nf=15` |
| `36068`, `55131–55160`, `25241–25270` | `Giga Helmet` + `+1..+6` | `item_part=4` (Watch), req `24000/10000` | แก้เป็น `item_part=9` (Helmet), `need_str=143`, `need_dex=142`, `Item02 (3,7)` |

### ง. ธง `13406–13409` และแฟชั่นทหาร 6 ชิ้น (`33006–33009`, `36075–36076`)
- `13406–13409`: แก้ SQL `upgrade_flag=0, bAddClass=0` (คง `hero_flag=1`) และแก้ EXE ให้ `0x00A5C5F4=1` (`hero_flag`), `0x009EEBBC=0` (`bCreate_Upgrade`), `0x009F34D4=0`
- `33006–33009`, `36075–36076`: ยืนยัน `0x00A5C5F4=0` (`hero_flag=0`) และ `0x009EEBBC=0` (`bCreate_Upgrade=0`)

### จ. จุดที่สคริปต์ Audit ตรวจพบเพิ่มเติมรอบ 2 (แก้ไขแล้วทั้งหมด — สำรองที่ `NageOps_Backup_ItemInfo_Parity2_20261227`)
- **กุญแจรถ/ไอเท็มกิจกรรม `41506` (`InfinityKey`, `SnowBall`) และ `41518`:** SQL เดิมตั้งค่า `need_dex=4000, need_esp=4000` (`41518` = `10000/10000`) ทั้งที่กุญแจรถคันอื่นทั้งหมดเป็น `0` → แก้เป็น `0` ทั้งหมดและซิงก์ลงทั้ง 2 Client EXE
- **ชุดดรอป 20 ชิ้น (`15951, 15971, 16161, 16181, 16941, 16961, 17091, 17181, 17201, 17961, 17981, 18111, 18201, 18221, 18921, 19011, 19031, 19131, 19221, 19241`):** ฝั่ง SQL ชี้ชีตเก่า `item19.ntt`/`item20.ntt` ที่ไม่มีใน Client → ปรับ `Item_Sheet`, `Inven_X`, `Inven_Y` ใน SQL ให้ตรงกับพิกัดที่ใช้งานได้จริง (`Item02`/`Item04`/`Item06`) ใน `N-Age-Play.exe` (ทำให้ทั้งในเกมและไอคอนบนเว็บทำงานตรงกัน)

---

## 4. ข้อจำกัดด้านไฟล์ Texture (`.ntt`) ฝั่ง Client
- โฟลเดอร์ `C:\Nage9-TH\item\` มีไฟล์ `item00.ntt` ถึง `item18.ntt` เท่านั้น (ไม่มี `item19.ntt` / `item20.ntt`)
- ไอเท็มใดๆ ที่แก้ไข `Item_Sheet` ฝั่ง SQL ต้องชี้ไปยังชีตที่มีอยู่จริงและตรงกับ `N-Age-Play.exe`

---

## 5. เช็กลิสต์บังคับก่อนปล่อยแพทช์ครั้งถัดไป

1. รันสคริปต์ตรวจ parity ทั้งเกม **ทุกครั้ง** หลังแก้ไข `iteminfo`, `giftitem`, `NpcDrop`, `BossDrop`, `StoreItem`, `MallItems`, หรือ `N-Age-Play.exe`:
   ```powershell
   python ops/Audit-ClientServerItemParity.py `
     --struct-csv <sql_struct.csv> `
     --drop-ids <nage_drop_ids.txt> `
     --web-items <obtainable_sources.txt> `
     --exe deliverables\Nage9-VM-192.168.1.13\Web-Registration\patches\files\N-Age-Play.exe `
     --item-dir C:\Nage9-TH\item
   ```
   ต้องได้ **Exit code `0`** (`0` ปัญหาร้ายแรง) ก่อนสร้างแพทช์
2. หลังอัปเดต SQL ให้ซิงก์ EXE ผ่าน `ops/Sync-ClientItemStats.py` และตรวจซ้ำด้วย `--verify-only` ต้องได้ `0` จุดต่าง
3. สร้าง `manifest.json` แบบ **UTF-8 NO BOM** (`firstByte == 0x7B`) และห้ามมีไฟล์ `.json` ใน `files[]` หรือ ZIP ผู้เล่น
4. หากรันรีสตาร์ท GameServer บน `AFK-98-179` **ห้าม** สตาร์ทใน SSH Session 0 เด็ดขาด — ต้องรันผ่าน Interactive Scheduled Task ใน RDP Session 2 เพื่อบูตครบ `67/67`
