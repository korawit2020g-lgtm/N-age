# คู่มือทดสอบตัวเกมจริงกับเซิร์ฟเวอร์ `n-age 64bit` (โซนแยก)

เอกสารนี้อธิบายการเชื่อมต่อ **N-Age 9.0 Real Client Wire Protocol** เข้ากับชุดเซิร์ฟเวอร์ `n-age 64bit` แบบแยกอิสระ โดย **ไม่แตะต้อง** เซิร์ฟเวอร์จริง (`C:\N-age\Server\*`), ฐานข้อมูลจริง (`.\NAGE`, `NageMember`), หรือ `C:\Nage9-TH\Nage9-Launcher.json`

## 1. สิ่งที่ Implement และ Verify แล้ว

1. **Legacy Client Packet Crypto (`LegacyClientCrypto`)** — Reverse-engineered ตรงจาก `login_server.exe` (`VA 0x00407E80..0x004098DB`):
   - Handshake **`0x292B`** (`66` ไบต์ ไม่เข้ารหัส): `[0x292B u16][mode u32][variant u32][shuffle u32][0x1000 u32][12 x u32 key]`
   - Envelope เข้ารหัสฝั่ง Client -> Server (`VA 0x004045E0`): `[crc: u8][enc_len: u16 LE][encrypted_payload]`
   - ครบทั้ง 4 variant (`0x10 XOR`, `0x20 ADD/SUB`, `0x40 SUB/ADD`, `0x80 MIXED`), ทั้ง 2 mode (`1-pass`, `3-pass`), ทั้งเปิด/ปิด shuffle 8-pair, และ LCG 4-lane advance
   - ทดสอบ round-trip ครบ **768** กรณี (2 modes × 4 variants × 2 shuffle × length 1..48) + ปฏิเสธ CRC ที่ถูกแก้ไข

2. **Legacy Login Server Adapter (`nage64_login_server.exe --legacy-port 16300`)**:
   - คง native protocol `--port 16001` (`0xFE10/0xFE11`) ไว้ตามเดิม
   - เพิ่ม legacy listener `--legacy-port 16300` รองรับ:
     - ส่ง `0x292B` ทันทีเมื่อเชื่อมต่อ
     - `0x2711` (`LOGIN_REQ`) -> ตรวจรหัสผ่านแบบ constant-time + `SecureZeroMemory` -> ตอบ `0x2712` (รายการตัวละคร `0x2C` ไบต์/ตัว จาก `NAGE_TEST` read-only หรือ `Test64Hero` ในโหมด offline) + `0x0009` (`0x04082401` server version) หรือ `0x2713` (error `1000`)
     - `0x000A` / `0x000B` (version check OK / mismatch)
     - `0x2714` (`NEW_CHAR`) -> ตรวจ stat rule (`>= 10`, ผลรวม `<= 55`) -> `0x2715` / `0x2716`
     - `0x2717` (`SEL_CHAR`, ช่องนับจาก 1) -> ตอบ `0x271A` (3B, เลขแมพนับจาก 1) ให้ client โหลดแมพก่อน
     - `0x0BBC` (client โหลดแมพเสร็จ) -> สร้าง 4×`u32` session key -> ส่ง `0x0BBF` (27B) แจ้ง `nage64_peer_hub.exe` + ตอบ `0x0BBD` (37B) กลับ client
     - `0x271B` (`DEL_CHAR`) -> ปฏิเสธด้วย `0x271C` (`1000`) เพื่อความปลอดภัยในโหมดทดสอบ
   - มีคำสั่งในตัว `--probe-legacy <host> <port> <user> <pass>` สำหรับจำลอง client เข้ารหัสจริงยิงเข้าทดสอบบนเครื่องใดก็ได้ (ไม่ต้องพึ่ง Python)

