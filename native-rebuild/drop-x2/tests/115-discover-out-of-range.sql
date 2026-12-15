-- READ ONLY. One batch, no GO. No character/account/password tables are read.
-- Native normal group = npcinfo.norm_drop. BossQuest.npcpropid is a verified
-- protected NPC-ID source. Normal_YN is exported as opaque data, not classification.
SET NOCOUNT ON;
DECLARE @ExpectedServer nvarchar(128);
SET @ExpectedServer = N'DESKTOP-S75RB4E\SQLEXPRESS';
IF DB_NAME()<>N'NageDropX2_QA_20261215_230714_e36790f3'
BEGIN
    RAISERROR(N'BLOCKED: connect explicitly to database NAGE.',16,1);
    RETURN;
END;
IF ISNULL(CONVERT(nvarchar(128),SERVERPROPERTY('ServerName')),N'')<>@ExpectedServer
BEGIN
    RAISERROR(N'BLOCKED: exact ServerName differs. Review the actual name; do not bypass the guard.',16,1);
    RETURN;
END;

-- Result0: Metadata
SELECT 1 AS ScopeFormatVersion,GETUTCDATE() AS ExportUtc,
       CONVERT(nvarchar(128),SERVERPROPERTY('ServerName')) AS ServerName,
       DB_NAME() AS DatabaseName,
       CONVERT(nvarchar(128),SERVERPROPERTY('ProductVersion')) AS ProductVersion,
       CONVERT(nvarchar(128),DATABASEPROPERTYEX(DB_NAME(),'Collation')) AS DatabaseCollation;

-- Result1: RelevantColumnMetadata (schema inspection only)
SELECT OBJECT_SCHEMA_NAME(c.object_id) AS SchemaName,OBJECT_NAME(c.object_id) AS TableName,
       c.column_id,c.name AS ColumnName,TYPE_NAME(c.system_type_id) AS SqlType,
       c.max_length,c.is_nullable,c.is_identity
FROM sys.columns c
WHERE c.object_id IN(OBJECT_ID(N'dbo.npcinfo'),OBJECT_ID(N'dbo.NpcDrop'),OBJECT_ID(N'dbo.BossQuest'))
ORDER BY TableName,c.column_id;

IF OBJECT_ID(N'dbo.npcinfo',N'U') IS NULL OR OBJECT_ID(N'dbo.NpcDrop',N'U') IS NULL
   OR OBJECT_ID(N'dbo.BossQuest',N'U') IS NULL
BEGIN
    RAISERROR(N'BLOCKED: reviewed scope tables npcinfo/NpcDrop/BossQuest are required.',16,1);
    RETURN;
END;

-- Result2: NpcTemplates. No claim that Normal_YN or a name alone identifies bosses.
SELECT n.nindex,n.propid,CONVERT(nvarchar(16),n.k_name) AS k_name,
       CONVERT(nvarchar(16),n.e_name) AS e_name,n.level,n.attribute,
       n.norm_drop,n.spec_drop,n.Normal_YN,
       CASE WHEN EXISTS(SELECT 1 FROM dbo.BossQuest b WHERE b.npcpropid=n.propid)
            THEN 1 ELSE 0 END AS ReferencedByBossQuest
FROM dbo.npcinfo n ORDER BY n.propid,n.nindex;

-- Result3: BossQuestReferences, the verified protected-ID source.
SELECT npcpropid,map,npc_cnt FROM dbo.BossQuest ORDER BY npcpropid,map;

-- Result4: OriginalNpcDropRows, raw values. prob is a weight against10000000,
-- not percent. minMoney/maxMoney/gop and class90 weights must remain unchanged.
SELECT di,dropid,CONVERT(nvarchar(16),npcName) AS npcName,
       CONVERT(binary(16),npcName) AS NpcNameBytes,
       itemid,prob,minMoney,maxMoney,gop,
       CASE WHEN itemid BETWEEN 45000 AND 45499 THEN 1 ELSE 0 END AS PreserveClass90
FROM dbo.NpcDrop ORDER BY dropid,di;

-- Result5: GroupNpcReferences. A proposed normal group shared by any NPC outside
-- the explicitly reviewed normal-NPC allowlist must be blocked, including bosses.
SELECT n.norm_drop AS dropid,n.nindex,n.propid,
       CONVERT(nvarchar(16),n.k_name) AS k_name,CONVERT(nvarchar(16),n.e_name) AS e_name,
       n.Normal_YN,
       CASE WHEN EXISTS(SELECT 1 FROM dbo.BossQuest b WHERE b.npcpropid=n.propid)
            THEN 1 ELSE 0 END AS ReferencedByBossQuest
FROM dbo.npcinfo n WHERE n.norm_drop<>0 ORDER BY n.norm_drop,n.propid,n.nindex;

-- Result6: GroupTotals; this is discovery, not an approved apply scope.
SELECT d.dropid,COUNT(*) AS EntryCount,SUM(CONVERT(bigint,d.prob)) AS OriginalWeightTotal,
       SUM(CASE WHEN d.itemid BETWEEN 45000 AND 45499 THEN CONVERT(bigint,d.prob)
                ELSE CONVERT(bigint,d.prob)*2 END) AS ProposedWeightTotalIfSelected,
       CASE WHEN COUNT(*)>50 OR MIN(d.prob)<0
                  OR d.dropid<1 OR d.dropid>255
                  OR MIN(d.itemid)<1 OR MAX(d.itemid)>65535
                  OR SUM(CASE WHEN d.itemid BETWEEN 45000 AND 45499 THEN CONVERT(bigint,d.prob)
                              ELSE CONVERT(bigint,d.prob)*2 END)>10000000
            THEN N'BLOCKED_IF_SELECTED' ELSE N'NEEDS_EXPLICIT_NORMAL_NPC_REVIEW' END AS DiscoveryStatus
FROM dbo.NpcDrop d GROUP BY d.dropid ORDER BY d.dropid;
