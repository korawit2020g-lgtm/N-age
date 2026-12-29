# Moves the row of six service NPCs added by Add-TownServiceNpcs.ps1 (map 1) to another place in the plaza.
# Give the X/Z of both ends of the new row; the NPCs are spread evenly between them.
#   -Mode Preview   read-only: shows the old and new places (default)
#   -Mode Apply     saves the old places in a backup table, then moves the six rows
#   -Mode Rollback  puts them back
# Game servers read NpcPos only at start-up. Add-TownServiceNpcs.ps1 -Mode Rollback works only after a rollback here.
param(
    [ValidateSet('Preview','Apply','Rollback')][string]$Mode = 'Preview',
    [int]$X1 = 286, [int]$Z1 = 502, [int]$X2 = 286, [int]$Z2 = 474,   # ends chosen by the owner
    [int]$Dir = -1,      # way they face; -1 = opposite of today
    [string]$SqlServer = '.\NAGE',
    [string]$Database = 'NAGE'
)
$ErrorActionPreference = 'Stop'
$backup = 'NpcPos_bak_townmove'; $mine = 'map=1 AND bd_id=0 AND npc_storeid BETWEEN 102 AND 107'
$name = @{ 102 = 'Med MinSoon'; 103 = 'Cour MiAe'; 104 = 'Cour Jim'; 105 = 'Cour Ria'; 106 = 'Banker MiDal'; 107 = 'Clerk Nina' }
$con = New-Object System.Data.SqlClient.SqlConnection "Data Source=$SqlServer;Initial Catalog=$Database;Integrated Security=SSPI;Connect Timeout=15"
$con.Open(); $tx = $null
function Invoke-Sql([string]$Sql, [switch]$Scalar) {
    $q = $con.CreateCommand(); $q.CommandText = $Sql; $q.CommandTimeout = 30; if ($script:tx) { $q.Transaction = $script:tx }
    if ($Scalar) { $q.ExecuteScalar() } else { $q.ExecuteNonQuery() }
}
try {
    $script:tx = $con.BeginTransaction([System.Data.IsolationLevel]::Serializable)
    if ([int](Invoke-Sql "SELECT COUNT(DISTINCT npc_storeid)*10+COUNT(*) FROM dbo.NpcPos WHERE $mine" -Scalar) -ne 66) { throw 'The six service NPCs were not found as expected. Nothing changed.' }
    $hasBackup = (Invoke-Sql "SELECT ISNULL(OBJECT_ID('dbo.$backup'),0)" -Scalar) -ne 0
    if ($Mode -eq 'Rollback') {
        if (-not $hasBackup) { 'Nothing to roll back.'; return }
        $n = Invoke-Sql "UPDATE p SET p.cx=b.cx,p.cz=b.cz,p.minx=b.minx,p.minz=b.minz,p.maxx=b.maxx,p.maxz=b.maxz,p.dir=b.dir FROM dbo.NpcPos p JOIN dbo.$backup b ON b.posindex=p.posindex AND b.npc_storeid=p.npc_storeid"
        if ($n -ne 6) { throw "Expected 6 rows, got $n. Nothing changed." }
        [void](Invoke-Sql "DROP TABLE dbo.$backup")
        $script:tx.Commit(); $script:tx = $null
        'ROLLED BACK: 6 NPCs are at their old places. Restart the game servers to apply.'; return
    }
    foreach ($p in 'X1','Z1','X2','Z2') { $v = (Get-Variable $p).Value; if ($v -lt 1 -or $v -gt 1023) { throw 'Give -X1 -Z1 -X2 -Z2 (both ends of the new row, as shown in the game).' } }
    $length = [Math]::Sqrt([Math]::Pow($X2 - $X1, 2) + [Math]::Pow($Z2 - $Z1, 2))
    if ($length -lt 10) { throw 'The row is too short for six NPCs (at least 10 between the ends). Nothing changed.' }
    if ($length -gt 60) { throw 'The two ends are more than 60 apart. Check the numbers. Nothing changed.' }
    $plan = foreach ($i in 0..5) {
        $store = 102 + $i
        $oldDir = [int](Invoke-Sql "SELECT dir FROM dbo.NpcPos WHERE $mine AND npc_storeid=$store" -Scalar)
        @{ store = $store; x = [int][Math]::Round($X1 + ($X2 - $X1) * $i / 5.0); z = [int][Math]::Round($Z1 + ($Z2 - $Z1) * $i / 5.0)
           dir = $(if ($Dir -ge 0) { $Dir } else { ($oldDir + 16) % 32 }); old = (Invoke-Sql "SELECT 'X '+CAST(cx AS varchar(6))+' Z '+CAST(cz AS varchar(6))+' dir '+CAST(dir AS varchar(6)) FROM dbo.NpcPos WHERE $mine AND npc_storeid=$store" -Scalar) }
    }
    foreach ($p in $plan) {
        "  $($name[$p.store]): $($p.old)  ->  X $($p.x) Z $($p.z) dir $($p.dir)"
        if ([int](Invoke-Sql "SELECT COUNT(*) FROM dbo.NpcPos WHERE map=1 AND npc_storeid<>0 AND NOT (npc_storeid BETWEEN 102 AND 107) AND ABS(cx-$($p.x))<=1 AND ABS(cz-$($p.z))<=1" -Scalar)) { throw 'Another shop NPC already stands there. Nothing changed.' }
    }
    if ($Mode -eq 'Preview') { 'PREVIEW ONLY: nothing changed. Whether the spot is walkable must be checked in the game.'; return }
    if ($hasBackup) { throw "They were moved before. Run -Mode Rollback first. Nothing changed." }
    [void](Invoke-Sql "SELECT posindex,npc_storeid,cx,cz,minx,minz,maxx,maxz,dir INTO dbo.$backup FROM dbo.NpcPos WHERE $mine")
    foreach ($p in $plan) {
        if ((Invoke-Sql "UPDATE dbo.NpcPos SET cx=$($p.x),cz=$($p.z),minx=$($p.x),minz=$($p.z),maxx=$($p.x),maxz=$($p.z),dir=$($p.dir) WHERE $mine AND npc_storeid=$($p.store)") -ne 1) { throw 'Move failed. Nothing changed.' }
    }
    $script:tx.Commit(); $script:tx = $null
    "APPLIED: 6 NPCs moved. Backup: dbo.$backup. Restart the game servers to apply."
}
finally { if ($script:tx) { try { $script:tx.Rollback() } catch {} }; $con.Close() }
