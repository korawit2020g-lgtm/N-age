# แบบฟอร์มสมัครสมาชิก Nage9

โปรแกรม `Nage9-Register.exe` เปิดแบบฟอร์มภาษาไทยแยกจากเกม เพื่อสร้างบัญชีผู้เล่นผ่าน HTTPS API ของ Server ไม่เชื่อม SQL จากเครื่องผู้เล่นและไม่ใช้บัญชีผู้ดูแล

วางสองไฟล์ข้าง `N-Age-Play.exe` ที่แพตช์ปุ่มสมัครสมาชิกแล้ว:

- `Nage9-Register.exe`
- `Nage9-Register.json`

ไฟล์ตั้งค่าเป็นข้อมูลสาธารณะ:

```json
{
  "Endpoint": "https://140.99.98.145:8443",
  "CertificateSha256": ""
}
```

`Endpoint` ต้องเป็น HTTPS ของบริการสมัครสมาชิก ไม่ใส่ `/api/register` ต่อท้าย โปรแกรมเรียก `/api/csrf` แล้วส่งแบบฟอร์มไป `/api/register` พร้อม cookie, Origin และ CSRF token เอง เมื่อมีใบรับรองที่ระบบเชื่อถือได้ให้เว้น `CertificateSha256` ว่าง หากใช้ใบรับรองเฉพาะ Server ให้ผู้ดูแลส่ง SHA256 ของใบรับรอง DER ทั้งใบเป็นเลขฐานสิบหก 64 ตัว โดยชื่อ/IP และวันหมดอายุของใบรับรองยังต้องถูกต้อง การเปลี่ยนใบรับรองต้องปรับค่า pin ให้ตรง

โปรแกรมอ่าน JSON ข้าง EXE เสมอ จึงเปิดจากปุ่มในเกมหรือเปิดด้วยตนเองได้ พาธทำงานของ launcher ไม่มีผลต่อการหาไฟล์ตั้งค่า ชื่อบัญชีใช้ A–Z, a–z, 0–9 หรือ _ จำนวน 3–15 ตัว รหัสผ่านใช้ 6–15 ตัว ภาษาอังกฤษ ตัวเลข หรือ `!@#$%^&*()_+-=.?` ตาม API เดิม ไม่มีการเขียนรหัสผ่านลงไฟล์หรือ log เมื่อสมัครสำเร็จจะล้างช่องรหัสผ่าน ให้ผู้เล่นจดจำรหัสที่ตั้งไว้แล้วกลับไปเข้าเกมเอง

เมื่อเปิดจากเกม จะหาเฉพาะหน้าต่าง `N-Age-Play.exe` หรือ `Nage.exe` ที่อยู่ในโฟลเดอร์เดียวกัน ให้ความสำคัญกับ process ที่เปิดแบบฟอร์มนี้ แบบฟอร์มจะอยู่เหนือเกมและพักการกดหน้าต่างเกมจนปิด ไม่ปิดเกมหรือกรอกรหัสผ่านเข้าเกมอัตโนมัติ หากระบุหน้าต่างเกมไม่ได้อย่างแน่นอนจะเปิดแบบฟอร์มแยกตามปกติ

## Build และตรวจสอบ

ต้องมี .NET SDK 10 บนเครื่องจัดทำ โปรแกรมที่ publish แล้วรวม runtime สำหรับ Windows x64 จึงไม่ต้องติดตั้ง .NET SDK บนเครื่องผู้เล่น

```powershell
dotnet build registration/Player/Nage9.Register.csproj -c Release
dotnet run --project registration/Player/tests/Nage9.Register.Tests.csproj -c Release -- .
dotnet publish registration/Player/Nage9.Register.csproj -c Release -o .staging/nage-register-published
```

Tests ใช้ HTTP handler และใบรับรองจำลอง ตรวจ policy การสมัคร, CSRF/Origin/payload, การปฏิเสธ error, จำกัดขนาด response, cancellation, hostname/date/pin และภาพ WinForms สามสถานะใน `.staging/nage-register-qa` โดยไม่เปิดเกมและไม่เชื่อมฐานเกมจริง ชุดนี้ผ่าน 124 checks

มีคำสั่งทดสอบกับ HTTPS API จริงบน loopback สำหรับฐานทดสอบที่ผู้ดูแลสร้างแยกไว้เท่านั้น:

```powershell
dotnet run --project registration/Player/tests/Nage9.Register.Tests.csproj -c Release -- . --https <fixture-config.json> <ชื่อบัญชีทดสอบใหม่>
```

คำสั่งนี้สร้างบัญชีทดสอบหนึ่งชื่อ แล้วตรวจว่าการสมัครชื่อเดิมถูกปฏิเสธ ไม่ให้ใช้กับฐานเกมจริง การเปิดแบบฟอร์มเหนือหน้าต่างเกมและการคลิกจากเกมจริงยังต้องตรวจเพิ่มเติมกับชุด Client/Server ที่นำไปใช้

ชุดสร้าง fixture ใหม่ทั้งชุดและลบทิ้งหลังตรวจ อยู่ที่ `gm-tool/tests/SignupIntegrationTests.cs`:

```powershell
dotnet run --project gm-tool/tests/UiQA.csproj -c Release -- . --signup-integration
```

ผล `.staging/nage-register-https-qa.json` ผ่าน 34 checks กับ HTTPS จริง, Player API client จริง, cookie/CSRF/Origin และ stored procedure สมัครสมาชิกเดิมในฐานจำลองสามฐานที่สร้างใหม่ทั้งหมดบน local SQLEXPRESS ตรวจสมัครสำเร็จหนึ่งบัญชี, ชื่อซ้ำ, ค่าอายุบัญชีเดิม 6 วัน, และการปฏิเสธ pin/CSRF/Origin ผิด ชุดทดสอบลบฐาน, ใบรับรอง CurrentUser และ private key ที่สร้างเองหลังเสร็จ ไม่ได้ทดสอบ SQL 2014 บน Server จริงและไม่ได้แก้ฐานเกมเดิม
