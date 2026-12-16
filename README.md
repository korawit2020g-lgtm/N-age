# N-age 9.0 Tools & Server Suite

ชุดเครื่องมือและซอร์สโค้ดสำหรับบริหารจัดการและพัฒนาเพิ่มเติมสำหรับเซิร์ฟเวอร์ **N-age 9.0** (Windows Server / SQL Server)

## โครงสร้างโปรเจ็ค

| โฟลเดอร์ | รายละเอียด | เอกสารหลัก |
| --- | --- | --- |
| `web-admin/` | เว็บแอดมินและ HTTPS API (.NET 10) สำหรับสมัครไอดี จัดการบัญชี/ตัวละคร และระบบ audit | [web-admin/README.txt](web-admin/README.txt) |
| `gm-tool/` | โปรแกรม GMTool 3.3 ภาษาไทย (WinForms / SQL Direct & API) จัดการตัวละคร ไอเท็ม สกิล จุดเกิดมอนสเตอร์ ร้าน NPC และแพตช์ Client | [gm-tool/README.txt](gm-tool/README.txt) |
| `registration/` | แบบฟอร์มสมัครสมาชิกฝั่งผู้เล่น (`Nage9-Register`) เชื่อมผ่าน HTTPS API พร้อมชุดแพตช์ปุ่มสมัครใน Client และสคริปต์ส่งออก config | [registration/Player/README-TH.md](registration/Player/README-TH.md) |
| `offline-shop/` | ระบบทดลองร้านค้าออฟไลน์ (`Gateway`, `Companion`, `ClientPatch`, `MapTimeoutPatch`, `SoakTests`, `TransportTests`) | [offline-shop/README-TH.txt](offline-shop/README-TH.txt) |
| `launcher/` | ตัวเปิดเกมผู้เล่น `Nage9-Launcher` (.NET 10 WinForms) เช็กสถานะเซิร์ฟสด ตรวจไฟล์ SHA-256 และรองรับ Auto-Patch | [launcher/Nage9-Launcher.json](launcher/Nage9-Launcher.json) |
| `ops/` | ชุดดูแลระบบบน VM: Auto-Backup SQL + `RESTORE VERIFYONLY`, Watchdog Auto-Heal และสคริปต์ตรวจรีเซ็ตข้อมูลทดสอบ | [ops/README-TH.md](ops/README-TH.md) |
| `native-rebuild/` | โครงการ rebuild โค้ดส่วนย่อยภาษา C (`ClientLogic`, `ServerLogic`, `NativeTests`, `DropPreview`) และชุด SQL นโยบายดรอปไอเท็ม ×2 (`drop-x2/`) | [native-rebuild/README-TH.md](native-rebuild/README-TH.md) |

## ข้อกำหนดเบื้องต้นในการ Build

- **.NET 10 SDK** (สำหรับ `web-admin`, `gm-tool`, `registration`, `offline-shop`)
- **Visual Studio C++ x86 Build Tools + Windows SDK** (สำหรับ `native-rebuild`)
- **Python 3.9+** และ `pefile` (สำหรับสคริปต์แพตช์/ตรวจสอบบางส่วนใน `offline-shop` และ `native-rebuild`)

## หมายเหตุด้านความปลอดภัย

- โฟลเดอร์ `deliverables/`, ไฟล์ build (`bin/`, `obj/`, `build/`), ไฟล์ไบนารี/แพ็กเกจ (`.exe`, `.dll`, `.zip`, `.rar`), ใบรับรอง/กุญแจส่วนตัว (`.pfx`, `.key`, `.pem`) และ `GMToolConfig.json` ถูกกันไว้ใน `.gitignore` ไม่ถูกอัปโหลดขึ้น Git
- ห้าม commit ไฟล์ private key, ไฟล์ backup ฐานข้อมูล หรือรหัสผ่านจริงขึ้น repository
