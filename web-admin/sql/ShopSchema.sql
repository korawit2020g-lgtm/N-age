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

-- TMWeasy Automatic PromptPay QR columns on ShopSettings (idempotent upgrade for existing DBs)
IF COL_LENGTH('dbo.ShopSettings','TmwEnabled') IS NULL
 ALTER TABLE dbo.ShopSettings ADD TmwEnabled bit NOT NULL CONSTRAINT DF_ShopSettings_TmwEnabled DEFAULT(1);
IF COL_LENGTH('dbo.ShopSettings','TmwApiUrl') IS NULL
 ALTER TABLE dbo.ShopSettings ADD TmwApiUrl nvarchar(256) NOT NULL CONSTRAINT DF_ShopSettings_TmwApiUrl DEFAULT(N'https://tmwallet.thaighost.net/apipp.php');
IF COL_LENGTH('dbo.ShopSettings','TmwUser') IS NULL
 ALTER TABLE dbo.ShopSettings ADD TmwUser nvarchar(64) NOT NULL CONSTRAINT DF_ShopSettings_TmwUser DEFAULT(N'rebirth2027');
IF COL_LENGTH('dbo.ShopSettings','TmwPassword') IS NULL
 ALTER TABLE dbo.ShopSettings ADD TmwPassword nvarchar(1024) NOT NULL CONSTRAINT DF_ShopSettings_TmwPassword DEFAULT(N'123456');
IF COL_LENGTH('dbo.ShopSettings','TmwConId') IS NULL
 ALTER TABLE dbo.ShopSettings ADD TmwConId nvarchar(32) NOT NULL CONSTRAINT DF_ShopSettings_TmwConId DEFAULT(N'111812');
IF COL_LENGTH('dbo.ShopSettings','TmwPromptPayType') IS NULL
 ALTER TABLE dbo.ShopSettings ADD TmwPromptPayType varchar(8) NOT NULL CONSTRAINT DF_ShopSettings_TmwPromptPayType DEFAULT('03');
IF COL_LENGTH('dbo.ShopSettings','TmwPromptPayNo') IS NULL
 ALTER TABLE dbo.ShopSettings ADD TmwPromptPayNo nvarchar(32) NOT NULL CONSTRAINT DF_ShopSettings_TmwPromptPayNo DEFAULT(N'004999144376810');
IF COL_LENGTH('dbo.ShopSettings','TmwPromptPayName') IS NULL
 ALTER TABLE dbo.ShopSettings ADD TmwPromptPayName nvarchar(100) NOT NULL CONSTRAINT DF_ShopSettings_TmwPromptPayName DEFAULT(N'กรวิชญ์ นวมจิตต์');
IF COL_LENGTH('dbo.ShopSettings','TmwAccode') IS NULL
 ALTER TABLE dbo.ShopSettings ADD TmwAccode nvarchar(1024) NOT NULL CONSTRAINT DF_ShopSettings_TmwAccode DEFAULT(N'');
IF COL_LENGTH('dbo.ShopSettings','TmwAccountNo') IS NULL
 ALTER TABLE dbo.ShopSettings ADD TmwAccountNo nvarchar(32) NOT NULL CONSTRAINT DF_ShopSettings_TmwAccountNo DEFAULT(N'');
IF COL_LENGTH('dbo.ShopSettings','TmwDummyMode') IS NULL
 ALTER TABLE dbo.ShopSettings ADD TmwDummyMode bit NOT NULL CONSTRAINT DF_ShopSettings_TmwDummyMode DEFAULT(0);

-- Persistent TMWeasy QR payment session audit log (prevents tampering, replay, and tracks every QR created)
IF OBJECT_ID('dbo.TmwPaySessions','U') IS NULL
BEGIN
 CREATE TABLE dbo.TmwPaySessions(
  IdPay varchar(64) NOT NULL PRIMARY KEY,
  MemberPropId int NOT NULL,
  LoginId varchar(16) NOT NULL,
  AmountBaht int NOT NULL CHECK(AmountBaht>0),
  AmountExact decimal(12,2) NOT NULL DEFAULT(0),
  PointsPreview int NOT NULL DEFAULT(0),
  Channel varchar(24) NOT NULL DEFAULT('web_member'),
  Status varchar(20) NOT NULL DEFAULT('open') CHECK(Status IN('open','confirmed','cancelled','expired')),
  OrderId varchar(32) NULL,
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE()),
  ExpiresUtc datetime NULL,
  ConfirmedUtc datetime NULL
 );
 CREATE INDEX IX_TmwPaySessions_Member ON dbo.TmwPaySessions(MemberPropId,CreatedUtc DESC);
 CREATE INDEX IX_TmwPaySessions_Status ON dbo.TmwPaySessions(Status,CreatedUtc DESC);
END;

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

-- =====================================================================
-- v2.7.0 Retro QoL, Rewards & Redeem Pack (SQL Server 2014+ compatible)
-- =====================================================================

-- 1. Online Points & Daily Check-in columns on PlayerWallets
IF COL_LENGTH('dbo.PlayerWallets','OnlinePoints') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD OnlinePoints int NOT NULL CONSTRAINT DF_PlayerWallets_OnlinePoints DEFAULT(0) CHECK(OnlinePoints>=0);
IF COL_LENGTH('dbo.PlayerWallets','LastOnlineRewardUtc') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD LastOnlineRewardUtc datetime NULL;
IF COL_LENGTH('dbo.PlayerWallets','LastDailyCheckinDate') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD LastDailyCheckinDate date NULL;
IF COL_LENGTH('dbo.PlayerWallets','DailyCheckinStreak') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD DailyCheckinStreak int NOT NULL CONSTRAINT DF_PlayerWallets_DailyCheckinStreak DEFAULT(0);

