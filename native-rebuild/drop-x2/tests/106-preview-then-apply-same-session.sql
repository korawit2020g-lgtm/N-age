-- NpcDrop item probability x2. Prepared only; never applied by this package.
-- Connect explicitly to the intended instance and database NAGE.
-- Set ExpectedServer to SELECT CONVERT(nvarchar(128),SERVERPROPERTY('ServerName')).
-- Policy: double non-class90 weights; preserve IDs45000..45499, money fields and gop.
-- Class90 exclusion is conservative preparation policy, not proof every such ID
-- follows the native money branch. Native Map money ID45001 is verified separately.
SET NOCOUNT ON;
SET XACT_ABORT ON;
-- Rerunnable in one session: remove temp tables left by an earlier run.
IF OBJECT_ID('tempdb..#NpcScopeReferences') IS NOT NULL DROP TABLE #NpcScopeReferences;
IF OBJECT_ID('tempdb..#BossScopeReferences') IS NOT NULL DROP TABLE #BossScopeReferences;
IF OBJECT_ID('tempdb..#ScopeIssues') IS NOT NULL DROP TABLE #ScopeIssues;
IF OBJECT_ID('tempdb..#SelectedGroups') IS NOT NULL DROP TABLE #SelectedGroups;
IF OBJECT_ID('tempdb..#Plan') IS NOT NULL DROP TABLE #Plan;
IF OBJECT_ID('tempdb..#Groups') IS NOT NULL DROP TABLE #Groups;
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

-- Actual normal NPC IDs must come from the reviewed read-only discovery export.
-- This is a data-scope requirement, not a permission/confirmation flag.
DECLARE @NormalNpcIds TABLE(propid int NOT NULL PRIMARY KEY);
-- BEGIN VERIFIED NORMAL NPC IDS
INSERT @NormalNpcIds(propid) VALUES(101);
INSERT @NormalNpcIds(propid) VALUES(102);
-- END VERIFIED NORMAL NPC IDS
IF OBJECT_ID(N'dbo.npcinfo',N'U') IS NULL OR OBJECT_ID(N'dbo.BossQuest',N'U') IS NULL
   OR COL_LENGTH(N'dbo.npcinfo',N'propid') IS NULL
   OR COL_LENGTH(N'dbo.npcinfo',N'norm_drop') IS NULL
   OR COL_LENGTH(N'dbo.BossQuest',N'npcpropid') IS NULL
BEGIN
    RAISERROR(N'BLOCKED: reviewed npcinfo/BossQuest scope schema is required.',16,1);
    RETURN;
END;
IF (SELECT COUNT(*) FROM sys.columns WHERE object_id=OBJECT_ID(N'dbo.npcinfo')
      AND name IN(N'propid',N'norm_drop') AND TYPE_NAME(system_type_id)=N'int'
      AND max_length=4 AND is_nullable=0)<>2
   OR (SELECT COUNT(*) FROM sys.columns WHERE object_id=OBJECT_ID(N'dbo.BossQuest')
       AND name=N'npcpropid' AND TYPE_NAME(system_type_id)=N'int'
       AND max_length=4 AND is_nullable=0)<>1
BEGIN
    RAISERROR(N'BLOCKED: native scope IDs/groups must use the reviewed non-null int schema.',16,1);
    RETURN;
END;
SELECT n.propid,n.norm_drop INTO #NpcScopeReferences FROM dbo.npcinfo n;
SELECT b.npcpropid INTO #BossScopeReferences FROM dbo.BossQuest b;
CREATE TABLE #ScopeIssues(Issue nvarchar(100),PropId int NULL,DropId int NULL);
IF NOT EXISTS(SELECT 1 FROM @NormalNpcIds)
    INSERT #ScopeIssues VALUES(N'EMPTY_VERIFIED_NORMAL_NPC_SCOPE',NULL,NULL);
