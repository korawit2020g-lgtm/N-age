# ESP (chakra, wand) proficiency grows slower than every other class: at level 20 ChakraInfo.getexp is 2,400 and
# PranaInfo.getexp is 2,400,000, with the same hit chance and 1,000,000 points per level. The map server keeps only 16 bits
# of the value, so the real gap is smaller (about 17 times at level 20 if the low 16 bits are kept). This copies the gun values.
# Most players never notice: the beginner weapon quest (Borbon 4 / Liberty 10, level 1-2 only) sets the class skill to 100.
#   -Mode Preview (default, read-only) | Apply | Rollback. Restart the game servers after Apply or Rollback.
param(
    [ValidateSet('Preview','Apply','Rollback')][string]$Mode = 'Preview',
    [string]$SqlServer = '.\NAGE', [string]$Database = 'NAGE'
)
$ErrorActionPreference = 'Stop'; $backup = 'ChakraInfo_bak_gain'
$con = New-Object System.Data.SqlClient.SqlConnection "Data Source=$SqlServer;Initial Catalog=$Database;Integrated Security=SSPI;Connect Timeout=15"
$con.Open(); $tx = $null
function Invoke-Sql([string]$Sql, [switch]$Scalar) {
    $q = $con.CreateCommand(); $q.CommandText = $Sql; $q.CommandTimeout = 30; $q.Transaction = $script:tx
    if ($Scalar) { $q.ExecuteScalar() } else { $q.ExecuteNonQuery() }
}
try {
    $script:tx = $con.BeginTransaction([System.Data.IsolationLevel]::Serializable)
    $hasBackup = (Invoke-Sql "SELECT ISNULL(OBJECT_ID('dbo.$backup'),0)" -Scalar) -ne 0
    if ($Mode -eq 'Rollback') {
        if (-not $hasBackup) { 'Nothing to roll back.'; return }
        if ((Invoke-Sql "UPDATE c SET c.getexp=b.getexp FROM dbo.ChakraInfo c JOIN dbo.$backup b ON b.level=c.level") -ne 101) { throw 'Rollback failed. Nothing changed.' }
        [void](Invoke-Sql "DROP TABLE dbo.$backup"); $script:tx.Commit(); $script:tx = $null; 'ROLLED BACK. Restart the game servers to apply.'; return
    }
    if ($hasBackup) { 'Already applied. Nothing changed.'; return }
    $same = [int](Invoke-Sql "SELECT COUNT(*) FROM dbo.ChakraInfo c JOIN dbo.PranaInfo p ON p.level=c.level WHERE p.nprob=c.nprob AND CAST(c.getexp AS bigint)*1000=p.getexp" -Scalar)
    "Levels where ESP gains exactly 1/1000 of the gun value: $same of 101"
    if ($same -ne 101) { throw 'The tables are not as expected. Nothing changed.' }
    if ($Mode -eq 'Preview') { 'PREVIEW ONLY: nothing changed.'; return }
    [void](Invoke-Sql "SELECT level,getexp INTO dbo.$backup FROM dbo.ChakraInfo")
    if ((Invoke-Sql "UPDATE c SET c.getexp=p.getexp FROM dbo.ChakraInfo c JOIN dbo.PranaInfo p ON p.level=c.level") -ne 101) { throw 'Update failed. Nothing changed.' }
    $script:tx.Commit(); $script:tx = $null; "APPLIED: 101 levels. Backup: dbo.$backup. Restart the game servers to apply."
}
finally { if ($script:tx) { try { $script:tx.Rollback() } catch {} }; $con.Close() }
