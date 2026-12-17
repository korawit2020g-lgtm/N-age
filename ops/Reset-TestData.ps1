[CmdletBinding()]
param(
    [string]$SqlInstance = '.\NAGE',
    [string[]]$LoginIds = @('nage111', 'nage222'),
    [switch]$Apply,
    [switch]$AllowWhileGameRunning
)
$ErrorActionPreference = 'Stop'

if ($LoginIds.Count -eq 0) { throw 'At least one LoginId is required.' }
foreach ($id in $LoginIds) {
    if ($id -notmatch '^[A-Za-z0-9_]{3,15}$') { throw "Invalid LoginId format: $id" }
}

if ($Apply -and -not $AllowWhileGameRunning) {
    $running = @(Get-Process -ErrorAction SilentlyContinue | Where-Object {
        $_.ProcessName -match '^(system_server|map_server|agent_server|agent_server_board|login_server|npc_server|board_server|\[\d+\](map|npc)_)'
    })
    if ($running.Count -gt 0) {
        throw 'BLOCKED: Stop N-age game processes (4-Stop-All.cmd) before resetting test accounts.'
    }
}

if ($SqlInstance -notmatch '^(\.|[A-Za-z0-9_.-]+)(\\[A-Za-z][A-Za-z0-9_]{0,30})?$') { throw "Invalid SqlInstance: $SqlInstance" }
$csb = New-Object System.Data.SqlClient.SqlConnectionStringBuilder
$csb['Data Source'] = $SqlInstance
$csb['Initial Catalog'] = 'NageMember'
$csb['Integrated Security'] = $true
$csb['Connect Timeout'] = 15
$csb['Application Name'] = 'Nage9.ResetTestData'
$conn = New-Object System.Data.SqlClient.SqlConnection($csb.ConnectionString)
$conn.Open()
try {
    $paramNames = @()
    $cmd = $conn.CreateCommand()
    for ($i = 0; $i -lt $LoginIds.Count; $i++) {
        $pn = "@p$i"
        $paramNames += $pn
        [void]$cmd.Parameters.AddWithValue($pn, $LoginIds[$i])
    }
    $inList = $paramNames -join ', '
    $cmd.CommandText = @"
SELECT m.member_id, m.login_id,
       c.propid AS char_propid, c.char_name, c.level, c.money
FROM NageMember.dbo.MemberInfo m
LEFT JOIN NAGE.dbo.charinfo c ON c.mem_id = m.member_id
WHERE m.login_id IN ($inList)
ORDER BY m.login_id, c.propid;
"@
    $ad = New-Object System.Data.SqlClient.SqlDataAdapter($cmd)
    $dt = New-Object System.Data.DataTable
    [void]$ad.Fill($dt)

    Write-Output ("=== Test Accounts Preview ({0} row(s)) ===" -f $dt.Rows.Count)
    $dt | Format-Table -AutoSize

    if (-not $Apply) {
        Write-Output "PREVIEW ONLY: No database rows were modified. Re-run with -Apply (after stopping game server) to zero test gold/reset test characters or delete test accounts via WebAdmin/GMTool."
        return
    }

    # Safe reset: reset test character gold to 0 (non-destructive) so accounts stay usable for QA, or admin can delete via SQL/WebAdmin
    $tx = $conn.BeginTransaction()
    try {
        $upd = $conn.CreateCommand()
        $upd.Transaction = $tx
        for ($i = 0; $i -lt $LoginIds.Count; $i++) {
            [void]$upd.Parameters.AddWithValue("@p$i", $LoginIds[$i])
        }
        $upd.CommandText = @"
UPDATE c
SET c.money = 0
FROM NAGE.dbo.charinfo c
JOIN NageMember.dbo.MemberInfo m ON m.member_id = c.mem_id
WHERE m.login_id IN ($inList);
SELECT @@ROWCOUNT AS UpdatedCharacters;
"@
        $updated = $upd.ExecuteScalar()
        $tx.Commit()
        Write-Output ("APPLIED: Reset gold to 0 on {0} test character(s)." -f $updated)
    } catch {
        $tx.Rollback()
        throw
    }
} finally {
    $conn.Close()
}
