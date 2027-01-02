<#
.SYNOPSIS
  Configures Windows Firewall inbound TCP rules for N-Age 64-bit LAN play (ports 300, 100, 16001, 17101)
  and generates a ready-to-copy nage64.ini pointing to this machine's LAN IPv4 address.
  Defaults to -DryRun so it never modifies firewall rules unless you pass -Apply.
#>
[CmdletBinding()]
param(
    [switch]$Apply,
    [string]$LanIp = '',
    [string]$OutIni = 'C:\Nage9-64Play\nage64.lan.ready.ini'
)
$ErrorActionPreference = 'Stop'

if ([string]::IsNullOrWhiteSpace($LanIp)) {
    $ipObj = Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue |
        Where-Object { $_.IPAddress -notlike '127.*' -and $_.IPAddress -notlike '169.254.*' -and $_.PrefixOrigin -ne 'WellKnown' } |
        Sort-Object InterfaceMetric | Select-Object -First 1
    $LanIp = if ($ipObj) { $ipObj.IPAddress } else { '192.168.1.100' }
}

$rules = @(
    @{ Name = 'N-Age64 Legacy Login (TCP 300)'; Port = 300 },
    @{ Name = 'N-Age64 Agent Hub (TCP 100)';    Port = 100 },
    @{ Name = 'N-Age64 Native Login (TCP 16001)'; Port = 16001 },
    @{ Name = 'N-Age64 Map Server (TCP 17101)'; Port = 17101 }
)

Write-Host "[LAN-SETUP] Detected LAN IPv4: $LanIp"
foreach ($r in $rules) {
    if ($Apply) {
        $existing = Get-NetFirewallRule -DisplayName $r.Name -ErrorAction SilentlyContinue
        if ($existing) {
            Write-Host "[LAN-SETUP] Rule exists: $($r.Name)"
        } else {
            New-NetFirewallRule -DisplayName $r.Name -Direction Inbound -Protocol TCP -LocalPort $r.Port -Action Allow -Profile Private,Domain | Out-Null
            Write-Host "[LAN-SETUP] Added firewall rule: $($r.Name)"
        }
    } else {
        Write-Host "[LAN-SETUP] DRY-RUN would allow Inbound TCP $($r.Port) ($($r.Name))"
    }
}

$iniBody = @"
# Auto-generated N-Age 64-bit LAN Client Config (copy beside N-Age64.exe as nage64.ini on Player 2 PC)
# Passwords are NEVER saved here.
[nage64]
server_host=$LanIp
login_port=300
agent_port=100
asset_dir=C:\Nage9-Test64
last_user=
save_id=1
bgm_on=1
lang=th
"@
New-Item -ItemType Directory -Force (Split-Path $OutIni) | Out-Null
Set-Content -Path $OutIni -Value $iniBody -Encoding ascii
Write-Host "[LAN-SETUP] PASS generated=$OutIni apply=$([bool]$Apply)"
