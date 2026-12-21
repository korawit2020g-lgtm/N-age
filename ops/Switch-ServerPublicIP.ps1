<#
.SYNOPSIS
    Switches the N-Age 9.0 VM Server (C:\N-age) to a new VPN or Public IPv4 address (e.g. Radmin VPN 26.146.193.35)
    while keeping local LAN Admin access (192.168.1.13) working via dual-SAN TLS certificate.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$PublicIP,
    [string]$LanIP = '192.168.1.13',
    [string]$InstallRoot = 'C:\N-age',
    [ValidateRange(1, 65535)][int]$WebPort = 8443,
    [ValidateRange(1, 65535)][int]$GatewayPort = 8444,
    [string]$OfflineGameSha256 = '087d6692641c4793fbbc4b3e39e984664ce15f2d6e386256353bba371e587435'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# Validate IPv4 inputs
$parsedPublic = $null
if (-not [Net.IPAddress]::TryParse($PublicIP.Trim(), [ref]$parsedPublic) -or $parsedPublic.AddressFamily -ne [Net.Sockets.AddressFamily]::InterNetwork) {
    throw "Invalid IPv4 -PublicIP: '$PublicIP'"
}
$PublicIP = $parsedPublic.ToString()

$parsedLan = $null
if (-not [string]::IsNullOrWhiteSpace($LanIP)) {
    if (-not [Net.IPAddress]::TryParse($LanIP.Trim(), [ref]$parsedLan) -or $parsedLan.AddressFamily -ne [Net.Sockets.AddressFamily]::InterNetwork) {
        throw "Invalid IPv4 -LanIP: '$LanIP'"
    }
    $LanIP = $parsedLan.ToString()
}

$InstallRoot = [IO.Path]::GetFullPath($InstallRoot).TrimEnd('\')

$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Please run this script as Administrator on the VM server.'
}

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

Write-Host "=== N-Age 9.0 Server IP Switch -> $PublicIP (LAN keep: $LanIP) ===" -ForegroundColor Cyan

# Check local network adapters for $PublicIP
$localIps = @(Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty IPAddress)
if ($localIps -contains $PublicIP) {
    Write-Host "[OK] Local network adapter already has IPv4 $PublicIP" -ForegroundColor Green
} else {
    Write-Warning "Local adapters do not currently list $PublicIP (found: $($localIps -join ', ')). Continuing anyway (normal if behind NAT/Port Forward)."
}

# 1. Update serverlist.txt files (login_server, agent_server, agent_server_board, board_server)
$gameRoot = Join-Path $InstallRoot 'Server\GameServer'
$serverListTargets = @(
    'login_server\serverlist.txt',
    'agent_server\serverlist.txt',
    'agent_server_board\serverlist.txt',
    'board_server\serverlist.txt'
)
Write-Host '--- [1/6] Updating GameServer serverlist.txt ---' -ForegroundColor Yellow
foreach ($rel in $serverListTargets) {
    $path = Join-Path $gameRoot $rel
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        Write-Warning "Skipping missing file: $path"
        continue
    }
    $bak = $path + '.before-ip-switch.bak'
    if (-not (Test-Path -LiteralPath $bak)) {
        Copy-Item -LiteralPath $path -Destination $bak -Force
    }
    $lines = Get-Content -LiteralPath $path
    $updated = New-Object System.Collections.Generic.List[string]
    $changed = $false
    foreach ($line in $lines) {
        if ($line -match '^(\s*OWN_SERVER\s+\S+\s+\S+\s+\d+\s+)(\d{1,3}(?:\.\d{1,3}){3})(\s+\d+\s*)$') {
            $newLine = $Matches[1] + $PublicIP + $Matches[3]
            $updated.Add($newLine)
            $changed = $true
            Write-Host "  [UPDATED] $rel -> $PublicIP"
        } else {
            $updated.Add($line)
        }
    }
    if (-not $changed) {
        Write-Warning "  [WARN] No OWN_SERVER IPv4 line matched in $rel"
    } else {
        [IO.File]::WriteAllLines($path, $updated.ToArray(), [Text.Encoding]::ASCII)
    }
}

