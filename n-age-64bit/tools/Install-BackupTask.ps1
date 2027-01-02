<#
.SYNOPSIS
  Registers a daily Windows Scheduled Task to run Backup-NageDb.ps1 and verify integrity.
  Defaults to dry-run preview unless -Apply is explicitly supplied.
#>
[CmdletBinding()]
param(
    [switch]$Apply,
    [string]$TaskName = 'Nage64-DailyDbBackup',
    [string]$Database = 'NAGE_PROD',
    [string]$BackupDir = 'C:\Nage9-Backups',
    [string]$AtTime = '04:00',
    [int]$KeepDays = 14
)
$ErrorActionPreference = 'Stop'

$backupScript = Join-Path $PSScriptRoot 'Backup-NageDb.ps1'
if (-not (Test-Path $backupScript)) { throw "Backup script not found: $backupScript" }

$argLine = "-NoProfile -ExecutionPolicy Bypass -File `"$backupScript`" -Database `"$Database`" -BackupDir `"$BackupDir`" -KeepDays $KeepDays"
if (-not $Apply) {
    Write-Host "[BACKUP-TASK] DRY-RUN task=$TaskName time=$AtTime db=$Database dir=$BackupDir"
    Write-Host "[BACKUP-TASK] Action: powershell.exe $argLine"
    exit 0
}

$action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument $argLine
$trigger = New-ScheduledTaskTrigger -Daily -At $AtTime
$settings = New-ScheduledTaskSettingsSet -StartWhenAvailable -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
Register-ScheduledTask -TaskName $TaskName -Action $action -Trigger $trigger -Settings $settings -Force | Out-Null
Write-Host "[BACKUP-TASK] PASS registered task=$TaskName daily_at=$AtTime db=$Database"
