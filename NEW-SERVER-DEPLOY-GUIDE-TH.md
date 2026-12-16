# คู่มือติดตั้ง N-age 9.0 บนเครื่อง Server ใหม่ (ชุดแก้บั๊ค 2026-12-15)

คู่มือนี้เรียงขั้นตอนการนำแพ็กเกจใน `deliverables\` (ซึ่ง build ใหม่จากโค้ดที่แก้บั๊คครบแล้ว) ไปติดตั้งบน **Windows Server 2019 + SQL Server 2014 SP3 (instance `.\NAGE`)** เครื่องใหม่

---

## เวอร์ชันโปรแกรมที่เตรียมไว้แล้วใน `deliverables\`

| แพ็กเกจ | เวอร์ชัน | ไฟล์หลัก | SHA256 |
| --- | --- | --- | --- |
| `Nage9-WebAdmin` / `Nage9-Player-Registration-v1` | `2.2.1.0` | `Nage9WebAdmin.exe` | `20ba9755061409a1ef5c0187d215b60120f0f86a9fce1b7f31b3a82072cc22b1` |
| `Nage9-GMTool-3.3` | `3.3.1.0` | `Nage9-GMTool.exe` / `GMToolConfig.exe` | `d159459c136ee075b814dc7768a3dd1924f4f70d3eca0fdaae7e6359bc443137` |
| `Nage9-Player-Registration-v1` | `1.0.1.0` | `Nage9-Register.exe` | `b939586238fa3835d9338eebb93aab618341c722613ffa5de89b58e75c5084a3` |
| `Nage9-Offline-Shop-Lab` / `Nage9-OfflineShop-Fix-v2` | `0.1.2.0` | `NageOfflineShopGateway.exe` | `d478b94cf57df75729225289226556e0ba0c66e1ac7d9d14fead97db1dc0f5b3` |
| `Nage9-Offline-Shop-Lab` / `Nage9-OfflineShop-Fix-v2` | `0.1.2.0` | `Nage9-Offline-Shop.exe` | `7fba60e6af8037de2f7854e6574b174067d61e976518a5e57676dabb4f0b95b8` |

---

## โฟลเดอร์ที่ต้องคัดลอกไปวางบน Server ใหม่ (`C:\N-age\`)

1. `Nage9-WS2019-SQL2014` — ชุดฐานข้อมูล SQL 2014 + `server-template` (31 map/npc)
2. `Nage9-Ready` / `Nage9-OneClick-Control-v2` — ตัวช่วยติดตั้ง/เปิด-ปิดเซิร์ฟเวอร์เกม
3. `Nage9-Player-Registration-v1\Server` — บริการเว็บสมัครสมาชิก & WebAdmin (`Nage9WebAdmin.exe` 2.2.1.0)
4. `Nage9-Offline-Shop-Lab\Server` — บริการ Offline Shop Gateway (`NageOfflineShopGateway.exe` 0.1.2.0)
5. `Nage9-OfflineShop-Fix-v2\Server` — ชุดแพตช์ `MapTimeoutFix` สำหรับแก้ Map ตัดผู้เปิดร้าน 30 วิ (ทั้ง 31 map)
6. `Nage9-Drop-X2` *(ถ้าต้องการเปิดดรอป ×2)* — สคริปต์ SQL ตรวจขอบเขต/preview/apply/rollback

> ฝั่งเครื่องแอดมิน (PC ส่วนตัว): ใช้ `deliverables\Nage9-GMTool-3.3` (`GMToolConfig.exe` + `Nage9-GMTool.exe` รุ่น 3.3.1.0)

---

## ขั้นตอนติดตั้งบนเครื่อง Server ใหม่

### ขั้นที่ 1: เตรียมฐานข้อมูล SQL 2014 (`.\NAGE`) และ Game Server
1. ติดตั้ง SQL Server 2014 SP3 instance ชื่อ `NAGE` และ restore ฐาน `NAGE` + `NageMember` ให้สถานะ `ONLINE` ตามชุด `Nage9-WS2019-SQL2014` / `Nage9-Ready`
2. ตรวจให้แน่ใจว่าโฟลเดอร์เกมอยู่ที่ `C:\N-age\Nage9-WS2019-SQL2014\Nage9-WS2019-SQL2014\server-template` (หรือจดพาธจริงไว้สำหรับส่งผ่าน `-ServerRoot` / `-GameRoot`)
3. หาก Server ใหม่ใช้ **IP ใหม่** ให้อัปเดต IP ในไฟล์ `serverlist.txt` ของ Agent/Game Server และเปิดพอร์ตไฟร์วอลล์ที่ผู้ให้บริการเครื่อง (Game ports + TCP `8443` + TCP `8444` + SQL port สำหรับ GMTool ถ้าใช้ SQL Direct)

### ขั้นที่ 2: แพตช์ Map Timeout ทั้ง 31 แผนที่ (ทำก่อนเปิดเกม)
*(กันปัญหา Map Server ตัดตัวละครที่เปิดร้านออฟไลน์เมื่อครบ 30 วินาที)*
1. ตรวจให้แน่ใจว่ายังไม่ได้สตาร์ตโปรเซสเกม N-age
2. รัน `C:\N-age\Nage9-OfflineShop-Fix-v2\Server\MapTimeoutFix\1-Audit-Maps.cmd` → ต้องขึ้น `AUDIT PASS` (Verified maps: 31)
3. คลิกขวา `2-Apply-MapTimeoutFix.cmd` → **Run as administrator** → ต้องขึ้น `Apply PASS. Changed maps: 31`
   *(หากใช้พาธเกมอื่น ให้รัน PowerShell: `.\Install-MapTimeoutFix.ps1 -Mode Apply -GameRoot '<พาธ server-template>'`)*

### ขั้นที่ 3: ติดตั้งบริการสมัครสมาชิก & WebAdmin (HTTPS พอร์ต `8443`)
เปิด PowerShell แบบ **Administrator** (ด้วย Windows account ที่เป็น `sysadmin` บน `.\NAGE`) แล้วรัน:

```powershell
& 'C:\N-age\Nage9-Player-Registration-v1\Server\scripts\Manage-Web.ps1' -Mode Setup -PublicIP '<IP จริงของ Server ใหม่>' -Port 8443
```

- ครั้งแรกโปรแกรมจะให้ตั้งชื่อและรหัส `owner` ของเว็บ (12–128 ตัวอักษร)
- สคริปต์จะตรวจ `APP-SHA256.csv`, สร้างฐาน `NageWebAdmin` (รวม `AdminSchema.sql` + `ContentSchema.sql`), ตั้งสิทธิ์เฉพาะคอลัมน์ให้ `NT SERVICE\Nage9WebAdmin`, สร้างใบรับรอง HTTPS, เปิด Firewall TCP `8443`, และสตาร์ตบริการ `Nage9WebAdmin` ให้ทันที
- ตรวจสถานะด้วย `4-Check-Web.cmd`

### ขั้นที่ 4: เปิด Game Server และติดตั้ง Offline Shop Gateway (HTTPS พอร์ต `8444`)
1. สตาร์ต N-age Game Server ตามลำดับเดิมให้ครบ 31 map/npc (เพื่อยืนยันว่า `agent_server` ฟังพอร์ตผู้เล่นจริง เช่น พอร์ต `100`)
2. เปิด PowerShell แบบ **Administrator** แล้วติดตั้ง Gateway (`0.1.2.0`):

```powershell
& 'C:\N-age\Nage9-Offline-Shop-Lab\Server\scripts\Manage-Gateway.ps1' -Mode Setup -WebRoot 'C:\N-age\Nage9-Player-Registration-v1\Server' -GameRoot 'C:\N-age\Nage9-WS2019-SQL2014\Nage9-WS2019-SQL2014\server-template' -Port 8444
```

3. เริ่มบริการ Gateway ด้วย `C:\N-age\Nage9-Offline-Shop-Lab\Server\2-Start-Gateway.cmd` (Run as Admin)
4. ตรวจด้วย `4-Check-Gateway.cmd` และลองเปิด `https://<IP Server ใหม่>:8444/health`

