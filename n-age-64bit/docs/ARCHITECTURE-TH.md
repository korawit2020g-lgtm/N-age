# โปรเจกต์ `n-age 64bit` — สถาปัตยกรรมและแผนสร้าง `map_server.exe` ใหม่ (C++20, x64)

เป้าหมายระยะยาวของ **`n-age 64bit`** คือการเขียน **`map_server.exe`** ใหม่ทั้งหมดเป็น **Native 64-bit C++20** ทีละระบบ เพื่อให้เราเป็นเจ้าของซอร์สโค้ด 100% ไม่มีเพดานเก่า (`32-bit`, `+7`, `50` ช่องดรอป, `COM INetwork.dll`) โดย **ยังเข้ากันได้กับ Client N-Age 9.0 เดิม** ผ่าน Wire Protocol เดียวกัน

---

## 1. หลักฐานจากไบนารี N-Age 9.0 ที่ตรวจพบแล้ว

| รายการ | ค่าที่ยืนยัน |
| --- | --- |
| ต้นแบบ `map_server.exe` | 32-bit x86 PE, `1,560,576` bytes, SHA-256 `e9722a2f8a9db5c16e7112247474b0eba81300a008affd28d4c16c7ba5e979fa` (31 แมพใช้ไฟล์เดียวกันทั้งหมด) |
| ฟังก์ชันใน Ghidra (`Nage9-Recovered-Source`) | ทั้งหมด `4,047` รายการ → เป็น thunk `1,353`, `Unwind@` `94`, **ฟังก์ชันจริง `2,600`** (รวม CRT) |
| ช่องว่างสำคัญของ Ghidra ที่ต้องแกะเพิ่ม | **`VA 0x004679D0 .. 0x004AC3E0`** (~281 KB ของ `.text`) เป็น **main packet dispatcher** ของ `map_server.exe` (Ghidra timeout 8s ที่ `0x004679D0` และหยุดก่อน `0x004AC3E0`; ไฟล์ assembly ต้นช่วงเก็บไว้ที่ `failed-assembly/004679d0.asm`) — มี case `0x0C12` ที่ `0x004993C7` และจบ switch ที่ `0x0049DA54` |
| Packet Framing (`INetwork.dll @ 0x60001495`) | Little-endian `uint16` ความยาว payload + payload (คงพฤติกรรม `remaining > 2` เดิมไว้เพื่อความเข้ากันได้ 100%) |
| Drop RNG (`map_server.exe @ 0x0042F740`) | 32-bit LCG (`* 0x10DCD + 1` สองรอบต่อการสุ่ม 1 ครั้ง) |
| Drop Picker (`map_server.exe @ 0x0042A990`) | Cumulative roll mod `10,000,000`, สูงสุด `50` รายการในโหมด 9.0 compat |
| Wire structs ที่ยืนยันแล้วจาก `NageBuff.cpp` | `BuffSlotWire` (`21B`), `BuffPacketWire` `0x2898` (`26B`), `BulkReplyWire` `0x272F` (`4B`), `DbSlotWire` (`7B`), `DbDropWire` (`10B`), `AreaDropWire` (`17B`) |

---

## 2. สถานะปัจจุบัน v0.2.0 (Build & Test ผ่านจริง — x64 `.exe`)

| ไฟล์ / โมดูล | หน้าที่ |
| --- | --- |
| [CMakeLists.txt](../CMakeLists.txt), [Build.ps1](../tools/Build.ps1) | Build config แบบ **x64 C++20** (บังคับ `CMAKE_SIZEOF_VOID_P == 8`, link `ws2_32` + `odbc32`) |
| [extract_opcodes.py](../tools/extract_opcodes.py) | สกัด **676 opcode จริง** จาก switch tree + 11 jump tables ของ `map_server.exe` |
| [OPCODE-TABLE.csv](OPCODE-TABLE.csv), [opcodes_generated.hpp](../include/nage64/opcodes_generated.hpp) | ตาราง `opcode -> handler VA` ครบทั้ง 676 ตัว (ยืนยัน `0x0C12 -> 0x004993C7`) |
| [packet_framing.hpp](../include/nage64/packet_framing.hpp) | `ExtractFrames()` (ตรงกับ `0x60001495`), `PacketReader`, `PacketWriter` |
| [drop_engine.hpp](../include/nage64/drop_engine.hpp) | `LegacyDropRng` (`0x0042F740`), `PickDropLegacy()` (`0x0042A990`), โหมด **64-bit uncapped** |
| [net_server.hpp](../include/nage64/net_server.hpp) | Native 64-bit **Windows IOCP** TCP server แทน COM `INetwork.dll` |
| [peer_client.hpp](../include/nage64/peer_client.hpp) | `TcpPeerClient` เชื่อม `system_server` / `agent_server` / `npc_server` แบบ auto-reconnect |
| [database_odbc.hpp](../include/nage64/database_odbc.hpp), [game_data.hpp](../include/nage64/game_data.hpp) | Async **ODBC x64** pool + `GameDataStore` อ้างชื่อคอลัมน์จริงของ `NAGE.dbo.*` |
| [world_grid.hpp](../include/nage64/world_grid.hpp), [buff_manager.hpp](../include/nage64/buff_manager.hpp) | Spatial AOI grid, `CheckCanEnterMap`, buff scaling จาก `NageBuff.cpp`, snapshot ข้ามแมพ |
| [inventory.hpp](../include/nage64/inventory.hpp) | Atomic `BulkMoveAtomic` / `BulkDropAtomic` (`0x272F`), `GroundDropManager` (`17B AreaDropWire`) |
| [upgrade_engine.hpp](../include/nage64/upgrade_engine.hpp), [combat_boss.hpp](../include/nage64/combat_boss.hpp) | ตีบวก **`+0..+10+`** (ปรับเพดานใน INI), combat formula, boss `bSelfRegen` + drop roll + respawn |
| [map_server_app.hpp](../include/nage64/map_server_app.hpp), [test_main.cpp](../tests/test_main.cpp) | ตัว orchestrator ครบทุก subsystem + ชุดทดสอบ **1,659 checks** (`fails=0`) |
| [dist/nage64-win-x64/](../dist/nage64-win-x64/) | แพ็กเกจ `.exe` พร้อมรัน (`nage64_map_server.exe`, `Start-MapServer.cmd`, `nage64_map.ini.example`, `OPCODE-TABLE.csv`) |

