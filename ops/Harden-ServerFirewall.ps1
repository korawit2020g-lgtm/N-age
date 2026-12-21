<#
.SYNOPSIS
    Hardens Windows Defender Firewall rules on the N-Age 9.0 VM server (C:\N-age).
.DESCRIPTION
    - Enables Windows Defender Firewall on Domain, Private, and Public profiles with DefaultInboundAction = Block.
    - Removes legacy overly-broad Nage9-TCP-* rules (especially 310, 700, 1990, 1290).
    - Allows public inbound TCP only for player-facing ports bound to exact executable paths when present:
        * TCP 100  -> agent_server.exe
        * TCP 300  -> login_server.exe
        * TCP 8443 -> Nage9WebAdmin.exe (Admin /admin routes are further protected by AdminAllowedIps in settings.json)
        * TCP 8444 -> NageOfflineShopGateway.exe
        * TCP 700  -> agent_server_board.exe (BLOCKED by default to eliminate legacy board_server SQLi surface; pass -AllowBoardPort700 only if in-game board is required)
    - Explicitly blocks external inbound access to:
        * Internal cluster ports: TCP 310, 5001, 6001, 7001, 7999, 8001-8031, 9001-9031, 10001
        * SQL Server ports: TCP 1433, 1990, 1290 and UDP 1434 (unless explicit -SqlAdminSubnets /32 admin IPs are supplied; never opens SQL to LocalSubnet by default!)
    - Supports -Preview / -WhatIf for safe non-destructive inspection.
