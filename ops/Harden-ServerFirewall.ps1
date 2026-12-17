<#
.SYNOPSIS
    Idempotently hardens Windows Defender Firewall rules on the N-Age 9.0 VM server (192.168.1.13).
.DESCRIPTION
    - Allows public inbound TCP:
        * 100, 300, 700 (Game Agent, Login, Board)
        * 8443 (Web Registration / WebAdmin HTTPS)
        * 8444 (Offline Shop Gateway HTTPS)
    - Explicitly blocks inbound external TCP access to internal inter-server ports:
        * 310, 5001, 6001, 7001, 7999, 8001-8031, 9001-9031, 10001
        (Loopback 127.0.0.1 traffic is unaffected by Windows Firewall.)
    - Restricts SQL Server TCP ports (1990, 1290) strictly to -AdminSubnets (default: LocalSubnet)
      and removes legacy overly-broad Nage9-TCP-310 / Nage9-TCP-1990 / Nage9-TCP-1290 allow rules.
    - Supports -WhatIf and -Preview for non-destructive inspection.
#>
[CmdletBinding(SupportsShouldProcess = $true, ConfirmImpact = 'Medium')]
param(
    [string[]]$AdminSubnets = @('LocalSubnet'),
    [int[]]$PublicGamePorts = @(100, 300, 700),
    [int[]]$PublicHttpsPorts = @(8443, 8444),
    [int[]]$SqlPorts = @(1990, 1290),
    [string[]]$InternalBlockedPorts = @('310', '5001', '6001', '7001', '7999', '8001-8031', '9001-9031', '10001'),
    [switch]$Preview
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ($Preview) {
    $WhatIfPreference = $true
}

# Validate AdminSubnets strictly: never allow wildcard / entire internet for SQL
if ($null -eq $AdminSubnets -or $AdminSubnets.Count -eq 0) {
    throw 'At least one -AdminSubnets entry is required (default: LocalSubnet).'
}
$validatedSubnets = New-Object System.Collections.Generic.List[string]
foreach ($entry in $AdminSubnets) {
    $trimmed = $entry.Trim()
    if ([string]::IsNullOrWhiteSpace($trimmed)) {
        throw 'AdminSubnets cannot contain empty values.'
    }
    if ($trimmed -iin @('Any', '*', '0.0.0.0/0', '::/0', 'Internet')) {
        throw "Refusing overly broad SQL AdminSubnets entry '$trimmed'. Specify LocalSubnet or specific admin IPs/CIDRs."
    }
    if ($trimmed -ieq 'LocalSubnet') {
        $validatedSubnets.Add('LocalSubnet')
        continue
    }
    if ($trimmed -match '^([^/]+)/(\d{1,3})$') {
        $ipPart = $Matches[1]
        $prefix = [int]$Matches[2]
        $parsedIp = $null
        if (-not [Net.IPAddress]::TryParse($ipPart, [ref]$parsedIp)) {
            throw "Invalid IP/CIDR in AdminSubnets: '$trimmed'"
        }
        $maxPrefix = if ($parsedIp.AddressFamily -eq [Net.Sockets.AddressFamily]::InterNetwork) { 32 } else { 128 }
        if ($prefix -lt 1 -or $prefix -gt $maxPrefix) {
            throw "Invalid CIDR prefix in AdminSubnets: '$trimmed'"
        }
        $validatedSubnets.Add("$($parsedIp.ToString())/$prefix")
    } else {
        $parsedIp = $null
        if (-not [Net.IPAddress]::TryParse($trimmed, [ref]$parsedIp)) {
            throw "Invalid IP or subnet in AdminSubnets: '$trimmed' (expected 'LocalSubnet', IP, or IP/CIDR)"
        }
        $validatedSubnets.Add($parsedIp.ToString())
    }
}

foreach ($p in @($PublicGamePorts + $PublicHttpsPorts + $SqlPorts)) {
    if ($p -lt 1 -or $p -gt 65535) { throw "Invalid TCP port: $p" }
}
foreach ($spec in $InternalBlockedPorts) {
    if ($spec -notmatch '^\d{1,5}(-\d{1,5})?$') {
        throw "Invalid port or port range in InternalBlockedPorts: '$spec'"
    }
}

$isWhatIf = [bool]$WhatIfPreference
if (-not $isWhatIf) {
    $principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Run this script as Administrator to modify Windows Firewall rules (or pass -WhatIf / -Preview to inspect).'
    }
}

$ruleGroup = 'Nage9 Hardened Firewall'
$legacyRulesToRemove = @('Nage9-TCP-310', 'Nage9-TCP-1990', 'Nage9-TCP-1290')

