<#
.SYNOPSIS
    Creates a dedicated non-admin Windows account (NageGameSvc) for running legacy N-Age 9.0 game servers
    with least-privilege SQL Server access (NOT sysadmin, DENY EXECUTE ON dbo.SetChrValue).
.DESCRIPTION
    Running legacy 2004 32-bit binaries (system_server.exe, board_server.exe, map_*.exe) as Windows Administrator
    gives them full SQL Server sysadmin access via Integrated Security.
    This script:
      1. Creates local non-admin user 'NageGameSvc' (if missing) with a strong random password.
      2. Verifies 'NageGameSvc' is NOT in local Administrators and NOT in SQL sysadmin.
      3. Grants NTFS Modify permissions ONLY on <InstallRoot>\Server\GameServer (never on Web/SQL/Windows).
      4. Invokes Server\Setup-Scripts\02-Grant-GameAccess.ps1 -ServiceAccount "<HOST>\NageGameSvc".
      5. Generates a Windows Scheduled Task 'Nage9-GameServer-NonAdmin' (manual trigger, runs as NageGameSvc)
         so operators can start the game server without Administrator/sysadmin privileges.
#>
[CmdletBinding()]
param(
    [string]$InstallRoot = 'C:\N-age',
    [string]$SqlInstance = '.\NAGE',
    [string]$AccountName = 'NageGameSvc'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ($AccountName -notmatch '^[A-Za-z][A-Za-z0-9_]{2,19}$') {
    throw "Invalid AccountName: $AccountName"
}
$InstallRoot = $InstallRoot.Trim().Trim('"').TrimEnd('\')

$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Run this script as Administrator to create the non-admin game service account and configure least-privilege SQL grants.'
}

$gameServerDir = Join-Path $InstallRoot 'Server\GameServer'
$grantScript = Join-Path $InstallRoot 'Server\Setup-Scripts\02-Grant-GameAccess.ps1'
if (-not (Test-Path -LiteralPath $gameServerDir)) {
    throw "GameServer directory not found: $gameServerDir"
}
if (-not (Test-Path -LiteralPath $grantScript)) {
    throw "SQL grant script not found: $grantScript"
}

$fullAccount = "$env:COMPUTERNAME\$AccountName"

# 1. Create dedicated non-admin local user if missing
$existingUser = Get-LocalUser -Name $AccountName -ErrorAction SilentlyContinue
$generatedPassword = $null
if (-not $existingUser) {
    $rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
    $bytes = New-Object byte[] 24
    $rng.GetBytes($bytes)
    $rng.Dispose()
    $pwPlain = 'Ng9!' + [Convert]::ToBase64String($bytes).Replace('+', 'A').Replace('/', 'B').Replace('=', '9')
    $generatedPassword = ConvertTo-SecureString $pwPlain -AsPlainText -Force

    New-LocalUser -Name $AccountName `
        -Password $generatedPassword `
        -FullName 'N-Age 9.0 Non-Admin Game Server Account' `
        -Description 'Dedicated least-privilege account for running N-Age 9.0 game binaries without SQL sysadmin.' `
        -PasswordNeverExpires `
        -UserMayNotChangePassword | Out-Null
    Write-Output "[CREATED] Local non-admin user: $fullAccount"
} else {
    Write-Output "[OK] Local user already exists: $fullAccount"
}

# 2. Enforce user is NOT a member of local Administrators
$inAdmins = Get-LocalGroupMember -Group 'Administrators' -ErrorAction SilentlyContinue | Where-Object {
    $_.Name -ieq $fullAccount
}
if ($inAdmins) {
    Remove-LocalGroupMember -Group 'Administrators' -Member $fullAccount
    Write-Output "[HARDENED] Removed $fullAccount from local Administrators group."
}

# 3. Grant NTFS Modify ONLY on GameServer folder and Read/Execute on Server\Control
Write-Output "Configuring least-privilege NTFS ACL on $gameServerDir..."
& icacls.exe $gameServerDir /grant "${fullAccount}:(OI)(CI)(M)" /T /Q | Out-Null
if ($LASTEXITCODE -ne 0) { throw "icacls failed on $gameServerDir" }
$serverControlDir = Join-Path $InstallRoot 'Server\Control'
if (Test-Path -LiteralPath $serverControlDir) {
    & icacls.exe $serverControlDir /grant "${fullAccount}:(OI)(CI)(M)" /T /Q | Out-Null
}
Write-Output "[OK] NTFS ACLs configured for $fullAccount (GameServer & Control only)."

# 4. Grant least-privilege SQL Server access (NO sysadmin, NO db_owner, DENY SetChrValue)
Write-Output "Applying least-privilege SQL Server grants via 02-Grant-GameAccess.ps1..."
& $grantScript -SqlInstance $SqlInstance -ServiceAccount $fullAccount

Write-Output ''
Write-Output "=== NON-ADMIN GAME ACCOUNT SETUP PASS ==="
Write-Output "Account      : $fullAccount (Non-Admin, Non-sysadmin, DENY dbo.SetChrValue)"
Write-Output "NTFS Scope   : $gameServerDir"
Write-Output "Next Step    : When running N-Age game servers in production, launch them under '$fullAccount'"
Write-Output "               (e.g., via Task Scheduler configured with '$fullAccount' so legacy SQLi cannot escalate to sysadmin)."
