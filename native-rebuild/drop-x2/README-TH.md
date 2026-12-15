# เพิ่มโอกาสดรอปไอเทมปกติ ×2 โดยรักษาเงินและบอส

ส่วนนี้ใช้ข้อมูล `NAGE.dbo.NpcDrop` ที่ System Server อ่านจริง แล้ว Map Server นำไปสุ่ม ไม่ต้อง rebuild เกมเพื่อเปลี่ยนตารางนี้ **ยังไม่ได้แก้ฐานข้อมูลบน Server และยังไม่ใส่รายชื่อ NPC จริงลงในขอบเขตที่จะเปลี่ยน** เพราะต้องใช้ข้อมูล NPC/กลุ่มดรอปจากเครื่อง Server ก่อน

## เริ่มจากข้อมูลจริงของ Server

นำโฟลเดอร์นี้ไปไว้บน Server แล้วกด `Export-Drop-Scope.cmd` ใช้ Windows authentication อ่านเฉพาะ NPC/ดรอป/การอ้างอิง BossQuest และ metadata ไม่อ่านบัญชี ตัวละคร หรือรหัสผ่าน ไม่เขียน SQL

เครื่องมือสร้างโฟลเดอร์รายงานใหม่บน Desktop ชื่อ `Nage9-Drop-Scope-...` ให้ใช้รายงานนั้นระบุ NPC ปกติที่ตรวจยืนยันแล้ว จากนั้นจึงเติม IDs ลงในช่วง `BEGIN VERIFIED NORMAL NPC IDS` ของ `Preview.sql` และ `Apply.sql` ด้วยขอบเขตเดียวกัน ห้ามเดา IDs หรือใช้ `Normal_YN`/ชื่อ NPC อย่างเดียวเป็นตัวตัดสินว่าตัวใดเป็นบอส

เป้าหมายที่เตรียมไว้คือ `WIN-V61IEHIOU8I\NAGE` และฐาน `NAGE` มี guard เทียบ `SERVERPROPERTY('ServerName')` และ `DB_NAME()` ถ้าเครื่องเปลี่ยนชื่อ ให้ตรวจชื่อจริงแล้วปรับค่าที่ระบุไว้ใน SQL ไม่ข้าม guard หรือเปลี่ยนไปใช้ instance เกมอื่น

## กฎที่ยืนยันจาก native code

- System Server เรียก `GetNpcDrop` ซึ่งอ่าน `dropid,itemid,prob,minMoney,maxMoney,gop` จาก `NpcDrop`
- `npcinfo.norm_drop` เป็นกลุ่มดรอปปกติจริง: SQL column32 → template offset `0x47` → NPC runtime `+0x160` ส่วน `spec_drop` เป็นอีกช่องหนึ่ง ไม่ได้ใช้เพื่อเลือกขอบเขตนี้
- Map loader `0042A7A0` ทำ `prob` แต่ละแถวเป็น cumulative thresholds; picker `0042A990` ใช้ roll modulo **10,000,000** แล้วเลือกช่วงแรกที่ threshold มากกว่า roll ดังนั้น `prob` ไม่ใช่ค่าร้อยละ
- การเตรียม ×2 จะเพิ่มเฉพาะ weights ของไอเทมในกลุ่มที่เลือก ไม่เพิ่มจำนวนชิ้นต่อครั้ง และไม่ normalize/clip ถ้าผลรวมใหม่เกิน 10,000,000 จะถูกบล็อก
- เก็บ weights ของ IDs `45000`–`45499` ไว้เดิมตามนโยบายรักษาหมวดเงินแบบอนุรักษ์นิยม ตัว System loader แยกหมวดนี้เพื่อโหลดข้อมูลเงิน และตรวจพบ Map money branch สำหรับ ID `45001` โดยตรง ไม่ได้อ้างว่าทุก ID ในช่วงนี้เข้าทางเดินเงินเหมือนกัน
- `minMoney`, `maxMoney`, `gop` และ `npcName` ไม่เปลี่ยน `gop` เก็บเป็นข้อมูล opaque ไม่เดาความหมายหรือปรับตัวคูณ

## การป้องกันผลต่อบอสและกลุ่มที่แชร์กัน

SQL จะ derive กลุ่มจาก allowlist ของ NPC ปกติที่ตรวจแล้วเท่านั้น และบล็อกเมื่อ:

- allowlist ว่าง, ID หาย/ซ้ำใน `npcinfo`, กลุ่มไม่อยู่ใน native byte range `1..255` หรือไม่พบข้อมูลดรอป
- NPC ที่เลือกอยู่ใน `BossQuest.npcpropid` ซึ่งเป็นชุด IDs ที่ตรวจเส้นทาง native ของบอสได้จริง
- กลุ่มที่เลือกถูก NPC นอก allowlist ใช้ด้วย รวมถึงกลุ่มที่ใช้ร่วมกับ NPC จาก BossQuest

