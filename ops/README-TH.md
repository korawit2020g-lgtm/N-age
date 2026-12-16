# ชุดดูแลระบบอัตโนมัติสำหรับ VM N-age 9.0 (`Operations`)

โฟลเดอร์นี้รวมสคริปต์สำหรับดูแลเซิร์ฟเวอร์จริงบน VM (`WIN-AV5627QU3F3\NAGE` / `192.168.1.13`) ให้ปลอดภัยและทำงานอัตโนมัติ:

## 1. ระบบสำรองฐานข้อมูล SQL อัตโนมัติ (`Auto-Backup`)
- **`1-Run-Backup-Now.cmd`** — สั่งสำรองทันทีทั้ง 5 ฐาน (`NAGE`, `NageMember`, `NageWebAdmin`, `NageBoard`, `NageManager`) ลง `C:\N-age\Backups\backup-YYYYMMDD-HHmmss\`
  - ใช้ `BACKUP DATABASE ... WITH COPY_ONLY, INIT, FORMAT, CHECKSUM` (ไม่รบกวน log chain และรองรับ SQL 2014 ทุกรุ่น)
  - ตรวจความสมบูรณ์ทุกไฟล์ทันทีด้วย `RESTORE VERIFYONLY WITH CHECKSUM` และบันทึก `backup-manifest.json` พร้อม SHA-256
  - ลบชุดสำรองเก่ากว่า 7 วันอัตโนมัติ (แต่จะเก็บไว้อย่างน้อย 3 ชุดล่าสุดเสมอ และจะไม่ลบของเก่าหากรอบปัจจุบันสำรองไม่ผ่าน)
- **`2-Install-AutoBackup-Task.cmd`** — ติดตั้ง Windows Scheduled Task (`Nage9-AutoBackup`) ให้สำรองอัตโนมัติทุก **6 ชั่วโมง**
- **`3-Uninstall-AutoBackup-Task.cmd`** — ยกเลิกงานสำรองอัตโนมัติ

## 2. ระบบเฝ้าระวังและฟื้นฟูเซิร์ฟเวอร์ (`Watchdog`)
- **`4-Check-Health-Now.cmd`** — ตรวจสุขภาพระบบทั้งหมดในครั้งเดียว (SQL, 5 Core + 31 Map + 31 NPC, พอร์ต TCP `100/300/700`, บริการ WebAdmin `8443` และ OfflineShop Gateway `8444`) พร้อมบันทึกรายงานลง `C:\N-age\Operations\logs\latest-health.json`
- **`5-Install-Watchdog-Task.cmd`** — ติดตั้ง Scheduled Task (`Nage9-Watchdog`) ตรวจทุก **5 นาที** (เปิดโหมด `-AutoHeal` ช่วยปลุกบริการ/โปรเซสที่หลุดอัตโนมัติ)
- **`6-Uninstall-Watchdog-Task.cmd`** — ยกเลิกงาน Watchdog
- **โหมดปิดปรับปรุง (`MAINTENANCE.lock`):** หากจะปิดเซิร์ฟเวอร์เพื่ออัปเดตหรือลง Drop-X2 ให้สร้างไฟล์เปล่าชื่อ `C:\N-age\MAINTENANCE.lock` ไว้ก่อน Watchdog จะงด Auto-Heal โดยอัตโนมัติจนกว่าจะลบไฟล์นั้นออก

## 3. เครื่องมือตรวจ/รีเซ็ตข้อมูลทดสอบก่อนเปิดจริง
- **`7-Reset-TestAccounts-Preview.cmd`** — ดูยอดเงินและตัวละครของไอดีทดสอบ (`nage111`, `nage222`) แบบอ่านอย่างเดียว (หากต้องการรีเซ็ตยอดเงินทดสอบเป็น `0` ให้ปิดเกมก่อนแล้วรัน `Reset-TestData.ps1 -Apply`)
