# Adds 126LevelGun +7..+10 (ops/high_guns.json) to the item table and lets +6 be upgraded to +7, and so on up to +10.
# The upgrade server only reads results for +1..+7, so +7, +8 and +9 are each their own "base" item: every step uses
# the +6 -> +7 chance of UpgradeProb (30% up, 32% stays, 38% lost). The client needs Add-HighGunsClient.py in the same release.
#   -Mode Preview (default, read-only) | Apply | Rollback. Restart the game servers after Apply or Rollback.
param(
    [ValidateSet('Preview','Apply','Rollback')][string]$Mode = 'Preview',
    [string]$SqlServer = '.\NAGE', [string]$Database = 'NAGE',
    [string]$Definition = (Join-Path $PSScriptRoot 'high_guns.json')
)
$ErrorActionPreference = 'Stop'
$def = Get-Content -LiteralPath $Definition -Raw | ConvertFrom-Json
$ids = @($def.guns | ForEach-Object { [int]$_.id }); $in = $ids -join ','; $template = [int]$def.template; $base = [int]$def.base
$backup = 'iteminfo_bak_highguns'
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
    $sum + [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.giftitem WHERE itemid IN ($in)" -Scalar)
}
try {
    $script:tx = $con.BeginTransaction([System.Data.IsolationLevel]::ReadCommitted)
    $hasBackup = (Invoke-Sql "SELECT ISNULL(OBJECT_ID('dbo.$backup'),0)" -Scalar) -ne 0
    $owned = Get-OwnedCount
    if ($Mode -eq 'Rollback') {
        if (-not $hasBackup) { 'Nothing to roll back.'; return }
        if ($owned) { throw "Players already own $owned of these guns; a rollback would turn them into other weapons. Nothing changed." }
        $set = (Get-Column 'iteminfo' | Where-Object { $_ -notin 'itemindex','ItemID' } | ForEach-Object { "i.[$_]=b.[$_]" }) -join ','
        if ((Invoke-Sql "UPDATE i SET $set FROM dbo.iteminfo i JOIN dbo.$backup b ON b.ItemID=i.ItemID") -ne $ids.Count) { throw 'Rollback failed. Nothing changed.' }
        [void](Invoke-Sql "DELETE dbo.UpgradeInfo WHERE ItemID IN ($in)")
        if ((Invoke-Sql "UPDATE dbo.UpgradeInfo SET add7_1=0 WHERE ItemID=$base AND add7_1=$($ids[0])") -ne 1) { throw 'Rollback failed. Nothing changed.' }
        [void](Invoke-Sql "DROP TABLE dbo.$backup")
        $script:tx.Commit(); $script:tx = $null; 'ROLLED BACK. Restart the game servers to apply.'; return
    }
    if ($hasBackup) { 'Already applied. Nothing changed.'; return }
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM dbo.iteminfo WHERE ItemID IN ($in) AND RTRIM(ItemName)='Lv115Wnd+3'" -Scalar) -ne $ids.Count) { throw 'The item slots are not the expected spare rows. Nothing changed.' }
    if ($owned) { throw "Somebody owns $owned item(s) in these slots. Nothing changed." }
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM dbo.iteminfo WHERE ItemID=$template AND RTRIM(ItemName)='126LevelGun+6' AND wBaseItemID=$base" -Scalar) -ne 1) { throw 'The +6 template was not found. Nothing changed.' }
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM dbo.UpgradeInfo WHERE ItemID=$base AND add7_1=0" -Scalar) -ne 1 -or [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.UpgradeInfo WHERE ItemID IN ($in)" -Scalar)) { throw 'The upgrade table is not as expected. Nothing changed.' }
    foreach ($g in $def.guns) { "  $($g.id) $($g.ItemName): attack $($g.attack), AP +$($g.bAddAp) +$($g.bAddApPer)%, HP +$($g.wAddHp), SP +$($g.wAddSp)" }
    if ($Mode -eq 'Preview') { 'PREVIEW ONLY: nothing changed.'; return }

    [void](Invoke-Sql "SELECT * INTO dbo.$backup FROM dbo.iteminfo WHERE ItemID IN ($in)")
    $copy = (Get-Column 'iteminfo' | Where-Object { $_ -notin 'itemindex','ItemID' } | ForEach-Object { "i.[$_]=t.[$_]" }) -join ','
    if ((Invoke-Sql "UPDATE i SET $copy FROM dbo.iteminfo i CROSS JOIN (SELECT * FROM dbo.iteminfo WHERE ItemID=$template) t WHERE i.ItemID IN ($in)") -ne $ids.Count) { throw 'Copy failed. Nothing changed.' }
    foreach ($g in $def.guns) {
        $set = ($g.PSObject.Properties | Where-Object Name -ne 'id' | ForEach-Object { if ($_.Value -is [string]) { "[$($_.Name)]='$($_.Value)'" } else { "[$($_.Name)]=$($_.Value)" } }) -join ','
        if ((Invoke-Sql "UPDATE dbo.iteminfo SET $set WHERE ItemID=$($g.id)") -ne 1) { throw 'Update failed. Nothing changed.' }
    }
    if ((Invoke-Sql "UPDATE dbo.UpgradeInfo SET add7_1=$($ids[0]) WHERE ItemID=$base") -ne 1) { throw 'Upgrade link failed. Nothing changed.' }
    $adds = @(Get-Column 'UpgradeInfo' | Where-Object { $_ -match '^add\d+_\d+$' })
    foreach ($i in 0..($ids.Count - 2)) {
        $val = ($adds | ForEach-Object { if ($_ -eq 'add7_1') { $ids[$i + 1] } else { 0 } }) -join ','
        [void](Invoke-Sql "INSERT dbo.UpgradeInfo (ItemID,K_name,$($adds -join ',')) VALUES ($($ids[$i]),'126Gun+$($i + 7)',$val)")
    }
    $script:tx.Commit(); $script:tx = $null
    "APPLIED: $($ids.Count) guns. Backup: dbo.$backup. Release the client patch and restart the game servers to apply."
}
finally { if ($script:tx) { try { $script:tx.Rollback() } catch {} }; $con.Close() }
