# Nage9: โครงการกู้โค้ดส่วนย่อยที่ build ได้

**ยังไม่ได้ build Client/Server ทั้งเกมกลับจาก source** โครงการนี้สร้าง EXE/DLL ใหม่จาก C ที่ตรวจพฤติกรรมของส่วนย่อยแล้ว พร้อมตัวทดสอบ และเตรียมกติกา **ดรอปไอเท็ม ×2** ตามที่ขอ ผลดิบ 33,542 function entries ในชุด Recovered-Source ยังต้องกู้ types/globals/classes/ABI และ link configuration อีกมากก่อนใช้ build เกมทั้งชุด

ไฟล์ใน `build/win32-Release` เป็นโปรแกรมและ DLL ของโครงการทดลองนี้ **ห้ามเปลี่ยนชื่อเป็น INetwork.dll หรือเอาไปทับ EXE/DLL ของเกม** เพราะยังไม่ได้สร้าง COM interfaces, class layout และ runtime ทั้งโมดูลให้เข้ากัน

## ดรอปไอเท็ม ×2

Server ใช้ `NAGE.dbo.NpcDrop.prob` สร้างคะแนนสะสม แล้ว Map เลือกด้วยค่าที่หารเอาเศษด้วย **10,000,000** ตรวจจาก machine code แล้ว การเปลี่ยนตารางที่ Server อ่านจึงเป็นช่องทางนำกติกานี้ไปใช้ได้ โดยยังไม่ต้องแทน engine ด้วย DLL ทดลอง

เริ่มจาก `drop-x2/Export-Drop-Scope.cmd` บน Server เพื่อส่งออกรายงานอ่านอย่างเดียว แล้วใช้รายการ NPC ปกติที่ตรวจแล้วกำหนดขอบเขตใน SQL กลุ่มที่ใช้ร่วมกับ NPC นอกขอบเขตหรือบอสที่อ้างจาก `BossQuest` ต้องถูกป้องกัน ค่า `Normal_YN` อย่างเดียวไม่ใช่หลักฐานเพียงพอว่าเป็นมอนสเตอร์ปกติในเงื่อนไขดรอป จึงยังไม่ได้กรอกรายการ NPC ให้จากการเดา

คู่มือและ SQL ใน `drop-x2/` มีขั้น preview, apply พร้อม backup และ rollback คงน้ำหนักกลุ่มเงิน IDs `45000..45499`, `minMoney`, `maxMoney` และ `gop` ไว้ ตรวจเพดานกลุ่มและจำนวน entries ก่อนแก้ หากกลุ่มใดไม่ผ่านจะไม่ตัดคะแนนทิ้งเพื่อบังคับให้ผ่าน ต้องตรวจข้อมูลกลุ่มนั้นก่อน

ยังไม่มีการรันสคริปต์กับ Server จริง และยังไม่ได้ทดสอบผลดรอปในเกมออนไลน์ ค่าที่แสดงใน `Nage9.DropPreview.exe` เป็น nominal weights สำหรับตรวจนโยบาย ไม่ใช่รายงานข้อมูลสดจากฐานข้อมูลของคุณ

## แก้ source และ build

1. เปิด source ใน `src/client` หรือ `src/server` ด้วย editor ที่ต้องการ
2. ดับเบิลคลิก `Build.cmd` หรือเปิด PowerShell จากโฟลเดอร์นี้แล้วรัน:

   ```powershell
   .\scripts\Build.ps1
   ```

3. อ่าน `build/win32-Release/test-results.txt` และ `build-report.json` หลัง build ผ่าน ชุดที่เตรียมไว้นี้ทั้ง Release และ Debug ผ่าน **3,108 จุดตรวจ ชุดละ 0 failures** รวม fixtures เทียบ opcode เดิมและข้อกำหนดของนโยบายใหม่

ต้องมี Visual Studio C++ x86 build tools และ Windows SDK เครื่องนี้มีพร้อมแล้ว สคริปต์หา compiler ผ่าน `vswhere` และใช้ `vcvarsall x64_x86` ตั้ง environment เฉพาะ process นี้ ไม่ดาวน์โหลด/ติดตั้งเครื่องมือเพิ่ม

