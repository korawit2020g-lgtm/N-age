[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('Preview', 'Apply', 'Rollback')]
    [string]$Mode,
    [string]$SqlInstance = '.\NAGE',
    [string]$GameDatabase = 'NAGE',
    [string]$MemberDatabase = 'NageMember',
    [switch]$SkipGameRunningCheck
)
$ErrorActionPreference = 'Stop'

if ($SqlInstance -match '[;\r\n''"]') { throw "Invalid SqlInstance: $SqlInstance" }
foreach ($db in @($GameDatabase, $MemberDatabase)) {
    if ($db -notmatch '^[A-Za-z0-9_]+$') { throw "Invalid database name: $db" }
}

if ($Mode -in @('Apply', 'Rollback') -and -not $SkipGameRunningCheck) {
    $running = @(Get-Process -ErrorAction SilentlyContinue | Where-Object {
        $_.ProcessName -match '^(system_server|map_server|agent_server|login_server|npc_server|board_server|\[\d+\](map|npc)_)'
    })
    if ($running.Count -gt 0) {
        throw "BLOCKED: Stop N-age game server (C:\N-age\Server\4-Stop-All.cmd) first so Borbon NPC spawns reload cleanly after Apply/Rollback!"
    }
}

$connStr = "Server=$SqlInstance;Database=master;Integrated Security=True;Connect Timeout=15;Application Name=Nage9.ServerQoL"
$conn = New-Object System.Data.SqlClient.SqlConnection($connStr)
$conn.Open()
try {
    function Query-Table([string]$sql) {
        $cmd = $conn.CreateCommand()
        $cmd.CommandTimeout = 30
        $cmd.CommandText = $sql
        $ad = New-Object System.Data.SqlClient.SqlDataAdapter($cmd)
        $dt = New-Object System.Data.DataTable
        [void]$ad.Fill($dt)
        return ,$dt
    }
    function Exec-Sql([string]$sql) {
        $cmd = $conn.CreateCommand()
        $cmd.CommandTimeout = 60
        $cmd.CommandText = $sql
        return $cmd.ExecuteNonQuery()
    }

    if ($Mode -eq 'Preview') {
        Write-Output "=== Preview: Account Expiry ($MemberDatabase.dbo.chr_log_info) ==="
        $accts = Query-Table "SELECT TOP 30 propid, id_loginid, sta_num, id_eday, type_num FROM [$MemberDatabase].dbo.chr_log_info ORDER BY propid DESC;"
        $accts | Format-Table -AutoSize

        Write-Output "=== Preview: sp_member_regist Definition ==="
        $sp = Query-Table "SELECT OBJECT_DEFINITION(OBJECT_ID(N'[$MemberDatabase].dbo.sp_member_regist')) AS Def;"
        Write-Output $sp.Rows[0].Def

        Write-Output "=== Preview: Borbon Starter Bots ($GameDatabase.dbo.NpcPos) ==="
        $bots = Query-Table @"
SELECT p.posindex, p.map, p.cx, p.cz, p.npc_id1, p.npc_n1, CONVERT(nvarchar(32), n.e_name) AS e_name
FROM [$GameDatabase].dbo.NpcPos p
LEFT JOIN [$GameDatabase].dbo.npcinfo n ON n.propid = p.npc_id1
WHERE p.map = 1 AND p.posindex IN (8,9,10,11,12,13,14,55,56) AND p.npc_id1 IN (2211,2221)
ORDER BY p.posindex;
"@
        $bots | Format-Table -AutoSize
        $totalBots = ($bots.Rows | Measure-Object -Property npc_n1 -Sum).Sum
        Write-Output ("Current Borbon starter bot count: {0} (rows={1})" -f $totalBots, $bots.Rows.Count)
        return
    }

    if ($Mode -eq 'Apply') {
        Write-Output "1/3 Updating [$MemberDatabase].dbo.sp_member_regist -> unlimited expiry (2037-12-31)..."
        # ALTER PROCEDURE must be the first statement in its batch inside the target database
        $conn.ChangeDatabase($MemberDatabase)
        $alterSp = @"
ALTER PROCEDURE dbo.sp_member_regist
@propid int,
@login_id varchar(15),
@passwd varchar(15)
AS
BEGIN
insert into chr_log_info (propid, id_loginid, id_passwd, sta_num, id_eday, type_num)
values (@propid, @login_id, @passwd, 1, CONVERT(datetime, '2037-12-31 23:59:59', 120), 10)
END
"@
        [void](Exec-Sql $alterSp)

        Write-Output "2/3 Extending existing accounts in [$MemberDatabase].dbo.chr_log_info -> 2037-12-31..."
        $updAccts = Exec-Sql "UPDATE dbo.chr_log_info SET id_eday = CONVERT(datetime, '2037-12-31 23:59:59', 120) WHERE id_eday IS NOT NULL AND id_eday < CONVERT(datetime, '2037-12-31 00:00:00', 120);"
        Write-Output ("   Updated accounts: {0}" -f $updAccts)

        Write-Output "3/3 Disabling Borbon starter bots (2211 Extra1 & 2221 Extra2) in [$GameDatabase].dbo.NpcPos..."
        $conn.ChangeDatabase($GameDatabase)
        $updBots = Exec-Sql "UPDATE dbo.NpcPos SET npc_n1 = 0 WHERE map = 1 AND posindex IN (8,9,10,11,12,13,14,55,56) AND npc_id1 IN (2211,2221);"
        Write-Output ("   Updated NpcPos rows: {0} (expected 9)" -f $updBots)
        if ($updBots -ne 9) { throw "Unexpected NpcPos row count: $updBots (expected 9)" }

        Write-Output "`r`nAPPLY PASS! Start Game Server with C:\N-age\Server\2-Start-All.cmd to see Borbon without starter bots."
        return
    }

    if ($Mode -eq 'Rollback') {
        Write-Output "1/2 Restoring [$MemberDatabase].dbo.sp_member_regist -> original +6 days..."
        $conn.ChangeDatabase($MemberDatabase)
        $origSp = @"
ALTER PROCEDURE dbo.sp_member_regist
@propid int,
@login_id varchar(15),
@passwd varchar(15)
AS
BEGIN
insert into chr_log_info (propid, id_loginid, id_passwd, sta_num, id_eday, type_num)
values (@propid, @login_id, @passwd, 1, dateadd(dd, 6, getdate()), 10)
END
"@
        [void](Exec-Sql $origSp)

        Write-Output "2/2 Restoring Borbon starter bots (posindex 8..14 -> 1, posindex 55..56 -> 3)..."
        $conn.ChangeDatabase($GameDatabase)
        $r1 = Exec-Sql "UPDATE dbo.NpcPos SET npc_n1 = 1 WHERE map = 1 AND posindex IN (8,9,10,11,12,13,14) AND npc_id1 = 2221;"
        $r2 = Exec-Sql "UPDATE dbo.NpcPos SET npc_n1 = 3 WHERE map = 1 AND posindex IN (55,56) AND npc_id1 = 2211;"
        Write-Output ("   Restored NpcPos rows: {0} + {1} = {2}" -f $r1, $r2, ($r1 + $r2))
        Write-Output "`r`nROLLBACK PASS!"
    }
} finally {
    $conn.Close()
}
