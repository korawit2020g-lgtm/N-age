# ปุ่มสมัครสมาชิกจากหน้าเข้าเกม

สถานะ: ตรวจตำแหน่งปุ่มและเตรียมเครื่องมือสร้างสำเนา Client แล้ว ยังไม่ได้เปลี่ยนไฟล์ Client ที่ส่งมอบ และยังไม่ได้ทดสอบสมัครบัญชีจากเกมจริง

Client รุ่นที่รองรับเท่านั้น:

- `deliverables/Nage9-TH/Nage9-TH/N-Age-Play.exe`
- ขนาด 47,157,760 ไบต์
- SHA256 `7d376d27349c54c5109ef9803f0a44c1e3c1b55349b49f588a8f6393f10b1630`

## หลักฐานจาก Client

ปุ่มสมัครสมาชิกเดิมเรียก `WinExec` เพื่อเปิด Internet Explorer พร้อมเว็บไซต์เดิม ไม่ได้เรียก `ShellExecute` ตัวจัดการหน้า Login อยู่ที่ VA `005450B0` ใน `client/decompiled/c/functions-0012.c` ของชุด Recovered Source

ฟังก์ชันเริ่มหน้า Login ที่ VA `00542CC0` กำหนดปุ่มสมัครสมาชิกเป็นวัตถุ `this+1A58` และกรอบ `this+1B18` พิกัดเดิม 800×600 คือ x=349, y=259, กว้าง=91, สูง=26 การจัดกึ่งกลางสำหรับจอกว้างเป็นส่วนที่แก้ก่อนหน้านี้ เครื่องมือสมัครสมาชิกนี้ไม่เปลี่ยนกรอบหรือตำแหน่งคลิก

| ตำแหน่ง | หลักฐาน |
| --- | --- |
| VA `005452F6` ถึง `00545312` | ตรวจคลิกวัตถุปุ่ม `this+1A58` |
| VA `00545314` ถึง `0054536A` | สร้างคำสั่งแล้วเรียกโปรแกรมสำหรับสมัครสมาชิก |
| VA `00545364`, offset `00145364` | ไบต์เดิม `FF 15 08 64 6C 00` เรียก IAT `WinExec` |
| IAT `006C6408` | `KERNEL32.DLL!WinExec` |
| IAT `006C6614` | `KERNEL32.DLL!GetModuleFileNameA` |
| VA `006CD588` | `C:/Program Files/Internet Explorer/Iexplore.exe` ใช้ร่วมกับปุ่มเว็บไซต์ |
| VA `006CD5B8` | เว็บไซต์เดิม `http://www.jr-nage.com` |
| VA `00545449` | `WinExec` ของปุ่มเว็บไซต์อีกปุ่ม ต้องคงไว้ |

คำสั่งเดิมมีสองแขนงตามค่า `A67A38` โดย string ที่ `006CD554` มี NUL นำหน้า เครื่องมือเปลี่ยนเฉพาะจุดเรียกของปุ่มสมัครสมาชิก จึงครอบคลุมทั้งสองแขนงและไม่เปลี่ยน string ที่ปุ่มเว็บไซต์ใช้ร่วมกัน

## วิธีเปลี่ยนที่เตรียมไว้

`Patch-Signup-Button.py` เปลี่ยนจุดเรียก 6 ไบต์ที่ VA `00545364` ให้เรียกโค้ดใหม่ 136 ไบต์ในพื้นที่ศูนย์ที่ตรวจไว้ VA `006C5B00` โปรแกรมยังมีขนาดเท่าเดิม ไม่เพิ่ม section/import ไม่เปลี่ยนข้อมูล Login/เครือข่ายของเกม

โค้ดใหม่นำตำแหน่ง EXE ที่กำลังทำงานจาก `GetModuleFileNameA(NULL)` แล้วเปิดโปรแกรมข้างกันด้วยคำสั่งแบบมีเครื่องหมายคำพูด:

```text
"<โฟลเดอร์ Client>\Nage9-Register.exe"
```

ไม่อาศัย working directory หรือการค้นหา EXE ผ่าน PATH เมื่ออ่านพาธไม่สำเร็จหรือถูกตัดเพราะยาวเกินบัฟเฟอร์ จะไม่เปิดคำสั่งเดิม โปรแกรมสมัครสมาชิกต้องอ่าน config ของตนจากโฟลเดอร์ EXE เช่นกัน

`Nage9-Register.exe` และ API สมัครสมาชิกเป็นอีกส่วนที่ต้องจัดเตรียมและทดสอบ การทดสอบของเครื่องมือนี้ไม่ได้ยืนยันว่าบัญชีถูกสร้างบน Server แล้ว Client ไม่ควรมีรหัสผ่าน SQL หรือบัญชีผู้ดูแล

## คำสั่งสำหรับผู้จัดทำชุดไฟล์

ตรวจอย่างเดียว เป็นค่าเริ่มต้น:

```powershell
python registration/Client/Patch-Signup-Button.py --report registration/Client/signup-button-evidence.json
```

สร้างสำเนาใหม่ในพื้นที่ staging หลังจัดเตรียม helper แล้ว:

```powershell
python registration/Client/Patch-Signup-Button.py --mode build --output .staging/signup-client/N-Age-Play.exe --report .staging/signup-client/patch-report.json
```

ไฟล์ปลายทางต้องยังไม่มีอยู่ เครื่องมือไม่เขียนทับไฟล์ต้นฉบับและไม่เปิดโปรแกรมเกม SHA ของ Client หลังแพตช์ที่คำนวณได้คือ `9ae24e65def43c2d1d0f6fafe3dc692b70c5213891afb85aa0e6ee97db2791ba`

คืนสำเนาที่แพตช์ให้เป็นไบต์เดิม โดยตรวจ hash และเนื้อหาแพตช์ครบก่อน:

```powershell
python registration/Client/Patch-Signup-Button.py --mode restore --input .staging/signup-client/N-Age-Play.exe --output .staging/signup-client/N-Age-Play-restored.exe
```

## ผลตรวจและข้อจำกัด

`Test-Signup-Patch.py` ใช้ Unicorn จำลองเฉพาะ call-site และโค้ดใหม่ โดยแทน Win32 API ด้วยฟังก์ชันทดสอบ ไม่มีการเปิดเกมหรือโปรแกรมอื่น ผล `signup-patch-qa.json` ผ่าน 24 checks ครอบคลุมพาธที่มีช่องว่าง, UNC, ตำแหน่งโฟลเดอร์ราก, พาธยาว, API ล้มเหลว, ค่า error ของ WinExec, stack, registers, จำกัดการเปลี่ยนสองช่วง, ย้อนคืนได้ตรงไบต์เดิม และป้องกันพาธรายงานเขียนทับไบนารีต้นฉบับ/ปลายทาง

Client เดิมเป็น PE32 x86 แบบ fixed image base ไม่มี relocation directory และไม่มี ASLR การแพตช์นี้ใช้ฐานและ imports เดิม ต้องใช้กับ hash ที่ระบุเท่านั้น API พาธแบบ ANSI ของเกมยังมีข้อจำกัดกับชื่อโฟลเดอร์ที่แทนด้วย code page ของเครื่องไม่ได้ ต้องทดสอบการคลิกจริงพร้อม helper/API ก่อนส่งให้ผู้เล่น
