# คู่มือ Shadow Test (จับแพ็กเก็ต Client N-Age 9.0 จริงแบบไม่กระทบเซิร์ฟเวอร์หลัก)

เป้าหมาย: จับแพ็กเก็ต C2S/S2C ที่ Client N-Age 9.0 ส่งจริงบน **แมพทดสอบแยก** เพื่อจัดลำดับว่า opcode กลุ่ม `baseline_stub` ตัวไหนถูกเรียกบ่อยที่สุด แล้วนำมาเติมสูตรเกมจริงทีละตัว

## 1. ทดสอบ Proxy แบบ Offline

```powershell
cd "C:\Users\admin\Documents\ChatGPT\N-age\n-age-64bit"
python tools\shadow_proxy.py --selftest
```

## 2. ดักจับแพ็กเก็ตบนเครื่องทดสอบแยก

### แบบ A: ใช้ `nage64_shadow_proxy.exe` (แนะนำบน Windows Server — ไม่ต้องติดตั้ง Python)
```powershell
C:\N-age\nage64-test\nage64_shadow_proxy.exe --listen 127.0.0.1:17002 --target 127.0.0.1:17001 --out C:\N-age\nage64-test\logs\shadow_capture.jsonl
```

### แบบ B: ใช้ `tools\shadow_proxy.py` (บนเครื่อง dev ที่มี Python)
```powershell
# ตัวอย่าง: ให้ Client ทดสอบต่อเข้า 127.0.0.1:17002 แล้ว Proxy ส่งต่อไปยัง map_server ทดสอบที่ 127.0.0.1:17001
python tools\shadow_proxy.py --listen 127.0.0.1:17002 --target 127.0.0.1:17001 --out logs\shadow_capture.jsonl
```

- Proxy ทั้งสองตัวใช้ framing `INetwork.dll` LE `uint16` แบบเดียวกับเซิร์ฟเวอร์จริง (`remaining > 2`) และเขียน JSONL รูปแบบเดียวกัน
- บันทึกเป็น JSONL พร้อม `opcode`, `len`, `va`, และ `hex` สูงสุด 256 ไบต์ (เปิดดูสรุปได้ด้วย `python tools\shadow_proxy.py --summary shadow_capture.jsonl`)

## 3. สรุปลำดับความสำคัญหลังเล่นทดสอบ

```powershell
python tools\shadow_proxy.py --summary logs\shadow_capture.jsonl
```

ระบบจะจัดอันดับ `Top C2S opcodes` พร้อมระบุว่าเป็น `baseline_stub` หรือ `implemented` เพื่อให้เลือกเติมสูตรเกมจริง (เช่น ต่อสู้, สกิล, เทรด, ปาร์ตี้, กิลด์, ตีบวก `+0..+10+`) ได้ตรงจุดที่สุด

## 4. กฎความปลอดภัย

- **ห้าม** ชี้ `--target` เข้าพอร์ตเซิร์ฟเวอร์ผู้เล่นจริงโดยไม่ผ่านแผนบำรุงรักษา
- `odbc_allow_writes` ใน `nage64_map.ini` มีค่าเริ่มต้นเป็น `false` (อ่านอย่างเดียว) จนกว่าจะ backup ฐานข้อมูลและทดสอบ shadow test ผ่านครบ
- การตรวจ `CharInfo` บน SQL ให้ใช้โหมดอ่านอย่างเดียว:
  `nage64_map_server.exe --check-char <charPropID> "<ODBC conn string>"`