ไม่ได้ถือว่าทุกแถวใน `NpcDrop` เป็นมอนสเตอร์ปกติ และไม่ได้ถือว่า BossQuest ครอบคลุมความหมายของ “บอส” ทุกชนิด จึงยังต้องใช้รายชื่อ NPC ปกติที่ตรวจจากข้อมูลจริง ถ้าพบกลุ่มแชร์กับบอส ให้หยุดและออกแบบแยกกลุ่มตามข้อมูลจริง ไม่ตัดแถวหรือแก้บอสไปด้วยโดยเงียบ ๆ ตาราง `BossDrop`, `RoundDrop`, `BossQuest` และ `npcinfo` ไม่ถูกแก้

## Preview → Apply → Rollback

1. หลังเติมขอบเขตจริง เปิด `Preview.sql` โดยเชื่อมต่อ instance และฐานที่ระบุ ดู `ScopeIssues`, กลุ่มที่ถูกบล็อก และรายการ Before/After ต้องไม่มีรายการ `BLOCKED` ไม่อนุญาตให้ข้ามกลุ่มผิดแล้ว apply ส่วนที่เหลือ
2. หยุดเฉพาะ process เกม N-age ที่ใช้ชุดนี้ก่อน apply เพื่อโหลดข้อมูล cache ใหม่ภายหลัง ไม่ต้อง restart SQL Server และไม่หยุดเกมอื่น จากนั้นเรียก `Apply.sql` โดยตั้งใจ ไฟล์นี้ทำการแก้ข้อมูลตามแผนที่ผ่านการตรวจ
3. Apply ใช้ transaction และ application lock อ่าน `npcinfo`/`BossQuest` ด้วย `HOLDLOCK` ใน transaction เดียวกับ snapshot ดรอป เก็บข้อมูลเดิมทุกแถวใน `NageNpcDropX2Rows` พร้อม batch ledger ใน `NageNpcDropX2Batches` ตรวจผลทั้งแถวหลัง update และห้าม apply ซ้ำเมื่อมี batch ที่ยังไม่ได้ rollback
4. เก็บ `BatchId` ที่ได้ แล้วเริ่ม process N-age ใหม่เพื่อโหลดตาราง หากต้องคืนค่า ให้หยุด process ที่เกี่ยวข้อง ใส่ `BatchId` เดิมใน `Rollback.sql` และเรียกไฟล์นั้น

Rollback คืน `prob` เดิมตาม backup โดยตรวจทั้ง rowset ว่ายังตรงกับสถานะหลัง apply รวม `npcName` แบบ binary16, เงิน และ `gop` ถ้ามีแถวเพิ่ม/ลบหรือมีการแก้ภายหลัง จะบล็อกแทนการทับข้อมูลของงานอื่น หลัง rollback สำเร็จค่อยเริ่ม N-age ใหม่

## ผลทดสอบและขอบเขต

ทดสอบ SQL จริง **31 กรณี** (118 ขั้น SQL) บนฐาน QA ที่สร้างใหม่เฉพาะงานใน local SQL Server 2005 Express แล้วลบฐาน QA นั้นหลังจบ ใช้ T-SQL subset ที่ใช้ได้กับ SQL2014 ด้วย ครอบคลุม instance/database/schema guards, scope ว่าง, กลุ่มแชร์/บอส (รวม `norm_drop` นอกช่วง 0..255 ที่ byte ต่ำชนกลุ่มที่เลือก), weights/จำนวน entries, รักษาเงิน, apply ซ้ำ, optimistic rollback, schema ของ npcinfo/BossQuest ผิดต้องหยุดทันที และการรัน Preview/Apply ซ้ำใน session เดียวกัน ดู `qa/SQL-QA.json` รันซ้ำได้ด้วย `powershell -NoProfile -ExecutionPolicy Bypass -File qa\Run-SQL-QA.ps1` (ค่าเริ่มต้น `.\SQLEXPRESS` เฉพาะเครื่อง local; สคริปต์ปฏิเสธ instance NAGE จริง) ซึ่งสร้างไฟล์ `tests\NN-*.sql` ใหม่จาก SQL หลัก และอัปเดต `results.json`, `SQL-QA.json` และ hash ใน `SOURCE-EVIDENCE.json`

ข้อมูลทดสอบเป็น fixture สังเคราะห์ ไม่ใช่ค่าดรอปของ Server ผู้ใช้ ยังไม่ได้อ่านหรือแก้ฐานเกมจริง และยังไม่อ้างว่า allowlist ของ NPC จริงครบแล้ว การสุ่ม native ใช้ modulo จึงไม่ได้รับรองว่าอัตราที่วัดจากจำนวนครั้งน้อย ๆ จะตรง ×2 พอดี