# 2. Stop Web & Gateway services cleanly
Write-Host '--- [2/6] Stopping Web & Gateway Services ---' -ForegroundColor Yellow
$webSvc = Get-Service -Name 'Nage9WebAdmin' -ErrorAction SilentlyContinue
$gwSvc  = Get-Service -Name 'Nage9OfflineShop' -ErrorAction SilentlyContinue
$gwWasRunning = ($null -ne $gwSvc -and $gwSvc.Status -eq 'Running')
foreach ($s in @($webSvc, $gwSvc)) {
    if ($null -ne $s -and $s.Status -ne 'Stopped') {
        Write-Host "  Stopping $($s.Name)..."
        Stop-Service -Name $s.Name -Force -ErrorAction Stop
        (Get-Service -Name $s.Name).WaitForStatus('Stopped', [TimeSpan]::FromSeconds(30))
    }
}

# 3. Generate dual-SAN self-signed TLS certificate in LocalMachine\My
Write-Host '--- [3/6] Creating Dual-SAN HTTPS Certificate ---' -ForegroundColor Yellow
$sanParts = New-Object System.Collections.Generic.List[string]
$sanParts.Add("IPAddress=$PublicIP")
if (-not [string]::IsNullOrWhiteSpace($LanIP) -and $LanIP -ne $PublicIP) {
    $sanParts.Add("IPAddress=$LanIP")
}
$sanParts.Add('DNS=localhost')
$sanParts.Add("DNS=$env:COMPUTERNAME")
$sanExt = '2.5.29.17={text}' + ($sanParts -join '&')

