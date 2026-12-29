# Changes item values listed in a definition file (e.g. ops/armor_fixes.json): {backup, items:[], edits:[{id, expect, <column>:<value>}]}.
# The client needs Add-HighGunsClient.py <in> <out> <definition> in the same release.
#   -Mode Preview (default, read-only) | Test (applies, checks, undoes) | Apply | Rollback. Restart the game servers after Apply or Rollback.
param(
    [ValidateSet('Preview','Test','Apply','Rollback')][string]$Mode = 'Preview',
    [string]$SqlServer = '.\NAGE', [string]$Database = 'NAGE',
    [string]$Definition = (Join-Path $PSScriptRoot 'armor_fixes.json')
)
$ErrorActionPreference = 'Stop'
$def = Get-Content -LiteralPath $Definition -Raw | ConvertFrom-Json
$edits = @($def.edits); $backup = $def.backup; $skip = 'id','expect'
if ($backup -notmatch '^iteminfo_bak_\w+$' -or -not $edits.Count) { throw 'The definition file is not valid.' }
$all = ($edits | ForEach-Object { [int]$_.id }) -join ','
$con = New-Object System.Data.SqlClient.SqlConnection "Data Source=$SqlServer;Initial Catalog=$Database;Integrated Security=SSPI;Connect Timeout=15"
$con.Open(); $tx = $null
function Invoke-Sql([string]$Sql, [switch]$Scalar) {
    $q = $con.CreateCommand(); $q.CommandText = $Sql; $q.CommandTimeout = 60; $q.Transaction = $script:tx
    if ($Scalar) { $q.ExecuteScalar() } else { $q.ExecuteNonQuery() }
}
function Get-Table([string]$Sql) {
    $q = $con.CreateCommand(); $q.CommandText = $Sql; $q.CommandTimeout = 60; $q.Transaction = $script:tx
    $t = New-Object Data.DataTable; $r = $q.ExecuteReader(); $t.Load($r); , $t
}
try {
    $script:tx = $con.BeginTransaction([System.Data.IsolationLevel]::ReadCommitted)
    $hasBackup = (Invoke-Sql "SELECT ISNULL(OBJECT_ID('dbo.$backup'),0)" -Scalar) -ne 0
    if ($Mode -eq 'Rollback') {
        if (-not $hasBackup) { 'Nothing to roll back.'; return }
        $cols = (Get-Table 'SELECT TOP 0 * FROM dbo.iteminfo').Columns | ForEach-Object ColumnName | Where-Object { $_ -notin 'itemindex','ItemID' }
        $set = ($cols | ForEach-Object { "i.[$_]=b.[$_]" }) -join ','
        if ((Invoke-Sql "UPDATE i SET $set FROM dbo.iteminfo i JOIN dbo.$backup b ON b.ItemID=i.ItemID") -ne $edits.Count) { throw 'Rollback failed. Nothing changed.' }
        [void](Invoke-Sql "DROP TABLE dbo.$backup"); $script:tx.Commit(); $script:tx = $null
        'ROLLED BACK. Restart the game servers to apply.'; return
    }
    if ($hasBackup) { 'Already applied. Nothing changed.'; return }
    $names = @{}; foreach ($r in (Get-Table "SELECT ItemID, RTRIM(ItemName) AS n FROM dbo.iteminfo WHERE ItemID IN ($all)").Rows) { $names[[int]$r.ItemID] = $r.n }
    foreach ($e in $edits) { if ($names[[int]$e.id] -ne $e.expect) { throw "Item $($e.id) is '$($names[[int]$e.id])', not '$($e.expect)'. Nothing changed." } }
    if ($Mode -eq 'Preview') { "PREVIEW ONLY: nothing changed. $($edits.Count) items match."; return }

    [void](Invoke-Sql "SELECT * INTO dbo.$backup FROM dbo.iteminfo WHERE ItemID IN ($all)")
    foreach ($e in $edits) {
        $set = ($e.PSObject.Properties | Where-Object Name -notin $skip | ForEach-Object { "[$($_.Name)]=$([int]$_.Value)" }) -join ','
        if ((Invoke-Sql "UPDATE dbo.iteminfo SET $set WHERE ItemID=$([int]$e.id)") -ne 1) { throw "Update of $($e.id) failed. Nothing changed." }
    }
    $now = @{}; $t = Get-Table "SELECT * FROM dbo.iteminfo WHERE ItemID IN ($all)"; foreach ($r in $t.Rows) { $now[[int]$r.ItemID] = $r }
    foreach ($e in $edits) { foreach ($p in $e.PSObject.Properties) { if ($p.Name -notin $skip -and [int]$now[[int]$e.id][$p.Name] -ne [int]$p.Value) { throw "Check failed on $($e.id) $($p.Name). Nothing changed." } } }
    if ($Mode -eq 'Test') {
        foreach ($row in $t.Rows) { '@@ROW ' + (($t.Columns | ForEach-Object { "$($_.ColumnName)=$("$($row[$_])".Trim())" }) -join '|') }
        "TEST OK: $($edits.Count) items, then undone. Nothing changed."; return
    }
    $script:tx.Commit(); $script:tx = $null
    "APPLIED: $($edits.Count) items. Backup: dbo.$backup. Release the client patch and restart the game servers to apply."
}
finally { if ($script:tx) { try { $script:tx.Rollback() } catch {} }; $con.Close() }
