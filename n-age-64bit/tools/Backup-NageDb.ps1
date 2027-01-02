<#
.SYNOPSIS
  Creates a timestamped SQL Server backup (.bak) for the N-Age 64-bit database and verifies integrity.
  Refuses to touch remote servers unless explicitly supplied via -Server.
#>
[CmdletBinding()]
param(
    [string]$Server = '.\SQLEXPRESS',
    [string]$Database = 'NAGE_PROD',
    [string]$BackupDir = 'C:\Nage9-Backups',
    [int]$KeepDays = 14
)
$ErrorActionPreference = 'Stop'

if ($Database -eq 'NAGE_TEST') {
    Write-Warning "Backing up NAGE_TEST (test database)."
}
if (-not (Test-Path $BackupDir)) {
    New-Item -ItemType Directory -Force -Path $BackupDir | Out-Null
}
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$bakFile = Join-Path $BackupDir ("{0}_{1}.bak" -f $Database, $stamp)

$conn = New-Object System.Data.SqlClient.SqlConnection "Server=$Server;Database=master;Integrated Security=SSPI"
$conn.Open()
try {
    $cmd = $conn.CreateCommand()
    $cmd.CommandTimeout = 300
    $cmd.CommandText = "BACKUP DATABASE [$Database] TO DISK = @path WITH INIT, COMPRESSION, STATS = 25"
    [void]$cmd.Parameters.AddWithValue('@path', $bakFile)
    try {
        [void]$cmd.ExecuteNonQuery()
    } catch {
        # Express edition does not support BACKUP WITH COMPRESSION; retry without COMPRESSION.
        $cmd.CommandText = "BACKUP DATABASE [$Database] TO DISK = @path WITH INIT, STATS = 25"
        [void]$cmd.ExecuteNonQuery()
    }

    $verify = $conn.CreateCommand()
    $verify.CommandTimeout = 300
    $verify.CommandText = "RESTORE VERIFYONLY FROM DISK = @path"
    [void]$verify.Parameters.AddWithValue('@path', $bakFile)
    [void]$verify.ExecuteNonQuery()
} finally {
    $conn.Close()
}

$cutoff = (Get-Date).AddDays(-$KeepDays)
Get-ChildItem -Path $BackupDir -Filter ("{0}_*.bak" -f $Database) |
    Where-Object { $_.LastWriteTime -lt $cutoff } |
    Remove-Item -Force

$sizeMb = [math]::Round((Get-Item $bakFile).Length / 1MB, 2)
Write-Host "[BACKUP] PASS file=$bakFile size=${sizeMb}MB verified=1 retention=${KeepDays}d"
