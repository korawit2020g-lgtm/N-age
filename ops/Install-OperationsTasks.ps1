[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('InstallBackup', 'UninstallBackup', 'InstallWatchdog', 'UninstallWatchdog')]
    [string]$Action,
    [string]$SqlInstance = '.\NAGE',
    [string]$BackupRoot = 'C:\N-age\Backups',
    [ValidateRange(1, 168)][int]$BackupEveryHours = 6,
    [ValidateRange(1, 1440)][int]$WatchdogEveryMinutes = 5,
    [switch]$WatchdogAutoHeal,
    [string]$WebhookUrl = '',
    [string]$WebhookSecretPath = 'C:\N-age\Operations\webhook.dpapi'
)
$ErrorActionPreference = 'Stop'

$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Run this script as Administrator to manage Windows Scheduled Tasks.'
}

$psExe = 'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe'
$icaclsExe = Join-Path $env:SystemRoot 'System32\icacls.exe'
$webhookEntropy = [Text.Encoding]::UTF8.GetBytes('Nage9-Operations-Webhook-v1')

function Assert-SafePath([string]$Path, [string]$ParamName, [switch]$RequireAbsolute) {
    if ([string]::IsNullOrWhiteSpace($Path)) {
        throw "Invalid ${ParamName}: value cannot be empty."
    }
    if ($Path -match '["\*\?\r\n\x00-\x1F]') {
        throw "Invalid ${ParamName}: contains forbidden characters (quotes, wildcards, or control characters)."
    }
    if ($Path.EndsWith('\') -or $Path.EndsWith('/')) {
        throw "Invalid ${ParamName}: trailing path separator is not allowed."
    }
    if ($RequireAbsolute -and -not [IO.Path]::IsPathRooted($Path)) {
        throw "Invalid ${ParamName}: must be an absolute path."
    }
}

function Assert-ValidSqlInstance([string]$Value) {
    if ($Value -notmatch '^(\.|[A-Za-z0-9_.-]+)\\[A-Za-z][A-Za-z0-9_]{0,30}$') {
        throw "Invalid SqlInstance '$Value'. Expected format like '.\NAGE' or 'HOST\INSTANCE'."
    }
}

function Assert-ValidWebhookUrl([string]$Url) {
    if ($Url -match '[\s"\x00-\x1F\x7F]') {
        throw 'Invalid WebhookUrl: must not contain quotes, whitespace, or control characters.'
    }
    $parsed = $null
    if (-not [Uri]::TryCreate($Url, [UriKind]::Absolute, [ref]$parsed) -or
        $parsed.Scheme -ine 'https' -or
        [string]::IsNullOrWhiteSpace($parsed.Host)) {
        throw 'Invalid WebhookUrl: must be an absolute https:// URL.'
    }
}

function Set-HardenedDirectoryAcl([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Container)) { return }
    $out = & $icaclsExe $Path /inheritance:r /grant:r "*S-1-5-18:(OI)(CI)F" "*S-1-5-32-544:(OI)(CI)F" "*S-1-5-32-545:(OI)(CI)RX" 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw ("Failed to harden NTFS ACL on '$Path' (icacls exit code $LASTEXITCODE): " + ($out -join ' '))
    }
}

function Save-ProtectedWebhookUrl([string]$Url, [string]$SecretPath) {
    Assert-ValidWebhookUrl $Url
    Assert-SafePath -Path $SecretPath -ParamName 'WebhookSecretPath' -RequireAbsolute
    Add-Type -AssemblyName System.Security
    $secretDir = Split-Path -Parent $SecretPath
    if (-not (Test-Path -LiteralPath $secretDir -PathType Container)) {
        New-Item -ItemType Directory -Path $secretDir -Force | Out-Null
    }
    $plain = [Text.Encoding]::UTF8.GetBytes($Url)
    try {
        $protected = [System.Security.Cryptography.ProtectedData]::Protect(
            $plain,
            $webhookEntropy,
            [System.Security.Cryptography.DataProtectionScope]::LocalMachine
        )
    } finally {
        [Array]::Clear($plain, 0, $plain.Length)
    }
    $tempFile = $SecretPath + '.' + [Guid]::NewGuid().ToString('N') + '.tmp'
    try {
        [IO.File]::WriteAllBytes($tempFile, $protected)
        $out = & $icaclsExe $tempFile /inheritance:r /grant:r "*S-1-5-18:(F)" "*S-1-5-32-544:(F)" 2>&1
        if ($LASTEXITCODE -ne 0) {
            throw ("Failed to harden ACL on webhook secret '$tempFile' (icacls exit code $LASTEXITCODE): " + ($out -join ' '))
        }
        if (Test-Path -LiteralPath $SecretPath) {
            [IO.File]::Replace($tempFile, $SecretPath, $null)
        } else {
            [IO.File]::Move($tempFile, $SecretPath)
        }
        $out2 = & $icaclsExe $SecretPath /inheritance:r /grant:r "*S-1-5-18:(F)" "*S-1-5-32-544:(F)" 2>&1
        if ($LASTEXITCODE -ne 0) {
            throw ("Failed to harden ACL on webhook secret '$SecretPath' (icacls exit code $LASTEXITCODE): " + ($out2 -join ' '))
        }
    } finally {
        if (Test-Path -LiteralPath $tempFile) {
            Remove-Item -LiteralPath $tempFile -Force -ErrorAction SilentlyContinue
        }
    }
}

