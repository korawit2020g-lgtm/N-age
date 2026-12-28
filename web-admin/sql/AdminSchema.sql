-- Run only in the dedicated Web Admin database. Does not alter NAGE procedures.
IF OBJECT_ID('dbo.WebSchemaInfo','U') IS NULL
BEGIN
 CREATE TABLE dbo.WebSchemaInfo(Id int NOT NULL PRIMARY KEY CHECK(Id=1),Product varchar(32) NOT NULL,Version int NOT NULL);
 INSERT dbo.WebSchemaInfo(Id,Product,Version) VALUES(1,'Nage9WebAdmin',1);
END;
IF OBJECT_ID('dbo.AdminUsers','U') IS NULL
CREATE TABLE dbo.AdminUsers(
 Id int IDENTITY(1,1) NOT NULL PRIMARY KEY,
 UserName varchar(32) NOT NULL UNIQUE,
 PasswordHash nvarchar(512) NOT NULL,
 Role varchar(16) NOT NULL CHECK(Role IN('owner','editor','viewer')),
 Enabled bit NOT NULL DEFAULT(1),
 SecurityStamp varchar(64) NOT NULL,
 FailedLogins int NOT NULL DEFAULT(0),
 LockedUntil datetime NULL,
 CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
);
IF OBJECT_ID('dbo.AdminAuditLog','U') IS NULL
CREATE TABLE dbo.AdminAuditLog(
 Id bigint IDENTITY(1,1) NOT NULL PRIMARY KEY,
 ActorId int NOT NULL,Actor varchar(32) NOT NULL,Action varchar(64) NOT NULL,
 Target nvarchar(100) NOT NULL,Reason nvarchar(250) NOT NULL,
 BeforeJson nvarchar(max) NULL,AfterJson nvarchar(max) NULL,
 Ip varchar(64) NOT NULL,CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
);
IF NOT EXISTS(SELECT 1 FROM sys.indexes WHERE object_id=OBJECT_ID('dbo.AdminAuditLog') AND name='IX_AdminAuditLog_Created')
CREATE INDEX IX_AdminAuditLog_Created ON dbo.AdminAuditLog(CreatedUtc DESC);
IF OBJECT_ID('dbo.PackedBackups','U') IS NULL
CREATE TABLE dbo.PackedBackups(
 BackupId varchar(32) NOT NULL PRIMARY KEY,
 CharId int NOT NULL,Scope varchar(16) NOT NULL CHECK(Scope IN('inventory','skills','equipment')),
 Actor varchar(32) NOT NULL,Reason nvarchar(250) NOT NULL,
 BeforeJson nvarchar(max) NOT NULL,AfterHash varchar(64) NOT NULL,
 RestoredFrom varchar(32) NULL,CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
);
IF NOT EXISTS(SELECT 1 FROM sys.indexes WHERE object_id=OBJECT_ID('dbo.PackedBackups') AND name='IX_PackedBackups_Char')
CREATE INDEX IX_PackedBackups_Char ON dbo.PackedBackups(CharId,CreatedUtc DESC);
UPDATE dbo.WebSchemaInfo SET Version=2 WHERE Id=1 AND Product='Nage9WebAdmin' AND Version=1;
