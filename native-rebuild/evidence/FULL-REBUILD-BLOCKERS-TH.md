# ผลลองคอมไพล์โค้ดที่ถอดกลับมา

เครื่องนี้มีเครื่องมือ C/C++ อยู่แล้ว การ build ทั้ง Client/Server ยังติดที่โค้ดและชนิดข้อมูลซึ่งต้องสร้างคืน ไม่ใช่ติดว่าไม่มี compiler

## เครื่องมือที่พบและใช้จริง

- Visual Studio 2026 Community: MSVC x86 `cl.exe` เวอร์ชัน `19.51.36260.0` (toolset `14.51.36231`) พร้อม linker และ NMake
- เตรียม environment ด้วย `C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat x64_x86`
- มี compiler เก่าเพิ่มเติม: VS2003 `13.10.3077`, VS2008 `15.00.30729.01`, VS2010 `16.00.40219.01` แต่การทดสอบด้านล่างใช้ MSVC รุ่นปัจจุบันเท่านั้น
- พบ Windows SDK `10.0.19041.0` และ `10.0.26100.0`, MFC/ATL, DirectX SDK March 2008 และ header D3D รุ่นเก่าใน Windows SDK การมี SDK เหล่านี้ไม่ได้กู้ class layout หรือ build settings เดิมให้อัตโนมัติ

## ผล syntax-only ที่เกิดขึ้นจริง

เรียก `cl /nologo /Zs /TC /diagnostics:classic` กับ `c/functions-0001.c` ของแต่ละโมดูล โดยใช้ `/FI` รวม `inferred-types.h` ของโมดูลนั้นตามเดิม ไม่แก้ header ไม่เติมฟังก์ชันปลอม และไม่ได้สั่ง link หรือรันเกม

| โมดูล | Exit code | ผลที่พบก่อนหยุด |
| --- | --- | --- |
| Client | 2 | `pointer32` / `ImageBaseOffset32` ไม่เป็นชนิด C ที่ใช้ได้; struct ที่ฝังเป็นสมาชิกยังไม่สมบูรณ์ เช่น `_FILETIME`, `_FLOATING_SAVE_AREA`, `_LIST_ENTRY`, `tagPOINT` |
| INetwork | 2 | ปัญหา `pointer32` และ incomplete structs เช่นเดียวกัน รวมทั้ง declaration/type conflicts ใน header |
| Map Server | 2 | ปัญหา `pointer32`, incomplete embedded structs และ declaration errors ใน header |
| System Server | 2 | เริ่มผิดตั้งแต่ `float10` ใน header แล้วเกิด error ต่อเนื่อง |

แต่ละรอบมี **102 error diagnostics ที่ compiler พิมพ์ออกมา รวม C1003 ที่หยุดเพราะข้อผิดพลาดมากเกินไป** ไม่ใช่จำนวนปัญหาอิสระ 102 จุด เพราะหลายข้อความเป็นผลต่อเนื่องจาก header ที่ parse ไม่ผ่าน และยังไม่ได้ตรวจเนื้อฟังก์ชันทั้งหมด

คำสั่งเต็ม, source/header paths, exit codes และรหัส error อยู่ใน [syntax-probes.json](compiler-probes/syntax-probes.json) ส่วนข้อความจริงอยู่ใน [Client](compiler-probes/client-syntax.log), [INetwork](compiler-probes/INetwork-syntax.log), [Map](compiler-probes/map_server-syntax.log) และ [System](compiler-probes/system_server-syntax.log) มี log การตั้ง environment เก็บไว้ด้วย ตรวจ hash ของ source/header หลังทดสอบแล้วไม่เปลี่ยน

## สิ่งที่ยังต้องสร้างคืนก่อน build ทั้งเกม

1. **ชนิดข้อมูลและ C syntax ที่ถูกต้อง** — header ปัจจุบันเป็นรายการชนิดข้อมูลจากตัววิเคราะห์ ยังไม่ใช่ SDK/header ของโปรแกรมเดิม มี type ordering/incomplete types, ชื่อเฉพาะของ Ghidra และรูปแบบใน C เช่น `CONCAT31` หรือ `local_8._1_3_` ที่ต้องแปลงโดยรักษาความหมาย ไม่ใช่เปลี่ยนเป็นศูนย์หรือเพิ่ม stub ให้เงียบ
2. **declarations และ definitions ที่เชื่อมกันจริง** — C chunks ไม่ใช่ translation units เดิม ไม่มีชุด prototype/global definitions ที่พร้อม link ครบทั้งโมดูล ชื่อ `DAT_...`, vtables, RTTI, imports และ static initialization ต้องจับคู่กับข้อมูลไบนารีและ layout จริง
3. **ABI และ class/interface layout** — ต้องยืนยัน ECX/stack arguments, `thiscall`, return registers, struct packing, COM/vtable slots และอายุของ object การเปลี่ยน compiler หรือเดาชนิดให้คอมไพล์ผ่านไม่ได้พิสูจน์ว่าทำงานเข้ากันได้
4. **build/link configuration และส่วนที่ถอดไม่ครบ** — ยังไม่มีโครงการเดิม `.sln/.vcproj`, resource/build scripts หรือ link settings ที่กู้ครบ อีกทั้งยังมีฟังก์ชัน Map/System ที่ไม่มี C สำเร็จและ coverage ของบาง switch ที่ต้องตรวจต่อ ดูข้อจำกัดในชุด Recovered-Source ประกอบ

การ build ส่วนย่อยที่ตรวจความหมายและ ABI ได้ก่อนเป็นงานที่ทำต่อได้ ส่วนการ build เกมทั้งชุดต้องแก้ปัญหาเหล่านี้ตามหลักฐานทีละส่วน ผล syntax-only นี้ไม่ได้สร้าง EXE/DLL ใหม่ ไม่เปลี่ยนไฟล์เกม ชุด Recovered-Source, Ghidra project, SQL, ODBC หรือ Firewall
