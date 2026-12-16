-- Optional additive content-definition backups in the dedicated Admin database.
-- Explicit setup only. Does not change NAGE tables/procedures or Version2.
SET NOCOUNT ON;
SET XACT_ABORT ON;
IF OBJECT_ID(N'dbo.WebSchemaInfo',N'U') IS NULL
BEGIN
 RAISERROR(N'Install the Admin schema before ContentSchema.sql.',16,1);
 RETURN;
END;
IF NOT EXISTS(SELECT 1 FROM dbo.WebSchemaInfo WHERE Id=1 AND Product='Nage9WebAdmin' AND Version IN(2,3))
BEGIN
 RAISERROR(N'ContentSchema.sql requires the dedicated Nage9WebAdmin schema Version2 or 3.',16,1);
 RETURN;
END;
DECLARE @ContentOwnTransaction bit;
SET @ContentOwnTransaction=0;
IF @@TRANCOUNT=0
BEGIN
 BEGIN TRANSACTION;
 SET @ContentOwnTransaction=1;
END
ELSE SAVE TRANSACTION NageContentSchema;
BEGIN TRY
 IF OBJECT_ID(N'dbo.ContentBackups',N'U') IS NULL
 CREATE TABLE dbo.ContentBackups(
  BackupId varchar(32) NOT NULL PRIMARY KEY,
  Resource varchar(8) NOT NULL CONSTRAINT CK_ContentBackups_Resource CHECK(Resource IN('items','npcs','spawns','shops')),
  DefinitionId int NOT NULL,
  Actor varchar(32) NOT NULL,
  Reason nvarchar(250) NOT NULL,
  BeforeJson nvarchar(max) NOT NULL,
  AfterJson nvarchar(max) NOT NULL,
  BeforeHash varchar(64) NOT NULL,
  AfterHash varchar(64) NOT NULL,
  ChangedFieldsJson nvarchar(1000) NOT NULL,
  RestoredFrom varchar(32) NULL,
  CreatedUtc datetime NOT NULL DEFAULT(GETUTCDATE())
 );
 -- Only the exact two-resource constraint shipped by this tool may be
 -- replaced. Unknown Resource expressions fail closed; unrelated checks stay.
 DECLARE @ContentChecks TABLE(Name sysname,Normalized nvarchar(max),Kind int);
 INSERT @ContentChecks(Name,Normalized,Kind)
 SELECT name,LOWER(REPLACE(REPLACE(REPLACE(REPLACE(REPLACE(REPLACE(REPLACE(REPLACE(definition,
  N'[',N''),N']',N''),N'(',N''),N')',N''),N' ',N''),NCHAR(9),N''),NCHAR(10),N''),NCHAR(13),N'')),0
 FROM sys.check_constraints
 WHERE parent_object_id=OBJECT_ID(N'dbo.ContentBackups') AND LOWER(definition) LIKE N'%resource%';
 UPDATE @ContentChecks SET Kind=1 WHERE Normalized IN(
  N'resourcein''items'',''npcs''',
  N'resource=''items''orresource=''npcs''',
  N'resource=''npcs''orresource=''items''');
 UPDATE @ContentChecks SET Kind=2 WHERE Normalized IN(
  N'resourcein''items'',''npcs'',''spawns'',''shops''',
  N'resource=''items''orresource=''npcs''orresource=''spawns''orresource=''shops''',
  N'resource=''shops''orresource=''spawns''orresource=''npcs''orresource=''items''');
 IF (SELECT COUNT(*) FROM @ContentChecks)<>1 OR EXISTS(SELECT 1 FROM @ContentChecks WHERE Kind=0)
  RAISERROR(N'Unknown ContentBackups Resource CHECK. No constraint or backup row was changed.',16,1);
 IF EXISTS(SELECT 1 FROM dbo.ContentBackups WITH(UPDLOCK,HOLDLOCK) WHERE Resource NOT IN('items','npcs','spawns','shops'))
  RAISERROR(N'ContentBackups contains unknown resources. Migration was not applied.',16,1);
 DECLARE @ContentCheckName sysname,@ContentKind int,@ContentSql nvarchar(max);
 SELECT @ContentCheckName=Name,@ContentKind=Kind FROM @ContentChecks;
 IF @ContentKind=1
 BEGIN
  SET @ContentSql=N'ALTER TABLE dbo.ContentBackups DROP CONSTRAINT '+QUOTENAME(@ContentCheckName);
  EXEC sp_executesql @ContentSql;
  ALTER TABLE dbo.ContentBackups WITH CHECK ADD CONSTRAINT CK_ContentBackups_Resource CHECK(Resource IN('items','npcs','spawns','shops'));
 END
 ELSE
 BEGIN
  SET @ContentSql=N'ALTER TABLE dbo.ContentBackups WITH CHECK CHECK CONSTRAINT '+QUOTENAME(@ContentCheckName);
  EXEC sp_executesql @ContentSql;
 END;
 IF NOT EXISTS(SELECT 1 FROM sys.indexes WHERE object_id=OBJECT_ID(N'dbo.ContentBackups') AND name=N'IX_ContentBackups_Definition')
  CREATE INDEX IX_ContentBackups_Definition ON dbo.ContentBackups(Resource,DefinitionId,CreatedUtc DESC);
 IF @ContentOwnTransaction=1 COMMIT TRANSACTION;
END TRY
BEGIN CATCH
 IF @ContentOwnTransaction=1 AND XACT_STATE()<>0 ROLLBACK TRANSACTION;
 ELSE IF @ContentOwnTransaction=0 AND XACT_STATE()=1 ROLLBACK TRANSACTION NageContentSchema;
 DECLARE @ContentError nvarchar(2048);
 SET @ContentError=ERROR_MESSAGE();
 RAISERROR(N'%s',16,1,@ContentError);
END CATCH;
