-- NpcDrop item probability x2. Prepared only; never applied by this package.
-- Connect explicitly to the intended instance and database NAGE.
-- Set ExpectedServer to SELECT CONVERT(nvarchar(128),SERVERPROPERTY('ServerName')).
-- Policy: double non-class90 weights; preserve IDs45000..45499, money fields and gop.
-- Class90 exclusion is conservative preparation policy, not proof every such ID
-- follows the native money branch. Native Map money ID45001 is verified separately.
SET NOCOUNT ON;
SET XACT_ABORT ON;
DECLARE @ExpectedServer nvarchar(128);
SET @ExpectedServer = N'DESKTOP-S75RB4E\SQLEXPRESS';
IF DB_NAME() <> N'NageDropX2_QA_20261215_230714_e36790f3'
BEGIN
    RAISERROR(N'BLOCKED: connect explicitly to database NAGE.',16,1);
    RETURN;
END;
IF @ExpectedServer = N'REPLACE_WITH_EXACT_SERVER_INSTANCE'
   OR ISNULL(CONVERT(nvarchar(128),SERVERPROPERTY('ServerName')),N'') <> @ExpectedServer
BEGIN
    RAISERROR(N'BLOCKED: ExpectedServer must exactly match SERVERPROPERTY(ServerName).',16,1);
    RETURN;
END;
IF OBJECT_ID(N'dbo.NpcDrop',N'U') IS NULL
BEGIN
    RAISERROR(N'BLOCKED: dbo.NpcDrop table not found.',16,1);
    RETURN;
END;
IF (SELECT COUNT(*) FROM sys.columns WHERE object_id=OBJECT_ID(N'dbo.NpcDrop')) <> 8
   OR (SELECT COUNT(*) FROM sys.columns
       WHERE object_id=OBJECT_ID(N'dbo.NpcDrop') AND is_nullable=0
         AND ((name IN (N'di',N'dropid',N'itemid',N'prob',N'minMoney',N'maxMoney',N'gop')
               AND TYPE_NAME(system_type_id)=N'int' AND max_length=4)
           OR (name=N'npcName' AND TYPE_NAME(system_type_id)=N'char' AND max_length=16))) <> 8
   OR COLUMNPROPERTY(OBJECT_ID(N'dbo.NpcDrop'),N'di',N'IsIdentity') <> 1
BEGIN
    RAISERROR(N'BLOCKED: NpcDrop schema differs from the reviewed eight-column int/char16 schema.',16,1);
    RETURN;
END;
IF NOT EXISTS(SELECT 1 FROM sys.indexes i
              JOIN sys.index_columns ic ON ic.object_id=i.object_id AND ic.index_id=i.index_id
              JOIN sys.columns c ON c.object_id=ic.object_id AND c.column_id=ic.column_id
              WHERE i.object_id=OBJECT_ID(N'dbo.NpcDrop') AND i.is_primary_key=1
                AND ic.key_ordinal=1 AND c.name=N'di'
                AND NOT EXISTS(SELECT 1 FROM sys.index_columns x
                               WHERE x.object_id=i.object_id AND x.index_id=i.index_id AND x.key_ordinal>1))
BEGIN
    RAISERROR(N'BLOCKED: reviewed identity primary key di is required.',16,1);
    RETURN;
END;
IF EXISTS(SELECT 1 FROM sys.triggers WHERE parent_id=OBJECT_ID(N'dbo.NpcDrop') AND is_disabled=0)
BEGIN
    RAISERROR(N'BLOCKED: enabled NpcDrop triggers require separate review.',16,1);
    RETURN;
END;

DECLARE @BatchId uniqueidentifier;
SET @BatchId='f77443b9-c41d-43c9-8629-ccd98dbab05e'; -- Paste the exact BatchId returned by Apply.sql.
IF @BatchId IS NULL
BEGIN
    RAISERROR(N'BLOCKED: exact BatchId from Apply.sql is required.',16,1);
    RETURN;
END;
IF OBJECT_ID(N'dbo.NageNpcDropX2Batches',N'U') IS NULL OR OBJECT_ID(N'dbo.NageNpcDropX2Rows',N'U') IS NULL
BEGIN
    RAISERROR(N'BLOCKED: no matching apply audit tables exist.',16,1);
    RETURN;
