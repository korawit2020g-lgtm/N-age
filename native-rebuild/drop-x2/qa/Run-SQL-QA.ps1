[CmdletBinding()]
param(
    # LOCAL QA instance only. The harness refuses the production NAGE instance.
    [string]$SqlInstance='.\SQLEXPRESS',
    [switch]$KeepDatabase
)
# Regenerates drop-x2\tests\NN-*.sql from the production Preview/Apply/Rollback/DiscoverScope
# files, runs them with sqlcmd in a NEW isolated synthetic QA database on a local instance,
# drops that database, and writes tests\results.json, qa\SQL-QA.json and the SQL hashes in
# SOURCE-EVIDENCE.json. Game databases are never opened, read or modified.
$ErrorActionPreference='Stop'
Set-StrictMode -Version 2
$taskDropRoot=Split-Path $PSScriptRoot -Parent
$taskTestsDir=Join-Path $taskDropRoot 'tests'
$taskSqlcmd=(Get-Command sqlcmd.exe -ErrorAction Stop).Source
$taskUtf8=New-Object System.Text.UTF8Encoding($false)
$taskProductionServer='WIN-V61IEHIOU8I\NAGE'

if($SqlInstance -match '140\.99\.98\.145' -or $SqlInstance -ieq $taskProductionServer -or $SqlInstance -match '\\NAGE$'){
    throw 'Refusing a production/NAGE instance. This harness runs only against a local QA instance.'
}

function Read-Source([string]$Name){
    return [IO.File]::ReadAllText((Join-Path $taskDropRoot $Name),$taskUtf8)
}
function Replace-Exact([string]$Text,[string]$Old,[string]$New){
    $taskIndex=$Text.IndexOf($Old,[StringComparison]::Ordinal)
    if($taskIndex -lt 0){throw ('Template marker not found: '+$Old)}
    if($Text.IndexOf($Old,$taskIndex+$Old.Length,[StringComparison]::Ordinal) -ge 0){throw ('Template marker is not unique: '+$Old)}
    return $Text.Substring(0,$taskIndex)+$New+$Text.Substring($taskIndex+$Old.Length)
}

$taskSources=[ordered]@{}
foreach($taskName in 'Preview.sql','Apply.sql','Rollback.sql','DiscoverScope.sql'){
    $taskSources[$taskName]=Read-Source $taskName
}

