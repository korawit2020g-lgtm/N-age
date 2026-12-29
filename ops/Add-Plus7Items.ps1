# Adds the +7 step (ops/plus7_items.json) for the wands and guns that stopped at +6, and applies the file's small edits.
# +7 is the top step for every class: the file's unlink list stops 126LevelGun+7 from going on to +8..+10.
# The upgrade server counts the filled add7_N columns from the first one, so one +7 result per weapon is enough.
# The client needs Add-HighGunsClient.py <in> <out> ops/plus7_items.json in the same release.
#   -Mode Preview (default, read-only) | Test (applies, checks, undoes) | Apply | Rollback. Restart the game servers after Apply or Rollback.
param(
    [ValidateSet('Preview','Test','Apply','Rollback')][string]$Mode = 'Preview',
    [string]$SqlServer = '.\NAGE', [string]$Database = 'NAGE',
    [string]$Definition = (Join-Path $PSScriptRoot 'plus7_items.json')
)
$ErrorActionPreference = 'Stop'
$def = Get-Content -LiteralPath $Definition -Raw | ConvertFrom-Json
$new = @($def.items | ForEach-Object { [int]$_.id }); $in = $new -join ','
$all = (@($new) + @($def.edits | ForEach-Object { [int]$_.id })) -join ','; $total = $new.Count + @($def.edits).Count
$unlink = @($def.unlink); $backup = 'iteminfo_bak_plus7'; $skip = 'id','template','base','expect'
$con = New-Object System.Data.SqlClient.SqlConnection "Data Source=$SqlServer;Initial Catalog=$Database;Integrated Security=SSPI;Connect Timeout=15"
$con.Open(); $tx = $null
function Invoke-Sql([string]$Sql, [switch]$Scalar) {
    $q = $con.CreateCommand(); $q.CommandText = $Sql; $q.CommandTimeout = 60; if ($script:tx) { $q.Transaction = $script:tx }
    if ($Scalar) { $q.ExecuteScalar() } else { $q.ExecuteNonQuery() }
}
function Get-Column([string]$Table) {
    $q = $con.CreateCommand(); $q.Transaction = $script:tx; $q.CommandText = "SELECT name FROM syscolumns WHERE id=OBJECT_ID('dbo.$Table') ORDER BY colid"
    $r = $q.ExecuteReader(); try { while ($r.Read()) { $r.GetString(0) } } finally { $r.Close() }
}
function Get-OwnedCount {   # items are stored as 60-byte records that start with the item id
    $sum = 0
    foreach ($s in @('CharInfo','hitem_',1), @('CharInfo','eitem_',9), @('CharInfo','iitem_',18), @('CharInfo','titem_',12), @('RoomInfo','oitem_',60)) {
        foreach ($k in 0..($s[2] - 1)) {
            $sum += [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.$($s[0]) WHERE CAST(SUBSTRING($($s[1]),$($k*60+2),1) AS int)*256+CAST(SUBSTRING($($s[1]),$($k*60+1),1) AS int) IN ($in)" -Scalar)
        }
    }
    foreach ($t in 'giftitem','StoreItem','NpcDrop','BossDrop') { $sum += [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.$t WHERE itemid IN ($in)" -Scalar) }
    $sum
}
function Set-Item($g) {
    $set = ($g.PSObject.Properties | Where-Object Name -notin $skip | ForEach-Object { if ($_.Value -is [string]) { "[$($_.Name)]='$($_.Value)'" } else { "[$($_.Name)]=$($_.Value)" } }) -join ','
    if ((Invoke-Sql "UPDATE dbo.iteminfo SET $set WHERE ItemID=$($g.id)") -ne 1) { throw "Update of $($g.id) failed. Nothing changed." }
}
try {
    $script:tx = $con.BeginTransaction([System.Data.IsolationLevel]::ReadCommitted)
    $hasBackup = (Invoke-Sql "SELECT ISNULL(OBJECT_ID('dbo.$backup'),0)" -Scalar) -ne 0
    $owned = Get-OwnedCount
    if ($Mode -eq 'Rollback') {
        if (-not $hasBackup) { 'Nothing to roll back.'; return }
        if ($owned) { throw "Players already own $owned of these weapons; a rollback would turn them into other weapons. Nothing changed." }
        $set = (Get-Column 'iteminfo' | Where-Object { $_ -notin 'itemindex','ItemID' } | ForEach-Object { "i.[$_]=b.[$_]" }) -join ','
        if ((Invoke-Sql "UPDATE i SET $set FROM dbo.iteminfo i JOIN dbo.$backup b ON b.ItemID=i.ItemID") -ne $total) { throw 'Rollback failed. Nothing changed.' }
        if ((Invoke-Sql "UPDATE dbo.UpgradeInfo SET add7_1=0 WHERE add7_1 IN ($in)") -ne $new.Count) { throw 'Rollback failed. Nothing changed.' }
        foreach ($id in $unlink) { if ((Invoke-Sql "UPDATE dbo.UpgradeInfo SET add7_1=$([int]$id + 1) WHERE ItemID=$id AND add7_1=0") -ne 1) { throw 'Rollback failed. Nothing changed.' } }
        [void](Invoke-Sql "DROP TABLE dbo.$backup")
        $script:tx.Commit(); $script:tx = $null; 'ROLLED BACK. Restart the game servers to apply.'; return
    }
    if ($hasBackup) { 'Already applied. Nothing changed.'; return }
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM dbo.iteminfo WHERE ItemID IN ($in) AND RTRIM(ItemName) IN ('Lv115Wnd+3','Lv130Wnd+3','Lv111Gun+3','118LevelGun+3')" -Scalar) -ne $new.Count) { throw 'The item slots are not the expected spare rows. Nothing changed.' }
    if ($owned) { throw "$owned item(s) in these slots are in use. Nothing changed." }
    $adds = @(Get-Column 'UpgradeInfo' | Where-Object { $_ -match '^add\d+_\d+$' })
    foreach ($a in $adds) { if ([int](Invoke-Sql "SELECT COUNT(*) FROM dbo.UpgradeInfo WHERE [$a] IN ($in)" -Scalar)) { throw 'A slot is already an upgrade result. Nothing changed.' } }
    foreach ($g in $def.items) {
        if ([int](Invoke-Sql "SELECT COUNT(*) FROM dbo.iteminfo i JOIN dbo.UpgradeInfo u ON u.ItemID=i.wBaseItemID WHERE i.ItemID=$($g.template) AND i.wBaseItemID=$($g.base) AND u.add6_1=i.ItemID AND u.add7_1=0 AND RTRIM(i.ItemName)='$($g.ItemName -replace '\+7$','+6')'" -Scalar) -ne 1) { throw "The +6 of $($g.ItemName) is not as expected. Nothing changed." }
        "  $($g.id) $($g.ItemName): attack $($g.attack), AP +$($g.bAddAp), HP +$($g.wAddHp), SP +$($g.wAddSp)"
    }
    foreach ($g in $def.edits) { if ([int](Invoke-Sql "SELECT COUNT(*) FROM dbo.iteminfo WHERE ItemID=$($g.id) AND RTRIM(ItemName)='$($g.expect)'" -Scalar) -ne 1) { throw "Item $($g.id) is not $($g.expect). Nothing changed." } }
    foreach ($id in $unlink) { if ([int](Invoke-Sql "SELECT COUNT(*) FROM dbo.UpgradeInfo WHERE ItemID=$id AND add7_1=$([int]$id + 1)" -Scalar) -ne 1) { throw "Upgrade row $id is not as expected. Nothing changed." } }
    if ($Mode -eq 'Preview') { "PREVIEW ONLY: nothing changed. $($new.Count) new weapons, $(@($def.edits).Count) edits."; return }

    [void](Invoke-Sql "SELECT * INTO dbo.$backup FROM dbo.iteminfo WHERE ItemID IN ($all)")
    $copy = (Get-Column 'iteminfo' | Where-Object { $_ -notin 'itemindex','ItemID' } | ForEach-Object { "i.[$_]=t.[$_]" }) -join ','
    foreach ($g in $def.items) {
        if ((Invoke-Sql "UPDATE i SET $copy FROM dbo.iteminfo i CROSS JOIN (SELECT * FROM dbo.iteminfo WHERE ItemID=$($g.template)) t WHERE i.ItemID=$($g.id)") -ne 1) { throw 'Copy failed. Nothing changed.' }
        Set-Item $g
        if ((Invoke-Sql "UPDATE dbo.UpgradeInfo SET add7_1=$($g.id) WHERE ItemID=$($g.base)") -ne 1) { throw 'Upgrade link failed. Nothing changed.' }
    }
    foreach ($g in $def.edits) { Set-Item $g }
    foreach ($id in $unlink) { if ((Invoke-Sql "UPDATE dbo.UpgradeInfo SET add7_1=0 WHERE ItemID=$id") -ne 1) { throw 'Unlink failed. Nothing changed.' } }
    $dead = [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.iteminfo i LEFT JOIN dbo.UpgradeInfo u ON u.ItemID=i.wBaseItemID WHERE i.bCreate_Upgrade=1 AND i.bAddClass=6 AND ISNULL(u.add7_1,0)=0" -Scalar)
    $over = [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.iteminfo WHERE bCreate_Upgrade=1 AND bAddClass>7" -Scalar)
    if ($dead -or $over) { throw "$dead +6 item(s) would have no +7. Nothing changed." }
    $ok = [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.UpgradeInfo u JOIN dbo.iteminfo i ON i.ItemID=u.add7_1 WHERE i.ItemID IN ($in) AND i.bAddClass=7 AND i.bCreate_Upgrade=0 AND i.ItemName LIKE '%+7'" -Scalar)
    if ($ok -ne $new.Count) { throw "Check failed ($ok of $($new.Count)). Nothing changed." }
    if ($Mode -eq 'Test') {
        $q = $con.CreateCommand(); $q.Transaction = $script:tx; $q.CommandText = "SELECT * FROM dbo.iteminfo WHERE ItemID IN ($all) ORDER BY ItemID"
        $t = New-Object Data.DataTable; $r = $q.ExecuteReader(); $t.Load($r)
        foreach ($row in $t.Rows) { '@@ROW ' + (($t.Columns | ForEach-Object { "$($_.ColumnName)=$("$($row[$_])".Trim())" }) -join '|') }
        "TEST OK: $ok weapons linked, then undone. Nothing changed."; return
    }
    $script:tx.Commit(); $script:tx = $null
    "APPLIED: $($new.Count) weapons, $(@($def.edits).Count) edits. Backup: dbo.$backup. Release the client patch and restart the game servers to apply."
}
finally { if ($script:tx) { try { $script:tx.Rollback() } catch {} }; $con.Close() }