#>
[CmdletBinding(SupportsShouldProcess = $true, ConfirmImpact = 'Medium')]
param(
    [string]$InstallRoot = 'C:\N-age',
    [string[]]$SqlAdminSubnets = @(),
    [switch]$AllowBoardPort700,
    [int[]]$SqlPorts = @(1433, 1990, 1290),
    [string[]]$InternalBlockedPorts = @('310', '5001', '6001', '7001', '7999', '8001-8031', '9001-9031', '10001'),
    [switch]$Preview
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ($Preview) {
    $WhatIfPreference = $true
}

$InstallRoot = [IO.Path]::GetFullPath($InstallRoot).TrimEnd('\')

# Validate explicit SqlAdminSubnets (empty by default = SQL strictly loopback-only!)
$validatedSubnets = New-Object System.Collections.Generic.List[string]
foreach ($entry in $SqlAdminSubnets) {
    $trimmed = $entry.Trim()
    if ([string]::IsNullOrWhiteSpace($trimmed)) { continue }
    if ($trimmed -iin @('Any', '*', '0.0.0.0/0', '::/0', 'Internet', 'LocalSubnet')) {
        throw "Refusing overly broad SQL AdminSubnets entry '$trimmed'. Specify explicit static admin IP/CIDR (e.g. '192.168.1.50/32') or omit -SqlAdminSubnets to keep SQL loopback-only."
    }
    if ($trimmed -match '^([^/]+)/(\d{1,3})$') {
        $ipPart = $Matches[1]
        $prefix = [int]$Matches[2]
        $parsedIp = $null
        if (-not [Net.IPAddress]::TryParse($ipPart, [ref]$parsedIp)) {
            throw "Invalid IP/CIDR in SqlAdminSubnets: '$trimmed'"
        }
        $maxPrefix = if ($parsedIp.AddressFamily -eq [Net.Sockets.AddressFamily]::InterNetwork) { 32 } else { 128 }
        if ($prefix -lt 16 -or $prefix -gt $maxPrefix) {
            throw "Refusing overly broad CIDR prefix /$prefix in SqlAdminSubnets: '$trimmed' (minimum /16)"
        }
        $validatedSubnets.Add("$($parsedIp.ToString())/$prefix")
    } else {
        $parsedIp = $null
        if (-not [Net.IPAddress]::TryParse($trimmed, [ref]$parsedIp)) {
            throw "Invalid IP in SqlAdminSubnets: '$trimmed'"
        }
        $validatedSubnets.Add($parsedIp.ToString())
    }
}

$isWhatIf = [bool]$WhatIfPreference
if (-not $isWhatIf) {
    $principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Run this script as Administrator to apply hardened Windows Firewall rules (or pass -Preview / -WhatIf).'
    }
}

function Resolve-ProgramPath([string]$rel) {
    $full = Join-Path $InstallRoot $rel
    if (Test-Path -LiteralPath $full) { return $full }
    return 'Any'
}

$blockedTcp = New-Object System.Collections.Generic.List[string]
foreach ($spec in $InternalBlockedPorts) { $blockedTcp.Add($spec) }
if (-not $AllowBoardPort700) {
    $blockedTcp.Add('700')
}
if ($validatedSubnets.Count -eq 0) {
    foreach ($sp in $SqlPorts) { $blockedTcp.Add([string]$sp) }
}

$legacyRulesToRemove = @(
    'Nage9-TCP-100', 'Nage9-TCP-300', 'Nage9-TCP-310', 'Nage9-TCP-700',
    'Nage9-TCP-1290', 'Nage9-TCP-1990', 'Nage9-TCP-8443', 'Nage9-TCP-8444',
    'Nage9-Allow-Game-TCP', 'Nage9-Allow-HTTPS-TCP', 'Nage9-Allow-SQL-Admin-TCP',
    'Nage9-Allow-Board-TCP'
)

$ruleGroup = 'Nage9 Hardened Firewall'

$desiredRules = New-Object System.Collections.Generic.List[hashtable]

$desiredRules.Add([ordered]@{
    Name          = 'Nage9-Allow-Agent-100'
    DisplayName   = 'Nage9 Allow Game Agent (TCP 100)'
    Description   = 'Allows player connections to agent_server.exe on TCP 100.'
    Direction     = 'Inbound'
    Action        = 'Allow'
    Protocol      = 'TCP'
    LocalPort     = @('100')
    RemoteAddress = @('Any')
    Program       = (Resolve-ProgramPath 'Server\GameServer\agent_server\agent_server.exe')
    Profile       = 'Any'
})
$desiredRules.Add([ordered]@{
    Name          = 'Nage9-Allow-Login-300'
    DisplayName   = 'Nage9 Allow Game Login (TCP 300)'
    Description   = 'Allows player connections to login_server.exe on TCP 300.'
    Direction     = 'Inbound'
    Action        = 'Allow'
    Protocol      = 'TCP'
    LocalPort     = @('300')
    RemoteAddress = @('Any')
    Program       = (Resolve-ProgramPath 'Server\GameServer\login_server\login_server.exe')
    Profile       = 'Any'
})
if ($AllowBoardPort700) {
    $desiredRules.Add([ordered]@{
        Name          = 'Nage9-Allow-Board-700'
        DisplayName   = 'Nage9 Allow Game Board (TCP 700)'
        Description   = 'Allows player connections to agent_server_board.exe on TCP 700 (opt-in).'
        Direction     = 'Inbound'
        Action        = 'Allow'
        Protocol      = 'TCP'
        LocalPort     = @('700')
        RemoteAddress = @('Any')
        Program       = (Resolve-ProgramPath 'Server\GameServer\agent_server_board\agent_server_board.exe')
        Profile       = 'Any'
    })
}
$desiredRules.Add([ordered]@{
    Name          = 'Nage9-Allow-Web-8443'
    DisplayName   = 'Nage9 Allow Web & Shop HTTPS (TCP 8443)'
    Description   = 'Allows HTTPS access to Nage9WebAdmin.exe on TCP 8443 (Admin paths restricted by AdminAllowedIps).'
    Direction     = 'Inbound'
    Action        = 'Allow'
    Protocol      = 'TCP'
    LocalPort     = @('8443')
    RemoteAddress = @('Any')
    Program       = (Resolve-ProgramPath 'Web-Registration\app\Nage9WebAdmin.exe')
    Profile       = 'Any'
})
$desiredRules.Add([ordered]@{
    Name          = 'Nage9-Allow-OfflineShop-8444'
    DisplayName   = 'Nage9 Allow OfflineShop Gateway (TCP 8444)'
    Description   = 'Allows authenticated HTTPS/WSS access to NageOfflineShopGateway.exe on TCP 8444.'
    Direction     = 'Inbound'
    Action        = 'Allow'
    Protocol      = 'TCP'
    LocalPort     = @('8444')
    RemoteAddress = @('Any')
    Program       = (Resolve-ProgramPath 'OfflineShop-Gateway\app\NageOfflineShopGateway.exe')
    Profile       = 'Any'
})
$desiredRules.Add([ordered]@{
    Name          = 'Nage9-Block-Internal-TCP'
    DisplayName   = 'Nage9 Block Internal Game, Board & SQL Ports (TCP)'
    Description   = 'Explicitly blocks external inbound access to internal inter-server ports and unpermitted SQL/Board ports; loopback 127.0.0.1 remains unaffected.'
    Direction     = 'Inbound'
    Action        = 'Block'
    Protocol      = 'TCP'
    LocalPort     = @($blockedTcp)
    RemoteAddress = @('Any')
    Program       = 'Any'
    Profile       = 'Any'
})
$desiredRules.Add([ordered]@{
    Name          = 'Nage9-Block-SQLBrowser-UDP1434'
    DisplayName   = 'Nage9 Block SQL Server Browser (UDP 1434)'
    Description   = 'Blocks external UDP 1434 SQL Server instance discovery.'
    Direction     = 'Inbound'
    Action        = 'Block'
    Protocol      = 'UDP'
    LocalPort     = @('1434')
    RemoteAddress = @('Any')
    Program       = 'Any'
    Profile       = 'Any'
})

if ($validatedSubnets.Count -gt 0) {
    $desiredRules.Add([ordered]@{
        Name          = 'Nage9-Allow-SQL-Admin-TCP'
        DisplayName   = 'Nage9 Allow SQL Server (Explicit Admin IPs Only)'
        Description   = 'Restricts inbound SQL Server TCP access strictly to explicitly specified admin IPs.'
        Direction     = 'Inbound'
        Action        = 'Allow'
        Protocol      = 'TCP'
        LocalPort     = @($SqlPorts | ForEach-Object { [string]$_ })
        RemoteAddress = @($validatedSubnets)
        Program       = 'Any'
        Profile       = 'Any'
    })
}

Write-Output '=== N-Age 9.0 Hardened Windows Firewall v2.5.0 ==='
Write-Output ("Mode          : {0}" -f $(if ($isWhatIf) { 'PREVIEW (-WhatIf)' } else { 'APPLY' }))
Write-Output ("InstallRoot   : {0}" -f $InstallRoot)
Write-Output ("Board TCP 700 : {0}" -f $(if ($AllowBoardPort700) { 'ALLOWED (opt-in)' } else { 'BLOCKED (recommended - prevents legacy board_server SQLi)' }))
Write-Output ("SQL Inbound   : {0}" -f $(if ($validatedSubnets.Count -gt 0) { "RESTRICTED to $($validatedSubnets -join ', ')" } else { 'BLOCKED (127.0.0.1 loopback only)' }))
Write-Output ("Blocked TCP   : {0}" -f ($blockedTcp -join ', '))
Write-Output ''

# 1. Enforce Windows Firewall enabled with default inbound block
if ($PSCmdlet.ShouldProcess('Windows Firewall Profiles (Domain, Private, Public)', 'Enable firewall and set DefaultInboundAction=Block')) {
    Set-NetFirewallProfile -Profile Domain, Private, Public -Enabled True -DefaultInboundAction Block
    Write-Output '[OK] Enabled Domain/Private/Public firewall profiles with DefaultInboundAction=Block'
}

# 2. Remove legacy/broad rules
foreach ($legacyName in $legacyRulesToRemove) {
    $existingLegacy = Get-NetFirewallRule -Name $legacyName -ErrorAction SilentlyContinue
    if ($existingLegacy) {
        if ($PSCmdlet.ShouldProcess("Firewall rule '$legacyName'", 'Remove legacy rule')) {
            Remove-NetFirewallRule -Name $legacyName -ErrorAction Stop
            Write-Output "[REMOVED] Legacy rule: $legacyName"
        }
    }
}
if (-not $AllowBoardPort700) {
    $ex700 = Get-NetFirewallRule -Name 'Nage9-Allow-Board-700' -ErrorAction SilentlyContinue
    if ($ex700 -and $PSCmdlet.ShouldProcess('Nage9-Allow-Board-700', 'Remove opt-in board port rule')) {
        Remove-NetFirewallRule -Name 'Nage9-Allow-Board-700' -ErrorAction Stop
        Write-Output '[REMOVED] Nage9-Allow-Board-700'
    }
}

# 3. Audit broad sqlservr.exe allow rules
$broadSqlRules = @(Get-NetFirewallRule -Direction Inbound -Action Allow -Enabled True -ErrorAction SilentlyContinue | Where-Object {
    $_.Name -notlike 'Nage9-*' -and (
        $_.DisplayName -match 'SQL|1433|1990|NAGE' -or
        ((Get-NetFirewallApplicationFilter -AssociatedNetFirewallRule $_ -ErrorAction SilentlyContinue).Program -like '*sqlservr.exe')
    )
})
foreach ($sr in $broadSqlRules) {
    Write-Warning ("Audit: Existing non-Nage9 SQL allow rule detected: '{0}' ({1}) — consider disabling if SQL should stay loopback-only." -f $sr.DisplayName, $sr.Name)
}

# 4. Apply hardened rules idempotently
foreach ($r in $desiredRules) {
    $targetDesc = "{0} (Action={1}, {2}={3}, Remote={4}, Program={5})" -f $r.Name, $r.Action, $r.Protocol, ($r.LocalPort -join ','), ($r.RemoteAddress -join ','), $r.Program
    $existing = Get-NetFirewallRule -Name $r.Name -ErrorAction SilentlyContinue
    if ($existing) {
        if ($PSCmdlet.ShouldProcess($targetDesc, 'Update hardened firewall rule')) {
            Set-NetFirewallRule -Name $r.Name `
                -DisplayName $r.DisplayName `
                -Description $r.Description `
                -Enabled True `
                -Direction $r.Direction `
                -Action $r.Action `
                -Profile $r.Profile `
                -Protocol $r.Protocol `
                -LocalPort $r.LocalPort `
                -RemoteAddress $r.RemoteAddress `
                -Program $r.Program | Out-Null
            Write-Output "[UPDATED] $targetDesc"
        }
    } else {
        if ($PSCmdlet.ShouldProcess($targetDesc, 'Create hardened firewall rule')) {
            New-NetFirewallRule -Name $r.Name `
                -Group $ruleGroup `
                -DisplayName $r.DisplayName `
                -Description $r.Description `
                -Enabled True `
                -Direction $r.Direction `
                -Action $r.Action `
                -Profile $r.Profile `
                -Protocol $r.Protocol `
                -LocalPort $r.LocalPort `
                -RemoteAddress $r.RemoteAddress `
                -Program $r.Program | Out-Null
            Write-Output "[CREATED] $targetDesc"
        }
    }
}

Write-Output ''
Write-Output 'FIREWALL HARDENING COMPLETE.'
