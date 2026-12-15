# ตัวช่วยชุดทดลองร้านผู้เล่นออฟไลน์

โปรเจกต์ WinForms .NET 10 / Windows x64 สร้างเป็น `Nage9-Offline-Shop.exe` แบบ self-contained โดยไม่ได้รวมเกมหรือ Server ไว้ใน source นี้

- อ่าน `Nage9-Offline-Shop.json` ข้างโปรแกรม รับเฉพาะ HTTPS origin และ LocalPort `17001` ใช้นโยบายตรวจใบรับรองร่วมกับตัวสมัครสมาชิก
- เปิดเฉพาะ `N-Age-Play.exe 1 0` ข้างตัวช่วย ด้วย working directory เดียวกัน ตรวจ SHA256 `6a2a9ab077688cbd4c12c299e6fb4eaa353947d32547bf8173e2fe0b874d7c5a` ก่อน `Process.Start`
- เปิด TCP bridge ก่อนเริ่มเกม ปุ่มฝากร้านเปิดใช้เมื่อ Gateway ยืนยันร้าน active เท่านั้น
- เก็บ token สิทธิ์ควบคุม session ด้วย DPAPI CurrentUser และผูกกับ HTTPS endpoint **ก่อน** ส่งคำขอ detach เพื่อให้ยังปิดร้านได้หาก ACK หาย ไม่เก็บ SQL/game password และไม่บันทึก token ลง log
- ปิดเฉพาะ Process ที่ตัวช่วยเปิด หลัง detached ACK หรือ own-session status ยืนยัน detached สำหรับคำขอที่ผู้ใช้กดไว้ ไม่ค้นหา/ฆ่าเกมอื่นด้วยชื่อหรือ PID ภายนอก
- รุ่น 0.1.1 คง socket ฝั่งเกมจนเกมที่ตัวช่วยเปิดออกจริง และรอ HTTP ยืนยันเมื่อ ACK ขาดหาย ก่อนตัดสินใจปิดเกม
- เมื่อตรวจร้านที่ปิดไปแล้ว แสดงเหตุผลจาก Gateway รุ่น 0.1.1 ด้วยข้อความไทยและรหัสที่กำหนดไว้เท่านั้น
- การปิดร้านเดิมไม่เปิดเกมใหม่อัตโนมัติ และไม่อ้างว่า SQL save เสร็จแล้ว: native BD6 อาจปลด LoginTable ก่อนบันทึก inventory
- ไม่มีการเก็บร้านข้ามการ restart Gateway/Agent/Map/System และยังไม่ได้ยืนยันการซื้อขายจริงหลังปิด Client

โหมดทดสอบ UI ใช้ `IBridgeTransport`, `IGameHost`, `ITokenVault`, `IRetainedSessionService` ปลอมผ่าน constructor ของ `MainForm` จึงไม่ต้องเปิด native game หรือเครือข่าย

```powershell
dotnet build offline-shop/Companion/OfflineShop.Companion.csproj
dotnet run --project offline-shop/Companion/tests/CompanionTests.csproj -- .staging/offline-companion-ui-qa
```

ผล UI/config/vault QA: 114 checks ผ่าน และ Companion/Gateway transport ผ่าน 43 checks บน loopback การทดสอบนี้ไม่ใช่การทดสอบ gameplay หรือความสมบูรณ์ของ native persistence

Server ต้องติดตั้ง `offline-shop/MapTimeoutPatch` ด้วย: Map เดิมตัดผู้เล่นที่ไม่มีแพ็กเก็ตเกมครบ 30 วินาที แม้ Gateway ยังเก็บ TCP ไว้ แพตช์ยกเว้นเฉพาะสถานะเปิดร้าน BYTE `player+0x1A0 == 10` โดยคง timeout ของสถานะอื่นไว้
