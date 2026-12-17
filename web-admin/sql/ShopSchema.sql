-- Run only in the dedicated NageWebAdmin database. Compatible with SQL Server 2005 & 2014+.
-- Adds Player Wallets, PromptPay Slip Top-Up, Cumulative Top-Up Tiers, Web Item Mall, and Warehouse Inbox.

IF OBJECT_ID('dbo.ShopSettings','U') IS NULL
BEGIN
 CREATE TABLE dbo.ShopSettings(
  Id int NOT NULL PRIMARY KEY CHECK(Id=1),
  PromptPayNumber nvarchar(32) NOT NULL DEFAULT(N'080-000-0000'),
  PromptPayName nvarchar(100) NOT NULL DEFAULT(N'กรุณาตั้งชื่อบัญชีในหน้า WebAdmin'),
  BankName nvarchar(64) NOT NULL DEFAULT(N'พร้อมเพย์ (PromptPay)'),
  PointsPerBaht int NOT NULL DEFAULT(10) CHECK(PointsPerBaht BETWEEN 1 AND 100000),
  MinTopupBaht int NOT NULL DEFAULT(50) CHECK(MinTopupBaht BETWEEN 1 AND 100000),
  SlipVerifyMode varchar(20) NOT NULL DEFAULT('manual') CHECK(SlipVerifyMode IN('manual','slipok','easyslip','webhook')),
  SlipVerifyEndpoint nvarchar(256) NOT NULL DEFAULT(N''),
  SlipVerifyApiKey nvarchar(1024) NOT NULL DEFAULT(N''),
  PromoSeasonName nvarchar(100) NOT NULL DEFAULT(N'Season 1 — โปรโมชั่นเติมเงินสะสม'),
  UpdatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
 INSERT dbo.ShopSettings(Id) VALUES(1);
END;

IF EXISTS(SELECT 1 FROM sys.columns WHERE object_id=OBJECT_ID('dbo.ShopSettings') AND name='SlipVerifyApiKey' AND max_length > 0 AND max_length < 2048)
 ALTER TABLE dbo.ShopSettings ALTER COLUMN SlipVerifyApiKey nvarchar(1024) NOT NULL;

IF OBJECT_ID('dbo.PlayerWallets','U') IS NULL
BEGIN
 CREATE TABLE dbo.PlayerWallets(
  MemberPropId int NOT NULL PRIMARY KEY,
  LoginId varchar(16) NOT NULL,
  PointsBalance int NOT NULL DEFAULT(0) CHECK(PointsBalance>=0),
  TotalTopupBaht int NOT NULL DEFAULT(0) CHECK(TotalTopupBaht>=0),
  SeasonTopupBaht int NOT NULL DEFAULT(0) CHECK(SeasonTopupBaht>=0),
  SessionStamp nvarchar(64) NOT NULL DEFAULT(N''),
  UpdatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
END;

IF COL_LENGTH('dbo.PlayerWallets','SessionStamp') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD SessionStamp nvarchar(64) NOT NULL CONSTRAINT DF_PlayerWallets_SessionStamp DEFAULT(N'');

IF OBJECT_ID('dbo.PlayerAuthState','U') IS NULL
BEGIN
 CREATE TABLE dbo.PlayerAuthState(
  MemberId nvarchar(32) NOT NULL PRIMARY KEY,
  FailedAttempts int NOT NULL DEFAULT(0),
  LockedUntilUtc datetime2 NULL,
  SessionStamp nvarchar(64) NOT NULL DEFAULT(N'')
 );
END;

IF OBJECT_ID('dbo.TopupOrders','U') IS NULL
BEGIN
 CREATE TABLE dbo.TopupOrders(
  OrderId varchar(32) NOT NULL PRIMARY KEY,
  MemberPropId int NOT NULL,
  LoginId varchar(16) NOT NULL,
  AmountBaht int NOT NULL CHECK(AmountBaht>0),
  PointsAwarded int NOT NULL CHECK(PointsAwarded>0),
  Channel varchar(24) NOT NULL DEFAULT('promptpay_slip'),
  TransferRef nvarchar(64) NULL,
  SlipFileName nvarchar(120) NULL,
  SlipSha256 varchar(64) NULL,
  Status varchar(20) NOT NULL CHECK(Status IN('pending','approved','rejected')),
  Note nvarchar(250) NULL,
  ReviewedBy varchar(32) NULL,
  ReviewedUtc datetime NULL,
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
 CREATE INDEX IX_TopupOrders_Member ON dbo.TopupOrders(MemberPropId,CreatedUtc DESC);
 CREATE INDEX IX_TopupOrders_Status ON dbo.TopupOrders(Status,CreatedUtc DESC);
 CREATE INDEX IX_TopupOrders_SlipSha ON dbo.TopupOrders(SlipSha256);
END;

IF NOT EXISTS(SELECT 1 FROM sys.indexes WHERE object_id=OBJECT_ID('dbo.TopupOrders') AND name='UX_TopupOrders_ActiveRef')
 CREATE UNIQUE INDEX UX_TopupOrders_ActiveRef ON dbo.TopupOrders(TransferRef) WHERE TransferRef IS NOT NULL AND Status IN('pending','approved');
IF NOT EXISTS(SELECT 1 FROM sys.indexes WHERE object_id=OBJECT_ID('dbo.TopupOrders') AND name='UX_TopupOrders_ActiveSha')
 CREATE UNIQUE INDEX UX_TopupOrders_ActiveSha ON dbo.TopupOrders(SlipSha256) WHERE SlipSha256 IS NOT NULL AND Status IN('pending','approved');

IF OBJECT_ID('dbo.PointLedger','U') IS NULL
BEGIN
 CREATE TABLE dbo.PointLedger(
  Id bigint IDENTITY(1,1) NOT NULL PRIMARY KEY,
  MemberPropId int NOT NULL,
  LoginId varchar(16) NOT NULL,
  DeltaPoints int NOT NULL,
  BalanceAfter int NOT NULL,
  Kind varchar(32) NOT NULL,
  RefId varchar(64) NOT NULL,
  Note nvarchar(250) NOT NULL,
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
 CREATE INDEX IX_PointLedger_Member ON dbo.PointLedger(MemberPropId,Id DESC);
END;

IF OBJECT_ID('dbo.TopupTiers','U') IS NULL
BEGIN
 CREATE TABLE dbo.TopupTiers(
  TierId int IDENTITY(1,1) NOT NULL PRIMARY KEY,
  SeasonName nvarchar(100) NOT NULL,
  Title nvarchar(100) NOT NULL,
  Description nvarchar(300) NOT NULL,
  ThresholdBaht int NOT NULL CHECK(ThresholdBaht>0),
  BonusPoints int NOT NULL DEFAULT(0) CHECK(BonusPoints>=0),
  ItemsJson nvarchar(max) NOT NULL,
  Enabled bit NOT NULL DEFAULT(1),
  SortOrder int NOT NULL DEFAULT(0),
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
END;

IF OBJECT_ID('dbo.TopupTierClaims','U') IS NULL
BEGIN
 CREATE TABLE dbo.TopupTierClaims(
  ClaimId bigint IDENTITY(1,1) NOT NULL PRIMARY KEY,
  MemberPropId int NOT NULL,
  LoginId varchar(16) NOT NULL,
  TierId int NOT NULL,
  ClaimedUtc datetime NOT NULL DEFAULT(GETUTCDATE()),
  CONSTRAINT UQ_TopupTierClaims_Member_Tier UNIQUE(MemberPropId,TierId)
 );
END;

IF OBJECT_ID('dbo.MallItems','U') IS NULL
BEGIN
 CREATE TABLE dbo.MallItems(
  MallId int IDENTITY(1,1) NOT NULL PRIMARY KEY,
  Category varchar(32) NOT NULL CHECK(Category IN('fashion_set','fashion_head','vehicle','utility','rare')),
  Title nvarchar(100) NOT NULL,
  Description nvarchar(300) NOT NULL,
  Badge nvarchar(32) NOT NULL DEFAULT(N''),
  PricePoints int NOT NULL CHECK(PricePoints>0),
  ItemsJson nvarchar(max) NOT NULL,
  StockLimit int NULL,
  SoldCount int NOT NULL DEFAULT(0),
  Enabled bit NOT NULL DEFAULT(1),
  SortOrder int NOT NULL DEFAULT(0),
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
END;

IF OBJECT_ID('dbo.PlayerInbox','U') IS NULL
BEGIN
 CREATE TABLE dbo.PlayerInbox(
  InboxId bigint IDENTITY(1,1) NOT NULL PRIMARY KEY,
  MemberPropId int NOT NULL,
  LoginId varchar(16) NOT NULL,
  SourceKind varchar(32) NOT NULL,
  SourceRef varchar(64) NOT NULL,
  Title nvarchar(120) NOT NULL,
  ItemsJson nvarchar(max) NOT NULL,
  Status varchar(20) NOT NULL CHECK(Status IN('pending','delivered')),
  TargetCharId int NULL,
  TargetCharName nvarchar(32) NULL,
  DeliverySummary nvarchar(400) NULL,
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE()),
  DeliveredUtc datetime NULL
 );
 CREATE INDEX IX_PlayerInbox_Member ON dbo.PlayerInbox(MemberPropId,Status,InboxId DESC);
END;

-- Seed default cumulative top-up tiers using verified NAGE.dbo.iteminfo IDs (only when empty).
IF NOT EXISTS(SELECT 1 FROM dbo.TopupTiers)
BEGIN
 INSERT dbo.TopupTiers(SeasonName,Title,Description,ThresholdBaht,BonusPoints,ItemsJson,Enabled,SortOrder)
 VALUES(N'Season 1 — โปรโมชั่นเติมเงินสะสม',N'สะสมครบ 100 บาท — แพ็กเริ่มต้นสายฟาร์ม',N'การ์ดคูณ EXP x2 + การ์ดเปลี่ยนทรงผม + ถุงโชคดี 2 ชิ้น',100,100,N'[{"itemId":43520,"count":1,"label":"การ์ดคูณ EXP x2"},{"itemId":43521,"count":1,"label":"การ์ดเปลี่ยนทรงผม"},{"itemId":43501,"count":2,"label":"ถุงโชคดี"}]',1,10);
 INSERT dbo.TopupTiers(SeasonName,Title,Description,ThresholdBaht,BonusPoints,ItemsJson,Enabled,SortOrder)
 VALUES(N'Season 1 — โปรโมชั่นเติมเงินสะสม',N'สะสมครบ 300 บาท — เซ็ตแฟชั่นฮาวายซัมเมอร์',N'เสื้อฮาวาย + กางเกงฮาวาย + โทรโข่งประกาศเซิร์ฟเวอร์',300,300,N'[{"itemId":33016,"count":1,"label":"เสื้อฮาวาย"},{"itemId":33017,"count":1,"label":"กางเกงฮาวาย"},{"itemId":43525,"count":1,"label":"โทรโข่ง"}]',1,20);
 INSERT dbo.TopupTiers(SeasonName,Title,Description,ThresholdBaht,BonusPoints,ItemsJson,Enabled,SortOrder)
 VALUES(N'Season 1 — โปรโมชั่นเติมเงินสะสม',N'สะสมครบ 500 บาท — เซ็ตทหารป่า + ฮาร์เลย์ 1500cc',N'ชุดทหารป่าครบเซ็ต 3 ชิ้น พร้อมมอเตอร์ไซค์ฮาร์เลย์ 1500cc',500,500,N'[{"itemId":33006,"count":1,"label":"เสื้อทหารป่า"},{"itemId":33007,"count":1,"label":"กางเกงทหารป่า"},{"itemId":36075,"count":1,"label":"หมวกทหารป่า"},{"itemId":41003,"count":1,"label":"ฮาร์เลย์ 1500cc"}]',1,30);
 INSERT dbo.TopupTiers(SeasonName,Title,Description,ThresholdBaht,BonusPoints,ItemsJson,Enabled,SortOrder)
 VALUES(N'Season 1 — โปรโมชั่นเติมเงินสะสม',N'สะสมครบ 1,000 บาท — เซ็ตนักแข่ง Red Racer + เปลวเพลิงสีฟ้า',N'ชุดนักแข่งรถ 3 ชิ้น + มอเตอร์ไซค์เปลวเพลิงสีฟ้า + อัญมณีทองคำ',1000,1200,N'[{"itemId":33010,"count":1,"label":"เสื้อแข่งรถ Red Racer"},{"itemId":33011,"count":1,"label":"กางเกงแข่งรถ"},{"itemId":36079,"count":1,"label":"หมวกกันน็อกแข่งรถ"},{"itemId":41005,"count":1,"label":"มอเตอร์ไซค์เปลวเพลิงสีฟ้า"},{"itemId":45516,"count":1,"label":"อัญมณีทองคำ"}]',1,40);
 INSERT dbo.TopupTiers(SeasonName,Title,Description,ThresholdBaht,BonusPoints,ItemsJson,Enabled,SortOrder)
 VALUES(N'Season 1 — โปรโมชั่นเติมเงินสะสม',N'สะสมครบ 3,000 บาท — เซ็ตนาวิกโยธิน + แขนพระเจ้า + แสงความเร็วสูง',N'ชุดนาวิกโยธินครบเซ็ต + แขนพระเจ้า + พาหนะแสงความเร็วสูง + อัญมณีทองคำ 3 ชิ้น',3000,4000,N'[{"itemId":33008,"count":1,"label":"เสื้อนาวิกโยธิน"},{"itemId":33009,"count":1,"label":"กางเกงนาวิกโยธิน"},{"itemId":36076,"count":1,"label":"หมวกเหล็กนาวิก"},{"itemId":36088,"count":1,"label":"แขนพระเจ้า"},{"itemId":41018,"count":1,"label":"พาหนะแสงความเร็วสูง"},{"itemId":45516,"count":3,"label":"อัญมณีทองคำ"}]',1,50);
END;

-- Seed default Web Mall catalog using verified NAGE.dbo.iteminfo IDs (only when empty).
IF NOT EXISTS(SELECT 1 FROM dbo.MallItems)
BEGIN
 INSERT dbo.MallItems(Category,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES('fashion_set',N'เซ็ตแฟชั่นนาวิกโยธิน (3 ชิ้น)',N'เสื้อนาวิกโยธิน + กางเกงนาวิกโยธิน + หมวกเหล็กนาวิก ครบเซ็ต',N'HOT',1500,N'[{"itemId":33008,"count":1,"label":"เสื้อนาวิกโยธิน"},{"itemId":33009,"count":1,"label":"กางเกงนาวิกโยธิน"},{"itemId":36076,"count":1,"label":"หมวกเหล็กนาวิก"}]',NULL,1,10);
 INSERT dbo.MallItems(Category,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES('fashion_set',N'เซ็ตนักแข่งรถ Red Racer (3 ชิ้น)',N'เสื้อแข่งรถ + กางเกงแข่งรถ + หมวกกันน็อกแข่งรถ สุดเท่',N'HOT',1500,N'[{"itemId":33010,"count":1,"label":"เสื้อแข่งรถ"},{"itemId":33011,"count":1,"label":"กางเกงแข่งรถ"},{"itemId":36079,"count":1,"label":"หมวกกันน็อกแข่งรถ"}]',NULL,1,20);
 INSERT dbo.MallItems(Category,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES('fashion_set',N'เซ็ตซานต้าครอส (3 ชิ้น)',N'เสื้อซานต้า + กางเกงซานต้า + หมวกซานต้า ครบเซ็ต',N'SET',1200,N'[{"itemId":33002,"count":1,"label":"เสื้อซานต้า"},{"itemId":33003,"count":1,"label":"กางเกงซานต้า"},{"itemId":36063,"count":1,"label":"หมวกซานต้า"}]',NULL,1,30);
 INSERT dbo.MallItems(Category,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES('fashion_set',N'เซ็ตนักเรียนหญิง (3 ชิ้น)',N'เสื้อนักเรียนหญิง + กางเกง/กระโปรง + หมวกนักเรียน',N'NEW',1200,N'[{"itemId":33021,"count":1,"label":"เสื้อนักเรียนหญิง"},{"itemId":33022,"count":1,"label":"กางเกงนักเรียนหญิง"},{"itemId":36081,"count":1,"label":"หมวกนักเรียน"}]',NULL,1,40);
 INSERT dbo.MallItems(Category,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES('fashion_set',N'เซ็ตฟุตบอลโลก (3 ชิ้น)',N'เสื้อบอลโลก + กางเกงบอลโลก + หมวกฟุตบอล',N'SET',1000,N'[{"itemId":33012,"count":1,"label":"เสื้อบอลโลก"},{"itemId":33013,"count":1,"label":"กางเกงบอลโลก"},{"itemId":36078,"count":1,"label":"หมวกฟุตบอล"}]',NULL,1,50);
 INSERT dbo.MallItems(Category,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES('fashion_set',N'เซ็ตชุดแต่งงานจีน + ผ้าคลุมเจ้าสาว',N'ชุดแต่งงานมงคลสไตล์จีนพร้อมผ้าคลุมหน้า',N'LIMITED',1400,N'[{"itemId":33018,"count":1,"label":"ชุดแต่งงานจีน"},{"itemId":36083,"count":1,"label":"ผ้าคลุมเจ้าสาว"}]',NULL,1,60);
 INSERT dbo.MallItems(Category,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES('fashion_head',N'แขนเทวดา & แขนปีศาจ (คู่แรร์)',N'เครื่องประดับแขนเทวดา + แขนปีศาจ สุดคลาสสิก',N'RARE',1800,N'[{"itemId":36087,"count":1,"label":"แขนเทวดา"},{"itemId":36086,"count":1,"label":"แขนปีศาจ"}]',NULL,1,70);
 INSERT dbo.MallItems(Category,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES('vehicle',N'มอเตอร์ไซค์ดาวแห่งอนาคต',N'พาหนะแห่งอนาคตขับขี่ไวในเมือง',N'HOT',2000,N'[{"itemId":41006,"count":1,"label":"ดาวแห่งอนาคต"}]',NULL,1,80);
 INSERT dbo.MallItems(Category,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES('vehicle',N'มอเตอร์ไซค์กาลอวกาศสีรุ้ง',N'พาหนะสายรุ้งสุดล้ำระดับท็อป',N'LIMITED',2500,N'[{"itemId":41014,"count":1,"label":"กาลอวกาศสีรุ้ง"}]',NULL,1,90);
 INSERT dbo.MallItems(Category,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES('utility',N'การ์ดคูณ EXP x2',N'เพิ่มประสบการณ์การเก็บเลเวลเป็น 2 เท่า',N'POPULAR',300,N'[{"itemId":43520,"count":1,"label":"การ์ดคูณ EXP x2"}]',NULL,1,100);
 INSERT dbo.MallItems(Category,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES('utility',N'การ์ดเปลี่ยนทรงผม/หน้าตา',N'ปรับแต่งรูปลักษณ์ตัวละครใหม่ได้ตามใจ',N'',250,N'[{"itemId":43521,"count":1,"label":"การ์ดเปลี่ยนทรงผม"}]',NULL,1,110);
 INSERT dbo.MallItems(Category,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES('rare',N'แพ็กอัญมณีทองคำ + ถุงโชคดี',N'อัญมณีทองคำ 1 ชิ้น + ถุงโชคดี 2 ชิ้น',N'HOT',900,N'[{"itemId":45516,"count":1,"label":"อัญมณีทองคำ"},{"itemId":43501,"count":2,"label":"ถุงโชคดี"}]',NULL,1,120);
END;

UPDATE dbo.WebSchemaInfo SET Version=3 WHERE Id=1 AND Product='Nage9WebAdmin' AND Version IN(1,2);