$desiredRules = @(
    [ordered]@{
        Name          = 'Nage9-Allow-Game-TCP'
        DisplayName   = 'Nage9 Allow Game Ports (TCP 100, 300, 700)'
        Description   = 'Allows player connections to N-Age Agent (100), Login (300), and Board (700).'
        Direction     = 'Inbound'
        Action        = 'Allow'
        Protocol      = 'TCP'
        LocalPort     = @($PublicGamePorts | ForEach-Object { [string]$_ })
        RemoteAddress = @('Any')
        Profile       = 'Any'
    },
    [ordered]@{
        Name          = 'Nage9-Allow-HTTPS-TCP'
        DisplayName   = 'Nage9 Allow Web & OfflineShop HTTPS (TCP 8443, 8444)'
        Description   = 'Allows HTTPS access to Nage9 Web Registration/Admin (8443) and Offline Shop Gateway (8444).'
        Direction     = 'Inbound'
        Action        = 'Allow'
        Protocol      = 'TCP'
        LocalPort     = @($PublicHttpsPorts | ForEach-Object { [string]$_ })
        RemoteAddress = @('Any')
        Profile       = 'Any'
    },
    [ordered]@{
        Name          = 'Nage9-Block-Internal-TCP'
        DisplayName   = 'Nage9 Block Internal Game Ports (External Inbound)'
        Description   = 'Explicitly blocks external inbound access to internal inter-server game ports; loopback 127.0.0.1 remains unaffected.'
        Direction     = 'Inbound'
        Action        = 'Block'
        Protocol      = 'TCP'
        LocalPort     = @($InternalBlockedPorts)
        RemoteAddress = @('Any')
        Profile       = 'Any'
    },
    [ordered]@{
        Name          = 'Nage9-Allow-SQL-Admin-TCP'
        DisplayName   = 'Nage9 Allow SQL Server (Admin Subnets Only)'
        Description   = 'Restricts inbound SQL Server TCP access (1990, 1290) strictly to trusted local/admin subnets.'
        Direction     = 'Inbound'
        Action        = 'Allow'
        Protocol      = 'TCP'
        LocalPort     = @($SqlPorts | ForEach-Object { [string]$_ })
        RemoteAddress = @($validatedSubnets)
        Profile       = 'Any'
    }
)

Write-Output '=== N-Age 9.0 Windows Firewall Hardening ==='
Write-Output ("Mode         : {0}" -f $(if ($isWhatIf) { 'PREVIEW (-WhatIf)' } else { 'APPLY' }))
Write-Output ("Game Allow   : TCP {0}" -f ($PublicGamePorts -join ', '))
Write-Output ("HTTPS Allow  : TCP {0}" -f ($PublicHttpsPorts -join ', '))
Write-Output ("Internal Blk : TCP {0}" -f ($InternalBlockedPorts -join ', '))
Write-Output ("SQL Restrict : TCP {0} -> RemoteAddress={1}" -f ($SqlPorts -join ', '), ($validatedSubnets -join ', '))
Write-Output ''

# 1. Remove legacy overly-broad allow rules for SQL and internal port 310
foreach ($legacyName in $legacyRulesToRemove) {
    $existingLegacy = Get-NetFirewallRule -Name $legacyName -ErrorAction SilentlyContinue
    if ($existingLegacy) {
        if ($PSCmdlet.ShouldProcess("Firewall rule '$legacyName'", 'Remove overly-broad legacy Allow rule')) {
            Remove-NetFirewallRule -Name $legacyName -ErrorAction Stop
            Write-Output "[REMOVED] Legacy overly-broad rule: $legacyName"
        }
    } elseif ($isWhatIf) {
        Write-Output "[OK]      Legacy rule not present: $legacyName"
    }
}

# 2. Create or update hardened rules idempotently
foreach ($r in $desiredRules) {
    $targetDesc = "{0} (Action={1}, TCP={2}, Remote={3})" -f $r.Name, $r.Action, ($r.LocalPort -join ','), ($r.RemoteAddress -join ',')
    $existing = Get-NetFirewallRule -Name $r.Name -ErrorAction SilentlyContinue
    if ($existing) {
        if ($PSCmdlet.ShouldProcess($targetDesc, 'Update existing firewall rule')) {
            Set-NetFirewallRule -Name $r.Name `
                -DisplayName $r.DisplayName `
                -Description $r.Description `
                -Enabled True `
                -Direction $r.Direction `
                -Action $r.Action `
                -Profile $r.Profile `
                -Protocol $r.Protocol `
                -LocalPort $r.LocalPort `
                -RemoteAddress $r.RemoteAddress | Out-Null
            Write-Output "[UPDATED] $targetDesc"
        }
    } else {
        if ($PSCmdlet.ShouldProcess($targetDesc, 'Create hardened firewall rule')) {
            New-NetFirewallRule -Name $r.Name `
                -DisplayName $r.DisplayName `
                -Description $r.Description `
                -Group $ruleGroup `
                -Enabled True `
                -Direction $r.Direction `
                -Action $r.Action `
                -Profile $r.Profile `
                -Protocol $r.Protocol `
                -LocalPort $r.LocalPort `
                -RemoteAddress $r.RemoteAddress | Out-Null
            Write-Output "[CREATED] $targetDesc"
        }
    }
}

Write-Output ''
if ($isWhatIf) {
    Write-Output 'PREVIEW COMPLETE: No Windows Firewall rules were modified. Re-run without -Preview/-WhatIf as Administrator to apply.'
} else {
    Write-Output 'HARDENING COMPLETE: Windows Firewall rules applied cleanly.'
}
