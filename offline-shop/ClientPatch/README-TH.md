# Client connect redirect สำหรับชุดทดลองร้านออฟไลน์

ไฟล์นี้เป็นส่วนทดสอบการส่งต่อ TCP เท่านั้น ยังไม่ทำให้ร้านออฟไลน์พร้อมใช้ และไม่เปลี่ยน Client ชุดหลักโดยอัตโนมัติ

`patch_client_redirect.py` ใช้ Python 3 แบบไม่ต้องติดตั้งแพ็กเกจเพิ่ม โหมดปกติตรวจและแสดงรายงานโดยไม่สร้าง EXE ตัวอย่างรันจากราก workspace:

```powershell
python offline-shop/ClientPatch/patch_client_redirect.py .staging/nage9-signup-game-candidate.exe
```

เมื่อต้องการสร้าง **ไฟล์ทดลองใหม่** เพิ่ม `--output` ไปยังโฟลเดอร์ที่มีอยู่แล้ว:

```powershell
python offline-shop/ClientPatch/patch_client_redirect.py .staging/nage9-signup-game-candidate.exe --output .staging/nage9-offline-lab-candidate.exe
```

เครื่องมือปฏิเสธการเขียนทับ input และปฏิเสธ output ที่มีอยู่แล้ว รองรับเฉพาะ SHA256 ของ Client ไทย/HUD รุ่นที่ตรวจแล้ว และ candidate สมัครสมาชิกที่ต่อจากรุ่นนั้น ไม่รองรับ EXE ที่แก้โดยไม่ทราบที่มา

การเปลี่ยนแปลงมีสองตำแหน่ง:

- Call `00601F53` เดิมเรียก WinSock `connect` ผ่าน IAT `006C6A80` เปลี่ยนเป็นเรียก helper ที่ `006C5C00`
- Helper 100 ไบต์อยู่ใน zero padding ที่มีไบต์จริงในไฟล์และอยู่ใน section ที่ executable ไม่ชน signup helper ช่วง `006C5B00..006C5B87` และไม่เปลี่ยนพิกัด UI/ข้อความไทย

ค่าเริ่มต้นเปลี่ยนปลายทางเฉพาะ `AF_INET`, sockaddr ยาว 16 ไบต์, `140.99.98.145:100` ให้เป็น `127.0.0.1:17001` โดย copy sockaddr ไว้บน stack ส่วนตัว ไม่มีการเขียนใส่ buffer ของผู้เรียก Login `6001`, board `7999`, Agent ภายใน `7001` และโฮสต์อื่นไม่เปลี่ยน ค่า `--server-ip`, `--server-port`, `--proxy-port` ใช้ระบุปลายทางที่ยืนยันแล้วได้ ค่าเริ่มต้น `100` มาจาก public Agent endpoint ของชุดเซิร์ฟเวอร์นี้

Helper เก็บ nonvolatile registers, ใช้ x86 stdcall `RET 12`, เรียก WinSock จริงหนึ่งครั้ง และไม่มี API อื่นหลัง `connect` เพื่อคงค่า return/WinSock last error ของคำสั่งนั้น ถ้า local companion ไม่ได้ฟัง `17001` การเชื่อมต่อส่วน Agent ของ candidate จะล้มเหลวตามปกติ จึงใช้ candidate นี้เฉพาะโฟลเดอร์ทดลอง

`test_client_redirect.py` ใช้ Unicorn เฉพาะในเครื่องพัฒนาเพื่อรัน **คำสั่ง x86 ของ helper และ call ที่แก้จริง** จำลองเฉพาะ imported WinSock `connect` ไม่เปิดเกมหรือ socket จริง ตรวจสอง source images ผ่าน 3,790 checks / 540 native wrapper cases รายงานอยู่ที่ `.staging/offline-shop-client-redirect-qa.json` ผลนี้ไม่ใช่การทดสอบซื้อขายร้านออฟไลน์ เข้าเกมใหม่ หรือ persistence ของเซิร์ฟเวอร์
