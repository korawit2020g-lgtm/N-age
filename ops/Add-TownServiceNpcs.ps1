# Adds a row of service NPCs beside the map 1 spawn point (X 273, Z 474-494).
# The original NPCs stay where they are. Game servers read NpcPos only at start-up.
#   -Mode Preview   read-only: shows what would be added (default)
#   -Mode Apply     backs up NpcPos, then adds the rows and their shop stock in one transaction
#   -Mode Repair    gives rows added by the first version their own shop ids (see below)
#   -Mode Rollback  removes exactly the rows and shop stock this script added
# The servers build a shop NPC's identity from npc_storeid, so an id used twice on one map
# leaves only one of the two NPCs visible. Each copy therefore needs its own unused id.
param(
    [ValidateSet('Preview','Apply','Repair','Rollback')][string]$Mode = 'Preview',
    [string]$SqlServer = '.\NAGE',
    [string]$Database = 'NAGE',
    [string]$Table = 'NpcPos',
    [string]$StockTable = 'StoreItem'
)
$ErrorActionPreference = 'Stop'
foreach ($n in $Table, $StockTable) { if ($n -notmatch '^[A-Za-z][A-Za-z0-9_]{0,60}$') { throw 'Invalid table name.' } }
$mapId = 1; $x = 273; $dir = 8   # dir 8 faces the plaza, like Gate Railman and AutoMkt Andy
# src = existing map 1 row that supplies the NPC; from = its shop id; store = new id for the copy
$row = @(
    @{ z = 494; npc = 1142; store = 102; from = 9;  src = 44; name = 'Med MinSoon' },
    @{ z = 490; npc = 1102; store = 103; from = 20; src = 35; name = 'Cour MiAe' },
    @{ z = 486; npc = 1112; store = 104; from = 4;  src = 38; name = 'Cour Jim' },
    @{ z = 482; npc = 1172; store = 105; from = 14; src = 49; name = 'Cour Ria' },
    @{ z = 478; npc = 1151; store = 106; from = 83; src = 45; name = 'Banker MiDal' },
    @{ z = 474; npc = 1131; store = 107; from = 81; src = 1;  name = 'Clerk Nina' }
)
$backup = "${Table}_bak_townnpc"
$con = New-Object System.Data.SqlClient.SqlConnection "Data Source=$SqlServer;Initial Catalog=$Database;Integrated Security=SSPI;Connect Timeout=15"
$con.Open(); $tx = $null
function Invoke-Sql([string]$Sql, [switch]$Scalar) {
    $q = $con.CreateCommand(); $q.CommandText = $Sql; $q.CommandTimeout = 30
    if ($script:tx) { $q.Transaction = $script:tx }
    if ($Scalar) { $q.ExecuteScalar() } else { $q.ExecuteNonQuery() }
}
function Get-RowFilter($r, [int]$Store) { "map=$mapId AND cx=$x AND cz=$($r.z) AND npc_id1=$($r.npc) AND npc_storeid=$Store AND bd_id=0" }
$newIds = ($row | ForEach-Object { $_.store }) -join ','
function Assert-NewIdsFree {
    if ([int](Invoke-Sql "SELECT (SELECT COUNT(*) FROM dbo.$Table WHERE npc_storeid IN ($newIds)) + (SELECT COUNT(*) FROM dbo.$StockTable WHERE storeid IN ($newIds))" -Scalar) -ne 0) { throw "A shop id in $newIds is already in use. Nothing changed." }
}
function Copy-Stock {
    foreach ($r in $row) {
        $n = Invoke-Sql "INSERT dbo.$StockTable(storeid,itemid,maxstored,stored,sold,restored,keep,sold_cnt,sold_money) SELECT $($r.store),itemid,maxstored,stored,0,0,keep,0,0 FROM dbo.$StockTable WHERE storeid=$($r.from)"
        "  shop $($r.from) -> $($r.store)  $($r.name): $n item(s)"
    }
}
try {
    $script:tx = $con.BeginTransaction([System.Data.IsolationLevel]::Serializable)
    $lock = if ($Mode -eq 'Preview') { '' } else { ' WITH(TABLOCKX,HOLDLOCK)' }
    $count = [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.$Table$lock" -Scalar)
    $max = [int](Invoke-Sql "SELECT MAX(posindex) FROM dbo.$Table" -Scalar)
    $present = 0; $old = 0
    foreach ($r in $row) {
        $present += [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.$Table WHERE $(Get-RowFilter $r $r.store)" -Scalar)
        $old += [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.$Table WHERE $(Get-RowFilter $r $r.from)" -Scalar)
    }
    "$Table rows=$count, highest posindex=$max, rows from this script=$present, rows with a shared shop id=$old"

    if ($Mode -eq 'Repair') {
        if ($present -ne 0 -or $old -ne $row.Count) { throw "Expected $($row.Count) rows with a shared shop id, found $old. Nothing changed." }
        Assert-NewIdsFree
        foreach ($r in $row) { if ((Invoke-Sql "UPDATE dbo.$Table SET npc_storeid=$($r.store) WHERE $(Get-RowFilter $r $r.from)") -ne 1) { throw "Update failed: $($r.name)" } }
        Copy-Stock
        $script:tx.Commit(); $script:tx = $null
        "REPAIRED: $($row.Count) rows now have their own shop ids. Restart the game servers to apply."
        return
    }

    if ($Mode -eq 'Rollback') {
        if ($present + $old -eq 0) { 'Nothing to roll back.'; $script:tx.Rollback(); return }
        if ($present -ne $row.Count -and $old -ne $row.Count) { throw "Expected $($row.Count) rows, found $present new and $old old. Nothing changed." }
        if ($present -and $old) { throw 'Found both row versions. Nothing changed.' }
        foreach ($r in $row) {
            $store = if ($present) { $r.store } else { $r.from }
            if ((Invoke-Sql "DELETE FROM dbo.$Table WHERE $(Get-RowFilter $r $store)") -ne 1) { throw "Delete failed: $($r.name)" }
        }
        if ($present) { [void](Invoke-Sql "DELETE FROM dbo.$StockTable WHERE storeid IN ($newIds)") }
        $script:tx.Commit(); $script:tx = $null
        $top = [int](Invoke-Sql "SELECT MAX(posindex) FROM dbo.$Table" -Scalar)
        [void](Invoke-Sql "DBCC CHECKIDENT('dbo.$Table',RESEED,$top) WITH NO_INFOMSGS")
        "ROLLED BACK: $($row.Count) rows removed. Restart the game servers to apply."
        return
    }
    if ($present -ne 0) { throw 'These NPCs are already in place. Nothing changed.' }
    if ($old -ne 0) { throw 'These NPCs are in place with shared shop ids. Use -Mode Repair. Nothing changed.' }
    Assert-NewIdsFree
    foreach ($r in $row) {
        $ok = [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.$Table WHERE posindex=$($r.src) AND map=$mapId AND npc_id1=$($r.npc) AND npc_storeid=$($r.from) AND npc_id2=0" -Scalar)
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
        $n = Invoke-Sql "INSERT dbo.$Table(posindex,npc_storeid,city,map,bd_id,layer,dir,cx,cz,minx,minz,maxx,maxz,npc_id1,$rest) SELECT $i,$($r.store),city,map,0,layer,$dir,$x,$($r.z),$x,$($r.z),$x,$($r.z),npc_id1,$rest FROM dbo.$Table WHERE posindex=$($r.src)"
        if ($n -ne 1) { throw "Insert failed: $($r.name)" }
    }
    [void](Invoke-Sql "SET IDENTITY_INSERT dbo.$Table OFF")
    Copy-Stock
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM dbo.$Table" -Scalar) -ne $count + $row.Count) { throw 'Row count check failed.' }
    $script:tx.Commit(); $script:tx = $null
    "APPLIED: $($row.Count) rows added. Restart the game servers to apply."
}
catch { if ($script:tx) { try { $script:tx.Rollback() } catch {} }; throw }
finally { $con.Close() }
