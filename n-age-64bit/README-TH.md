# N-Age 64bit (`nage64_map_server.exe`) — คู่มือการใช้งาน

เซิร์ฟเวอร์แผนที่ **N-Age 64bit** สร้างใหม่ด้วย **C++20 (Native Windows x64)** โดยอ้างอิงไบนารีและฐานข้อมูล N-Age 9.0 จริง เพื่อเป็นเจ้าของซอร์สโค้ด 100% ไร้เพดานเก่า (`32-bit`, `+7`, `50` ช่องดรอป, `COM INetwork.dll`)

## คำสั่งที่มีใน `nage64_map_server.exe`

| คำสั่ง | หน้าที่ |
| :--- | :--- |
| `nage64_map_server.exe --version` | แสดงเวอร์ชัน, สถาปัตยกรรม x64 และจำนวน opcode ที่สกัดได้จริง (`676`) |
| `nage64_map_server.exe --dump-opcodes` | สรุปกลุ่ม opcode ทั้ง 676 ตัวจาก `map_server.exe` |
| `nage64_map_server.exe --self-test` | บูตระบบจริง (IOCP + ODBC pool + simulation tick) แล้วปิดอย่างสะอาด |
| `nage64_map_server.exe --tick-bench` | ทดสอบความเร็ว 1,000 ticks (200 ผู้เล่น, 1 บอส, 100 ของตก) |
| `nage64_map_server.exe --config nage64_map.ini` | รันเซิร์ฟเวอร์จริงตามไฟล์ config |

## หมายเหตุสำคัญ (ตรงไปตรงมา)
- Build นี้ผ่านการคอมไพล์ **x64 Release**, unit/oracle tests, และ IOCP loopback tests ในเครื่องครบทั้งหมดแล้ว
- **ยังไม่ได้นำไปรันแทน `map_server.exe` บนเซิร์ฟเวอร์จริง** เพราะต้องไล่เชื่อมต่อรายละเอียด payload ภายในของแต่ละ opcode จากทั้งหมด `676` ตัว (เก็บรายการ `opcode -> VA` ครบแล้วที่ `docs/OPCODE-TABLE.csv`) และทดสอบร่วมกับ `system_server` / `agent_server` / `npc_server` / Client 9.0 จริงในรอบถัดไป
