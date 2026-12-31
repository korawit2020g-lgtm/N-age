# เทียบสถาปัตยกรรม: `D:\Juver2010\Source` (Read-Only) vs `n-age 64bit`

เอกสารนี้สรุปแนวคิดด้านสถาปัตยกรรมที่ได้จากการ **อ่านเปรียบเทียบแบบ read-only** ใน `D:\Juver2010\Source` (ไม่แก้ไข/ไม่คัดลอกโค้ดต้นฉบับ) เพื่อยกระดับความเสถียรของ `n-age 64bit`

## 1. ตารางจับคู่โครงสร้าง Server

| บทบาท | `D:\Juver2010\Source` (RAN x64) | N-Age 9.0 เดิม (x86) | `n-age 64bit` (C++20 x64) |
| :--- | :--- | :--- | :--- |
| Login | `ServerLogin` (`s_CLoginServer.h`) | `login_server.exe` | *(Phase ถัดไป)* |
| Session/Coord | `ServerSession` (`s_CSessionServer.h`) | `system_server.exe` | `TcpPeerClient` + `PeerRegistry` |
| Agent | `ServerAgent` (`s_CAgentServer.h`) | `agent_server.exe` | `TcpPeerClient` (`type=8` relay) |
| Map / Field | `ServerField` (`s_CFieldServer.h`) | `map_server.exe` (31 proc) | **`nage64_map_server.exe`** |
| ODBC Layer | `COdbcSupervisor` + `COdbcManager` | `DBTHREAD.dll` (32-bit COM) | `DatabaseOdbc` (`odbc32.lib` x64 async pool) |
| Network | `COverlapped` IOCP + `CAddressChecker` | `INetwork.dll` (32-bit COM) | `NetServer` (Windows IOCP + anti-flood) |
| Upgrade Data | Versioned structs (`SGRINDING_100..104`) | `UpgradeProb` + hardcoded `+7` | `UpgradeEngine` (configurable `max_upgrade_level`) |

## 2. แนวคิดหลักที่นำมาประยุกต์ใน `n-age 64bit`

1. **Heartbeat & Idle Session Sweep (`HEARTBEAT_TIME` / `SESSION_CHECK_TIME` จาก `s_CServer.h`):**
   - เก็บ timestamp กิจกรรมล่าสุดของทุก IOCP session (`last_activity_ms`) และมี `SweepIdleSessions(timeout_ms)` คอยตัดการเชื่อมต่อที่ค้าง/หลุดเงียบโดยไม่ปล่อย socket รั่ว
2. **Anti-Flood Packet Rate Guard (แนวคิดเดียวกับ `CAddressChecker`):**
   - จำกัดจำนวนแพ็กเก็ตต่อวินาทีต่อ session (`max_packets_per_sec` ตั้งใน config, ค่าเริ่มต้น `200/s`) กันยิงแพ็กเก็ตถล่มเซิร์ฟเวอร์ โดยไม่กระทบการเล่นปกติหรือบอท
3. **Configurable Timers (`CHA_SAVE_TIME` / `FPS_UPDATE_TIME`):**
   - แยกวงจรการบันทึกตัวละครและรายงานสถานะเป็น timer ที่ตั้งค่าได้ ไม่ผูกตายในลูปเกม
4. **Separation of Concerns ระหว่าง Network / Logic / DB:**
   - IOCP workers แยกจาก `DatabaseOdbc` async pool และ `Simulation` tick loop เพื่อไม่ให้ query ฐานข้อมูลบล็อกการตอบสนองผู้เล่น (ซึ่งเป็นจุดอ่อนใหญ่ของ `map_server.exe` เดิม)
5. **Versioned Data Design (แนวคิดจาก `SGRINDING_100..104` ใน `GLItemGrinding.h`):**
   - วางแผนใช้โครงสร้างข้อมูลแบบมี version header ตอนบันทึก/ย้าย snapshot ไอเท็มและบัฟข้ามแมพในอนาคต เพื่อให้เพิ่มฟีเจอร์ใหม่ (`+8..+10+`, option ใหม่) โดยไม่ทำข้อมูลผู้เล่นเก่าพัง