3. **Peer Hub Legacy Agent Gateway (`nage64_peer_hub.exe --client-port 17200`)**:
   - Reverse-engineered จาก `agent_server.exe` (`FUN_00410670`, `FUN_004114C0`, `FUN_00411530`, `FUN_00420F30`, `FUN_00421550`) — ยืนยันว่าใช้ **`LegacyClientCrypto` ตัวเดียวกับ `login_server.exe` 100%**
   - รับ `0x0BBF` จาก `nage64_login_server.exe` เก็บ pending session key (single-use) ของ `char_id`
   - เมื่อ client เชื่อม `--client-port 17200` และส่ง **`0x0BC2`** (`22B: [op u16][char_id u32][k0..k3 u32x4]`):
     - ตรวจคีย์ตรง -> ลบ token ป้องกัน replay -> ส่ง **`0x0005`** (`7B: [05 00 01][char_id u32]`) ให้ `nage64_map_server.exe` -> ตอบ **`0x0BC3`** (`66B` crypto descriptor ไม่เข้ารหัส) -> ถอดรหัสและตรวจ CRC ขาเข้า client->map ด้วย `LegacyClientCrypto::OpenEnvelope` และส่งต่อ map->client แบบไม่เข้ารหัส
     - คีย์ผิด/หมดอายุ -> ตอบ **`0x0BC4`** (`4B: [C4 0B EA 03]`)
   - คง passthrough สำหรับ native client (`0xFE01..0xFE08`) เมื่อแพ็กเก็ตแรกไม่ใช่ `0x0BC2`
   - คำสั่งทดสอบครบวงจร 3 โปรเซส: `nage64_login_server.exe --probe-full 127.0.0.1 16300 17200 test64 test64`

## 2. พอร์ตของโซนทดสอบแยก (127.0.0.1 เท่านั้น)

| Process | Port | หน้าที่ |
|---|---:|---|
| `nage64_login_server.exe` | `16001` | Native auth (`0xFE10/0xFE11`) |
| `nage64_login_server.exe` | `16300` | Legacy N-Age 9.0 client login (`0x292B` + encrypted `0x2711/0x2717`) |
| `nage64_peer_hub.exe` | `15001` | System peer (`0x0004` + 771 boot frames) |
| `nage64_peer_hub.exe` | `17001` | Agent peer (`0x0BBF` handoff + `0x0BE0/0x0BFB`) |
| `nage64_peer_hub.exe` | `17200` | Client gateway -> `nage64_map_server.exe` |
| `nage64_map_server.exe` | `17101` | Isolated map server (`NAGE_TEST`) |

## 3. วิธีรันโซนทดสอบแยก

```cmd
Start-TestZone.cmd
```

หรือรัน probe ทดสอบ handshake + encrypted login + char select:

```cmd
nage64_login_server.exe --probe-legacy 127.0.0.1 16300 test64 test64
```

## 4. เตรียมตัวเกมแยก (`Prepare-Test64Client.ps1`) และโปรไฟล์ Launcher

- `Nage9-Launcher.exe` (โปรดักชัน) ใช้ `LauncherConfig.LoadEmbedded()` เพื่อป้องกันการสลับ host ในตัวจริง จึง **ไม่แก้ไข** `C:\Nage9-TH\Nage9-Launcher.json` และไม่แก้ไขไฟล์ใดๆ ใน `C:\Nage9-TH`
- สคริปต์ [`Prepare-Test64Client.ps1`](../tools/Prepare-Test64Client.ps1) จะคัดลอก `N-Age-Play.exe` ออกมาเป็นไฟล์แยก และแพตช์เฉพาะ **7 ช่อง IPv4 ขนาด 16 ไบต์** ที่ `0x2CF514, 0x2CF524, 0x2CF534, 0x2CF544, 0x2CF554, 0x2CF564, 0x2CF574` (`140.99.98.179` -> `127.0.0.1`, ขนาดไฟล์เท่าเดิมทุกไบต์) พร้อม safety guard ปฏิเสธการเขียนลง `C:\Nage9-TH`:

```powershell
powershell -ExecutionPolicy Bypass -File n-age-64bit\tools\Prepare-Test64Client.ps1 -OutputExe C:\Nage9-Test64\N-Age-Play.test64.exe
```