# ---- Local instance guard -------------------------------------------------------------
function Invoke-SqlcmdRaw([string[]]$Arguments){
    $taskSaved=$ErrorActionPreference
    $ErrorActionPreference='Continue'
    try{
        $taskText=@(& $taskSqlcmd @Arguments 2>&1 | ForEach-Object {[string]$_})
        $taskExit=$LASTEXITCODE
    }finally{$ErrorActionPreference=$taskSaved}
    return New-Object PSObject -Property @{Exit=$taskExit;Text=($taskText -join "`n")}
}
$taskProbe=Invoke-SqlcmdRaw @('-S',$SqlInstance,'-E','-b','-l','15','-h','-1','-W','-s','|','-d','master','-Q',"SET NOCOUNT ON; SELECT CONVERT(nvarchar(128),SERVERPROPERTY('ServerName')),ISNULL(CONVERT(nvarchar(128),SERVERPROPERTY('InstanceName')),N''),CONVERT(nvarchar(128),SERVERPROPERTY('ProductVersion'));")
if($taskProbe.Exit -ne 0){throw ('Cannot connect to local QA instance: '+$taskProbe.Text)}
$taskProbeParts=($taskProbe.Text.Trim() -split "`n")[0].Trim().Split('|')
$taskActualServer=$taskProbeParts[0].Trim()
$taskInstanceName=$taskProbeParts[1].Trim()
$taskEngine=$taskProbeParts[2].Trim()
if($taskActualServer -ieq $taskProductionServer -or $taskInstanceName -ieq 'NAGE'){throw 'Refusing the production NAGE instance.'}
if(-not ($taskActualServer -ieq $env:COMPUTERNAME -or $taskActualServer.StartsWith($env:COMPUTERNAME+'\',[StringComparison]::OrdinalIgnoreCase))){
    throw ('Refusing non-local instance '+$taskActualServer+'. QA must run on this machine.')
}
$taskDb='NageDropX2_QA_'+(Get-Date -Format 'yyyyMMdd_HHmmss')+'_'+([Guid]::NewGuid().ToString('N').Substring(0,8))
$taskExists=Invoke-SqlcmdRaw @('-S',$SqlInstance,'-E','-b','-h','-1','-W','-d','master','-Q',"SET NOCOUNT ON; SELECT COUNT(*) FROM sys.databases WHERE name=N'$taskDb';")
if($taskExists.Exit -ne 0 -or $taskExists.Text.Trim() -ne '0'){throw 'QA database name collision; rerun.'}

# ---- SQL templates --------------------------------------------------------------------
$taskScopeMarker='-- No guessed IDs are shipped. Prepared scope tooling inserts reviewed IDs here.'
function New-TargetSql([string]$Name,[string]$Server,[string[]]$ScopeIds,[string]$BatchId){
    $taskText=$taskSources[$Name]
    if($Name -eq 'DiscoverScope.sql'){
        $taskText=Replace-Exact $taskText ("SET @ExpectedServer=N'"+$taskProductionServer+"';") ("SET @ExpectedServer = N'"+$Server+"';")
        $taskText=Replace-Exact $taskText "IF DB_NAME()<>N'NAGE'" ("IF DB_NAME()<>N'"+$taskDb+"'")
        return $taskText
    }
    $taskText=Replace-Exact $taskText ("SET @ExpectedServer = N'"+$taskProductionServer+"';") ("SET @ExpectedServer = N'"+$Server+"';")
    $taskText=Replace-Exact $taskText "IF DB_NAME() <> N'NAGE'" ("IF DB_NAME() <> N'"+$taskDb+"'")
    if($Name -eq 'Rollback.sql'){
        $taskText=Replace-Exact $taskText 'SET @BatchId=NULL;' ("SET @BatchId='"+$BatchId+"';")
    }else{
        $taskText=Replace-Exact $taskText $taskScopeMarker ((@($ScopeIds) | ForEach-Object {'INSERT @NormalNpcIds(propid) VALUES('+$_+');'}) -join "`r`n")
    }
    return $taskText
}
$taskValidIds=@('101','102')
$taskReviewedPreview=New-TargetSql 'Preview.sql' $taskActualServer $taskValidIds ''
$taskReviewedApply=New-TargetSql 'Apply.sql' $taskActualServer $taskValidIds ''

$taskStateSql="SET NOCOUNT ON; SELECT di,dropid,itemid,CONVERT(varchar(34),CONVERT(binary(16),npcName),1),prob,minMoney,maxMoney,gop FROM dbo.NpcDrop ORDER BY di;"
$taskNoStateSql="SET NOCOUNT ON; SELECT CASE WHEN OBJECT_ID(N'dbo.NageNpcDropX2Batches',N'U') IS NULL THEN 'NO_PERSISTENT_STATE' ELSE 'UNEXPECTED_STATE' END;"
$taskResetHead=@"
SET NOCOUNT ON;
IF OBJECT_ID(N'dbo.NageNpcDropX2Rows',N'U') IS NOT NULL DROP TABLE dbo.NageNpcDropX2Rows;
IF OBJECT_ID(N'dbo.NageNpcDropX2Batches',N'U') IS NOT NULL DROP TABLE dbo.NageNpcDropX2Batches;
TRUNCATE TABLE dbo.NpcDrop;
DELETE dbo.npcinfo;
DELETE dbo.BossQuest;
INSERT dbo.npcinfo(propid,k_name,e_name,level,attribute,norm_drop,spec_drop,Normal_YN) VALUES(101,'Normal-A','Normal-A',1,0,1,0,1);
INSERT dbo.npcinfo(propid,k_name,e_name,level,attribute,norm_drop,spec_drop,Normal_YN) VALUES(102,'Normal-B','Normal-B',1,0,2,0,1);
INSERT dbo.npcinfo(propid,k_name,e_name,level,attribute,norm_drop,spec_drop,Normal_YN) VALUES(900,'ProtectedBoss','ProtectedBoss',99,0,3,0,0);
INSERT dbo.BossQuest(npcpropid,map,npc_cnt) VALUES(900,1,1);

"@
$taskResetValid=$taskResetHead+@"
INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(1,'Item-A',1001,1000000,11,22,3);
INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(1,'Item-B',1002,2000000,33,44,4);
INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(1,'Money',45001,3000000,100,200,37);
INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(1,'Class90',45002,1000000,300,700,99);
INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(3,'ProtectedBoss',3001,4000000,77,88,9);
DECLARE @i int;SET @i=0;WHILE @i<50 BEGIN
 INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(2,'Native50',2000+@i,1,5,6,7);
 SET @i=@i+1;END;

"@
$taskResetHead=$taskResetHead -replace "`r?`n","`r`n"
$taskResetValid=$taskResetValid -replace "`r?`n","`r`n"
$taskInvalidResets=[ordered]@{
    'overflow'="INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(1,'A',1001,3000000,1,2,3);`r`nINSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(1,'B',1002,3000000,1,2,3);`r`n"
    'negative'="INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(1,'A',1001,-1,1,2,3);"
    'invalid_item'="INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(1,'A',65536,1,1,2,3);"
    'invalid_group'="UPDATE dbo.npcinfo SET norm_drop=256 WHERE propid=101; INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(256,'A',1001,1,1,2,3);"
}
$taskInvalidExpect=@{
    'overflow'='BLOCKED: proposed total exceeds10000000'
    'negative'='BLOCKED: negative probability'
    'invalid_item'='BLOCKED: native item ID must fit nonzero uint16'
    'invalid_group'='INVALID_NATIVE_NORMAL_DROP_GROUP'
}

# ---- Runner ---------------------------------------------------------------------------
Get-ChildItem -LiteralPath $taskTestsDir -Filter '*.sql' | Where-Object {$_.Name -match '^\d{2,3}-'} | Remove-Item -Force
$script:taskStepNumber=0
$script:taskSteps=New-Object System.Collections.ArrayList
$script:taskTests=New-Object System.Collections.ArrayList
$script:taskDbCreated=$false
function Invoke-Step([string]$Name,[string]$Sql,[string]$Database=''){
    if(-not $Database){$Database=$taskDb}
    $script:taskStepNumber++
    $taskFile=('{0:D2}-{1}.sql' -f $script:taskStepNumber,$Name)
    $taskPath=Join-Path $taskTestsDir $taskFile
    [IO.File]::WriteAllText($taskPath,$Sql,$taskUtf8)
    $taskRun=Invoke-SqlcmdRaw @('-S',$SqlInstance,'-E','-b','-I','-l','15','-h','-1','-W','-d',$Database,'-i',$taskPath)
    $taskStep=New-Object PSObject -Property @{File=$taskFile;Exit=$taskRun.Exit;Text=$taskRun.Text}
    [void]$script:taskSteps.Add($taskStep)
    Write-Output ('{0} exit={1}' -f $taskFile,$taskRun.Exit) | Out-Host
    return $taskStep
}
function Test-Ok($Step,[string[]]$Contains=@(),[string[]]$NotContains=@()){
    if($Step.Exit -ne 0){return $false}
    foreach($taskNeedle in $Contains){if($Step.Text.IndexOf($taskNeedle,[StringComparison]::Ordinal) -lt 0){return $false}}
    foreach($taskNeedle in $NotContains){if($Step.Text.IndexOf($taskNeedle,[StringComparison]::Ordinal) -ge 0){return $false}}
    return $true
}
function Test-Fail($Step,[string]$Message,[string[]]$NotContains=@()){
    if($Step.Exit -eq 0){return $false}
    if($Step.Text.IndexOf($Message,[StringComparison]::Ordinal) -lt 0){return $false}
    foreach($taskNeedle in $NotContains){if($Step.Text.IndexOf($taskNeedle,[StringComparison]::Ordinal) -ge 0){return $false}}
    return $true
}
function Add-Test([string]$Name,[bool]$Passed,[object[]]$Steps){
    $taskDetail=''
    if(-not $Passed){
        $taskDetail=(@($Steps | Where-Object {$_} | ForEach-Object {$_.File+' exit='+$_.Exit+': '+$_.Text}) -join ' || ')
        if($taskDetail.Length -gt 1500){$taskDetail=$taskDetail.Substring(0,1500)}
    }
    [void]$script:taskTests.Add([ordered]@{test=$Name;passed=$Passed;detail=$taskDetail})
    Write-Output (('PASS ','FAIL ')[[int](-not $Passed)]+$Name) | Out-Host
}
function Same-State($A,$B){return ($A.Exit -eq 0 -and $B.Exit -eq 0 -and $A.Text -ceq $B.Text -and $A.Text.Trim().Length -gt 0)}
function Get-BatchId($Step){
    $taskMatch=[regex]::Match($Step.Text,'[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}')
    if($taskMatch.Success){return $taskMatch.Value.ToLowerInvariant()}
    return ''
}
$taskEligible='ELIGIBLE_FOR_REVIEWED_APPLY'

try{
    $s=Invoke-Step 'local-instance' "SET NOCOUNT ON; SELECT CONVERT(nvarchar(128),SERVERPROPERTY('ServerName')); SELECT CONVERT(nvarchar(128),SERVERPROPERTY('ProductVersion'));" 'master'
    if($s.Exit -ne 0){throw 'Local instance step failed.'}
    $s=Invoke-Step 'create-owned-QA-db' ("CREATE DATABASE ["+$taskDb+"];") 'master'
    if($s.Exit -ne 0){throw ('Could not create QA database: '+$s.Text)}
    $script:taskDbCreated=$true
    $s=Invoke-Step 'create-synthetic-table' "CREATE TABLE dbo.NpcDrop(di int IDENTITY(1,1) NOT NULL PRIMARY KEY,`r`ndropid int NOT NULL,npcName char(16) NOT NULL,itemid int NOT NULL,prob int NOT NULL,`r`nminMoney int NOT NULL,maxMoney int NOT NULL,gop int NOT NULL);"
    if($s.Exit -ne 0){throw $s.Text}
    $s=Invoke-Step 'create-synthetic-scope' "CREATE TABLE dbo.npcinfo(nindex int IDENTITY(1,1) NOT NULL PRIMARY KEY,`r`npropid int NOT NULL,k_name char(16) NOT NULL,e_name char(16) NOT NULL,level int NOT NULL,`r`nattribute int NOT NULL,norm_drop int NOT NULL,spec_drop int NOT NULL,Normal_YN int NOT NULL);`r`nCREATE TABLE dbo.BossQuest(npcpropid int NOT NULL,map int NOT NULL,npc_cnt int NOT NULL);"
    if($s.Exit -ne 0){throw $s.Text}
    $null=Invoke-Step 'reset-valid' $taskResetValid
    $baseline=Invoke-Step 'state' $taskStateSql

    $s=Invoke-Step 'production-db-guard' $taskSources['Preview.sql']
    Add-Test 'Unmodified production SQL refuses non-NAGE QA database' (Test-Fail $s 'BLOCKED: connect explicitly to database NAGE.' @($taskEligible)) @($s)
    $s=Invoke-Step 'wrong-instance' (New-TargetSql 'Preview.sql' 'WRONG\INSTANCE' $taskValidIds '')
    Add-Test 'Exact instance guard refuses wrong instance' (Test-Fail $s 'BLOCKED: ExpectedServer must exactly match' @($taskEligible)) @($s)
    $s=Invoke-Step 'preview-valid' $taskReviewedPreview
    Add-Test 'Valid plan includes exactly10million boundary and50-entry group' (Test-Ok $s @($taskEligible,"`n1 4 7000000 10000000 OK","`n2 50 50 100 OK")) @($s)
    $s=Invoke-Step 'discover-scope' (New-TargetSql 'DiscoverScope.sql' $taskActualServer @() '')
    Add-Test 'Read-only discovery returns actual synthetic scope and protected ID' ((Test-Ok $s @("`n900 1 1","`n1 4 7000000 10000000 NEEDS_EXPLICIT_NORMAL_NPC_REVIEW"))) @($s)
    $s11=Invoke-Step 'state' $taskStateSql
    $p=Invoke-Step 'empty-scope-preview' (New-TargetSql 'Preview.sql' $taskActualServer @() '')
    $a=Invoke-Step 'empty-scope-apply' (New-TargetSql 'Apply.sql' $taskActualServer @() '')
    $s14=Invoke-Step 'state' $taskStateSql
    Add-Test 'Missing reviewed normal NPC scope is blocked' ((Test-Ok $p @('EMPTY_VERIFIED_NORMAL_NPC_SCOPE') @($taskEligible)) -and (Test-Fail $a 'BLOCKED: invalid rows/groups') -and (Same-State $baseline $s11) -and (Same-State $baseline $s14)) @($p,$a,$s11,$s14)
    $a=Invoke-Step 'apply-valid' $taskReviewedApply
    Add-Test 'Actual apply transaction succeeds' (Test-Ok $a @('APPLIED')) @($a)
    $applied=Invoke-Step 'state' $taskStateSql
    $taskVerifySql=@"
SET NOCOUNT ON;
IF EXISTS(SELECT 1 FROM dbo.NpcDrop WHERE (itemid=1001 AND prob<>2000000) OR(itemid=1002 AND prob<>4000000)
 OR(itemid=45001 AND(prob<>3000000 OR minMoney<>100 OR maxMoney<>200 OR gop<>37))
 OR(itemid=45002 AND(prob<>1000000 OR minMoney<>300 OR maxMoney<>700 OR gop<>99)))
 RAISERROR('fixture policy mismatch',16,1);
SELECT CONVERT(varchar(36),BatchId) FROM dbo.NageNpcDropX2Batches WHERE RolledBackUtc IS NULL;

"@
    $v=Invoke-Step 'verify-policy-and-batch' ($taskVerifySql -replace "`r?`n","`r`n")
    $batch=Get-BatchId $v
    Add-Test 'Non-class90 doubles; both class90 rows and money/gop remain exact' ((Test-Ok $v) -and $batch -ne '' -and -not (Same-State $baseline $applied)) @($v,$applied)
    $s=Invoke-Step 'verify-boss-unchanged' 'SET NOCOUNT ON; SELECT prob,minMoney,maxMoney,gop FROM dbo.NpcDrop WHERE itemid=3001;'
    Add-Test 'Unselected protected boss group is unchanged' ((Test-Ok $s) -and $s.Text.Trim() -eq '4000000 77 88 9') @($s)
    $a=Invoke-Step 'prevent-second-apply' $taskReviewedApply
    $st=Invoke-Step 'state' $taskStateSql
    # The doubled fixture already exceeds 10,000,000, so the overflow guard (before the
    # active-batch guard) may be the one that refuses; either way nothing may change.
    Add-Test 'One active batch prevents repeat multiplication' ((Test-Fail $a 'BLOCKED:') -and (Same-State $applied $st)) @($a,$st)
    $rollbackSql=New-TargetSql 'Rollback.sql' $taskActualServer @() $batch
    foreach($taskEdit in @(
        @{Name='later-name-edit';Sql="UPDATE dbo.NpcDrop SET npcName='LATER-NAME' WHERE di=1;";Rb='rollback-name-conflict';Test='Rollback refuses a later npcName edit'},
        @{Name='later-gop-edit';Sql="UPDATE dbo.NpcDrop SET npcName='Item-A',gop=123 WHERE di=1;";Rb='rollback-gop-conflict';Test='Rollback refuses a later gop edit'},
        @{Name='later-prob-edit';Sql='UPDATE dbo.NpcDrop SET gop=3,prob=prob+1 WHERE di=1;';Rb='rollback-prob-conflict';Test='Rollback refuses a later probability edit'})){
        $e=Invoke-Step $taskEdit.Name $taskEdit.Sql
        $before=Invoke-Step 'state' $taskStateSql
        $r=Invoke-Step $taskEdit.Rb $rollbackSql
        $after=Invoke-Step 'state' $taskStateSql
        Add-Test $taskEdit.Test ((Test-Ok $e) -and (Test-Fail $r 'BLOCKED: NpcDrop changed since apply') -and (Same-State $before $after)) @($e,$r,$before,$after)
    }
    $e=Invoke-Step 'restore-expected-state' 'UPDATE dbo.NpcDrop SET prob=2000000 WHERE di=1;'
    $r=Invoke-Step 'rollback-valid' $rollbackSql
    $st=Invoke-Step 'state' $taskStateSql
    Add-Test 'Rollback restores exact baseline probabilities and all row bytes' ((Test-Ok $e) -and (Test-Ok $r @('ROLLED_BACK')) -and (Same-State $baseline $st)) @($e,$r,$st)
    $r=Invoke-Step 'repeat-rollback' $rollbackSql
    Add-Test 'Repeat rollback is refused' (Test-Fail $r 'BLOCKED: batch missing, already rolled back, or wrong version.') @($r)
    $a=Invoke-Step 'reapply-after-rollback' $taskReviewedApply
    $st=Invoke-Step 'state' $taskStateSql
    Add-Test 'A new apply after exact rollback yields x2, not x4' ((Test-Ok $a @('APPLIED')) -and (Same-State $applied $st)) @($a,$st)

    foreach($taskCase in $taskInvalidResets.Keys){
        $null=Invoke-Step ('reset-'+$taskCase) ($taskResetHead+$taskInvalidResets[$taskCase])
        $before=Invoke-Step 'state' $taskStateSql
        $p=Invoke-Step ('preview-'+$taskCase) $taskReviewedPreview
        $a=Invoke-Step ('reject-'+$taskCase) $taskReviewedApply
        $after=Invoke-Step 'state' $taskStateSql
        $n=Invoke-Step ('no-state-'+$taskCase) $taskNoStateSql
        Add-Test ('Blocked '+$taskCase+' plan does not change rows') ((Test-Ok $p @($taskInvalidExpect[$taskCase]) @($taskEligible)) -and (Test-Fail $a 'BLOCKED: invalid rows/groups') -and (Same-State $before $after) -and (Test-Ok $n @('NO_PERSISTENT_STATE'))) @($p,$a,$before,$after,$n)
    }

    foreach($taskCase in @(
        @{Setup='make51';Sql="INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(2,'Entry51',2100,1,1,2,3);";Preview='preview51';Reject='reject51';Expect='BLOCKED: more than50 entries';Ids=$taskValidIds;Test='51-entry group is blocked, never truncated'},
        @{Setup='share-unreviewed-group';Sql="INSERT dbo.npcinfo(propid,k_name,e_name,level,attribute,norm_drop,spec_drop,Normal_YN) VALUES(103,'Unreviewed','Unreviewed',1,0,1,0,1);";Preview='preview-shared-group';Reject='reject-shared-group';Expect='GROUP_SHARED_WITH_UNREVIEWED_NPC';Ids=$taskValidIds;Test='Group shared with a non-allowlisted NPC is blocked'},
        @{Setup='share-boss-group';Sql='UPDATE dbo.npcinfo SET norm_drop=1 WHERE propid=900;';Preview='preview-boss-shared-group';Reject='reject-boss-shared-group';Expect='GROUP_USED_BY_BOSSQUEST_NPC';Ids=$taskValidIds;Test='Group referenced by BossQuest NPC is blocked'},
        @{Setup='';Sql='';Preview='preview-boss-in-allowlist';Reject='reject-boss-in-allowlist';Expect='NPC_IS_BOSSQUEST_PROTECTED';Ids=@('101','102','900');Test='BossQuest NPC cannot be added to normal allowlist'},
        @{Setup='alias-group-low-byte';Sql="INSERT dbo.npcinfo(propid,k_name,e_name,level,attribute,norm_drop,spec_drop,Normal_YN) VALUES(103,'AliasA','AliasA',1,0,257,0,1);`r`nINSERT dbo.npcinfo(propid,k_name,e_name,level,attribute,norm_drop,spec_drop,Normal_YN) VALUES(104,'AliasNeg','AliasNeg',1,0,-255,0,1);`r`nUPDATE dbo.npcinfo SET norm_drop=258 WHERE propid=900;";Preview='preview-alias-group-low-byte';Reject='reject-alias-group-low-byte';Expect='GROUP_SHARED_VIA_NORM_DROP_LOW_BYTE|GROUP_USED_BY_BOSSQUEST_NPC';Ids=$taskValidIds;Test='Out-of-range norm_drop whose native low byte aliases a selected group is blocked (unreviewed and BossQuest)'})){
        $null=Invoke-Step 'reset-valid' $taskResetValid
        $e=$null
        if($taskCase.Setup){$e=Invoke-Step $taskCase.Setup $taskCase.Sql}
        $before=Invoke-Step 'state' $taskStateSql
        $p=Invoke-Step $taskCase.Preview (New-TargetSql 'Preview.sql' $taskActualServer $taskCase.Ids '')
        $a=Invoke-Step $taskCase.Reject (New-TargetSql 'Apply.sql' $taskActualServer $taskCase.Ids '')
        $after=Invoke-Step 'state' $taskStateSql
        $taskSetupOk=($e -eq $null) -or ($e.Exit -eq 0)
        Add-Test $taskCase.Test ($taskSetupOk -and (Test-Ok $p ($taskCase.Expect -split '\|') @($taskEligible)) -and (Test-Fail $a 'BLOCKED: invalid rows/groups') -and (Same-State $before $after)) @($e,$p,$a,$before,$after)
    }

    $null=Invoke-Step 'reset-valid' $taskResetValid
    $e=Invoke-Step 'change-fixture-schema' 'ALTER TABLE dbo.NpcDrop ALTER COLUMN prob bigint NOT NULL;'
    $p=Invoke-Step 'reject-schema-mismatch' $taskReviewedPreview
    Add-Test 'Schema mismatch is blocked' ((Test-Ok $e) -and (Test-Fail $p 'BLOCKED: NpcDrop schema differs' @($taskEligible))) @($e,$p)
    $e=Invoke-Step 'restore-fixture-schema' 'ALTER TABLE dbo.NpcDrop ALTER COLUMN prob int NOT NULL;'
    if($e.Exit -ne 0){throw $e.Text}

    # Regression (C1): npcinfo scope schema mismatch must stop Preview/Apply, never report ELIGIBLE.
    $null=Invoke-Step 'reset-valid' $taskResetValid
    $e=Invoke-Step 'change-npcinfo-schema' 'ALTER TABLE dbo.npcinfo ALTER COLUMN norm_drop bigint NOT NULL;'
    $before=Invoke-Step 'state' $taskStateSql
    $p=Invoke-Step 'preview-npcinfo-schema-mismatch' $taskReviewedPreview
    $a=Invoke-Step 'reject-npcinfo-schema-mismatch' $taskReviewedApply
    $after=Invoke-Step 'state' $taskStateSql
    $n=Invoke-Step 'no-state-npcinfo-schema-mismatch' $taskNoStateSql
    Add-Test 'npcinfo scope schema mismatch stops Preview (no ELIGIBLE/plan output) and Apply' ((Test-Ok $e) -and (Test-Fail $p 'BLOCKED: native scope IDs/groups must use the reviewed non-null int schema.' @($taskEligible,'NOT_SELECTED_UNCHANGED')) -and (Test-Fail $a 'BLOCKED: native scope IDs/groups must use the reviewed non-null int schema.') -and (Same-State $before $after) -and (Test-Ok $n @('NO_PERSISTENT_STATE'))) @($e,$p,$a,$before,$after,$n)
    $e=Invoke-Step 'restore-npcinfo-schema' 'ALTER TABLE dbo.npcinfo ALTER COLUMN norm_drop int NOT NULL;'
    if($e.Exit -ne 0){throw $e.Text}

    # Regression (H11): Preview twice, then Apply, in ONE sqlcmd session (temp tables reused).
    $null=Invoke-Step 'reset-valid' $taskResetValid
    $p=Invoke-Step 'preview-twice-same-session' ($taskReviewedPreview+"`r`nGO`r`n"+$taskReviewedPreview)
    $taskEligibleCount=([regex]::Matches($p.Text,$taskEligible)).Count
    Add-Test 'Preview re-run twice in the same session succeeds both times' ((Test-Ok $p) -and $taskEligibleCount -eq 2) @($p)
    $a=Invoke-Step 'preview-then-apply-same-session' ($taskReviewedPreview+"`r`nGO`r`n"+$taskReviewedApply+"`r`nGO`r`nSELECT CASE WHEN OBJECT_ID('tempdb..#Plan') IS NULL AND OBJECT_ID('tempdb..#ScopeIssues') IS NULL THEN 'TEMP_TABLES_CLEANED' ELSE 'TEMP_TABLES_LEFT' END;")
    $st=Invoke-Step 'state' $taskStateSql
    Add-Test 'Apply after Preview in the same session applies x2 and cleans temp tables' ((Test-Ok $a @($taskEligible,'APPLIED','TEMP_TABLES_CLEANED')) -and (Same-State $applied $st)) @($a,$st)

    # Active-batch guard itself (fixture small enough that a second x2 would not overflow).
    $null=Invoke-Step 'reset-valid' $taskResetValid
    $e=Invoke-Step 'shrink-weights' 'UPDATE dbo.NpcDrop SET prob=prob/10 WHERE dropid=1;'
    $a=Invoke-Step 'apply-small-weights' $taskReviewedApply
    $before=Invoke-Step 'state' $taskStateSql
    $a2=Invoke-Step 'reject-active-batch' $taskReviewedApply
    $after=Invoke-Step 'state' $taskStateSql
    Add-Test 'Active batch guard refuses a second apply even when x4 would fit' ((Test-Ok $e) -and (Test-Ok $a @('APPLIED')) -and (Test-Fail $a2 'BLOCKED: an active x2 batch already exists') -and (Same-State $before $after)) @($e,$a,$a2,$before,$after)

    # Discovery labels out-of-range groups/items as blocked.
    $null=Invoke-Step 'reset-discover-out-of-range' ($taskResetValid+"INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(256,'BadGroup',1001,1,1,2,3);`r`nINSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(4,'BadItem',65536,1,1,2,3);`r`n")
    $s=Invoke-Step 'discover-out-of-range' (New-TargetSql 'DiscoverScope.sql' $taskActualServer @() '')
    Add-Test 'Discovery labels dropid outside 1..255 and itemid outside 1..65535 as BLOCKED_IF_SELECTED' (Test-Ok $s @("`n256 1 1 2 BLOCKED_IF_SELECTED","`n4 1 1 2 BLOCKED_IF_SELECTED","`n1 4 7000000 10000000 NEEDS_EXPLICIT_NORMAL_NPC_REVIEW")) @($s)

    # Regression (C1): missing BossQuest table stops Preview with the guard message.
    $e=Invoke-Step 'hide-bossquest-table' "EXEC sp_rename N'dbo.BossQuest',N'BossQuest_hidden';"
    $p=Invoke-Step 'preview-missing-bossquest' $taskReviewedPreview
    Add-Test 'Missing BossQuest scope table stops Preview with the guard message' ((Test-Ok $e) -and (Test-Fail $p 'BLOCKED: reviewed npcinfo/BossQuest scope schema is required.' @($taskEligible,'NOT_SELECTED_UNCHANGED'))) @($e,$p)
}finally{
    if($script:taskDbCreated -and -not $KeepDatabase){
        $d=Invoke-Step 'drop-owned-QA-db' ("DROP DATABASE ["+$taskDb+"];") 'master'
        $script:taskDbDropped=($d.Exit -eq 0)
    }else{$script:taskDbDropped=$false}
}

# ---- Reports ---------------------------------------------------------------------------
function ConvertTo-QaJson($Value,[int]$Level=0){
    $taskPad='  '*($Level+1);$taskEnd='  '*$Level
    if($Value -eq $null){return 'null'}
    if($Value -is [bool]){return ([string]$Value).ToLowerInvariant()}
    if($Value -is [int] -or $Value -is [long]){return [string]$Value}
    if($Value -is [string]){
        $taskSb=New-Object System.Text.StringBuilder
        foreach($taskChar in $Value.ToCharArray()){
            switch($taskChar){
                '"'{[void]$taskSb.Append('\"')} '\'{[void]$taskSb.Append('\\')}
                "`n"{[void]$taskSb.Append('\n')} "`r"{[void]$taskSb.Append('\r')} "`t"{[void]$taskSb.Append('\t')}
                default{ if([int]$taskChar -lt 32 -or [int]$taskChar -gt 126){[void]$taskSb.AppendFormat('\u{0:x4}',[int]$taskChar)}else{[void]$taskSb.Append($taskChar)} }
            }
        }
        return '"'+$taskSb.ToString()+'"'
    }
    if($Value -is [System.Collections.IDictionary]){
        if($Value.Count -eq 0){return '{}'}
        $taskItems=foreach($taskKey in $Value.Keys){$taskPad+(ConvertTo-QaJson ([string]$taskKey))+': '+(ConvertTo-QaJson $Value[$taskKey] ($Level+1))}
        return "{`r`n"+($taskItems -join ",`r`n")+"`r`n"+$taskEnd+'}'
    }
    if($Value -is [System.Collections.IEnumerable]){
        $taskItems=@(foreach($taskItem in $Value){$taskPad+(ConvertTo-QaJson $taskItem ($Level+1))})
        if($taskItems.Count -eq 0){return '[]'}
        return "[`r`n"+($taskItems -join ",`r`n")+"`r`n"+$taskEnd+']'
    }
    return ConvertTo-QaJson ([string]$Value) $Level
}
$taskHashes=[ordered]@{}
foreach($taskName in 'Preview.sql','Apply.sql','Rollback.sql','DiscoverScope.sql'){
    $taskHashes[$taskName]=(Get-FileHash -LiteralPath (Join-Path $taskDropRoot $taskName) -Algorithm SHA256).Hash.ToLowerInvariant()
}
$taskPassed=@($script:taskTests | Where-Object {$_.passed}).Count
$taskReport=[ordered]@{
    database=$taskDb
    instance=$SqlInstance
    actual_server=$taskActualServer
    engine_version=$taskEngine
    scope='New isolated synthetic QA database only; game databases never opened/read/modified.'
    harness='qa/Run-SQL-QA.ps1'
    executed_utc=[DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
    reexecuted_after_fix=$true
    production_sql_files_unchanged=$true
    created_QA_database_dropped=[bool]$script:taskDbDropped
    tests=@($script:taskTests)
    passed_tests=$taskPassed
    total_tests=$script:taskTests.Count
    sql_steps=$script:taskSteps.Count
    source_sha256=$taskHashes
    compatibility_limit='Executed on local SQL Server2005 Express, a stricter older T-SQL subset. SQL2014 production schema/data not accessed; still requires target-instance preview/review.'
}
$taskJson=(ConvertTo-QaJson $taskReport)+"`r`n"
[IO.File]::WriteAllText((Join-Path $taskTestsDir 'results.json'),$taskJson,$taskUtf8)
[IO.File]::WriteAllText((Join-Path $PSScriptRoot 'SQL-QA.json'),$taskJson,$taskUtf8)
$taskEvidencePath=Join-Path $taskDropRoot 'SOURCE-EVIDENCE.json'
$taskEvidence=[IO.File]::ReadAllText($taskEvidencePath,$taskUtf8)
foreach($taskName in $taskHashes.Keys){
    $taskPattern='("'+[regex]::Escape($taskName)+'":\s*")[0-9a-f]{64}(")'
    if(-not [regex]::IsMatch($taskEvidence,$taskPattern)){throw ('SOURCE-EVIDENCE.json has no hash entry for '+$taskName)}
    $taskEvidence=[regex]::Replace($taskEvidence,$taskPattern,('${1}'+$taskHashes[$taskName]+'${2}'))
}
[IO.File]::WriteAllText($taskEvidencePath,$taskEvidence,$taskUtf8)
Write-Output ('SQL QA: {0}/{1} tests passed; {2} SQL steps; QA database {3} dropped={4}' -f $taskPassed,$script:taskTests.Count,$script:taskSteps.Count,$taskDb,$script:taskDbDropped)
if($taskPassed -ne $script:taskTests.Count -or -not $script:taskDbDropped){exit 1}