-- 2. Discord URL & Online/Daily reward tuning on ShopSettings
IF COL_LENGTH('dbo.ShopSettings','DiscordUrl') IS NULL
 ALTER TABLE dbo.ShopSettings ADD DiscordUrl nvarchar(256) NOT NULL CONSTRAINT DF_ShopSettings_DiscordUrl DEFAULT(N'');
IF COL_LENGTH('dbo.ShopSettings','OnlinePointsPerPulse') IS NULL
 ALTER TABLE dbo.ShopSettings ADD OnlinePointsPerPulse int NOT NULL CONSTRAINT DF_ShopSettings_OnlinePointsPerPulse DEFAULT(5);
IF COL_LENGTH('dbo.ShopSettings','OnlinePulseMinutes') IS NULL
 ALTER TABLE dbo.ShopSettings ADD OnlinePulseMinutes int NOT NULL CONSTRAINT DF_ShopSettings_OnlinePulseMinutes DEFAULT(15);
IF COL_LENGTH('dbo.ShopSettings','DailyCheckinOnlinePoints') IS NULL
 ALTER TABLE dbo.ShopSettings ADD DailyCheckinOnlinePoints int NOT NULL CONSTRAINT DF_ShopSettings_DailyCheckinOnlinePoints DEFAULT(20);

-- 3. MallItems CurrencyType ('points' | 'online' | 'event') + 'online_shop' Category
IF COL_LENGTH('dbo.MallItems','CurrencyType') IS NULL
 ALTER TABLE dbo.MallItems ADD CurrencyType varchar(16) NOT NULL CONSTRAINT DF_MallItems_CurrencyType DEFAULT('points') CONSTRAINT CK_MallItems_CurrencyType CHECK(CurrencyType IN('points','online','event'));

DECLARE @catChk sysname;
SELECT TOP 1 @catChk = cc.name
FROM sys.check_constraints cc
JOIN sys.columns col ON col.object_id = cc.parent_object_id AND col.column_id = cc.parent_column_id
WHERE cc.parent_object_id = OBJECT_ID(N'dbo.MallItems') AND col.name = 'Category' AND cc.name <> N'CK_MallItems_Category';
IF @catChk IS NOT NULL
 EXEC(N'ALTER TABLE dbo.MallItems DROP CONSTRAINT [' + @catChk + N']');
IF NOT EXISTS(SELECT 1 FROM sys.check_constraints WHERE parent_object_id = OBJECT_ID(N'dbo.MallItems') AND name = N'CK_MallItems_Category')
 ALTER TABLE dbo.MallItems ADD CONSTRAINT CK_MallItems_Category CHECK(Category IN('fashion_set','fashion_head','vehicle','utility','rare','online_shop'));