### ขั้นที่ 5: ส่งออกไฟล์ตั้งค่า Client (`Nage9-Register.json` และ `Nage9-Offline-Shop.json`)
คลิกขวา `C:\N-age\Nage9-Player-Registration-v1\Server\2-Export-Player-Config.cmd` → **Run as administrator**
- จะได้โฟลเดอร์ `C:\N-age\Nage9-Player-Registration-v1\Server\Player-Config\` ที่มี:
  - `Nage9-Register.json` (พร้อม IP ใหม่ + `CertificateSha256` จริง)
  - `Nage9-Offline-Shop.json` (พร้อม IP ใหม่ + `CertificateSha256` จริง; หากเปลี่ยน IP หรือแพตช์ `N-Age-Play.exe` เพิ่ม ให้ระบุ `"GameSha256": "<SHA256 ของ N-Age-Play.exe โหมดร้านออฟไลน์>"` ด้วย)
  - `Nage9-Web-Server.cer`

### ขั้นที่ 6: ทดสอบจริงด้วย 2 ไอดีทดสอบก่อนแจกผู้เล่น
1. นำ Client ทดสอบ (`Nage9-TH`) มาวางทับด้วย `Nage9-Register.exe` (1.0.1.0), `Nage9-Offline-Shop.exe` (0.1.2.0), `N-Age-Play.exe` (ตัวแพตช์ปุ่มสมัคร + redirect 17001 หาก IP เปลี่ยนต้องแพตช์ `N-Age-Play.exe` ด้วย IP ใหม่ก่อน) และ JSON ทั้ง 2 ไฟล์จากขั้นที่ 5
2. **ทดสอบสมัครสมาชิก:** กดปุ่มสมัครจากหน้าเกม → สร้างไอดีทดสอบ 2 ไอดี (ผู้ขาย / ผู้ซื้อ)
3. **ทดสอบร้านออฟไลน์:**
   - ผู้ขายเข้าเกมผ่าน `Nage9-Offline-Shop.exe` → ตั้งร้านขายของราคาถูก 1 ชิ้น
   - ผู้ซื้อเข้าเกมเดินมาดูจนเห็นร้าน
   - ผู้ขายกด **"ปิดเกมและฝากร้านบน Server"** → รอเกิน **2 นาที**
   - ผู้ซื้อออก-เข้าเกมใหม่ ตรวจว่าร้านยังอยู่ → ซื้อของ 1 ชิ้น
   - ผู้ขายกด **"ปิดร้านเดิม"** รอเซิร์ฟเวอร์บันทึก → กลับเข้าเกมตรวจของและเงินทั้ง 2 ฝั่ง
4. **ตั้งค่า GMTool 3.3.1 บนเครื่องแอดมิน:** เปิด `GMToolConfig.exe` ใส่ IP ใหม่ + พอร์ต SQL → กด `ทดสอบ SQL / ฐานข้อมูล` → บันทึก → เปิด `Nage9-GMTool.exe`

### ขั้นที่ 7 (ตัวเลือก): ปรับดรอปไอเท็ม ×2 ด้วย `Nage9-Drop-X2`
1. รัน `C:\N-age\Nage9-Drop-X2\Export-Drop-Scope.cmd` บน Server (อ่านอย่างเดียว) เพื่อส่งออกรายชื่อ NPC และ `NpcNameBytes` (Hex) พร้อมตรวจ `SERVERPROPERTY('ServerName')` จริงของเครื่อง
2. คัดรายชื่อ `@NormalNpcIds` ที่ตรวจแล้ว (เฉพาะโซนมอนสเตอร์ปกติ 15 โซน / 132 ตัว — กัน `BossQuest` 6 ตัว, กลุ่ม `6` `小BOSS`, กลุ่ม `17` `寶箱` และแถวเงิน `45001` ไว้เดิม) ใส่ใน `Preview.sql` และ `Apply.sql` → รัน `Preview.sql` จนได้ `ELIGIBLE_FOR_REVIEWED_APPLY` (`ScopeIssues = 0`, `BlockedGroups = 0`, `BlockedRows = 0`)
3. สำรองฐาน `NAGE` → หยุดเฉพาะโปรเซสเกม N-age → รัน `Apply.sql` (หรือ `2-Apply-Drop-X2.cmd` ในแพ็ก VM) → เปิดเกมใหม่เพื่อให้ `system_server` / `map_server` โหลดตารางดรอปใหม่ (ย้อนคืนได้ทุกเมื่อด้วย `Rollback.sql` + `BatchId`)

### ขั้นที่ 8: แพ็กตัวเกมสำหรับแจกผู้เล่น
- เก็บ `N-Age-Play.exe` ไว้เป็นตัวโหมดร้านออฟไลน์ (ตรงกับ `GameSha256` ใน `Nage9-Offline-Shop.json`) และเก็บ `N-Age-Play.normal-192.exe` สำหรับโหมดปกติแยกไฟล์กัน เพื่อไม่ต้องสลับไฟล์ไปมา:
  - `1-เปิดเกม-ร้านออฟไลน์.cmd` → เปิด `Nage9-Offline-Shop.exe`
  - `2-เปิดเกม-โหมดปกติ.cmd` และ `PLAY.cmd` → เปิด `N-Age-Play.normal-192.exe 1 0` โดยตรง
  - `3-สมัครสมาชิก.cmd` → เปิด `Nage9-Register.exe` โดยตรง
- ตัดไฟล์ที่ไม่เกี่ยวกับฝั่งผู้เล่นออกก่อนบีบอัด ZIP (`settings.json`, `settings.example.json`, `DeviceInfo.txt`, `verification.txt`, `WIDESCREEN-*.json`, ไฟล์สำรอง `.orig-*.exe`) และตรวจ `MANIFEST-SHA256.csv` หลังแตกไฟล์ทุกครั้ง

---

## กรณีอัปเกรด Server เดิม (ที่มี Gateway 0.1.0 หรือ 0.1.1 อยู่แล้ว)
ไม่ต้องรัน `Manage-Gateway.ps1 -Mode Setup` ใหม่:
1. วาง `deliverables\Nage9-OfflineShop-Fix-v2` ที่ `C:\N-age\Nage9-OfflineShop-Fix-v2\`
2. รัน `Server\1-Audit-Server.cmd` → ปิด N-age และ `3-Stop-Gateway.cmd` → รัน `Server\2-Apply-Server.cmd` (Run as Admin)
   *(รองรับการอัปเกรดตรงจากทั้ง 0.1.0 และ 0.1.1 → 0.1.2.0 พร้อมสำรองไฟล์เก่าอัตโนมัติ)*