$tlsCert = New-SelfSignedCertificate -Type Custom `
    -Subject "CN=$PublicIP" `
    -CertStoreLocation 'Cert:\LocalMachine\My' `
    -FriendlyName "Nage9 Web HTTPS ($PublicIP)" `
    -KeyAlgorithm RSA -KeyLength 2048 -HashAlgorithm SHA256 `
    -NotAfter (Get-Date).AddYears(2) `
    -KeyExportPolicy NonExportable `
    -TextExtension @($sanExt, '2.5.29.37={text}1.3.6.1.5.5.7.3.1')

$sha = [Security.Cryptography.SHA256]::Create()
try {
    $certSha256 = ([BitConverter]::ToString($sha.ComputeHash($tlsCert.RawData))).Replace('-', '').ToLowerInvariant()
} finally {
    $sha.Dispose()
}
Write-Host "  Thumbprint : $($tlsCert.Thumbprint)" -ForegroundColor Green
Write-Host "  SHA-256 Pin: $certSha256" -ForegroundColor Green

# Grant private-key read ACL to service accounts via icacls (DACL only)
$key = [Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($tlsCert)
if ($null -eq $key) { throw 'Failed to open RSA private key for newly generated certificate.' }
try {
    $keyFile = $null
    if ($key -is [Security.Cryptography.RSACng]) {
        $keyFile = Join-Path $env:ProgramData ('Microsoft\Crypto\Keys\' + $key.Key.UniqueName)
    } elseif ($key -is [Security.Cryptography.RSACryptoServiceProvider]) {
        $keyFile = Join-Path $env:ProgramData ('Microsoft\Crypto\RSA\MachineKeys\' + $key.CspKeyContainerInfo.UniqueKeyContainerName)
    } else {
        throw "Unsupported key provider: $($key.GetType().FullName)"
    }
    if (-not (Test-Path -LiteralPath $keyFile -PathType Leaf)) {
        throw "Private key file not found: $keyFile"
    }
    if ($null -ne $webSvc) {
        & icacls.exe $keyFile /grant 'NT SERVICE\Nage9WebAdmin:(R)' | Out-Null
        if ($LASTEXITCODE -ne 0) { throw 'Failed to grant private key read to NT SERVICE\Nage9WebAdmin' }
    }
    if ($null -ne $gwSvc) {
        & icacls.exe $keyFile /grant 'NT SERVICE\Nage9OfflineShop:(R)' | Out-Null
        if ($LASTEXITCODE -ne 0) { throw 'Failed to grant private key read to NT SERVICE\Nage9OfflineShop' }
    }
} finally {
    $key.Dispose()
}

# 4. Update Web-Registration\settings.json
Write-Host '--- [4/6] Updating Web-Registration & OfflineShop-Gateway settings.json ---' -ForegroundColor Yellow
$webRoot = Join-Path $InstallRoot 'Web-Registration'
$webSettingsPath = Join-Path $webRoot 'settings.json'
if (-not (Test-Path -LiteralPath $webSettingsPath -PathType Leaf)) {
    throw "Missing $webSettingsPath. Run 6-Upgrade-Web-v2.5.cmd first."
}
Export-Certificate -Cert $tlsCert -FilePath (Join-Path $webRoot 'Nage9-Web-Server.cer') -Force | Out-Null

$webCfg = Get-Content -LiteralPath $webSettingsPath -Raw -Encoding UTF8 | ConvertFrom-Json
$webCfg | Add-Member -NotePropertyName 'PublicOrigin' -NotePropertyValue ("https://${PublicIP}:$WebPort") -Force
$webCfg | Add-Member -NotePropertyName 'CertificateThumbprint' -NotePropertyValue $tlsCert.Thumbprint -Force
$webCfg | Add-Member -NotePropertyName 'CertificateStoreName' -NotePropertyValue 'LocalMachine' -Force
if (-not ($webCfg.PSObject.Properties.Name -contains 'AdminAllowedIps')) {
    $webCfg | Add-Member -NotePropertyName 'AdminAllowedIps' -NotePropertyValue @('127.0.0.1','::1','192.168.0.0/16','10.0.0.0/8','172.16.0.0/12') -Force
}
[IO.File]::WriteAllText($webSettingsPath, ($webCfg | ConvertTo-Json -Depth 5), $utf8NoBom)
& icacls.exe $webSettingsPath /inheritance:r /grant 'SYSTEM:(F)' /grant 'Administrators:(F)' /grant 'NT SERVICE\Nage9WebAdmin:(R)' | Out-Null
Write-Host "  [OK] Updated $webSettingsPath"

# Update OfflineShop-Gateway\settings.json if present
$gwRoot = Join-Path $InstallRoot 'OfflineShop-Gateway'
$gwSettingsPath = Join-Path $gwRoot 'settings.json'
$tunnelToken = ''
if (Test-Path -LiteralPath $gwSettingsPath -PathType Leaf) {
    $gwCfg = Get-Content -LiteralPath $gwSettingsPath -Raw -Encoding UTF8 | ConvertFrom-Json
    $gwCfg | Add-Member -NotePropertyName 'LocalMachineThumbprint' -NotePropertyValue $tlsCert.Thumbprint -Force
    $gwUpstream = if ($localIps -contains $PublicIP) { $PublicIP } else { '127.0.0.1' }
    $gwCfg | Add-Member -NotePropertyName 'UpstreamHost' -NotePropertyValue $gwUpstream -Force
    if ($gwCfg.PSObject.Properties['TunnelAuthToken'] -and -not [string]::IsNullOrWhiteSpace([string]$gwCfg.TunnelAuthToken)) {
        $tunnelToken = [string]$gwCfg.TunnelAuthToken
    } else {
        $tb = New-Object byte[] 32
        $rng = [Security.Cryptography.RandomNumberGenerator]::Create()
        try { $rng.GetBytes($tb) } finally { $rng.Dispose() }
        $tunnelToken = [Convert]::ToBase64String($tb).TrimEnd('=').Replace('+','-').Replace('/','_')
        $gwCfg | Add-Member -NotePropertyName 'TunnelAuthToken' -NotePropertyValue $tunnelToken -Force
    }
    [IO.File]::WriteAllText($gwSettingsPath, ($gwCfg | ConvertTo-Json -Depth 5), $utf8NoBom)
    if ($null -ne $gwSvc) {
        & icacls.exe $gwSettingsPath /inheritance:r /grant 'SYSTEM:(F)' /grant 'Administrators:(F)' /grant 'NT SERVICE\Nage9OfflineShop:(R)' | Out-Null
    }
    Write-Host "  [OK] Updated $gwSettingsPath (TunnelAuthToken preserved/set)"
}

# 5. Start Web & Gateway services + health probe
Write-Host '--- [5/6] Starting Services & Applying Firewall ---' -ForegroundColor Yellow
if ($null -ne $webSvc) {
    Start-Service -Name 'Nage9WebAdmin'
    (Get-Service -Name 'Nage9WebAdmin').WaitForStatus('Running', [TimeSpan]::FromSeconds(30))
    Write-Host '  [OK] Nage9WebAdmin Running' -ForegroundColor Green
}
if ($null -ne $gwSvc -and $gwWasRunning) {
    Start-Service -Name 'Nage9OfflineShop'
    (Get-Service -Name 'Nage9OfflineShop').WaitForStatus('Running', [TimeSpan]::FromSeconds(30))
    Write-Host '  [OK] Nage9OfflineShop Running' -ForegroundColor Green
}

$fwScript = Join-Path $InstallRoot 'Operations\Harden-ServerFirewall.ps1'
if (Test-Path -LiteralPath $fwScript -PathType Leaf) {
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $fwScript -InstallRoot $InstallRoot
}

# 6. Export ready-to-copy client JSON configs
Write-Host '--- [6/6] Exporting Client Configs ---' -ForegroundColor Yellow
$exportDir = Join-Path $InstallRoot ("Player-Config-$PublicIP")
New-Item -ItemType Directory -Force -Path $exportDir | Out-Null

$u = { param([string]$s) [System.Text.RegularExpressions.Regex]::Unescape($s) }
$launcherJson = [ordered]@{
    ServerName        = (& $u 'N-Station \u2022 N-age 9.0')
    ServerSubtitle    = (& $u '\u0e40\u0e0b\u0e34\u0e23\u0e4c\u0e1f\u0e40\u0e27\u0e2d\u0e23\u0e4c\u0e20\u0e32\u0e29\u0e32\u0e44\u0e17\u0e22 16:9 (1280x720)')
    ServerHost        = $PublicIP
    GameLoginPort     = 300
    GameAgentPort     = 100
    WebUrl            = "https://${PublicIP}:$WebPort"
    GatewayUrl        = "https://${PublicIP}:$GatewayPort"
    CertificateSha256 = $certSha256
    NormalGameExe     = 'N-Age-Play.normal-192.exe'
    NormalGameArgs    = '1 0'
    OfflineShopExe    = 'Nage9-Offline-Shop.exe'
    OfflineGameExe    = 'N-Age-Play.exe'
    RegisterExe       = 'Nage9-Register.exe'
    GuideFile         = (& $u '\u0e2d\u0e48\u0e32\u0e19\u0e01\u0e48\u0e2d\u0e19\u0e40\u0e02\u0e49\u0e32\u0e40\u0e01\u0e21.txt')
    PatchManifestUrl  = "https://${PublicIP}:$WebPort/patch/manifest.json"
    WebsiteUrl        = "https://${PublicIP}:$WebPort/member"
    DiscordUrl        = ''
    Announcement      = (& $u '\u0e40\u0e02\u0e49\u0e32\u0e40\u0e25\u0e48\u0e19\u0e1b\u0e01\u0e15\u0e34\u0e2b\u0e23\u0e37\u0e2d\u0e40\u0e1b\u0e34\u0e14\u0e2b\u0e25\u0e32\u0e22\u0e08\u0e2d \u0e01\u0e14 "\u0e40\u0e02\u0e49\u0e32\u0e40\u0e01\u0e21 (\u0e42\u0e2b\u0e21\u0e14\u0e1b\u0e01\u0e15\u0e34)" | \u0e15\u0e31\u0e49\u0e07\u0e23\u0e49\u0e32\u0e19\u0e1d\u0e32\u0e01\u0e02\u0e32\u0e22 \u0e01\u0e14 "\u0e23\u0e49\u0e32\u0e19\u0e04\u0e49\u0e32\u0e2d\u0e2d\u0e1f\u0e44\u0e25\u0e19\u0e4c" | \u0e40\u0e15\u0e34\u0e21\u0e40\u0e07\u0e34\u0e19 \u0e40\u0e0a\u0e47\u0e01\u0e22\u0e2d\u0e14\u0e2a\u0e30\u0e2a\u0e21 \u0e41\u0e25\u0e30\u0e0b\u0e37\u0e49\u0e2d\u0e0a\u0e38\u0e14\u0e41\u0e1f\u0e0a\u0e31\u0e48\u0e19 \u0e01\u0e14 "\u0e40\u0e15\u0e34\u0e21\u0e40\u0e07\u0e34\u0e19 / \u0e40\u0e27\u0e47\u0e1a\u0e21\u0e2d\u0e25\u0e25\u0e4c"')
}
$registerJson = [ordered]@{
    Endpoint          = "https://${PublicIP}:$WebPort"
    CertificateSha256 = $certSha256
}
$offlineJson = [ordered]@{
    GatewayUrl        = "https://${PublicIP}:$GatewayPort"
    CertificateSha256 = $certSha256
    LocalPort         = 17001
    GameSha256        = $OfflineGameSha256
}
if (-not [string]::IsNullOrWhiteSpace($tunnelToken)) {
    $offlineJson['TunnelAuthToken'] = $tunnelToken
}

[IO.File]::WriteAllText((Join-Path $exportDir 'Nage9-Launcher.json'), ($launcherJson | ConvertTo-Json -Depth 4), $utf8NoBom)
[IO.File]::WriteAllText((Join-Path $exportDir 'Nage9-Register.json'), ($registerJson | ConvertTo-Json -Depth 4), $utf8NoBom)
[IO.File]::WriteAllText((Join-Path $exportDir 'Nage9-Offline-Shop.json'), ($offlineJson | ConvertTo-Json -Depth 4), $utf8NoBom)

Write-Host ''
Write-Host '====================================================================' -ForegroundColor Green
Write-Host "  SWITCH TO $PublicIP COMPLETE!" -ForegroundColor Green
Write-Host '====================================================================' -ForegroundColor Green
Write-Host "  Player Web   : https://${PublicIP}:$WebPort/"
if (-not [string]::IsNullOrWhiteSpace($LanIP)) {
    Write-Host "  Local Admin  : https://${LanIP}:$WebPort/admin  (LAN-only)"
} else {
    Write-Host "  Local Admin  : https://127.0.0.1:$WebPort/admin  (via RDP / AdminAllowedIps)"
}
Write-Host "  Cert SHA-256 : $certSha256"
if (-not [string]::IsNullOrWhiteSpace($tunnelToken)) {
    Write-Host "  Gateway Token: $tunnelToken"
}
Write-Host "  Client JSONs : $exportDir"
Write-Host ''

# Check if game server is currently running and remind to restart
$gameProcs = @(Get-Process -Name 'login_server','agent_server' -ErrorAction SilentlyContinue)
if ($gameProcs.Count -gt 0) {
    Write-Host 'IMPORTANT: Game Server is currently running with the old serverlist.txt!' -ForegroundColor Yellow
    Write-Host "Run C:\N-age\Server\4-Stop-All.cmd then C:\N-age\Server\2-Start-All.cmd to load $PublicIP!" -ForegroundColor Yellow
} else {
    Write-Host 'NEXT STEP: Start Game Server with C:\N-age\Server\2-Start-All.cmd' -ForegroundColor Cyan
}
