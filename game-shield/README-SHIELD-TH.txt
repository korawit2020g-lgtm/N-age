=== N-Age 9.0 Game Network Shield (v2.5.0) ===

โปรแกรม TCP Anti-Flood & Connection Shield Proxy น้ำหนักเบา (.NET 10) สำหรับป้องกันการโจมตี Network Flood / Slowloris / Connection Starvation หน้าพอร์ตเกม (TCP 300 login_server และ TCP 100 agent_server)

ความสามารถ:
1. จำกัดจำนวน Connection พร้อมกันต่อ 1 IP (ค่าเริ่มต้น: 8 ต่อ IP, รวมทั้งเซิร์ฟ 600)
2. จำกัดอัตราการเปิด Connection ใหม่ต่อ IP (ค่าเริ่มต้น: 30 ครั้ง/นาที)
3. จำกัดปริมาณไบต์และจำนวนแพ็กเก็ตต่อวินาที (กันเทคนิคสลับ 2 opcode หลบ agent_server)
4. ตัดการเชื่อมต่อค้าง (Idle Timeout 180s, Write Timeout 10s — ป้องกัน Slowloris / Slow-Reader)
5. แบน IP ชั่วคราวอัตโนมัติ (300 วินาที) เมื่อละเมิดซ้ำ >= 5 ครั้ง พร้อมรองรับ Allowlist / PermanentBan ใน shield.json

วิธีเปิดใช้งาน (Opt-in — ไม่มีผลกับเซิร์ฟเวอร์เดิมหากยังไม่ได้เปิดใช้):
1. แก้พอร์ตรับผู้เล่นของ login_server (300 -> 10300) และ agent_server (100 -> 10100) เฉพาะบน 127.0.0.1 หรือตั้งค่า Routes ใน shield.json ให้ตรงกัน
2. ปรับ Firewall ให้ TCP 100 และ 300 อนุญาตเฉพาะ Nage9GameShield.exe และบล็อก 10100/10300 จากภายนอก
3. รัน Nage9GameShield.exe --config shield.json (หรือติดตั้งเป็น Windows Service ชื่อ Nage9GameShield)
