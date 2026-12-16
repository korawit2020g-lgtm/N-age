[CmdletBinding()]
param(
    [string]$SqlInstance = '.\SQLEXPRESS'
)
$ErrorActionPreference = 'Stop'
$opsRoot = Split-Path $PSScriptRoot -Parent
$passed = 0
$total = 0

function Assert-Check([string]$Name, [bool]$Condition, [string]$Detail = '') {
    $script:total++
    if ($Condition) {
        $script:passed++
        Write-Output "PASS  $Name"
    } else {
        throw "FAIL  $Name : $Detail"
    }
}

# 1. Syntax parse check on all .ps1 scripts in ops/
$ps1Files = Get-ChildItem -LiteralPath $opsRoot -Filter '*.ps1'
foreach ($f in $ps1Files) {
    $errors = $null
    $null = [System.Management.Automation.Language.Parser]::ParseFile($f.FullName, [ref]$null, [ref]$errors)
    Assert-Check ("Syntax valid: " + $f.Name) ($errors.Count -eq 0) (($errors | Out-String))
}

# 2. Live Backup + RESTORE VERIFYONLY + Retention Pruning test on local SQLEXPRESS
$qaDb = 'NageOpsQA_' + ([Guid]::NewGuid().ToString('N').Substring(0, 8))
$qaRoot = Join-Path 'C:\Users\Public' ('NageOpsQA_' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $qaRoot -Force | Out-Null
$null = & icacls.exe $qaRoot /grant "*S-1-5-18:(OI)(CI)F" "*S-1-5-20:(OI)(CI)F" "*S-1-1-0:(OI)(CI)F" 2>&1

$conn = New-Object System.Data.SqlClient.SqlConnection("Server=$SqlInstance;Database=master;Integrated Security=True;Connect Timeout=15")
$conn.Open()
try {
    $c = $conn.CreateCommand()
    $c.CommandText = "CREATE DATABASE [$qaDb];"
    [void]$c.ExecuteNonQuery()

    # Seed 4 older synthetic backup sets (2 recent within 7d, 2 expired >10d) to verify RetentionDays + MinKeepSets
    foreach ($age in @(
        @{ Name = 'backup-20260101-010000'; DaysAgo = 20 },
        @{ Name = 'backup-20260102-010000'; DaysAgo = 15 },
        @{ Name = 'backup-20261215-010000'; DaysAgo = 1 },
        @{ Name = 'backup-20261215-120000'; DaysAgo = 1 }
    )) {
        $d = Join-Path $qaRoot $age.Name
        New-Item -ItemType Directory -Path $d -Force | Out-Null
        (Get-Item -LiteralPath $d).LastWriteTime = (Get-Date).AddDays(-$age.DaysAgo)
    }

    & (Join-Path $opsRoot 'Backup-NageDatabases.ps1') -SqlInstance $SqlInstance -Databases @($qaDb) -BackupRoot $qaRoot -RetentionDays 7 -MinKeepSets 3 | Out-Null

    $remaining = @(Get-ChildItem -LiteralPath $qaRoot -Directory | Sort-Object Name -Descending)
    Assert-Check 'Backup created & verified + old expired sets pruned while keeping >= MinKeepSets' ($remaining.Count -eq 3) ("remaining=$($remaining.Count)")

    $newestManifestPath = Join-Path $remaining[0].FullName 'backup-manifest.json'
    Assert-Check 'backup-manifest.json written' (Test-Path -LiteralPath $newestManifestPath)
    $manifest = Get-Content -LiteralPath $newestManifestPath -Raw | ConvertFrom-Json
    Assert-Check 'Manifest status PASS and database VERIFIED' ($manifest.status -eq 'PASS' -and $manifest.databases[0].verified -eq $true -and $manifest.databases[0].sha256.Length -eq 64)
    Assert-Check 'Pruned list recorded 2 expired backup sets' ($manifest.pruned_sets.Count -eq 2)

    # 3. Verify Watch-NageServer.ps1 respects MAINTENANCE.lock and emits valid JSON + logs
    $lockPath = Join-Path $qaRoot 'MAINTENANCE.lock'
    $logDir = Join-Path $qaRoot 'logs'
    [IO.File]::WriteAllText($lockPath, 'maintenance')
    $savedEap = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    $watchOut = & (Join-Path $opsRoot 'Watch-NageServer.ps1') -MaintenanceLockPath $lockPath -LogDir $logDir -AutoHeal -JsonOnly
    $watchCode = $LASTEXITCODE
    $ErrorActionPreference = $savedEap
    Assert-Check 'Watchdog exits 0 in MAINTENANCE mode' ($watchCode -eq 0) ("exit=$watchCode")
    $watchJson = ($watchOut -join "`n") | ConvertFrom-Json
    Assert-Check 'Watchdog JSON reports MAINTENANCE and skips AutoHeal' ($watchJson.status -eq 'MAINTENANCE' -and $watchJson.maintenance_lock -eq $true -and ($watchJson.heal_actions -join ' ') -match 'SKIPPED_AUTOHEAL')
    Assert-Check 'Watchdog wrote latest-health.json' (Test-Path -LiteralPath (Join-Path $logDir 'latest-health.json'))

    # 4. Verify Watch-NageServer.ps1 returns DEGRADED (exit 2) when services are absent without lock
    Remove-Item -LiteralPath $lockPath -Force
    $savedEap = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    $watchOut2 = & (Join-Path $opsRoot 'Watch-NageServer.ps1') -MaintenanceLockPath $lockPath -LogDir $logDir -JsonOnly
    $watchCode2 = $LASTEXITCODE
    $ErrorActionPreference = $savedEap
    $watchJson2 = ($watchOut2 -join "`n") | ConvertFrom-Json
    Assert-Check 'Watchdog exits 2 DEGRADED when game/web services missing' ($watchCode2 -eq 2 -and $watchJson2.status -eq 'DEGRADED' -and $watchJson2.issues.Count -ge 3)

    # 5. Verify Reset-TestData.ps1 rejects invalid login_id input (SQL-injection guard)
    $rejectedBadId = $false
    try {
        & (Join-Path $opsRoot 'Reset-TestData.ps1') -SqlInstance $SqlInstance -LoginIds @("nage111'; DROP TABLE x;--") | Out-Null
    } catch {
        if ($_.Exception.Message -match 'Invalid LoginId format') { $rejectedBadId = $true }
    }
    Assert-Check 'Reset-TestData rejects invalid LoginId format' $rejectedBadId
} finally {
    try {
        $drop = $conn.CreateCommand()
        $drop.CommandText = "IF DB_ID(N'$qaDb') IS NOT NULL BEGIN ALTER DATABASE [$qaDb] SET SINGLE_USER WITH ROLLBACK IMMEDIATE; DROP DATABASE [$qaDb]; END"
        [void]$drop.ExecuteNonQuery()
    } catch {}
    $conn.Close()
    if (Test-Path -LiteralPath $qaRoot) { Remove-Item -LiteralPath $qaRoot -Recurse -Force }
}

Write-Output ("=== Operations QA SUMMARY: {0}/{1} PASS ===" -f $passed, $total)