---

## 3. แผนพัฒนาทีละระบบ (Roadmap)

### Phase 0 — Core Foundation *(เสร็จแล้ว)*
- x64 CMake build, framing, RNG/drop engine, modular dispatcher, config, logger, TCP loopback test, oracle parity tests

### Phase 1 — ถอดตาราง Opcode & Disassemble `0x004679D0..0x004AC3E0`
- เขียนสคริปต์ Python แกะ jump table / switch จาก `map_server.exe` ช่วง `0x004679D0..0x0049DA54`
- จัดทำ `docs/OPCODE-TABLE.csv` ระบุ `opcode -> handler VA -> struct layout -> ทิศทาง (C->M / M->C / S->M / M->S)`
- อัปเกรด `NetServer` จาก `select()` เป็น **IOCP (I/O Completion Ports)** สำหรับรองรับผู้เล่นหลายพันคน

### Phase 2 — Peer Topology + SQL Server (ODBC x64)
- เชื่อม `system_server`, `agent_server`, `npc_server` ด้วยโปรโตคอลเดิม (เพื่อให้ทดสอบ **Map เดียว** ในโลก N-Age 9.0 จริงได้ก่อนใคร!)
- เชื่อม SQL Server ผ่าน **ODBC x64** (`odbc32.lib`) แบบ async worker pool แทน `DBTHREAD.dll` 32-bit
- โหลดตารางหลัก: `iteminfo`, `npcinfo`, `NpcDrop`, `UpgradeProb`, skill/level tables

### Phase 3 — World, Movement & Enter/Leave Map
- Spatial grid / sector broadcast (แทน `0x0043B880` SendArea / `0x0043BDF0` SendOne)
- เข้าแมพ / ออกแมพ / วาร์ป / ปลดเพดานเลเวลแมพด้วย config `unlock_max_map_level`
- โหลด/บันทึกตัวละคร + ของในตัว + บัฟข้ามแมพ (ไม่ต้องพึ่ง shared memory hack อีกต่อไป!)

### Phase 4 — Inventory, Bulk Stack, Storage & Trade
- รองรับย้าย/แยก/ทิ้งยกกอง (`0x0C12` + `0x272F`) เป็นโค้ด native ในตัวตั้งแต่แรก (atomic rollback!)
- กระเป๋า (`I`), คลัง, สวมใส่, ซ่อม, ทิ้ง/เก็บของบนพื้น (`0x0C05..0x0C0C`, `0x0E0B/0x0E0D`), ร้าน NPC, เทรดระหว่างผู้เล่น

### Phase 5 — Combat, Skills, Buffs & Monster AI / Bosses
- คำนวณดาเมจ/แม่น/หลบ/คริ, สกิลทั้ง 4 อาชีพ, บัฟปืน/คทา (อ่านเวลาจาก config), AoE
- การดรอปของ (ใช้ `drop_engine` โหมด 64-bit หรือ 9.0 compat), บอส (คุม `bSelfRegen`/เลือดจาก DB)

### Phase 6 — Upgrade `+0..+10+` & Cutover ทดสอบขนาน
- ระบบตีบวกที่ปรับเพดานได้จาก `nage64_map.ini` (`max_upgrade_level = 10` หรือมากกว่า)
- รันขนานกับ `map_server.exe` เดิมทีละแมพ (เริ่มจากแมพทดสอบก่อน) เก็บ packet replay เทียบผลลัพธ์จนนิ่ง 100%

---

## 4. วิธี Build และรันทดสอบ

```powershell
cd C:\Users\admin\Documents\ChatGPT\N-age\n-age-64bit
.\tools\Build.ps1
```

ไฟล์ที่ได้จะอยู่ที่ `build\x64-Release\`:
- `nage64_map_server.exe` — ตัวเซิร์ฟเวอร์ 64-bit (ทดลองรัน `.\nage64_map_server.exe --self-test`)
- `nage64_tests.exe` — ชุดทดสอบ parity + loopback TCP
