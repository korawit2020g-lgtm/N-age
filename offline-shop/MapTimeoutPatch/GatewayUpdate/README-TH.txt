อัปเดต Gateway เดิมโดยเก็บค่าของเครื่อง Server

พาธ Gateway ที่อัปเดต:
C:\N-age\Nage9-Offline-Shop-Lab\Server

ต้องเก็บ Update-Gateway.ps1 และไฟล์ใหม่ app\NageOfflineShopGateway.exe ตามโครงสร้างของแพตช์
อย่าคัดลอก settings.example.json ทับ settings.json เดิม และไม่ต้องรัน 1-Setup-Gateway.cmd ซ้ำ

1. เปิด PowerShell ด้วย Run as administrator
2. ตรวจแบบไม่แก้ไฟล์:
powershell.exe -NoProfile -ExecutionPolicy Bypass -File ".\Update-Gateway.ps1" -Mode Audit
   ต้องขึ้น GATEWAY AUDIT PASS
3. หลังแจ้งผู้เล่น ให้ปิด N-age ด้วยขั้นตอนปิด Server เดิม
   แล้วรันไฟล์เดิม C:\N-age\Nage9-Offline-Shop-Lab\Server\3-Stop-Gateway.cmd
   การหยุด Gateway จะตัดเซสชันร้านที่ฝากไว้ จึงต้องหยุดในช่วงที่เตรียมอัปเดต
4. ติดตั้ง:
powershell.exe -NoProfile -ExecutionPolicy Bypass -File ".\Update-Gateway.ps1" -Mode Apply
   ต้องขึ้น GATEWAY UPDATE PASS
   ถ้า service ยังไม่ Stopped, พาธหรือบัญชี service ไม่ตรง, EXE หรือ APP-SHA256.csv ไม่ตรงรุ่น
   สคริปต์จะปฏิเสธและไม่หยุด service ให้เอง
5. ติดตั้ง Map timeout fix ให้ครบ แล้วเริ่ม N-age ด้วยตัวเดิม
6. รันไฟล์เดิม C:\N-age\Nage9-Offline-Shop-Lab\Server\2-Start-Gateway.cmd
7. ใช้ตัวช่วย Client ชุดใหม่ ทดสอบฝากร้านเกิน 60 วินาทีและซื้อขายจริงด้วยสองบัญชี

ไฟล์ที่เขียนทับมีเพียง:
- Server\app\NageOfflineShopGateway.exe
- Server\APP-SHA256.csv

สำรองสองไฟล์เดิมและบันทึก SHA256 ไว้ใน backups\วันเวลา-GUID\ ข้างสคริปต์อัปเดต
settings.json, ใบรับรอง, บัญชี service, พอร์ต, SQL, ODBC และ firewall ไม่ถูกแก้ไข
ถ้าเขียนไฟล์ระหว่างทางไม่สำเร็จ จะย้อนคืนสองไฟล์ที่เปลี่ยนไปตาม SHA256 เดิม
Audit เป็นค่าเริ่มต้น การเปิดสคริปต์โดยไม่ระบุ Mode จะตรวจอย่างเดียว

หาก Gateway ติดตั้งอยู่พาธอื่น ใช้ -GatewayRoot "C:\พาธ\Server"
หากต้องการระบุไฟล์ EXE ใหม่เอง ใช้ -PayloadPath "C:\พาธแพตช์\app\NageOfflineShopGateway.exe"
สคริปต์ไม่ติดตั้ง service ใหม่ ไม่เปิด network connection และไม่อ่านรหัสผ่าน SQL
