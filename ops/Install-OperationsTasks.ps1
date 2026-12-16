[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('InstallBackup', 'UninstallBackup', 'InstallWatchdog', 'UninstallWatchdog')]
    [string]$Action,
    [string]$SqlInstance = '.\NAGE',
    [string]$BackupRoot = 'C:\N-age\Backups',
    [int]$BackupEveryHours = 6,
    [int]$WatchdogEveryMinutes = 5,
    [switch]$WatchdogAutoHeal,
    [string]$WebhookUrl = ''
)
$ErrorActionPreference = 'Stop'

$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Run this script as Administrator to manage Windows Scheduled Tasks.'
}

$backupTaskName = 'Nage9-AutoBackup'
$watchdogTaskName = 'Nage9-Watchdog'

switch ($Action) {
    'InstallBackup' {
        $scriptPath = Join-Path $PSScriptRoot 'Backup-NageDatabases.ps1'
        if (-not (Test-Path -LiteralPath $scriptPath)) { throw "Missing $scriptPath" }
        $args = "-NoProfile -ExecutionPolicy Bypass -File `"$scriptPath`" -SqlInstance `"$SqlInstance`" -BackupRoot `"$BackupRoot`""
        $act = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument $args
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
        if (-not (Test-Path -LiteralPath $scriptPath)) { throw "Missing $scriptPath" }
        $args = "-NoProfile -ExecutionPolicy Bypass -File `"$scriptPath`""
        if ($WatchdogAutoHeal) { $args += ' -AutoHeal' }
        if (-not [string]::IsNullOrWhiteSpace($WebhookUrl)) { $args += " -WebhookUrl `"$WebhookUrl`"" }
        $act = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument $args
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