- รันโซนทดสอบบนพอร์ต default ของตัวเกม (`127.0.0.1:300` login, `127.0.0.1:100` agent — bind เฉพาะ loopback ไม่เปิดออก LAN/WAN):

```cmd
Start-TestZone-LocalPorts.cmd
```

- ใช้ไฟล์ [`Nage9-Launcher.test64.json`](../dist/Nage9-Launcher.test64.json) เป็นโปรไฟล์อ้างอิงสำหรับโซนแยก `127.0.0.1:16300 -> 17200`

## 5. ข้อจำกัดที่ยังไม่ทดสอบ (ซื่อสัตย์)

- พิสูจน์ครบระดับ **encrypted TCP wire protocol 3 โปรเซส** รวมถึงโหลด `NAGE_TEST` `cid=400016` (`from_db=1`, `Lv=300`, `eq=1`, `bag=17`, `wh=4`) และสร้าง `N-Age-Play.test64.exe` ชี้ `127.0.0.1` สำเร็จแล้ว
- **ยังไม่ได้เปิดหน้าต่าง GUI ของ `N-Age-Play.test64.exe` ทดสอบล็อกอินด้วยตาจริง** — ขั้นต่อไปคือรัน `Start-TestZone-LocalPorts.cmd` แล้วเปิด `N-Age-Play.test64.exe 1 0` เพื่อจับ/ยืนยันโครงสร้างไบต์ของ `0x2C` (รายการตัวละครหน้าเลือกตัว) และแพ็กเก็ต enter-world ฝั่ง client จริงครับ

## NPC มอนสเตอร์ และเครื่องมือแก้ไข

- ข้อมูลอยู่ที่ `dist/data/world_spawns.tsv` และ `nage64_peer_hub --spawns <ไฟล์>` โหลดใหม่เองเมื่อไฟล์เปลี่ยน ถ้าไฟล์ผิดจะใช้ชุดเดิมต่อและแจ้งใน log
- แก้ไขบนแผนที่ด้วย `dist\N-Age-WorldEditor.exe` (สร้างด้วย `dotnet publish tools/world_editor/WorldEditor.csproj -c Release -o dist`) ทุกครั้งที่บันทึกจะสำรองไฟล์เดิมไว้ใน `dist/data/backups`
- ใช้ได้เฉพาะโมเดลที่ Client โหลดในแมพนั้น (`CharacterInfobyMap.tbl`) เซิร์ฟเวอร์รองรับทั้ง 31 แมพ ส่วนเครื่องมือแก้ไขวาดเฉพาะ Borbon และเก็บแถวของแมพอื่นไว้ตามเดิม
- ผู้เล่นทดสอบคนที่สองใช้บัญชีออฟไลน์ `test64b`
- ตีมอนสเตอร์ได้ (`0x291B`, `0x288C`): เลือดลด ตาย ศพหายใน 4 วินาที เกิดใหม่ใน 10 วินาที ความเสียหายยังเป็นค่าชั่วคราว 40-80 (คริติคอล x2) ทดสอบด้วย `nage64_login_server --combat --probe-full ...`
- ตัวละครทดสอบถือไม้พลอง (ไอเทม 21001) ในช่องอุปกรณ์ที่ 2 เพราะ client ไม่ยอมตีถ้าไม่มีอาวุธ ความทนทานยังไม่ลด
- คลิกร้านขายยา ร้านสะดวกซื้อ ร้านอาวุธ และร้านเสื้อผ้าเพื่อเปิดร้าน ซื้อและขายได้ (ขายคืนครึ่งราคา) รายการของอยู่ที่ `dist/data/npc_shops.tsv` ซึ่งต้องอยู่โฟลเดอร์เดียวกับไฟล์จุดเกิด ชื่อ NPC ต้องตรงกัน และราคาต้องตรงกับ `ItemDevide*.tbl` ของ client เพราะ client แสดงราคาจากตารางของตัวเอง
- จุดเกิด ร้าน และไอเทม (`items.tsv`) มาจากตารางจริง `NpcPos` `npcinfo` `StoreItem` `iteminfo` ดึงใหม่ด้วย `tools\Export-WorldTables.ps1` ซึ่งเขียนทับไฟล์ทั้งสามใน `dist\data` จึงทับสิ่งที่แก้ด้วยเครื่องมือด้วย
- ถ้า NPC ชื่อเดียวกันขายของต่างกันในบางแมพ ร้านของแมพนั้นใช้ชื่อ `ชื่อ@เลขแมพ`
- ประเภทร้าน (role) เป็นตัวกำหนดว่าแท็บ "ขายไอเทม" แสดงของชนิดใด: 10 หรือ 7 = อาวุธ, 3 = เสื้อผ้า, 1 หรือ 6 = อาหาร, 8 = ยา ถ้าใส่ role ไม่ตรงชนิด ร้านยังซื้อได้ แต่ขายของชนิดนั้นคืนไม่ได้
- ยาทั้งหมดในร้านขายยาขายคืนไม่ได้ เพราะตารางไอเทมของ client ไม่อนุญาต ไม่ใช่ข้อผิดพลาดของเซิร์ฟเวอร์
- ถ้ายืนห่าง NPC ราว 5.0 ถึง 5.9 หน่วย หน้าต่างร้านจะเปิดแล้วปิดเองทันที เพราะ client ตรวจระยะตอนเปิดกับตอนเปิดค้างไว้ไม่เหมือนกัน ให้เดินเข้าใกล้อีกนิด
- ย้ายของในกระเป๋า ใส่และถอดอุปกรณ์ สลับของที่ถืออยู่กับของที่ใส่ (`0x2914`) และกินของได้ ตัวละครทดสอบเริ่มด้วยเงิน 1,000,000 ในโหมดออฟไลน์เงินและของอยู่ในหน่วยความจำของ peer_hub จึงหายเมื่อปิดเซิร์ฟเวอร์
- client นับของที่กองเกิน 9 ชิ้นไม่ตรงหลังใช้ (ไม่ลดจำนวนบนจอ) จนกว่าจะเข้าเกมใหม่ เซิร์ฟเวอร์นับถูกต้อง
- ทดสอบร้านด้วย `nage64_login_server --shop --probe-full ...`
- ยังไม่มี EXP ดรอป มอนสเตอร์ตีกลับ ธนาคาร ซ่อมของ ซื้อแบบลัง ช่องลัด และทิ้งของลงพื้น

