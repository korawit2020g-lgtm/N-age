# Adds a row of service NPCs beside the map 1 spawn point (X 273, Z 474-494).
# The original NPCs stay where they are. Game servers read NpcPos only at start-up.
#   -Mode Preview   read-only: shows what would be added (default)
#   -Mode Apply     backs up NpcPos, then adds the rows in one transaction
#   -Mode Rollback  removes exactly the rows this script added
param(
    [ValidateSet('Preview','Apply','Rollback')][string]$Mode = 'Preview',
    [string]$SqlServer = '.\NAGE',
    [string]$Database = 'NAGE',
    [string]$Table = 'NpcPos'
)
$ErrorActionPreference = 'Stop'
if ($Table -notmatch '^[A-Za-z][A-Za-z0-9_]{0,60}$') { throw 'Invalid table name.' }
$mapId = 1; $x = 273; $dir = 8   # dir 8 faces the plaza, like Gate Railman and AutoMkt Andy
# src = existing map 1 row that supplies the NPC and its shop id
$row = @(
    @{ z = 494; npc = 1142; store = 9;  src = 44; name = 'Med MinSoon' },
    @{ z = 490; npc = 1102; store = 20; src = 35; name = 'Cour MiAe' },
    @{ z = 486; npc = 1112; store = 4;  src = 38; name = 'Cour Jim' },
    @{ z = 482; npc = 1172; store = 14; src = 49; name = 'Cour Ria' },
    @{ z = 478; npc = 1151; store = 83; src = 45; name = 'Banker MiDal' },
    @{ z = 474; npc = 1131; store = 81; src = 1;  name = 'Clerk Nina' }
)
$backup = "${Table}_bak_townnpc"
$con = New-Object System.Data.SqlClient.SqlConnection "Data Source=$SqlServer;Initial Catalog=$Database;Integrated Security=SSPI;Connect Timeout=15"
$con.Open(); $tx = $null
function Invoke-Sql([string]$Sql, [switch]$Scalar) {
    $q = $con.CreateCommand(); $q.CommandText = $Sql; $q.CommandTimeout = 30
    if ($script:tx) { $q.Transaction = $script:tx }
    if ($Scalar) { $q.ExecuteScalar() } else { $q.ExecuteNonQuery() }
}
function Get-RowFilter($r) { "map=$mapId AND cx=$x AND cz=$($r.z) AND npc_id1=$($r.npc) AND npc_storeid=$($r.store) AND bd_id=0" }
try {
    $script:tx = $con.BeginTransaction([System.Data.IsolationLevel]::Serializable)
    $lock = if ($Mode -eq 'Preview') { '' } else { ' WITH(TABLOCKX,HOLDLOCK)' }
    $count = [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.$Table$lock" -Scalar)
    $max = [int](Invoke-Sql "SELECT MAX(posindex) FROM dbo.$Table" -Scalar)
    $present = 0
    foreach ($r in $row) { $present += [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.$Table WHERE $(Get-RowFilter $r)" -Scalar) }
    "$Table rows=$count, highest posindex=$max, rows from this script=$present"

    if ($Mode -eq 'Rollback') {
        if ($present -eq 0) { 'Nothing to roll back.'; $script:tx.Rollback(); return }
        if ($present -ne $row.Count) { throw "Expected $($row.Count) rows, found $present. Nothing changed." }
        foreach ($r in $row) { if ((Invoke-Sql "DELETE FROM dbo.$Table WHERE $(Get-RowFilter $r)") -ne 1) { throw "Delete failed: $($r.name)" } }
        $script:tx.Commit(); $script:tx = $null
        $top = [int](Invoke-Sql "SELECT MAX(posindex) FROM dbo.$Table" -Scalar)
        [void](Invoke-Sql "DBCC CHECKIDENT('dbo.$Table',RESEED,$top) WITH NO_INFOMSGS")
        "ROLLED BACK: $($row.Count) rows removed. Restart the game servers to apply."
        return
    }
    if ($present -ne 0) { throw 'These NPCs are already in place. Nothing changed.' }
    foreach ($r in $row) {
        $ok = [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.$Table WHERE posindex=$($r.src) AND map=$mapId AND npc_id1=$($r.npc) AND npc_storeid=$($r.store) AND npc_id2=0" -Scalar)
        if ($ok -ne 1) { throw "Source row $($r.src) ($($r.name)) is not as expected. Nothing changed." }
        "  X $x Z $($r.z)  $($r.name)  npc=$($r.npc) shop=$($r.store)"
    }
    $near = [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.$Table WHERE map=$mapId AND npc_storeid<>0 AND cx BETWEEN $($x-3) AND $($x+3) AND cz BETWEEN 472 AND 496" -Scalar)
    if ($near -ne 0) { throw "$near shop NPC(s) already stand in this area. Nothing changed." }
    if ($Mode -eq 'Preview') { $script:tx.Rollback(); 'PREVIEW ONLY: nothing changed.'; return }

    if ((Invoke-Sql "SELECT ISNULL(OBJECT_ID('dbo.$backup'),0)" -Scalar) -eq 0) {
        [void](Invoke-Sql "SELECT * INTO dbo.$backup FROM dbo.$Table"); "Backup: dbo.$backup"
    } else { "Backup dbo.$backup already exists; kept." }
    $rest = 'npc_n1,' + ((2..10 | ForEach-Object { "npc_id$_,npc_n$_" }) -join ',')
    [void](Invoke-Sql "SET IDENTITY_INSERT dbo.$Table ON")
    $i = $max
    foreach ($r in $row) {
        $i++
        $n = Invoke-Sql "INSERT dbo.$Table(posindex,npc_storeid,city,map,bd_id,layer,dir,cx,cz,minx,minz,maxx,maxz,npc_id1,$rest) SELECT $i,npc_storeid,city,map,0,layer,$dir,$x,$($r.z),$x,$($r.z),$x,$($r.z),npc_id1,$rest FROM dbo.$Table WHERE posindex=$($r.src)"
        if ($n -ne 1) { throw "Insert failed: $($r.name)" }
    }
    [void](Invoke-Sql "SET IDENTITY_INSERT dbo.$Table OFF")
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM dbo.$Table" -Scalar) -ne $count + $row.Count) { throw 'Row count check failed.' }
    $script:tx.Commit(); $script:tx = $null
    "APPLIED: $($row.Count) rows added. Restart the game servers to apply."
}
catch { if ($script:tx) { try { $script:tx.Rollback() } catch {} }; throw }
finally { $con.Close() }
