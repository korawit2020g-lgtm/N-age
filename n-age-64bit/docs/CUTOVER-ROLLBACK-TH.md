# แผน Cutover และ Rollback ภายใน 10 วินาที (`n-age 64bit`)

เอกสารนี้กำหนดขั้นตอนปลอดภัยก่อนสลับแมพใด ๆ จาก N-Age 9.0 x86 (`map_server.exe`) มาใช้ `nage64_map_server.exe`

## 1. เกณฑ์ Go / No-Go ก่อนขึ้นแมพจริง

- [x] `676/676 (100.0%)` opcode coverage (`tools/coverage_report.py`) + `0` warning `/W4`
- [x] `nage64_tests.exe` ผ่าน 100% (framing oracles, drop oracles, live hex replay, boot stream `758x 0x0D5B`, gameplay v2, atomic trade rollback)
- [x] `--soak-bench` ผ่าน (16 concurrent clients × 200 pkts + 1,000 ticks, `fail=0`)
- [x] `--verify-write-test` ผ่านบนฐานข้อมูลแยก **`NAGE_TEST`** (hard-refuse ถ้าไม่ใช่ `NAGE_TEST`, รักษา `LegacyCharBlobs` 4,356B เป๊ะทุกไบต์, `CharSnapshotV1` 64-bit + `+10` round-trip)
- [ ] **ยังต้องผ่านก่อนสลับผู้เล่นจริง:** เติมและยืนยัน binary codec ของ `iitem_[1080]` / `eitem_[540]` / `titem_[720]` / `hitem_[60]` และทดสอบ Client N-Age 9.0 จริงบน **โซนทดสอบแยก** ให้ครบทุกสกิล/เทรด/ร้าน/ตีบวก

## 2. ขั้นตอนสลับทดสอบ (ทีละแมพ — แนะนำแมพว่างเช่น `map30`)

1. **Backup เต็มรอบ:** ตรวจไฟล์ backup ล่าสุดใน `C:\N-age\Backups\`
2. **สำรอง `serverlist.txt`:** `Copy-Item serverlist.txt serverlist.txt.before-nage64.bak`
3. **เปิด `nage64_map_server.exe`** ด้วย `Win32_Process.Create` (ไม่ดับตาม SSH) บนพอร์ตแยกก่อน ตรวจ `--check-sql` และ `--self-test`
4. **ตรวจความเสถียร:** ดู log ว่า `0x0004`, `0x0EF0..0x0EF1`, `0x0E1A=18710`, `0x0D83=17` ครบโดยไม่โดน rate-limit

## 3. Rollback กลับ x86 ภายใน 10 วินาที

```powershell
# 1. หยุดเฉพาะ nage64_map_server ของแมพทดสอบ
Get-Process -Name 'nage64_map_server' -ErrorAction SilentlyContinue | Stop-Process -Force
# 2. คืน serverlist.txt เดิม
Copy-Item 'C:\N-age\Server\GameServer\map\map30\serverlist.txt.before-nage64.bak' `
          'C:\N-age\Server\GameServer\map\map30\serverlist.txt' -Force
# 3. สตาร์ต map30 + npc30 กลับผ่าน Win32_Process.Create (ไม่ดับตาม SSH)
Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{
    CommandLine = '"C:\N-age\Server\GameServer\map\map30\[30]map_cv_f01.exe"'
    CurrentDirectory = 'C:\N-age\Server\GameServer\map\map30'
}
Start-Sleep -Seconds 3
Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{
    CommandLine = '"C:\N-age\Server\GameServer\npc\npc30\[30]npc_cv_f01.exe"'
    CurrentDirectory = 'C:\N-age\Server\GameServer\npc\npc30'
}
```
> หมายเหตุ: หากมีเหตุผิดปกติให้คืนค่า `map_server.exe` เดิมทันทีและไม่เปิด `odbc_allow_writes = true` บน `NAGE` จริงจนกว่าจะผ่านโซนทดสอบแยก 100%
