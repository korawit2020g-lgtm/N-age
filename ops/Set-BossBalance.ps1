# Makes the boss Blood II (npcinfo.propid 32002, map 14) easier to kill. Game servers read npcinfo only at start-up.
#   -Mode Preview   read-only: shows the change (default)
#   -Mode Apply     saves the old values in a backup table, then changes this one row
#   -Mode Rollback  puts the saved values back
param(
    [ValidateSet('Preview','Apply','Rollback')][string]$Mode = 'Preview',
    [ValidateRange(200000,40000000)][int]$Hp = 30000000,
    [ValidateSet(0,1)][int]$SelfRegen = 1,   # every other level-350 boss regenerates and has 40-50 million HP
    [string]$SqlServer = '.\NAGE',
    [string]$Database = 'NAGE'
)
$ErrorActionPreference = 'Stop'
$propId = 32002; $backup = 'npcinfo_bak_blood2'
$con = New-Object System.Data.SqlClient.SqlConnection "Data Source=$SqlServer;Initial Catalog=$Database;Integrated Security=SSPI;Connect Timeout=15"
$con.Open(); $tx = $null
function Invoke-Sql([string]$Sql, [switch]$Scalar) {
    $q = $con.CreateCommand(); $q.CommandText = $Sql; $q.CommandTimeout = 30; if ($script:tx) { $q.Transaction = $script:tx }
    if ($Scalar) { $q.ExecuteScalar() } else { $q.ExecuteNonQuery() }
}
function Get-Boss { Invoke-Sql "SELECT RTRIM(k_name)+' level='+CAST(level AS varchar(10))+' hp='+CAST(hp AS varchar(12))+' ap='+CAST(ap AS varchar(12))+' dp='+CAST(dp AS varchar(12))+' selfregen='+CAST(bSelfRegen AS varchar(3)) FROM dbo.npcinfo WHERE propid=$propId" -Scalar }
try {
    $script:tx = $con.BeginTransaction([System.Data.IsolationLevel]::Serializable)
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM dbo.npcinfo WHERE propid=$propId AND RTRIM(k_name)='blood II'" -Scalar) -ne 1) { throw 'Blood II was not found as expected. Nothing changed.' }
    $hasBackup = (Invoke-Sql "SELECT ISNULL(OBJECT_ID('dbo.$backup'),0)" -Scalar) -ne 0
    "Now: $(Get-Boss)"
    if ($Mode -eq 'Preview') { "New: hp=$Hp selfregen=$SelfRegen (everything else stays)"; 'PREVIEW ONLY: nothing changed.'; return }
    if ($Mode -eq 'Rollback') {
        if (-not $hasBackup) { 'Nothing to roll back.'; return }
        if ((Invoke-Sql "UPDATE n SET n.hp=b.hp, n.bSelfRegen=b.bSelfRegen FROM dbo.npcinfo n JOIN dbo.$backup b ON b.propid=n.propid WHERE n.propid=$propId") -ne 1) { throw 'Rollback failed. Nothing changed.' }
        $done = 'ROLLED BACK'
    } else {
        if ($hasBackup) { "Backup dbo.$backup already exists; kept." }
        else { [void](Invoke-Sql "SELECT * INTO dbo.$backup FROM dbo.npcinfo WHERE propid=$propId"); "Backup: dbo.$backup" }
        if ((Invoke-Sql "UPDATE dbo.npcinfo SET hp=$Hp, bSelfRegen=$SelfRegen WHERE propid=$propId") -ne 1) { throw 'Update failed. Nothing changed.' }
        $done = 'APPLIED'
    }
    $after = Get-Boss
    $script:tx.Commit(); $script:tx = $null
    "${done}: $after"; 'Restart the game servers to apply.'
}
finally { if ($script:tx) { try { $script:tx.Rollback() } catch {} }; $con.Close() }
