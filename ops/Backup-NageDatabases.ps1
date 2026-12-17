[CmdletBinding()]
param(
    [string]$SqlInstance = '.\NAGE',
    [string[]]$Databases = @('NAGE', 'NageMember', 'NageWebAdmin', 'NageBoard', 'NageManager'),
    [string]$BackupRoot = 'C:\N-age\Backups',
    [ValidateRange(1, 365)][int]$RetentionDays = 7,
    [ValidateRange(1, 100)][int]$MinKeepSets = 3,
    [switch]$SkipMissingOptional
)
$ErrorActionPreference = 'Stop'
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
$icaclsExe = Join-Path $env:SystemRoot 'System32\icacls.exe'

if ($SqlInstance -notmatch '^(\.|[A-Za-z0-9_.-]+)(\\[A-Za-z][A-Za-z0-9_]{0,30})?$') {
    throw "Invalid SqlInstance: $SqlInstance"
}
if ([string]::IsNullOrWhiteSpace($BackupRoot) -or $BackupRoot -match '["\*\?\r\n\x00-\x1F]') {
    throw "Invalid BackupRoot: $BackupRoot"
}
$BackupRoot = $BackupRoot.TrimEnd('\')
if (-not [IO.Path]::IsPathRooted($BackupRoot)) {
    throw "BackupRoot must be an absolute path: $BackupRoot"
}

$sqlServiceAccount = if ($SqlInstance -match '\\([A-Za-z][A-Za-z0-9_]{0,30})$') {
    "NT SERVICE\MSSQL`$$($Matches[1].ToUpperInvariant())"
} else {
    'NT SERVICE\MSSQLSERVER'
}

function Set-BackupDirectoryAcl([string]$Path, [string]$ServiceAccount) {
    # Disable inheritance; grant Full Control ONLY to SYSTEM (*S-1-5-18) and Administrators (*S-1-5-32-544),
    # and Modify strictly to the SQL Server virtual service account (never NETWORK SERVICE *S-1-5-20).
    $aclOut = & $icaclsExe $Path /inheritance:r /grant:r "*S-1-5-18:(OI)(CI)F" "*S-1-5-32-544:(OI)(CI)F" "${ServiceAccount}:(OI)(CI)M" 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw ("Failed to harden backup directory ACL on '$Path' for '$ServiceAccount' (icacls exit code $LASTEXITCODE): " + ($aclOut -join ' '))
    }
}

New-Item -ItemType Directory -Path $BackupRoot -Force | Out-Null
Set-BackupDirectoryAcl -Path $BackupRoot -ServiceAccount $sqlServiceAccount

$timestamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$batchDir = Join-Path $BackupRoot ("backup-$timestamp")
New-Item -ItemType Directory -Path $batchDir -Force | Out-Null
Set-BackupDirectoryAcl -Path $batchDir -ServiceAccount $sqlServiceAccount

$csb = New-Object System.Data.SqlClient.SqlConnectionStringBuilder
$csb['Data Source'] = $SqlInstance
$csb['Initial Catalog'] = 'master'
$csb['Integrated Security'] = $true
$csb['Connect Timeout'] = 15
$csb['Application Name'] = 'Nage9.AutoBackup'