## ตัวละครจากฐานข้อมูล

- เปิดด้วย `dist\Start-TestZone-DB.cmd` ใช้ฐานข้อมูล `NAGE_TEST` บน `.\SQLEXPRESS` ของเครื่องนี้เท่านั้น โค้ดไม่ยอมต่อฐานข้อมูลชื่ออื่น และถ้าต่อไม่ได้เซิร์ฟเวอร์จะไม่เปิด แทนที่จะใช้ตัวละครจำลองเงียบๆ
- `test64` และ `test64b` เป็นบัญชีว่างหมายเลข 199001 และ 199002 ต้องสร้างตัวละครในเกมก่อน สร้างและลบตัวละครได้จริง
- เงิน ของในกระเป๋า ของที่ใส่ และของที่ถืออยู่ บันทึกก่อนตอบ client ทุกครั้งที่เปลี่ยน ตำแหน่งบันทึกทุก 30 วินาที ตอนออกจากเกม และตอนปิดเซิร์ฟเวอร์ ถ้าบันทึกไม่ได้จะลองใหม่เองทุกวินาที
- ล็อกอินตัวละครเดิมซ้ำ คนที่เข้าก่อนจะหลุด และคนใหม่ได้สถานะล่าสุด
- หมายเลขไอเทมใหม่มาจากตาราง `Nage64Serial` ที่เซิร์ฟเวอร์สร้างเอง เริ่มที่ 2147483648 จึงไม่ซ้ำกับของเดิม
- HP, SP, EXP และเลเวลยังไม่เปลี่ยนระหว่างเล่น จึงเก็บค่าเดิมไว้
- ตรวจว่าของไม่หายเมื่อเซิร์ฟเวอร์ถูกปิดกลางคันด้วย `tools\Test-Persistence.ps1`