function Protect-OperationsAndServerRoots {
    $roots = New-Object System.Collections.Generic.List[string]
    foreach ($candidate in @('C:\N-age\Operations', 'C:\N-age\Server', $PSScriptRoot)) {
        if (-not [string]::IsNullOrWhiteSpace($candidate) -and (Test-Path -LiteralPath $candidate -PathType Container)) {
            $full = [IO.Path]::GetFullPath($candidate).TrimEnd('\')
            if (-not $roots.Contains($full)) { [void]$roots.Add($full) }
        }
    }
    foreach ($dir in $roots) {
        Set-HardenedDirectoryAcl $dir
    }
}

$backupTaskName = 'Nage9-AutoBackup'
$watchdogTaskName = 'Nage9-Watchdog'

switch ($Action) {
    'InstallBackup' {
        Assert-ValidSqlInstance $SqlInstance
        Assert-SafePath -Path $BackupRoot -ParamName 'BackupRoot' -RequireAbsolute
        $scriptPath = Join-Path $PSScriptRoot 'Backup-NageDatabases.ps1'
        Assert-SafePath -Path $scriptPath -ParamName 'ScriptPath' -RequireAbsolute
        if (-not (Test-Path -LiteralPath $scriptPath)) { throw "Missing $scriptPath" }

        Protect-OperationsAndServerRoots

        $taskArgs = "-NoProfile -ExecutionPolicy Bypass -File `"$scriptPath`" -SqlInstance `"$SqlInstance`" -BackupRoot `"$BackupRoot`""
        $act = New-ScheduledTaskAction -Execute $psExe -Argument $taskArgs
        $trig = New-ScheduledTaskTrigger -Once -At (Get-Date).AddMinutes(2) -RepetitionInterval (New-TimeSpan -Hours $BackupEveryHours) -RepetitionDuration (New-TimeSpan -Days 3650)
        $princ = New-ScheduledTaskPrincipal -UserId 'NT AUTHORITY\SYSTEM' -LogonType ServiceAccount -RunLevel Highest
        $set = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable -ExecutionTimeLimit (New-TimeSpan -Hours 1)
        Register-ScheduledTask -TaskName $backupTaskName -Action $act -Trigger $trig -Principal $princ -Settings $set -Description 'N-age 9.0 automated verified SQL database backup' -Force | Out-Null
        Write-Output "Installed scheduled task '$backupTaskName' (every $BackupEveryHours hours -> $BackupRoot)"
    }
    'UninstallBackup' {
        Unregister-ScheduledTask -TaskName $backupTaskName -Confirm:$false -ErrorAction SilentlyContinue
        Write-Output "Removed scheduled task '$backupTaskName'"
    }
    'InstallWatchdog' {
        $scriptPath = Join-Path $PSScriptRoot 'Watch-NageServer.ps1'
        Assert-SafePath -Path $scriptPath -ParamName 'ScriptPath' -RequireAbsolute
        if (-not (Test-Path -LiteralPath $scriptPath)) { throw "Missing $scriptPath" }

        Protect-OperationsAndServerRoots

        if (-not [string]::IsNullOrWhiteSpace($WebhookUrl)) {
            Save-ProtectedWebhookUrl -Url $WebhookUrl -SecretPath $WebhookSecretPath
            Write-Output "Saved DPAPI-protected webhook configuration to '$WebhookSecretPath' (Administrators/SYSTEM only)."
        }

        $taskArgs = "-NoProfile -ExecutionPolicy Bypass -File `"$scriptPath`""
        if ($WatchdogAutoHeal) { $taskArgs += ' -AutoHeal' }
        $act = New-ScheduledTaskAction -Execute $psExe -Argument $taskArgs
        $trig = New-ScheduledTaskTrigger -Once -At (Get-Date).AddMinutes(1) -RepetitionInterval (New-TimeSpan -Minutes $WatchdogEveryMinutes) -RepetitionDuration (New-TimeSpan -Days 3650)
        $princ = New-ScheduledTaskPrincipal -UserId 'NT AUTHORITY\SYSTEM' -LogonType ServiceAccount -RunLevel Highest
        $set = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable -ExecutionTimeLimit (New-TimeSpan -Minutes 4)
        Register-ScheduledTask -TaskName $watchdogTaskName -Action $act -Trigger $trig -Principal $princ -Settings $set -Description 'N-age 9.0 server health monitor and optional auto-heal' -Force | Out-Null
        Write-Output "Installed scheduled task '$watchdogTaskName' (every $WatchdogEveryMinutes minutes, AutoHeal=$WatchdogAutoHeal)"
    }
    'UninstallWatchdog' {
        Unregister-ScheduledTask -TaskName $watchdogTaskName -Confirm:$false -ErrorAction SilentlyContinue
        Write-Output "Removed scheduled task '$watchdogTaskName'"
    }
}