$conn = New-Object System.Data.SqlClient.SqlConnection($csb.ConnectionString)
$conn.Open()
$results = @()
$serverName = ''
try {
    $infoCmd = $conn.CreateCommand()
    $infoCmd.CommandText = "SELECT CONVERT(nvarchar(128), SERVERPROPERTY('ServerName')) AS ServerName, CONVERT(nvarchar(128), SERVERPROPERTY('ProductVersion')) AS ProductVersion;"
    $infoAd = New-Object System.Data.SqlClient.SqlDataAdapter($infoCmd)
    $infoDt = New-Object System.Data.DataTable
    [void]$infoAd.Fill($infoDt)
    $serverName = [string]$infoDt.Rows[0].ServerName
    $productVersion = [string]$infoDt.Rows[0].ProductVersion

    $dbCmd = $conn.CreateCommand()
    $dbCmd.CommandText = "SELECT name, state_desc FROM sys.databases;"
    $dbAd = New-Object System.Data.SqlClient.SqlDataAdapter($dbCmd)
    $dbDt = New-Object System.Data.DataTable
    [void]$dbAd.Fill($dbDt)
    $onlineDbs = @{}
    foreach ($r in $dbDt.Rows) {
        if ([string]$r.state_desc -eq 'ONLINE') {
            $onlineDbs[[string]$r.name] = $true
        }
    }

    foreach ($dbName in $Databases) {
        if ($dbName -notmatch '^[A-Za-z0-9_]+$') {
            throw "Invalid database name: $dbName"
        }
        if (-not $onlineDbs.ContainsKey($dbName)) {
            if ($SkipMissingOptional) {
                $results += [PSCustomObject]@{ database = $dbName; status = 'SKIPPED_NOT_ONLINE'; file = ''; bytes = 0; sha256 = ''; verified = $false }
                continue
            }
            throw "Required database is not ONLINE on $serverName : $dbName"
        }

        $bakFile = Join-Path $batchDir ("{0}_{1}.bak" -f $dbName, $timestamp)
        $escapedBak = $bakFile.Replace("'", "''")
        $bakCmd = $conn.CreateCommand()
        $bakCmd.CommandTimeout = 600
        $bakCmd.CommandText = "BACKUP DATABASE [$dbName] TO DISK = N'$escapedBak' WITH COPY_ONLY, INIT, FORMAT, CHECKSUM, NAME = N'Nage9 AutoBackup $dbName $timestamp';"
        [void]$bakCmd.ExecuteNonQuery()

        $verCmd = $conn.CreateCommand()
        $verCmd.CommandTimeout = 600
        $verCmd.CommandText = "RESTORE VERIFYONLY FROM DISK = N'$escapedBak' WITH CHECKSUM;"
        [void]$verCmd.ExecuteNonQuery()

        $fi = Get-Item -LiteralPath $bakFile
        $sha = (Get-FileHash -LiteralPath $bakFile -Algorithm SHA256).Hash.ToLowerInvariant()
        $results += [PSCustomObject]@{
            database = $dbName
            status   = 'VERIFIED'
            file     = $fi.Name
            bytes    = $fi.Length
            sha256   = $sha
            verified = $true
        }
        Write-Output ("PASS  {0,-16} {1,10:N0} bytes  SHA256={2}..." -f $dbName, $fi.Length, $sha.Substring(0, 16))
    }
} finally {
    $conn.Close()
}

# Retention pruning runs ONLY after all requested backups succeeded and verified.
$allSets = @(Get-ChildItem -LiteralPath $BackupRoot -Directory | Where-Object { $_.Name -match '^backup-\d{8}-\d{6}$' } | Sort-Object Name -Descending)
$cutoff = (Get-Date).AddDays(-$RetentionDays)
$pruned = @()
for ($i = 0; $i -lt $allSets.Count; $i++) {
    if ($i -lt $MinKeepSets) { continue }
    $dir = $allSets[$i]
    if ($dir.LastWriteTime -lt $cutoff) {
        Remove-Item -LiteralPath $dir.FullName -Recurse -Force
        $pruned += $dir.Name
    }
}

$manifest = [PSCustomObject]@{
    status          = 'PASS'
    captured_utc    = [DateTime]::UtcNow.ToString('o')
    server_name     = $serverName
    product_version = $productVersion
    backup_dir      = $batchDir
    retention_days  = $RetentionDays
    min_keep_sets   = $MinKeepSets
    pruned_sets     = @($pruned)
    databases       = @($results)
}
$manifestPath = Join-Path $batchDir 'backup-manifest.json'
[IO.File]::WriteAllText($manifestPath, ($manifest | ConvertTo-Json -Depth 6), $utf8NoBom)
Write-Output ("Backup batch complete: {0} (pruned={1})" -f $batchDir, $pruned.Count)