INSERT #ScopeIssues
SELECT N'NPC_ID_MISSING_OR_DUPLICATE',a.propid,NULL
FROM @NormalNpcIds a LEFT JOIN #NpcScopeReferences n ON n.propid=a.propid
GROUP BY a.propid HAVING COUNT(n.propid)<>1;
INSERT #ScopeIssues
SELECT N'INVALID_NATIVE_NORMAL_DROP_GROUP',n.propid,n.norm_drop
FROM #NpcScopeReferences n JOIN @NormalNpcIds a ON a.propid=n.propid
WHERE n.norm_drop IS NULL OR n.norm_drop<0 OR n.norm_drop>255;
INSERT #ScopeIssues
SELECT N'NPC_IS_BOSSQUEST_PROTECTED',a.propid,n.norm_drop
FROM @NormalNpcIds a JOIN #NpcScopeReferences n ON n.propid=a.propid
WHERE EXISTS(SELECT 1 FROM #BossScopeReferences b WHERE b.npcpropid=a.propid);
SELECT DISTINCT n.norm_drop AS dropid INTO #SelectedGroups
FROM #NpcScopeReferences n JOIN @NormalNpcIds a ON a.propid=n.propid
WHERE n.norm_drop BETWEEN 1 AND 255;
IF NOT EXISTS(SELECT 1 FROM #SelectedGroups)
    INSERT #ScopeIssues VALUES(N'NO_EFFECTIVE_NORMAL_DROP_GROUP',NULL,NULL);
-- Native copies norm_drop into one byte, so other NPCs are matched on the low byte.
INSERT #ScopeIssues
SELECT DISTINCT CASE WHEN n.norm_drop BETWEEN 0 AND 255 THEN N'GROUP_SHARED_WITH_UNREVIEWED_NPC'
                     ELSE N'GROUP_SHARED_VIA_NORM_DROP_LOW_BYTE' END,n.propid,n.norm_drop
FROM #NpcScopeReferences n JOIN #SelectedGroups g ON g.dropid=(CONVERT(bigint,n.norm_drop)&255)
WHERE NOT EXISTS(SELECT 1 FROM @NormalNpcIds a WHERE a.propid=n.propid);
INSERT #ScopeIssues
SELECT DISTINCT N'GROUP_USED_BY_BOSSQUEST_NPC',n.propid,n.norm_drop
FROM #NpcScopeReferences n JOIN #SelectedGroups g ON g.dropid=(CONVERT(bigint,n.norm_drop)&255)
WHERE EXISTS(SELECT 1 FROM #BossScopeReferences b WHERE b.npcpropid=n.propid);
INSERT #ScopeIssues
SELECT N'GROUP_MISSING_DROP_DATA',NULL,g.dropid FROM #SelectedGroups g
WHERE NOT EXISTS(SELECT 1 FROM dbo.NpcDrop d WHERE d.dropid=g.dropid);

SELECT di,dropid,itemid,CONVERT(binary(16),npcName) AS NpcNameBytes,
       prob AS BeforeProb,
       CASE WHEN itemid BETWEEN 45000 AND 45499
                  OR NOT EXISTS(SELECT 1 FROM #SelectedGroups g WHERE g.dropid=d.dropid)
            THEN CONVERT(bigint,prob) ELSE CONVERT(bigint,prob)*2 END AS AfterProb,
       minMoney,maxMoney,gop,
       CASE WHEN itemid BETWEEN 45000 AND 45499 THEN 1 ELSE 0 END AS PreservedClass90,
       CASE WHEN EXISTS(SELECT 1 FROM #SelectedGroups g WHERE g.dropid=d.dropid)
            THEN 1 ELSE 0 END AS SelectedScope
INTO #Plan
FROM dbo.NpcDrop d;
SELECT dropid,COUNT(*) AS EntryCount,
       SUM(CONVERT(bigint,BeforeProb)) AS BeforeTotal,
       SUM(AfterProb) AS ProposedTotal,
       CASE WHEN MAX(SelectedScope)=0 THEN N'NOT_SELECTED_UNCHANGED'
            WHEN COUNT(*)>50 THEN N'BLOCKED: more than50 entries'
            WHEN MIN(BeforeProb)<0 THEN N'BLOCKED: negative probability'
            WHEN SUM(AfterProb)>10000000 THEN N'BLOCKED: proposed total exceeds10000000'
            WHEN dropid<1 OR dropid>255 THEN N'BLOCKED: native group is unsigned byte1..255'
            ELSE N'OK' END AS GroupStatus
INTO #Groups
FROM #Plan GROUP BY dropid;

SELECT COUNT(*) AS SnapshotRows,
       SUM(CASE WHEN AfterProb<>BeforeProb THEN 1 ELSE 0 END) AS ChangedItemRows,
       SUM(PreservedClass90) AS PreservedClass90Rows,
       (SELECT COUNT(*) FROM #Plan WHERE SelectedScope=1 AND(BeforeProb<0 OR itemid<1 OR itemid>65535
                                          OR dropid<1 OR dropid>255)) AS BlockedRows,
       (SELECT COUNT(*) FROM #Groups WHERE GroupStatus NOT IN(N'OK',N'NOT_SELECTED_UNCHANGED')) AS BlockedGroups,
       (SELECT COUNT(*) FROM #ScopeIssues) AS ScopeIssues,
       CASE WHEN NOT EXISTS(SELECT 1 FROM #Plan WHERE SelectedScope=1 AND(BeforeProb<0 OR itemid<1 OR itemid>65535
                                                      OR dropid<1 OR dropid>255))
                 AND NOT EXISTS(SELECT 1 FROM #Groups WHERE GroupStatus NOT IN(N'OK',N'NOT_SELECTED_UNCHANGED'))
                 AND NOT EXISTS(SELECT 1 FROM #ScopeIssues)
                 AND EXISTS(SELECT 1 FROM #Plan WHERE SelectedScope=1)
            THEN N'ELIGIBLE_FOR_REVIEWED_APPLY' ELSE N'BLOCKED' END AS PlanStatus
FROM #Plan;
SELECT * FROM #ScopeIssues ORDER BY Issue,PropId,DropId;
SELECT di,dropid,itemid,BeforeProb,AfterProb,
       CASE WHEN BeforeProb<0 THEN N'BLOCKED: negative probability'
            WHEN itemid<1 OR itemid>65535 THEN N'BLOCKED: native item ID must fit nonzero uint16'
            WHEN dropid<1 OR dropid>255 THEN N'BLOCKED: native group1..255'
            ELSE N'OK' END AS RowStatus
FROM #Plan WHERE SelectedScope=1 AND(BeforeProb<0 OR itemid<1 OR itemid>65535 OR dropid<1 OR dropid>255);
SELECT * FROM #Groups ORDER BY dropid;
SELECT di,dropid,itemid,BeforeProb,AfterProb,SelectedScope,PreservedClass90,minMoney,maxMoney,gop
FROM #Plan ORDER BY dropid,di;
DROP TABLE #NpcScopeReferences;
DROP TABLE #BossScopeReferences;
DROP TABLE #ScopeIssues;
DROP TABLE #SelectedGroups;
DROP TABLE #Plan;
DROP TABLE #Groups;

GO
-- NpcDrop item probability x2. Prepared only; never applied by this package.
-- Connect explicitly to the intended instance and database NAGE.
-- Set ExpectedServer to SELECT CONVERT(nvarchar(128),SERVERPROPERTY('ServerName')).
-- Policy: double non-class90 weights; preserve IDs45000..45499, money fields and gop.
-- Class90 exclusion is conservative preparation policy, not proof every such ID
-- follows the native money branch. Native Map money ID45001 is verified separately.
SET NOCOUNT ON;
SET XACT_ABORT ON;
-- Rerunnable in one session: remove temp tables left by an earlier run.
IF OBJECT_ID('tempdb..#NpcScopeReferences') IS NOT NULL DROP TABLE #NpcScopeReferences;
IF OBJECT_ID('tempdb..#BossScopeReferences') IS NOT NULL DROP TABLE #BossScopeReferences;
IF OBJECT_ID('tempdb..#ScopeIssues') IS NOT NULL DROP TABLE #ScopeIssues;
IF OBJECT_ID('tempdb..#SelectedGroups') IS NOT NULL DROP TABLE #SelectedGroups;
IF OBJECT_ID('tempdb..#Plan') IS NOT NULL DROP TABLE #Plan;
IF OBJECT_ID('tempdb..#Groups') IS NOT NULL DROP TABLE #Groups;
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
-- Deliberately running this file applies the reviewed scope.
-- Stop only the relevant N-age game processes before apply, then restart them
-- to reload cached tables. Do not restart SQL Server or unrelated games.

DECLARE @LockResult int;
BEGIN TRY
    BEGIN TRANSACTION;
    EXEC @LockResult=sys.sp_getapplock @Resource=N'NageNpcDrop.ItemProbabilityX2',
         @LockMode=N'Exclusive',@LockOwner=N'Transaction',@LockTimeout=0;
    IF @LockResult<0 RAISERROR(N'BLOCKED: another drop-rule transaction holds the lock.',16,1);

-- Actual normal NPC IDs must come from the reviewed read-only discovery export.
-- This is a data-scope requirement, not a permission/confirmation flag.
DECLARE @NormalNpcIds TABLE(propid int NOT NULL PRIMARY KEY);
-- BEGIN VERIFIED NORMAL NPC IDS
INSERT @NormalNpcIds(propid) VALUES(101);
INSERT @NormalNpcIds(propid) VALUES(102);
-- END VERIFIED NORMAL NPC IDS
IF OBJECT_ID(N'dbo.npcinfo',N'U') IS NULL OR OBJECT_ID(N'dbo.BossQuest',N'U') IS NULL
   OR COL_LENGTH(N'dbo.npcinfo',N'propid') IS NULL
   OR COL_LENGTH(N'dbo.npcinfo',N'norm_drop') IS NULL
   OR COL_LENGTH(N'dbo.BossQuest',N'npcpropid') IS NULL
    RAISERROR(N'BLOCKED: reviewed npcinfo/BossQuest scope schema is required.',16,1);
IF (SELECT COUNT(*) FROM sys.columns WHERE object_id=OBJECT_ID(N'dbo.npcinfo')
      AND name IN(N'propid',N'norm_drop') AND TYPE_NAME(system_type_id)=N'int'
      AND max_length=4 AND is_nullable=0)<>2
   OR (SELECT COUNT(*) FROM sys.columns WHERE object_id=OBJECT_ID(N'dbo.BossQuest')
       AND name=N'npcpropid' AND TYPE_NAME(system_type_id)=N'int'
       AND max_length=4 AND is_nullable=0)<>1
    RAISERROR(N'BLOCKED: native scope IDs/groups must use the reviewed non-null int schema.',16,1);
SELECT n.propid,n.norm_drop INTO #NpcScopeReferences FROM dbo.npcinfo n WITH(HOLDLOCK);
SELECT b.npcpropid INTO #BossScopeReferences FROM dbo.BossQuest b WITH(HOLDLOCK);
CREATE TABLE #ScopeIssues(Issue nvarchar(100),PropId int NULL,DropId int NULL);
IF NOT EXISTS(SELECT 1 FROM @NormalNpcIds)
    INSERT #ScopeIssues VALUES(N'EMPTY_VERIFIED_NORMAL_NPC_SCOPE',NULL,NULL);
INSERT #ScopeIssues
SELECT N'NPC_ID_MISSING_OR_DUPLICATE',a.propid,NULL
FROM @NormalNpcIds a LEFT JOIN #NpcScopeReferences n ON n.propid=a.propid
GROUP BY a.propid HAVING COUNT(n.propid)<>1;
INSERT #ScopeIssues
SELECT N'INVALID_NATIVE_NORMAL_DROP_GROUP',n.propid,n.norm_drop
FROM #NpcScopeReferences n JOIN @NormalNpcIds a ON a.propid=n.propid
WHERE n.norm_drop IS NULL OR n.norm_drop<0 OR n.norm_drop>255;
INSERT #ScopeIssues
SELECT N'NPC_IS_BOSSQUEST_PROTECTED',a.propid,n.norm_drop
FROM @NormalNpcIds a JOIN #NpcScopeReferences n ON n.propid=a.propid
WHERE EXISTS(SELECT 1 FROM #BossScopeReferences b WHERE b.npcpropid=a.propid);
SELECT DISTINCT n.norm_drop AS dropid INTO #SelectedGroups
FROM #NpcScopeReferences n JOIN @NormalNpcIds a ON a.propid=n.propid
WHERE n.norm_drop BETWEEN 1 AND 255;
IF NOT EXISTS(SELECT 1 FROM #SelectedGroups)
    INSERT #ScopeIssues VALUES(N'NO_EFFECTIVE_NORMAL_DROP_GROUP',NULL,NULL);
-- Native copies norm_drop into one byte, so other NPCs are matched on the low byte.
INSERT #ScopeIssues
SELECT DISTINCT CASE WHEN n.norm_drop BETWEEN 0 AND 255 THEN N'GROUP_SHARED_WITH_UNREVIEWED_NPC'
                     ELSE N'GROUP_SHARED_VIA_NORM_DROP_LOW_BYTE' END,n.propid,n.norm_drop
FROM #NpcScopeReferences n JOIN #SelectedGroups g ON g.dropid=(CONVERT(bigint,n.norm_drop)&255)
WHERE NOT EXISTS(SELECT 1 FROM @NormalNpcIds a WHERE a.propid=n.propid);
INSERT #ScopeIssues
SELECT DISTINCT N'GROUP_USED_BY_BOSSQUEST_NPC',n.propid,n.norm_drop
FROM #NpcScopeReferences n JOIN #SelectedGroups g ON g.dropid=(CONVERT(bigint,n.norm_drop)&255)
WHERE EXISTS(SELECT 1 FROM #BossScopeReferences b WHERE b.npcpropid=n.propid);
INSERT #ScopeIssues
SELECT N'GROUP_MISSING_DROP_DATA',NULL,g.dropid FROM #SelectedGroups g
WHERE NOT EXISTS(SELECT 1 FROM dbo.NpcDrop d WHERE d.dropid=g.dropid);

SELECT di,dropid,itemid,CONVERT(binary(16),npcName) AS NpcNameBytes,
       prob AS BeforeProb,
       CASE WHEN itemid BETWEEN 45000 AND 45499
                  OR NOT EXISTS(SELECT 1 FROM #SelectedGroups g WHERE g.dropid=d.dropid)
            THEN CONVERT(bigint,prob) ELSE CONVERT(bigint,prob)*2 END AS AfterProb,
       minMoney,maxMoney,gop,
       CASE WHEN itemid BETWEEN 45000 AND 45499 THEN 1 ELSE 0 END AS PreservedClass90,
       CASE WHEN EXISTS(SELECT 1 FROM #SelectedGroups g WHERE g.dropid=d.dropid)
            THEN 1 ELSE 0 END AS SelectedScope
INTO #Plan
FROM dbo.NpcDrop d WITH (UPDLOCK,HOLDLOCK);
SELECT dropid,COUNT(*) AS EntryCount,
       SUM(CONVERT(bigint,BeforeProb)) AS BeforeTotal,
       SUM(AfterProb) AS ProposedTotal,
       CASE WHEN MAX(SelectedScope)=0 THEN N'NOT_SELECTED_UNCHANGED'
            WHEN COUNT(*)>50 THEN N'BLOCKED: more than50 entries'
            WHEN MIN(BeforeProb)<0 THEN N'BLOCKED: negative probability'
            WHEN SUM(AfterProb)>10000000 THEN N'BLOCKED: proposed total exceeds10000000'
            WHEN dropid<1 OR dropid>255 THEN N'BLOCKED: native group is unsigned byte1..255'
            ELSE N'OK' END AS GroupStatus
INTO #Groups
FROM #Plan GROUP BY dropid;

IF NOT EXISTS(SELECT 1 FROM #Plan WHERE SelectedScope=1)
   OR EXISTS(SELECT 1 FROM #ScopeIssues)
   OR EXISTS(SELECT 1 FROM #Plan WHERE SelectedScope=1 AND(BeforeProb<0 OR itemid<1 OR itemid>65535
                                      OR dropid<1 OR dropid>255))
   OR EXISTS(SELECT 1 FROM #Groups WHERE GroupStatus NOT IN(N'OK',N'NOT_SELECTED_UNCHANGED'))
BEGIN
    SELECT * FROM #ScopeIssues ORDER BY Issue,PropId,DropId;
    SELECT * FROM #Groups WHERE GroupStatus NOT IN(N'OK',N'NOT_SELECTED_UNCHANGED') ORDER BY dropid;
    SELECT di,dropid,itemid,BeforeProb,AfterProb FROM #Plan
     WHERE SelectedScope=1 AND(BeforeProb<0 OR itemid<1 OR itemid>65535 OR dropid<1 OR dropid>255);
    RAISERROR(N'BLOCKED: invalid rows/groups. No clipping or partial-group apply is allowed.',16,1);
END;

IF (OBJECT_ID(N'dbo.NageNpcDropX2Batches',N'U') IS NULL AND OBJECT_ID(N'dbo.NageNpcDropX2Rows',N'U') IS NOT NULL)
   OR (OBJECT_ID(N'dbo.NageNpcDropX2Batches',N'U') IS NOT NULL AND OBJECT_ID(N'dbo.NageNpcDropX2Rows',N'U') IS NULL)
    RAISERROR(N'BLOCKED: incomplete audit-state tables require review.',16,1);
IF OBJECT_ID(N'dbo.NageNpcDropX2Batches',N'U') IS NULL
BEGIN
    CREATE TABLE dbo.NageNpcDropX2Batches(
        BatchId uniqueidentifier NOT NULL PRIMARY KEY,
        AppliedUtc datetime NOT NULL,
        RolledBackUtc datetime NULL,
        Policy nvarchar(120) NOT NULL,
        SchemaVersion int NOT NULL,
        SnapshotRows int NOT NULL,
        ChangedRows int NOT NULL
    );
    CREATE TABLE dbo.NageNpcDropX2Rows(
        BatchId uniqueidentifier NOT NULL,
        di int NOT NULL,
        DropId int NOT NULL,
        ItemId int NOT NULL,
        NpcNameBytes binary(16) NOT NULL,
        BeforeProb int NOT NULL,
        AfterProb int NOT NULL,
        MinMoney int NOT NULL,
        MaxMoney int NOT NULL,
        Gop int NOT NULL,
        PRIMARY KEY(BatchId,di)
    );
END;
IF (SELECT COUNT(*) FROM sys.columns WHERE object_id=OBJECT_ID(N'dbo.NageNpcDropX2Batches'))<>7
   OR (SELECT COUNT(*) FROM sys.columns WHERE object_id=OBJECT_ID(N'dbo.NageNpcDropX2Rows'))<>10
    RAISERROR(N'BLOCKED: audit-state schema differs from this package.',16,1);
IF EXISTS(SELECT 1 FROM dbo.NageNpcDropX2Batches WHERE SchemaVersion<>1)
    RAISERROR(N'BLOCKED: unknown audit-state version.',16,1);
IF EXISTS(SELECT 1 FROM dbo.NageNpcDropX2Batches WHERE RolledBackUtc IS NULL)
    RAISERROR(N'BLOCKED: an active x2 batch already exists; do not multiply twice.',16,1);

    DECLARE @BatchId uniqueidentifier,@SnapshotRows int,@ChangedRows int;
    SET @BatchId=NEWID();
    SELECT @SnapshotRows=COUNT(*),@ChangedRows=SUM(CASE WHEN AfterProb<>BeforeProb THEN 1 ELSE 0 END)
    FROM #Plan;
    INSERT dbo.NageNpcDropX2Batches(BatchId,AppliedUtc,RolledBackUtc,Policy,SchemaVersion,SnapshotRows,ChangedRows)
    VALUES(@BatchId,GETUTCDATE(),NULL,N'NpcDrop item weights x2; preserve class90 and money/gop',1,@SnapshotRows,@ChangedRows);
    INSERT dbo.NageNpcDropX2Rows(BatchId,di,DropId,ItemId,NpcNameBytes,BeforeProb,AfterProb,MinMoney,MaxMoney,Gop)
    SELECT @BatchId,di,dropid,itemid,NpcNameBytes,BeforeProb,CONVERT(int,AfterProb),minMoney,maxMoney,gop
    FROM #Plan;
    UPDATE d SET prob=CONVERT(int,p.AfterProb)
    FROM dbo.NpcDrop d JOIN #Plan p ON p.di=d.di
    WHERE p.AfterProb<>p.BeforeProb;
IF EXISTS(SELECT di,dropid,itemid,CONVERT(binary(16),npcName),prob,minMoney,maxMoney,gop FROM dbo.NpcDrop EXCEPT SELECT di,DropId,ItemId,NpcNameBytes,CONVERT(int,AfterProb),MinMoney,MaxMoney,Gop FROM #Plan)
   OR EXISTS(SELECT di,DropId,ItemId,NpcNameBytes,CONVERT(int,AfterProb),MinMoney,MaxMoney,Gop FROM #Plan EXCEPT SELECT di,dropid,itemid,CONVERT(binary(16),npcName),prob,minMoney,maxMoney,gop FROM dbo.NpcDrop)

    RAISERROR(N'BLOCKED: post-update row comparison failed; transaction will be rolled back.',16,1);
    COMMIT TRANSACTION;
    SELECT N'APPLIED' AS Status,@BatchId AS BatchId,@SnapshotRows AS SnapshotRows,@ChangedRows AS ChangedRows;
    DROP TABLE #NpcScopeReferences;
    DROP TABLE #BossScopeReferences;
    DROP TABLE #ScopeIssues;
    DROP TABLE #SelectedGroups;
    DROP TABLE #Plan;
    DROP TABLE #Groups;

END TRY
BEGIN CATCH
    IF @@TRANCOUNT>0 ROLLBACK TRANSACTION;
    IF OBJECT_ID('tempdb..#NpcScopeReferences') IS NOT NULL DROP TABLE #NpcScopeReferences;
    IF OBJECT_ID('tempdb..#BossScopeReferences') IS NOT NULL DROP TABLE #BossScopeReferences;
    IF OBJECT_ID('tempdb..#ScopeIssues') IS NOT NULL DROP TABLE #ScopeIssues;
    IF OBJECT_ID('tempdb..#SelectedGroups') IS NOT NULL DROP TABLE #SelectedGroups;
    IF OBJECT_ID('tempdb..#Plan') IS NOT NULL DROP TABLE #Plan;
    IF OBJECT_ID('tempdb..#Groups') IS NOT NULL DROP TABLE #Groups;
    DECLARE @Failure nvarchar(2048);
    SET @Failure=ERROR_MESSAGE();
    RAISERROR(N'%s',16,1,@Failure);
    RETURN;
END CATCH;

GO
SELECT CASE WHEN OBJECT_ID('tempdb..#Plan') IS NULL AND OBJECT_ID('tempdb..#ScopeIssues') IS NULL THEN 'TEMP_TABLES_CLEANED' ELSE 'TEMP_TABLES_LEFT' END;