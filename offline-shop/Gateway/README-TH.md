Gateway นี้เป็นต้นแบบสำหรับร้านผู้เล่นออฟไลน์ ต้องทดสอบร่วมกับ Client/Agent/Map/System จริงก่อนใช้งานกับผู้เล่น ระบบจำลอง TCP/WebSocket ผ่านแล้ว แต่ยังไม่ได้ยืนยันการซื้อขายของ engine จริง

การรับส่งเกมเป็น raw binary tunnel: ไม่ถอดรหัส ไม่สร้าง heartbeat ของเกม ไม่ replay packet และไม่เขียน SQL. ข้อความเกมที่ไหลเข้าจากไคลเอนต์ถูกส่งต่อเหมือนเดิม; ฝั่ง Agent ตรวจ protocol/authentication ของเกมเดิมต่อไป. ระบบนี้ไม่ใช่ระบบยืนยันบัญชีเกมหรือระบบย้ายเงิน/ไอเทมใหม่

ตั้ง `settings.json` ให้ `UpstreamHost` เป็น IP ของ listener ผู้เล่นบนเครื่องนี้และ `UpstreamPort` เป็นพอร์ตผู้เล่น Agent. ชุดที่ตรวจเดิมใช้พอร์ต100; พอร์ต7001เป็นช่องภายในระหว่างเซิร์ฟเวอร์ จึงใช้แทนกันไม่ได้. รับเฉพาะ loopback หรือ IP ที่กำหนดอยู่บน NIC ของเครื่องนี้ ไม่รับ hostname หรือ backend เครื่องอื่น

Production รับ HTTPS เท่านั้น ต้องกำหนด `LocalMachineThumbprint` ของ certificate ใน `LocalMachine\My` ที่ยังไม่หมดอายุ มี private key และชื่อ/IPตรงกับ URLที่ companion ใช้. โปรแกรมไม่สร้าง certificate และไม่ปิดการตรวจ certificate ฝั่งลูกค้าให้เอง. เริ่มด้วย `NageOfflineShopGateway.exe --config settings.json`. รองรับ SCM ชื่อ service `Nage9OfflineShop` ผ่าน WindowsServices hosting; การรัน console ยังใช้คำสั่งเดียวกัน โปรแกรมไม่ติดตั้ง service ให้เอง

สัญญา API:

- WebSocket `/tunnel`: ข้อความแรกเป็น JSON text `{type:"ready",token:"...",sessionId:"...",prototype:true}`; token เป็น random32bytes แบบ Base64URL และแสดงครั้งเดียว ระบบเก็บเฉพาะ SHA256 ของ token. เกมใช้ WS binary ทั้งสองทิศทาง
- Server frame เป็น `ushort little-endian payloadLength` ตามด้วย payload. เฉพาะ payloadสองไบต์ opcode`2A7E` จึงตั้ง `shopActive=true`; opcode`2A82`สองไบต์จึงล้าง. ไม่ใช้ create request เป็นหลักฐานเปิดสำเร็จ และไม่ใช้ broadcast`2A80`ที่ยังยืนยันเจ้าของไม่ได้
- Companion ส่ง text `{"type":"detach"}` เมื่อผู้ใช้สั่งขายออฟไลน์. ถ้ายังไม่เห็น ACKเปิดร้าน จะตอบ `{type:"detach-rejected",reason:"shop-not-active"}` และคงการเชื่อมต่อเดิม
- เมื่ออนุมัติ จะปิดทาง C→S ก่อนตอบ `{type:"detached"}` แล้วปิด WS output แต่คง native upstream ไว้อ่าน/drain. Companion ต้องรอคำตอบนี้ก่อนยุติ processเกมที่ตนเป็นเจ้าของ เพื่อไม่ให้ graceful logout/ปิดร้านถูกส่งเข้าเกมก่อน detach
- ถ้า WSหายเองโดยไม่มีคำสั่ง detach จะปิด native upstream ตามปกติ แม้เคยเห็น ACKเปิดร้าน
- GET `/session/status` ใช้ header `Authorization: Bearer <token>` เท่านั้น; คืน `{sessionId,state,shopActive,prototype:true,enginePlaytested:false}` ของ sessionนั้น. `state`เป็น`attached`หรือ`detached`; tokenไม่ถูกต้องหรือ sessionปิดแล้วได้401
- POST `/session/close` ใช้ bearerเดียวกัน ปิดเฉพาะ upstreamของ sessionนั้น; ไม่ตรวจหรือแก้บัญชีเกม ไม่ takeoverบัญชีอื่น และไม่เรียก SQL. ไม่มี APIสำหรับ enumerate sessionทั้งหมด

Tokenไม่มีเวลา expiryแยก: ใช้ได้ตราบที่ sessionยังอยู่และเป็นสิทธิ์ควบคุมร้านนั้น จึงต้องเก็บในที่เก็บ secretของ companionและไม่ใส่ URL/log. ไม่มีการกู้ sessionหลัง gatewayหรือเครื่อง restart. เมื่อปิด service จะปิดทุก native connection เพื่อให้เกมเดิมทำ logout cleanup

จำนวน sessionถูกจำกัดด้วย `MaxSessions` (ค่าเริ่มต้น200). Server payloadไม่เกิน65535bytes, WS binary messageไม่เกินค่าที่ตั้งไว้ (เริ่มต้น65536), controltextไม่เกิน1024. WS binaryเป็นเพียง chunkของTCP จึงไม่ได้ตรวจขนาด encrypted packetของเกมใหม่; Agentเดิมยังเป็นผู้ตรวจ. การถือ socketไว้ไม่ได้เพิ่มการรับประกัน SQL atomicity/crash recoveryนอกเหนือระบบเดิม

ทดสอบแยก: `dotnet run --project tests/Gateway.Tests.csproj -- <report.json>` ใช้เฉพาะ synthetic TCP backendบน loopbackและ HTTPfixtureที่ต้องมี `Testing=true`, URLloopback และ environment `NAGE_OFFLINE_SHOP_TEST_MODE=1` พร้อมกัน. Fixtureไม่เปิดเกมหรืออ่าน/เขียนSQL และไม่อนุญาต HTTPบน wildcard/Production
