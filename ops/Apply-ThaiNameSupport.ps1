<#
.SYNOPSIS
    Enables full Thai (CP874 / TIS-620) character, union, friend, and ranking names on the N-Age 9.0 Server:
      1. Sets AutoTranslate = No on all 7 32-bit System ODBC DSNs (HKLM\SOFTWARE\WOW6432Node\ODBC\ODBC.INI\*)
         so system_server.exe ANSI SQLExecDirectA sends and receives raw CP874 bytes untouched.
      2. Sets database default collation to Thai_CI_AS on [NAGE], [NageMember], and [NageBoard].
      3. Sets column collation to Thai_CI_AS on CharInfo.charName, friend, UnionInfo, UnionMember,
         RoundRank_1..5, and NageMember.charname* tables.
.NOTES
    Stop Game Server (C:\N-age\Server\4-Stop-All.cmd) BEFORE running -Mode Apply.
    Temporarily stops Nage9WebAdmin during ALTER DATABASE and starts it back automatically.
#>
[CmdletBinding()]
param(
    [ValidateSet('Preview', 'Apply')]
    [string]$Mode = 'Preview',

    [string]$SqlServer = '.\NAGE'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$dsnNames = @('NageSystem', 'NageLocal', 'NageLocal10', 'NageLogin', 'NageBoard', 'NageBoard10', 'NageManager')
$odbcBase = 'HKLM:\SOFTWARE\WOW6432Node\ODBC\ODBC.INI'

function Get-RunningGameProcesses {
    Get-Process -ErrorAction SilentlyContinue | Where-Object {
        $_.ProcessName -match '^(system_server|agent_server|agent_server_board|board_server|login_server|\[\d+\](map|npc)_)'
    }
}

if ($SqlServer -notmatch '^(\.|[A-Za-z0-9_.-]+)(\\[A-Za-z][A-Za-z0-9_]{0,30})?$') {
    throw "Invalid SqlServer format: '$SqlServer'. Expected local '.\NAGE' or valid 'host\instance'."
}

$csb = New-Object System.Data.SqlClient.SqlConnectionStringBuilder
$csb['Data Source'] = $SqlServer
$csb['Initial Catalog'] = 'master'
$csb['Integrated Security'] = $true
$csb['Connect Timeout'] = 10
$csb['Application Name'] = 'Nage9.ApplyThaiNameSupport'
$connStr = $csb.ConnectionString

function Show-Status {
    Write-Output '--- 1. 32-bit ODBC DSN AutoTranslate ---'
    foreach ($d in $dsnNames) {
        $p = Join-Path $odbcBase $d
        if (Test-Path $p) {
            $at = (Get-ItemProperty -Path $p -Name 'AutoTranslate' -ErrorAction SilentlyContinue).AutoTranslate
            if (-not $at) { $at = '(default=Yes)' }
            Write-Output ("  {0,-14} AutoTranslate={1}" -f $d, $at)
        } else {
            Write-Output ("  {0,-14} MISSING!" -f $d)
        }
    }

    Write-Output '--- 2. SQL Database & Column Collations ---'
    $cn = New-Object System.Data.SqlClient.SqlConnection $connStr
    $cn.Open()
    try {
        $cmd = $cn.CreateCommand()
        $cmd.CommandText = "SELECT name, collation_name FROM sys.databases WHERE name IN ('NAGE','NageMember','NageBoard') ORDER BY name;"
        $rd = $cmd.ExecuteReader()
        while ($rd.Read()) { Write-Output ("  DB  {0,-14} Collation={1}" -f $rd[0], $rd[1]) }
        $rd.Close()

        $cmd2 = $cn.CreateCommand()
        $cmd2.CommandText = @"
SELECT 'NAGE.dbo.' + t.name + '.' + c.name AS Target, c.collation_name
FROM NAGE.sys.tables t
JOIN NAGE.sys.columns c ON c.object_id = t.object_id
WHERE (t.name='CharInfo' AND c.name='charName')
   OR (t.name='UnionInfo' AND c.name='name')
   OR (t.name='UnionMember' AND c.name='charname')
   OR (t.name='friend' AND c.name='charname')
UNION ALL
SELECT 'NageMember.dbo.' + t.name + '.' + c.name AS Target, c.collation_name
FROM NageMember.sys.tables t
JOIN NageMember.sys.columns c ON c.object_id = t.object_id
WHERE t.name='charname_1' AND c.name='charname'
ORDER BY Target;
"@
        $rd2 = $cmd2.ExecuteReader()
        while ($rd2.Read()) { Write-Output ("  COL {0,-32} Collation={1}" -f $rd2[0], $rd2[1]) }
        $rd2.Close()
    } finally {
        $cn.Close()
    }
}

if ($Mode -eq 'Preview') {
    Write-Output "=== PREVIEW: Thai Character Name Support (SQL + 32-bit ODBC) on $SqlServer ==="
    Show-Status
    Write-Output ''
    Write-Output 'Run 11-Enable-ThaiNames-SQL-ODBC.cmd (Mode=Apply) after stopping the game server.'
    exit 0
}

# Mode = Apply
$running = @(Get-RunningGameProcesses)
if ($running.Count -gt 0) {
    throw "BLOCKED: Stop N-age game server (C:\N-age\Server\4-Stop-All.cmd) first! ($($running.Count) game process(es) running)"
}

Write-Output "=== APPLY: Enabling Thai Character Name Support (SQL + 32-bit ODBC) on $SqlServer ==="

# 1. Set AutoTranslate = No on all 7 32-bit ODBC DSNs
Write-Output '1/3 Setting AutoTranslate=No on 32-bit System ODBC DSNs...'
foreach ($d in $dsnNames) {
    $p = Join-Path $odbcBase $d
    if (Test-Path $p) {
        Set-ItemProperty -Path $p -Name 'AutoTranslate' -Value 'No' -Type String
        Write-Output "  OK: $d -> AutoTranslate=No"
    } else {
        Write-Warning "  SKIP (DSN not found): $d"
    }
}

# Temporarily stop Nage9WebAdmin so ALTER DATABASE SET SINGLE_USER succeeds cleanly
$webSvc = Get-Service -Name 'Nage9WebAdmin' -ErrorAction SilentlyContinue
$restartWeb = $false
if ($webSvc -and $webSvc.Status -eq 'Running') {
    Write-Output 'Stopping Nage9WebAdmin briefly for SQL collation update...'
    Stop-Service -Name 'Nage9WebAdmin' -Force
    $webSvc.WaitForStatus('Stopped', [TimeSpan]::FromSeconds(30))
    $restartWeb = $true
}

$cn = New-Object System.Data.SqlClient.SqlConnection $connStr
$cn.Open()
try {
    # 2. Alter Database default collations to Thai_CI_AS
    Write-Output '2/3 Updating database default collations to Thai_CI_AS (NAGE, NageMember, NageBoard)...'
    foreach ($db in @('NAGE', 'NageMember', 'NageBoard')) {
        $c1 = $cn.CreateCommand()
        $c1.CommandTimeout = 120
        $c1.CommandText = @"
USE [master];
ALTER DATABASE [$db] SET SINGLE_USER WITH ROLLBACK IMMEDIATE;
ALTER DATABASE [$db] COLLATE Thai_CI_AS;
ALTER DATABASE [$db] SET MULTI_USER;
"@
        $c1.ExecuteNonQuery() | Out-Null
        Write-Output "  OK: [$db] COLLATE Thai_CI_AS"
    }

    # 3. Alter name columns to Thai_CI_AS
    Write-Output '3/3 Updating character/guild/friend/rank name columns to Thai_CI_AS...'
    $colSql = @"
USE [NAGE];
ALTER TABLE dbo.CharInfo ALTER COLUMN charName char(16) COLLATE Thai_CI_AS NOT NULL;
ALTER TABLE dbo.friend ALTER COLUMN charname varchar(16) COLLATE Thai_CI_AS NOT NULL;
ALTER TABLE dbo.friend ALTER COLUMN memo varchar(16) COLLATE Thai_CI_AS NOT NULL;
ALTER TABLE dbo.UnionInfo ALTER COLUMN name char(16) COLLATE Thai_CI_AS NOT NULL;
ALTER TABLE dbo.UnionInfo ALTER COLUMN fb_name char(16) COLLATE Thai_CI_AS NOT NULL;
ALTER TABLE dbo.UnionMember ALTER COLUMN charname char(16) COLLATE Thai_CI_AS NOT NULL;
ALTER TABLE dbo.UnionMember ALTER COLUMN nickname char(16) COLLATE Thai_CI_AS NOT NULL;
IF OBJECT_ID('dbo.RoundRank_1','U') IS NOT NULL ALTER TABLE dbo.RoundRank_1 ALTER COLUMN charName char(16) COLLATE Thai_CI_AS NOT NULL;
IF OBJECT_ID('dbo.RoundRank_2','U') IS NOT NULL ALTER TABLE dbo.RoundRank_2 ALTER COLUMN charName char(16) COLLATE Thai_CI_AS NOT NULL;
IF OBJECT_ID('dbo.RoundRank_3','U') IS NOT NULL ALTER TABLE dbo.RoundRank_3 ALTER COLUMN charName char(16) COLLATE Thai_CI_AS NOT NULL;
IF OBJECT_ID('dbo.RoundRank_4','U') IS NOT NULL ALTER TABLE dbo.RoundRank_4 ALTER COLUMN charName char(16) COLLATE Thai_CI_AS NOT NULL;
IF OBJECT_ID('dbo.RoundRank_5','U') IS NOT NULL ALTER TABLE dbo.RoundRank_5 ALTER COLUMN charName char(16) COLLATE Thai_CI_AS NOT NULL;

USE [NageMember];
IF OBJECT_ID('dbo.charname','U') IS NOT NULL ALTER TABLE dbo.charname ALTER COLUMN charName char(16) COLLATE Thai_CI_AS NOT NULL;
IF OBJECT_ID('dbo.charname_1','U') IS NOT NULL ALTER TABLE dbo.charname_1 ALTER COLUMN charname char(16) COLLATE Thai_CI_AS NOT NULL;
IF OBJECT_ID('dbo.charname_2','U') IS NOT NULL ALTER TABLE dbo.charname_2 ALTER COLUMN charName char(16) COLLATE Thai_CI_AS NOT NULL;
IF OBJECT_ID('dbo.charname_3','U') IS NOT NULL ALTER TABLE dbo.charname_3 ALTER COLUMN charName char(16) COLLATE Thai_CI_AS NOT NULL;
IF OBJECT_ID('dbo.charname_4','U') IS NOT NULL ALTER TABLE dbo.charname_4 ALTER COLUMN charName char(16) COLLATE Thai_CI_AS NOT NULL;
USE [master];
"@
    $c2 = $cn.CreateCommand()
    $c2.CommandTimeout = 120
    $c2.CommandText = $colSql
    $c2.ExecuteNonQuery() | Out-Null
    Write-Output '  OK: All 17 Thai name columns updated to Thai_CI_AS!'
} finally {
    # Ensure MULTI_USER in case anything failed mid-way
    foreach ($db in @('NAGE', 'NageMember', 'NageBoard')) {
        try {
            $cf = $cn.CreateCommand()
            $cf.CommandText = "USE [master]; ALTER DATABASE [$db] SET MULTI_USER;"
            $cf.ExecuteNonQuery() | Out-Null
        } catch {}
    }
    $cn.Close()
    if ($restartWeb) {
        Write-Output 'Restarting Nage9WebAdmin...'
        Start-Service -Name 'Nage9WebAdmin'
        $webSvc.WaitForStatus('Running', [TimeSpan]::FromSeconds(30))
        Write-Output '  OK: Nage9WebAdmin Running'
    }
}

Write-Output ''
Show-Status
Write-Output ''
Write-Output 'APPLY PASS! Start Game Server with C:\N-age\Server\2-Start-All.cmd to create & save Thai character names!'