EXEC(N'IF NOT EXISTS(SELECT 1 FROM dbo.MallItems WHERE CurrencyType=''online'')
BEGIN
 INSERT dbo.MallItems(Category,CurrencyType,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES(''online_shop'',''online'',N''การ์ดคูณ EXP x2 (แต้มออนไลน์)'',N''แลกได้ฟรีด้วยแต้มออนไลน์ที่ได้จากการอยู่ในเกม'',N''FREE'',50,N''[{"itemId":43520,"count":1,"label":"การ์ดคูณ EXP x2"}]'',NULL,1,200);
 INSERT dbo.MallItems(Category,CurrencyType,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES(''online_shop'',''online'',N''การ์ดเปลี่ยนทรงผม (แต้มออนไลน์)'',N''เปลี่ยนสไตล์ทรงผมหรือใบหน้าตัวละครได้ทันที'',N''ONLINE'',40,N''[{"itemId":43521,"count":1,"label":"การ์ดเปลี่ยนทรงผม"}]'',NULL,1,210);
 INSERT dbo.MallItems(Category,CurrencyType,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES(''online_shop'',''online'',N''ถุงโชคดี x2 (แต้มออนไลน์)'',N''สุ่มรับไอเทมและของรางวัลภายในเกม 2 ถุง'',N''HOT'',30,N''[{"itemId":43501,"count":2,"label":"ถุงโชคดี"}]'',NULL,1,220);
 INSERT dbo.MallItems(Category,CurrencyType,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder)
 VALUES(''online_shop'',''online'',N''โทรโข่ง x2 (แต้มออนไลน์)'',N''ประกาศข้อความทั้งเซิร์ฟเวอร์ 2 ชิ้น'',N''ONLINE'',25,N''[{"itemId":43525,"count":2,"label":"โทรโข่ง"}]'',NULL,1,230);
END;');

-- 4. Redeem Codes
IF OBJECT_ID('dbo.RedeemCodes','U') IS NULL
BEGIN
 CREATE TABLE dbo.RedeemCodes(
  CodeId int IDENTITY(1,1) NOT NULL PRIMARY KEY,
  Code varchar(32) NOT NULL CONSTRAINT UQ_RedeemCodes_Code UNIQUE,
  Title nvarchar(100) NOT NULL,
  BonusPoints int NOT NULL DEFAULT(0) CHECK(BonusPoints>=0),
  BonusOnlinePoints int NOT NULL DEFAULT(0) CHECK(BonusOnlinePoints>=0),
  ItemsJson nvarchar(max) NOT NULL,
  MaxUses int NULL,
  UsedCount int NOT NULL DEFAULT(0),
  ExpiresUtc datetime NULL,
  Enabled bit NOT NULL DEFAULT(1),
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
END;

IF OBJECT_ID('dbo.RedeemCodeClaims','U') IS NULL
BEGIN
 CREATE TABLE dbo.RedeemCodeClaims(
  ClaimId bigint IDENTITY(1,1) NOT NULL PRIMARY KEY,
  CodeId int NOT NULL,
  MemberPropId int NOT NULL,
  LoginId varchar(16) NOT NULL,
  ClaimedUtc datetime NOT NULL DEFAULT(GETUTCDATE()),
  CONSTRAINT UQ_RedeemCodeClaims_Code_Member UNIQUE(CodeId,MemberPropId)
 );
END;

IF NOT EXISTS(SELECT 1 FROM dbo.RedeemCodes)
BEGIN
 INSERT dbo.RedeemCodes(Code,Title,BonusPoints,BonusOnlinePoints,ItemsJson,MaxUses,ExpiresUtc,Enabled)
 VALUES('WELCOME2026',N'ของขวัญต้อนรับผู้เล่นใหม่',0,100,N'[{"itemId":43520,"count":1,"label":"การ์ดคูณ EXP x2"},{"itemId":43501,"count":2,"label":"ถุงโชคดี"}]',NULL,NULL,1);
END;

-- 5. Level-Up Rewards
IF OBJECT_ID('dbo.LevelRewards','U') IS NULL
BEGIN
 CREATE TABLE dbo.LevelRewards(
  RewardId int IDENTITY(1,1) NOT NULL PRIMARY KEY,
  RequiredLevel int NOT NULL CONSTRAINT UQ_LevelRewards_RequiredLevel UNIQUE CHECK(RequiredLevel BETWEEN 1 AND 300),
  Title nvarchar(100) NOT NULL,
  Description nvarchar(250) NOT NULL,
  BonusPoints int NOT NULL DEFAULT(0) CHECK(BonusPoints>=0),
  BonusOnlinePoints int NOT NULL DEFAULT(0) CHECK(BonusOnlinePoints>=0),
  ItemsJson nvarchar(max) NOT NULL,
  Enabled bit NOT NULL DEFAULT(1),
  SortOrder int NOT NULL DEFAULT(0)
 );
END;

IF OBJECT_ID('dbo.LevelRewardClaims','U') IS NULL
BEGIN
 CREATE TABLE dbo.LevelRewardClaims(
  ClaimId bigint IDENTITY(1,1) NOT NULL PRIMARY KEY,
  MemberPropId int NOT NULL,
  LoginId varchar(16) NOT NULL,
  RewardId int NOT NULL,
  CharPropId int NOT NULL,
  CharName nvarchar(32) NOT NULL,
  ClaimedUtc datetime NOT NULL DEFAULT(GETUTCDATE()),
  CONSTRAINT UQ_LevelRewardClaims_Member_Reward UNIQUE(MemberPropId,RewardId)
 );
END;

IF NOT EXISTS(SELECT 1 FROM dbo.LevelRewards)
BEGIN
 INSERT dbo.LevelRewards(RequiredLevel,Title,Description,BonusPoints,BonusOnlinePoints,ItemsJson,Enabled,SortOrder)
 VALUES(10,N'บรรลุ Lv 10 — เริ่มต้นการผจญภัย',N'ถุงโชคดี 1 ชิ้น + 20 แต้มออนไลน์',0,20,N'[{"itemId":43501,"count":1,"label":"ถุงโชคดี"}]',1,10);
 INSERT dbo.LevelRewards(RequiredLevel,Title,Description,BonusPoints,BonusOnlinePoints,ItemsJson,Enabled,SortOrder)
 VALUES(30,N'บรรลุ Lv 30 — นักสู้หน้าใหม่',N'การ์ดคูณ EXP x2 + 30 แต้มออนไลน์',0,30,N'[{"itemId":43520,"count":1,"label":"การ์ดคูณ EXP x2"}]',1,20);
 INSERT dbo.LevelRewards(RequiredLevel,Title,Description,BonusPoints,BonusOnlinePoints,ItemsJson,Enabled,SortOrder)
 VALUES(50,N'บรรลุ Lv 50 — เปลี่ยนลุคสุดเท่',N'การ์ดเปลี่ยนทรงผม + ถุงโชคดี 2 ชิ้น + 50 แต้มออนไลน์',0,50,N'[{"itemId":43521,"count":1,"label":"การ์ดเปลี่ยนทรงผม"},{"itemId":43501,"count":2,"label":"ถุงโชคดี"}]',1,30);
 INSERT dbo.LevelRewards(RequiredLevel,Title,Description,BonusPoints,BonusOnlinePoints,ItemsJson,Enabled,SortOrder)
 VALUES(70,N'บรรลุ Lv 70 — เสียงดังทั้งเมือง',N'โทรโข่ง 2 ชิ้น + การ์ดคูณ EXP x2 + 70 แต้มออนไลน์',0,70,N'[{"itemId":43525,"count":2,"label":"โทรโข่ง"},{"itemId":43520,"count":1,"label":"การ์ดคูณ EXP x2"}]',1,40);
 INSERT dbo.LevelRewards(RequiredLevel,Title,Description,BonusPoints,BonusOnlinePoints,ItemsJson,Enabled,SortOrder)
 VALUES(80,N'บรรลุ Lv 80 — แฟชั่นซัมเมอร์เสื้อ',N'เสื้อฮาวาย + 80 แต้มออนไลน์',0,80,N'[{"itemId":33016,"count":1,"label":"เสื้อฮาวาย"}]',1,50);
 INSERT dbo.LevelRewards(RequiredLevel,Title,Description,BonusPoints,BonusOnlinePoints,ItemsJson,Enabled,SortOrder)
 VALUES(90,N'บรรลุ Lv 90 — แฟชั่นซัมเมอร์กางเกง',N'กางเกงฮาวาย + 100 แต้มออนไลน์',0,100,N'[{"itemId":33017,"count":1,"label":"กางเกงฮาวาย"}]',1,60);
 INSERT dbo.LevelRewards(RequiredLevel,Title,Description,BonusPoints,BonusOnlinePoints,ItemsJson,Enabled,SortOrder)
 VALUES(100,N'บรรลุ Lv 100 — เส้นทางฮีโร่',N'อัญมณีทองคำ 1 ชิ้น + การ์ดคูณ EXP x2 + 150 แต้มออนไลน์',0,150,N'[{"itemId":45516,"count":1,"label":"อัญมณีทองคำ"},{"itemId":43520,"count":1,"label":"การ์ดคูณ EXP x2"}]',1,70);
 INSERT dbo.LevelRewards(RequiredLevel,Title,Description,BonusPoints,BonusOnlinePoints,ItemsJson,Enabled,SortOrder)
 VALUES(110,N'บรรลุ Lv 110 — ตำนานนักซิ่ง',N'มอเตอร์ไซค์ฮาร์เลย์ 1500cc + 200 แต้มออนไลน์',0,200,N'[{"itemId":41003,"count":1,"label":"ฮาร์เลย์ 1500cc"}]',1,80);
END;

-- 6. Boss Schedules
IF OBJECT_ID('dbo.BossSchedules','U') IS NULL
BEGIN
 CREATE TABLE dbo.BossSchedules(
  BossId int IDENTITY(1,1) NOT NULL PRIMARY KEY,
  BossName nvarchar(80) NOT NULL,
  MapName nvarchar(80) NOT NULL,
  SpawnTimesCsv nvarchar(200) NOT NULL,
  Note nvarchar(160) NOT NULL DEFAULT(N''),
  Enabled bit NOT NULL DEFAULT(1),
  SortOrder int NOT NULL DEFAULT(0)
 );
END;

IF NOT EXISTS(SELECT 1 FROM dbo.BossSchedules)
BEGIN
 INSERT dbo.BossSchedules(BossName,MapName,SpawnTimesCsv,Note,Enabled,SortOrder)
 VALUES(N'บอสสนามกลาง (Field Boss)',N'Field 1',N'02:00,06:00,10:00,14:00,18:00,22:00',N'เกิดทุก 4 ชั่วโมง (เวลาไทย UTC+7)',1,10);
 INSERT dbo.BossSchedules(BossName,MapName,SpawnTimesCsv,Note,Enabled,SortOrder)
 VALUES(N'บอสดันเจี้ยน 1',N'Dungeon 1-2',N'00:30,04:30,08:30,12:30,16:30,20:30',N'เหมาะกับปาร์ตี้เริ่มต้น-กลาง',1,20);
 INSERT dbo.BossSchedules(BossName,MapName,SpawnTimesCsv,Note,Enabled,SortOrder)
 VALUES(N'บอสดันเจี้ยน 3',N'Dungeon 3-2',N'01:00,07:00,13:00,19:00',N'ดรอปของแรร์ระดับสูง',1,30);
 INSERT dbo.BossSchedules(BossName,MapName,SpawnTimesCsv,Note,Enabled,SortOrder)
 VALUES(N'บอสไทม์วอลล์ (Twall Boss)',N'Twall Boss',N'12:00,20:00,23:00',N'บอสใหญ่ประจำวัน รางวัลพิเศษ',1,40);
END;

-- =====================================================================
-- v3.0.0 Economy, Craft, Mission, VIP, Office & Item Recovery Pack
-- (SQL Server 2014 SP3 compatible; WebSchemaInfo.Version remains 3)
-- =====================================================================

-- 1. EventPoints (EP), VIP perks & online minutes tracking on PlayerWallets
IF COL_LENGTH('dbo.PlayerWallets','EventPoints') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD EventPoints int NOT NULL CONSTRAINT DF_PlayerWallets_EventPoints DEFAULT(0) CHECK(EventPoints>=0);
IF COL_LENGTH('dbo.PlayerWallets','VipTier') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD VipTier tinyint NOT NULL CONSTRAINT DF_PlayerWallets_VipTier DEFAULT(0);
IF COL_LENGTH('dbo.PlayerWallets','VipExpiresUtc') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD VipExpiresUtc datetime NULL;
IF COL_LENGTH('dbo.PlayerWallets','VipPackageId') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD VipPackageId int NULL;
IF COL_LENGTH('dbo.PlayerWallets','VipDiscountPct') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD VipDiscountPct int NOT NULL CONSTRAINT DF_PlayerWallets_VipDiscountPct DEFAULT(0) CHECK(VipDiscountPct BETWEEN 0 AND 80);
IF COL_LENGTH('dbo.PlayerWallets','VipOnlineMultiplier') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD VipOnlineMultiplier int NOT NULL CONSTRAINT DF_PlayerWallets_VipOnlineMultiplier DEFAULT(1) CHECK(VipOnlineMultiplier BETWEEN 1 AND 10);
IF COL_LENGTH('dbo.PlayerWallets','VipCheckinBonusOp') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD VipCheckinBonusOp int NOT NULL CONSTRAINT DF_PlayerWallets_VipCheckinBonusOp DEFAULT(0) CHECK(VipCheckinBonusOp>=0);
IF COL_LENGTH('dbo.PlayerWallets','VipCheckinBonusEp') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD VipCheckinBonusEp int NOT NULL CONSTRAINT DF_PlayerWallets_VipCheckinBonusEp DEFAULT(0) CHECK(VipCheckinBonusEp>=0);
IF COL_LENGTH('dbo.PlayerWallets','DailyOnlineMinutes') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD DailyOnlineMinutes int NOT NULL CONSTRAINT DF_PlayerWallets_DailyOnlineMinutes DEFAULT(0);
IF COL_LENGTH('dbo.PlayerWallets','DailyOnlineDate') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD DailyOnlineDate date NULL;
IF COL_LENGTH('dbo.PlayerWallets','WeeklyOnlineMinutes') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD WeeklyOnlineMinutes int NOT NULL CONSTRAINT DF_PlayerWallets_WeeklyOnlineMinutes DEFAULT(0);
IF COL_LENGTH('dbo.PlayerWallets','WeeklyOnlineKey') IS NULL
 ALTER TABLE dbo.PlayerWallets ADD WeeklyOnlineKey varchar(16) NOT NULL CONSTRAINT DF_PlayerWallets_WeeklyOnlineKey DEFAULT('');

-- 2. Extend MallItems.CurrencyType to allow ('points','online','event') & RedeemCodes.BonusEventPoints
IF COL_LENGTH('dbo.RedeemCodes','BonusEventPoints') IS NULL
 ALTER TABLE dbo.RedeemCodes ADD BonusEventPoints int NOT NULL CONSTRAINT DF_RedeemCodes_BonusEventPoints DEFAULT(0) CHECK(BonusEventPoints>=0);

DECLARE @curChk sysname;
SELECT TOP 1 @curChk = cc.name
FROM sys.check_constraints cc
JOIN sys.columns col ON col.object_id = cc.parent_object_id AND col.column_id = cc.parent_column_id
WHERE cc.parent_object_id = OBJECT_ID(N'dbo.MallItems') AND col.name = 'CurrencyType' AND cc.name <> N'CK_MallItems_CurrencyType';
IF @curChk IS NOT NULL
 EXEC(N'ALTER TABLE dbo.MallItems DROP CONSTRAINT [' + @curChk + N']');
IF NOT EXISTS(SELECT 1 FROM sys.check_constraints WHERE parent_object_id = OBJECT_ID(N'dbo.MallItems') AND name = N'CK_MallItems_CurrencyType')
 EXEC(N'ALTER TABLE dbo.MallItems ADD CONSTRAINT CK_MallItems_CurrencyType CHECK(CurrencyType IN(''points'',''online'',''event''));');

-- 3. Craft System (CraftRecipes & CraftLogs)
IF OBJECT_ID('dbo.CraftRecipes','U') IS NULL
BEGIN
 CREATE TABLE dbo.CraftRecipes(
  RecipeId int IDENTITY(1,1) NOT NULL PRIMARY KEY,
  Category varchar(24) NOT NULL CHECK(Category IN('weapon','costume','vehicle','rare','etc')),
  Title nvarchar(100) NOT NULL,
  Description nvarchar(300) NOT NULL DEFAULT(N''),
  ResultItemId int NOT NULL,
  ResultCount int NOT NULL DEFAULT(1) CHECK(ResultCount BETWEEN 1 AND 255),
  MaterialsJson nvarchar(max) NOT NULL,
  CostPoints int NOT NULL DEFAULT(0) CHECK(CostPoints>=0),
  CostOnlinePoints int NOT NULL DEFAULT(0) CHECK(CostOnlinePoints>=0),
  CostEventPoints int NOT NULL DEFAULT(0) CHECK(CostEventPoints>=0),
  SuccessRatePct int NOT NULL DEFAULT(100) CHECK(SuccessRatePct BETWEEN 1 AND 100),
  KeepMaterialsOnFail bit NOT NULL DEFAULT(0),
  Enabled bit NOT NULL DEFAULT(1),
  SortOrder int NOT NULL DEFAULT(0),
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
END;

IF OBJECT_ID('dbo.CraftLogs','U') IS NULL
BEGIN
 CREATE TABLE dbo.CraftLogs(
  LogId bigint IDENTITY(1,1) NOT NULL PRIMARY KEY,
  MemberPropId int NOT NULL,
  LoginId varchar(16) NOT NULL,
  CharPropId int NOT NULL,
  CharName nvarchar(32) NOT NULL,
  RecipeId int NOT NULL,
  Title nvarchar(100) NOT NULL,
  CostPoints int NOT NULL,
  CostOnlinePoints int NOT NULL,
  CostEventPoints int NOT NULL,
  SuccessRatePct int NOT NULL,
  Succeeded bit NOT NULL,
  KeptMaterials bit NOT NULL,
  DeliveryMode varchar(24) NOT NULL,
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
 CREATE INDEX IX_CraftLogs_Member ON dbo.CraftLogs(MemberPropId,LogId DESC);
END;

IF NOT EXISTS(SELECT 1 FROM dbo.CraftRecipes)
BEGIN
 INSERT dbo.CraftRecipes(Category,Title,Description,ResultItemId,ResultCount,MaterialsJson,CostPoints,CostOnlinePoints,CostEventPoints,SuccessRatePct,KeepMaterialsOnFail,Enabled,SortOrder)
 VALUES('weapon',N'คราฟต์การ์ดคูณ EXP x2 (พิเศษ)',N'ใช้ถุงโชคดี 2 ชิ้น + แต้มออนไลน์เพื่อหลอมเป็นการ์ดคูณ EXP x2',43520,1,N'[{"itemId":43501,"count":2,"label":"ถุงโชคดี"}]',0,20,0,100,1,1,10);
 INSERT dbo.CraftRecipes(Category,Title,Description,ResultItemId,ResultCount,MaterialsJson,CostPoints,CostOnlinePoints,CostEventPoints,SuccessRatePct,KeepMaterialsOnFail,Enabled,SortOrder)
 VALUES('costume',N'คราฟต์ชุดนาวิกโยธิน (เสื้อ)',N'ใช้อัญมณีทองคำ 1 ชิ้น + EP เพื่อสร้างเสื้อนาวิกโยธิน',33008,1,N'[{"itemId":45516,"count":1,"label":"อัญมณีทองคำ"}]',0,0,20,85,1,1,20);
 INSERT dbo.CraftRecipes(Category,Title,Description,ResultItemId,ResultCount,MaterialsJson,CostPoints,CostOnlinePoints,CostEventPoints,SuccessRatePct,KeepMaterialsOnFail,Enabled,SortOrder)
 VALUES('vehicle',N'คราฟต์มอเตอร์ไซค์ฮาร์เลย์ 1500cc',N'ใช้อัญมณีทองคำ 2 ชิ้น + EP เพื่อประกอบฮาร์เลย์ 1500cc',41003,1,N'[{"itemId":45516,"count":2,"label":"อัญมณีทองคำ"}]',0,50,30,75,1,1,30);
 INSERT dbo.CraftRecipes(Category,Title,Description,ResultItemId,ResultCount,MaterialsJson,CostPoints,CostOnlinePoints,CostEventPoints,SuccessRatePct,KeepMaterialsOnFail,Enabled,SortOrder)
 VALUES('rare',N'หลอมอัญมณีทองคำ (Gold Gem)',N'ใช้ถุงโชคดี 3 ชิ้น + แต้ม EP หลอมเป็นอัญมณีทองคำ',45516,1,N'[{"itemId":43501,"count":3,"label":"ถุงโชคดี"}]',0,30,10,80,0,1,40);
 INSERT dbo.CraftRecipes(Category,Title,Description,ResultItemId,ResultCount,MaterialsJson,CostPoints,CostOnlinePoints,CostEventPoints,SuccessRatePct,KeepMaterialsOnFail,Enabled,SortOrder)
 VALUES('etc',N'คราฟต์โทรโข่งประกาศ x2',N'ใช้การ์ดเปลี่ยนทรงผม 1 ใบ แลกเป็นโทรโข่ง 2 ชิ้น',43525,2,N'[{"itemId":43521,"count":1,"label":"การ์ดเปลี่ยนทรงผม"}]',0,10,0,100,1,1,50);
END;

-- 4. Daily & Weekly Missions (Missions & MissionClaims)
IF OBJECT_ID('dbo.Missions','U') IS NULL
BEGIN
 CREATE TABLE dbo.Missions(
  MissionId int IDENTITY(1,1) NOT NULL PRIMARY KEY,
  PeriodType varchar(16) NOT NULL CHECK(PeriodType IN('daily','weekly')),
  MissionType varchar(24) NOT NULL CHECK(MissionType IN('online_minutes','checkin_streak','boss_kill')),
  TargetNpcPropId int NULL,
  TargetValue int NOT NULL CHECK(TargetValue>0),
  Title nvarchar(100) NOT NULL,
  Description nvarchar(300) NOT NULL DEFAULT(N''),
  RewardPoints int NOT NULL DEFAULT(0) CHECK(RewardPoints>=0),
  RewardOnlinePoints int NOT NULL DEFAULT(0) CHECK(RewardOnlinePoints>=0),
  RewardEventPoints int NOT NULL DEFAULT(0) CHECK(RewardEventPoints>=0),
  ItemsJson nvarchar(max) NOT NULL DEFAULT(N'[]'),
  Enabled bit NOT NULL DEFAULT(1),
  SortOrder int NOT NULL DEFAULT(0),
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
END;

IF OBJECT_ID('dbo.MissionClaims','U') IS NULL
BEGIN
 CREATE TABLE dbo.MissionClaims(
  ClaimId bigint IDENTITY(1,1) NOT NULL PRIMARY KEY,
  MemberPropId int NOT NULL,
  LoginId varchar(16) NOT NULL,
  MissionId int NOT NULL,
  PeriodKey varchar(16) NOT NULL,
  RewardPoints int NOT NULL,
  RewardOnlinePoints int NOT NULL,
  RewardEventPoints int NOT NULL,
  InboxId bigint NULL,
  ClaimedUtc datetime NOT NULL DEFAULT(GETUTCDATE()),
  CONSTRAINT UQ_MissionClaims_Member_Mission_Period UNIQUE(MemberPropId,MissionId,PeriodKey)
 );
END;

IF NOT EXISTS(SELECT 1 FROM dbo.Missions)
BEGIN
 INSERT dbo.Missions(PeriodType,MissionType,TargetNpcPropId,TargetValue,Title,Description,RewardPoints,RewardOnlinePoints,RewardEventPoints,ItemsJson,Enabled,SortOrder)
 VALUES('daily','online_minutes',NULL,60,N'ภารกิจรายวัน: ออนไลน์ครบ 60 นาที',N'สะสมเวลาออนไลน์ในเกมครบ 60 นาทีภายในวันนี้ รับแต้มกิจกรรม EP และถุงโชคดี',0,20,10,N'[{"itemId":43501,"count":1,"label":"ถุงโชคดี"}]',1,10);
 INSERT dbo.Missions(PeriodType,MissionType,TargetNpcPropId,TargetValue,Title,Description,RewardPoints,RewardOnlinePoints,RewardEventPoints,ItemsJson,Enabled,SortOrder)
 VALUES('daily','boss_kill',NULL,1,N'ภารกิจรายวัน: ล่าบอสประจำวัน 1 ตัว',N'สังหารบอสที่บันทึกใน BossKill อย่างน้อย 1 ตัวภายในวันนี้',0,30,15,N'[]',1,20);
 INSERT dbo.Missions(PeriodType,MissionType,TargetNpcPropId,TargetValue,Title,Description,RewardPoints,RewardOnlinePoints,RewardEventPoints,ItemsJson,Enabled,SortOrder)
 VALUES('weekly','checkin_streak',NULL,5,N'ภารกิจรายสัปดาห์: เช็คอินต่อเนื่อง 5 วัน',N'เช็คอินรายวันต่อเนื่องครบ 5 วัน รับแต้ม EP และการ์ดคูณ EXP x2',0,50,30,N'[{"itemId":43520,"count":1,"label":"การ์ดคูณ EXP x2"}]',1,30);
 INSERT dbo.Missions(PeriodType,MissionType,TargetNpcPropId,TargetValue,Title,Description,RewardPoints,RewardOnlinePoints,RewardEventPoints,ItemsJson,Enabled,SortOrder)
 VALUES('weekly','online_minutes',NULL,300,N'ภารกิจรายสัปดาห์: ออนไลน์ครบ 300 นาที',N'สะสมเวลาออนไลน์ในสัปดาห์นี้ครบ 300 นาที รับอัญมณีทองคำและ EP',0,80,40,N'[{"itemId":45516,"count":1,"label":"อัญมณีทองคำ"}]',1,40);
END;

-- 5. VIP Membership Packages (7-day & 30-day)
IF OBJECT_ID('dbo.VipPackages','U') IS NULL
BEGIN
 CREATE TABLE dbo.VipPackages(
  PackageId int IDENTITY(1,1) NOT NULL PRIMARY KEY,
  Title nvarchar(100) NOT NULL,
  Description nvarchar(300) NOT NULL DEFAULT(N''),
  DurationDays int NOT NULL CHECK(DurationDays BETWEEN 1 AND 365),
  PricePoints int NOT NULL CHECK(PricePoints>0),
  MallDiscountPct int NOT NULL DEFAULT(10) CHECK(MallDiscountPct BETWEEN 0 AND 80),
  OnlineMultiplier int NOT NULL DEFAULT(2) CHECK(OnlineMultiplier BETWEEN 1 AND 10),
  CheckinBonusOp int NOT NULL DEFAULT(20) CHECK(CheckinBonusOp>=0),
  CheckinBonusEp int NOT NULL DEFAULT(5) CHECK(CheckinBonusEp>=0),
  Enabled bit NOT NULL DEFAULT(1),
  SortOrder int NOT NULL DEFAULT(0)
 );
END;

IF NOT EXISTS(SELECT 1 FROM dbo.VipPackages)
BEGIN
 INSERT dbo.VipPackages(Title,Description,DurationDays,PricePoints,MallDiscountPct,OnlineMultiplier,CheckinBonusOp,CheckinBonusEp,Enabled,SortOrder)
 VALUES(N'VIP 7 วัน (Silver Pass)',N'รับแต้มออนไลน์ x2 • เช็คอินโบนัส +20 OP / +5 EP • ส่วนลดเว็บมอลล์ 10% • ป้าย [VIP] บน Ranking',7,500,10,2,20,5,1,10);
 INSERT dbo.VipPackages(Title,Description,DurationDays,PricePoints,MallDiscountPct,OnlineMultiplier,CheckinBonusOp,CheckinBonusEp,Enabled,SortOrder)
 VALUES(N'VIP 30 วัน (Gold Pass)',N'รับแต้มออนไลน์ x2 • เช็คอินโบนัส +40 OP / +10 EP • ส่วนลดเว็บมอลล์ 15% • ป้าย [VIP] บน Ranking',30,1500,15,2,40,10,1,20);
END;

-- 6. Item Recovery Requests (RECOVER ITEM)
IF OBJECT_ID('dbo.RecoveryRequests','U') IS NULL
BEGIN
 CREATE TABLE dbo.RecoveryRequests(
  RequestId bigint IDENTITY(1,1) NOT NULL PRIMARY KEY,
  MemberPropId int NOT NULL,
  LoginId varchar(16) NOT NULL,
  CharPropId int NOT NULL,
  CharName nvarchar(32) NOT NULL,
  BackupId varchar(32) NULL,
  ItemId int NOT NULL,
  ItemCount int NOT NULL DEFAULT(1) CHECK(ItemCount BETWEEN 1 AND 255),
  ItemName nvarchar(64) NOT NULL,
  Reason nvarchar(250) NOT NULL,
  Status varchar(20) NOT NULL DEFAULT('pending') CHECK(Status IN('pending','approved','rejected')),
  AdminNote nvarchar(250) NULL,
  ReviewedBy varchar(32) NULL,
  ReviewedUtc datetime NULL,
  InboxId bigint NULL,
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
 CREATE INDEX IX_RecoveryRequests_Status ON dbo.RecoveryRequests(Status,RequestId DESC);
 CREATE INDEX IX_RecoveryRequests_Member ON dbo.RecoveryRequests(MemberPropId,RequestId DESC);
END;

-- =====================================================================
-- v3.1.0 Upgrade-Break Auto-Recovery System (NageBoard itemtradeYYMMDD)
-- =====================================================================

IF OBJECT_ID('dbo.UpgradeRecoverySettings','U') IS NULL
BEGIN
 CREATE TABLE dbo.UpgradeRecoverySettings(
  Id int NOT NULL PRIMARY KEY CHECK(Id=1),
  Enabled bit NOT NULL DEFAULT(1),
  RetentionDays int NOT NULL DEFAULT(7) CHECK(RetentionDays BETWEEN 1 AND 30),
  MinGrade tinyint NOT NULL DEFAULT(1) CHECK(MinGrade BETWEEN 0 AND 10),
  CurrencyType varchar(16) NOT NULL DEFAULT('points') CHECK(CurrencyType IN('points','online','event')),
  FeeGrade0 int NOT NULL DEFAULT(50) CHECK(FeeGrade0>=0),
  FeeGrade1 int NOT NULL DEFAULT(50) CHECK(FeeGrade1>=0),
  FeeGrade2 int NOT NULL DEFAULT(100) CHECK(FeeGrade2>=0),
  FeeGrade3 int NOT NULL DEFAULT(150) CHECK(FeeGrade3>=0),
  FeeGrade4 int NOT NULL DEFAULT(200) CHECK(FeeGrade4>=0),
  FeeGrade5 int NOT NULL DEFAULT(500) CHECK(FeeGrade5>=0),
  FeeGrade6 int NOT NULL DEFAULT(1000) CHECK(FeeGrade6>=0),
  FeeGrade7 int NOT NULL DEFAULT(2000) CHECK(FeeGrade7>=0),
  FeeGrade8 int NOT NULL DEFAULT(3500) CHECK(FeeGrade8>=0),
  FeeGrade9 int NOT NULL DEFAULT(5000) CHECK(FeeGrade9>=0),
  FeeGrade10 int NOT NULL DEFAULT(8000) CHECK(FeeGrade10>=0),
  UpdatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
 INSERT dbo.UpgradeRecoverySettings(Id) VALUES(1);
END;

IF OBJECT_ID('dbo.UpgradeBreakLogs','U') IS NULL
BEGIN
 CREATE TABLE dbo.UpgradeBreakLogs(
  BreakId bigint IDENTITY(1,1) NOT NULL PRIMARY KEY,
  EventKey varchar(64) NOT NULL CONSTRAINT UQ_UpgradeBreakLogs_EventKey UNIQUE,
  SourceTable varchar(32) NOT NULL,
  SourceRowId int NOT NULL,
  MemberPropId int NOT NULL,
  LoginId varchar(16) NOT NULL,
  CharPropId int NOT NULL,
  CharName nvarchar(32) NOT NULL,
  ItemId int NOT NULL,
  ItemName nvarchar(80) NOT NULL,
  UpgradeGrade tinyint NOT NULL DEFAULT(0),
  ProdId bigint NOT NULL DEFAULT(0),
  MapId int NOT NULL DEFAULT(0),
  BrokenUtc datetime NOT NULL,
  ExpiresUtc datetime NOT NULL,
  Status varchar(20) NOT NULL DEFAULT('available') CHECK(Status IN('available','recovered','expired')),
  FeeCurrency varchar(16) NULL,
  FeeAmount int NULL,
  DeliveryMode varchar(24) NULL,
  TargetCharId int NULL,
  TargetCharName nvarchar(32) NULL,
  MailIdx int NULL,
  InboxId bigint NULL,
  RecoveredBy varchar(32) NULL,
  RecoveredUtc datetime NULL,
  Note nvarchar(250) NULL,
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
 CREATE INDEX IX_UpgradeBreakLogs_Member ON dbo.UpgradeBreakLogs(MemberPropId,Status,BreakId DESC);
 CREATE INDEX IX_UpgradeBreakLogs_Status ON dbo.UpgradeBreakLogs(Status,ExpiresUtc);
END;