ตัวเลือก `-Configuration Debug` สร้างผลใน `build/win32-Debug` ใช้ `/MT`, warnings เป็น errors และสร้าง PDB สำหรับ debug ของโค้ดใหม่ ไม่ใช่ PDB ต้นฉบับเกม หากเครื่องอื่นมี VS ในที่ต่างไป ระบุ `-VisualStudioPath '<โฟลเดอร์ Visual Studio>'`

## ผล build ที่มีจริง

| ไฟล์ | ส่วนที่สร้างคืน |
| --- | --- |
| `Nage9.ClientLogic.dll` | Hit test ของ sprite และตัวช่วยจัดตำแหน่ง Login/เลือกตัวละคร มี bridge x86 ECX/AL/RET4 สำหรับทดสอบ ABI |
| `Nage9.ServerLogic.dll` | ตัวแยก packet, RNG และแกนเลือกไอเท็มดรอป รวม API นโยบาย ×2 ที่เขียนเพิ่ม |
| `Nage9.NativeTests.exe` | เรียก DLL ที่ build จริง เทียบกับ fixtures จาก opcode เดิมและทดสอบขอบเขต/ข้อผิดพลาด |
| `Nage9.DropPreview.exe` | ตัวอย่าง EXE ที่เรียกโค้ดนโยบาย ×2 เพื่อ preview กลุ่มตัวอย่างแบบ offline |

ตัวอย่าง preview จากข้อมูลสมมติ:

```powershell
.\build\win32-Release\Nage9.DropPreview.exe 1000:100000 2000:50000 45000:10000
```

เลขหลัง `:` คือน้ำหนักก่อนคูณของแต่ละ entry ในกลุ่มเดียว ผลจะแสดงน้ำหนักไอเท็มปกติเป็น 200000/100000 และคงกลุ่มเงิน 10000 ไม่อ่านหรือเขียน SQL, เกม หรือ registry

## หลักฐานการตรวจ

- `tests/*oracle.json` เก็บ expected results จากการ emulation เฉพาะคำสั่งเดิมด้วยข้อมูลสังเคราะห์ ไม่ได้เปิดเกม EXE/DLL
- `tools/create_client_geometry_oracle.py` และ scripts ใต้ `src/server` สร้าง fixtures จากไบนารีที่ตรง hash ต้องใช้ Python + pefile + Unicorn เฉพาะเมื่อจะสร้าง oracle ใหม่ การ build ปกติใช้ fixtures/header ที่ให้มาได้เลย
- Source comments และบันทึกใต้ `src/client` / `src/server` ระบุ VA, hash, input/output ที่ตรวจแล้ว และสิ่งที่ตั้งชื่อ/ออกแบบ API ใหม่
- `evidence/FULL-REBUILD-BLOCKERS-TH.md` และ `evidence/compiler-probes/` เก็บข้อผิดพลาดจริงจากการลองคอมไพล์ C ที่ถอดทั้งโมดูล

API ของ DLL ใหม่นี้ใช้ host structs ที่ระบุไว้ใน headers ไม่ใช่โครงสร้าง class ของ engine เดิม การทดสอบไม่ได้พิสูจน์ว่าใช้แทน Client/Server ทั้งเกมได้ และไม่ได้ทดสอบระบบ SQL/socket/DirectDraw/Direct3D ของเกมทั้งชุด

## งานที่ยังเหลือก่อน build เกมทั้งชุด

ต้องกู้ declarations และ definitions ให้เชื่อมกันจริง, global/data/vtables, class/interface layouts, initialization/resource/link settings, calling conventions และส่วนที่ถอดไม่ครบ จากนั้นจึงทดสอบแต่ละโมดูลกับ protocol/DB/rendering จริง ยังไม่มี `.sln` หรือคำสั่งที่ build `N-Age-Play.exe`, `map_server.exe`, `system_server.exe` และ DLL เดิมทั้งชุดได้จาก source นี้

การแก้ C ในโครงการนี้เปลี่ยนเฉพาะผล build ของโครงการทดลอง ส่วนกติกา ×2 ที่จะใช้กับ Server เดิมอยู่ในชุด SQL แยก มีขั้นตรวจและย้อนกลับ ไม่ได้โหลด DLL ใหม่นี้เข้าเกมให้อัตโนมัติ