END;

DECLARE @LockResult int;
BEGIN TRY
    BEGIN TRANSACTION;
    EXEC @LockResult=sys.sp_getapplock @Resource=N'NageNpcDrop.ItemProbabilityX2',
         @LockMode=N'Exclusive',@LockOwner=N'Transaction',@LockTimeout=0;
    IF @LockResult<0 RAISERROR(N'BLOCKED: another drop-rule transaction holds the lock.',16,1);

    DECLARE @LockRows int,@ExpectedRows int;
    SELECT @LockRows=COUNT(*) FROM dbo.NpcDrop WITH(UPDLOCK,HOLDLOCK);
    IF NOT EXISTS(SELECT 1 FROM dbo.NageNpcDropX2Batches WITH(UPDLOCK,HOLDLOCK)
                  WHERE BatchId=@BatchId AND SchemaVersion=1 AND RolledBackUtc IS NULL)
        RAISERROR(N'BLOCKED: batch missing, already rolled back, or wrong version.',16,1);
    SELECT @ExpectedRows=SnapshotRows FROM dbo.NageNpcDropX2Batches WHERE BatchId=@BatchId;
    IF (SELECT COUNT(*) FROM dbo.NageNpcDropX2Rows WHERE BatchId=@BatchId)<>@ExpectedRows
        RAISERROR(N'BLOCKED: backup row count differs from ledger.',16,1);
IF EXISTS(SELECT di,dropid,itemid,CONVERT(binary(16),npcName),prob,minMoney,maxMoney,gop FROM dbo.NpcDrop EXCEPT SELECT di,DropId,ItemId,NpcNameBytes,CONVERT(int,AfterProb),MinMoney,MaxMoney,Gop FROM dbo.NageNpcDropX2Rows WHERE BatchId=@BatchId)
   OR EXISTS(SELECT di,DropId,ItemId,NpcNameBytes,CONVERT(int,AfterProb),MinMoney,MaxMoney,Gop FROM dbo.NageNpcDropX2Rows WHERE BatchId=@BatchId EXCEPT SELECT di,dropid,itemid,CONVERT(binary(16),npcName),prob,minMoney,maxMoney,gop FROM dbo.NpcDrop)

    BEGIN
        RAISERROR(N'BLOCKED: NpcDrop changed since apply. Rollback refuses to overwrite later edits/inserts/deletes.',16,1);
    END;
    UPDATE d SET prob=b.BeforeProb
    FROM dbo.NpcDrop d JOIN dbo.NageNpcDropX2Rows b ON b.di=d.di AND b.BatchId=@BatchId
    WHERE d.prob<>b.BeforeProb;
IF EXISTS(SELECT di,dropid,itemid,CONVERT(binary(16),npcName),prob,minMoney,maxMoney,gop FROM dbo.NpcDrop EXCEPT SELECT di,DropId,ItemId,NpcNameBytes,CONVERT(int,BeforeProb),MinMoney,MaxMoney,Gop FROM dbo.NageNpcDropX2Rows WHERE BatchId=@BatchId)
   OR EXISTS(SELECT di,DropId,ItemId,NpcNameBytes,CONVERT(int,BeforeProb),MinMoney,MaxMoney,Gop FROM dbo.NageNpcDropX2Rows WHERE BatchId=@BatchId EXCEPT SELECT di,dropid,itemid,CONVERT(binary(16),npcName),prob,minMoney,maxMoney,gop FROM dbo.NpcDrop)

        RAISERROR(N'BLOCKED: exact post-rollback comparison failed.',16,1);
    UPDATE dbo.NageNpcDropX2Batches SET RolledBackUtc=GETUTCDATE() WHERE BatchId=@BatchId;
    COMMIT TRANSACTION;
    SELECT N'ROLLED_BACK' AS Status,@BatchId AS BatchId,@ExpectedRows AS SnapshotRows;

END TRY
BEGIN CATCH
    IF @@TRANCOUNT>0 ROLLBACK TRANSACTION;
    DECLARE @Failure nvarchar(2048);
    SET @Failure=ERROR_MESSAGE();
    RAISERROR(N'%s',16,1,@Failure);
    RETURN;
END CATCH;
