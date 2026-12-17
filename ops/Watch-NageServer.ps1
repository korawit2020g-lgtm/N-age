[CmdletBinding()]
param(
    [string]$PublicIP = '192.168.1.13',
    [string]$ServerRoot = 'C:\N-age\Server',
    [string]$MaintenanceLockPath = 'C:\N-age\MAINTENANCE.lock',
    [string]$LogDir = 'C:\N-age\Operations\logs',
    [int]$ExpectedCoreCount = 5,
    [int]$ExpectedMapNpcCount = 62,
    [int]$WebPort = 8443,
    [int]$GatewayPort = 8444,
    [string]$WebServiceName = 'Nage9WebAdmin',
    [string]$GatewayServiceName = 'Nage9OfflineShop',
    [string]$SqlServiceName = 'MSSQL$NAGE',
    [switch]$AutoHeal,
    [string]$WebhookUrl = '',
    [string]$WebhookSecretPath = 'C:\N-age\Operations\webhook.dpapi',
    [string]$WebConfigPath = '',
    [string]$GatewayConfigPath = '',
    [switch]$JsonOnly
)
$ErrorActionPreference = 'Stop'
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
$psExe = 'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe'
$webhookEntropy = [Text.Encoding]::UTF8.GetBytes('Nage9-Operations-Webhook-v1')

function Test-ValidWebhookUrl([string]$Url) {
    if ([string]::IsNullOrWhiteSpace($Url)) { return $false }
    if ($Url -match '[\s"\x00-\x1F\x7F]') { return $false }
    $parsed = $null
    return ([Uri]::TryCreate($Url, [UriKind]::Absolute, [ref]$parsed) -and
        $parsed.Scheme -ieq 'https' -and
        -not [string]::IsNullOrWhiteSpace($parsed.Host))
}

function Resolve-WebhookUrl {
    if (-not [string]::IsNullOrWhiteSpace($WebhookUrl)) {
        if (-not (Test-ValidWebhookUrl $WebhookUrl)) {
            throw 'Invalid -WebhookUrl: must be a valid https:// URL without whitespace, quotes, or control characters.'
        }
        return $WebhookUrl
    }
    if (-not [string]::IsNullOrWhiteSpace($WebhookSecretPath) -and (Test-Path -LiteralPath $WebhookSecretPath -PathType Leaf)) {
        try {
            Add-Type -AssemblyName System.Security
            $protected = [IO.File]::ReadAllBytes($WebhookSecretPath)
            $plain = [System.Security.Cryptography.ProtectedData]::Unprotect(
                $protected,
                $webhookEntropy,
                [System.Security.Cryptography.DataProtectionScope]::LocalMachine
            )
            try {
                $decoded = [Text.Encoding]::UTF8.GetString($plain).Trim()
            } finally {
                [Array]::Clear($plain, 0, $plain.Length)
            }
            if (Test-ValidWebhookUrl $decoded) { return $decoded }
        } catch {
            # Corrupted or unreadable secret file must not prevent health checks from running
        }
    }
    return ''
}

function Get-CertSha256FromX509([System.Security.Cryptography.X509Certificates.X509Certificate2]$Cert) {
    if ($null -eq $Cert) { return '' }
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        return ([BitConverter]::ToString($sha.ComputeHash($Cert.RawData)) -replace '-', '').ToUpperInvariant()
    } finally {
        $sha.Dispose()
    }
}

function Get-ExpectedCertSha256([string[]]$ConfigCandidates, [string[]]$CerCandidates) {
    foreach ($cfgPath in $ConfigCandidates) {
        if ([string]::IsNullOrWhiteSpace($cfgPath) -or -not (Test-Path -LiteralPath $cfgPath -PathType Leaf)) { continue }
        try {
            $cfg = Get-Content -LiteralPath $cfgPath -Raw -Encoding UTF8 | ConvertFrom-Json
            if ($null -eq $cfg) { continue }
            $props = $cfg.PSObject.Properties.Name
            if ($props -contains 'CertificateSha256' -and [string]$cfg.CertificateSha256 -match '^[A-Fa-f0-9]{64}$') {
                return ([string]$cfg.CertificateSha256).ToUpperInvariant()
            }
            foreach ($thumbProp in @('CertificateThumbprint', 'LocalMachineThumbprint')) {
                if ($props -contains $thumbProp -and [string]$cfg.$thumbProp -match '^[A-Fa-f0-9]{40}$') {
                    $thumb = ([string]$cfg.$thumbProp).ToUpperInvariant()
                    $storeCert = Get-Item -LiteralPath ("Cert:\LocalMachine\My\$thumb") -ErrorAction SilentlyContinue
                    if ($storeCert) {
                        return (Get-CertSha256FromX509 $storeCert)
                    }
                }
            }
            if ($props -contains 'CertificatePath' -and -not [string]::IsNullOrWhiteSpace([string]$cfg.CertificatePath)) {
                $certFile = [string]$cfg.CertificatePath
                if (-not [IO.Path]::IsPathRooted($certFile)) {
                    $certFile = Join-Path (Split-Path -Parent $cfgPath) $certFile
                }
                if (Test-Path -LiteralPath $certFile -PathType Leaf) {
                    $loaded = $null
                    try {
                        $loaded = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($certFile)
                        return (Get-CertSha256FromX509 $loaded)
                    } catch {
                        # Encrypted PFX without password falls through to .cer check
                    } finally {
                        if ($loaded) { $loaded.Dispose() }
                    }
                }
            }
        } catch {
            # Ignore unreadable config candidate and continue checking others
        }
    }
    foreach ($cerPath in $CerCandidates) {
        if ([string]::IsNullOrWhiteSpace($cerPath) -or -not (Test-Path -LiteralPath $cerPath -PathType Leaf)) { continue }
        $loaded = $null
        try {
            $loaded = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($cerPath)
            return (Get-CertSha256FromX509 $loaded)
        } catch {
            # Ignore unreadable .cer candidate
        } finally {
            if ($loaded) { $loaded.Dispose() }
        }
    }
    return ''
}

function Test-LocalTcpPort([int]$Port) {
    $c = New-Object System.Net.Sockets.TcpClient
    try {
        $ar = $c.BeginConnect('127.0.0.1', $Port, $null, $null)
        return ($ar.AsyncWaitHandle.WaitOne(1500, $false) -and $c.Connected)
    } catch {
        return $false
    } finally {
        $c.Close()
    }
}

function Test-LocalHttpsHealth([int]$Port, [string]$ExpectedSha256 = '') {
    if (-not ('NageOpsPinnedHealthProbe' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Net;
using System.Net.Security;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;

public static class NageOpsPinnedHealthProbe {
    private static bool FixedTimeEquals(byte[] a, byte[] b) {
        if (a == null || b == null || a.Length != b.Length) return false;
        int diff = 0;
        for (int i = 0; i < a.Length; i++) diff |= a[i] ^ b[i];
        return diff == 0;
    }

    private static byte[] ParseHex32(string hex) {
        if (string.IsNullOrEmpty(hex) || hex.Length != 64) return null;
        var bytes = new byte[32];
        for (int i = 0; i < 32; i++) {
            bytes[i] = Convert.ToByte(hex.Substring(i * 2, 2), 16);
        }
        return bytes;
    }

    public static int GetStatus(string url, string expectedSha256) {
        var prev = ServicePointManager.SecurityProtocol;
        try {
            ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
            var req = (HttpWebRequest)WebRequest.Create(url);
            req.Timeout = 4000;
            req.AllowAutoRedirect = false;
            byte[] expectedPin = ParseHex32(expectedSha256);
            req.ServerCertificateValidationCallback = (sender, cert, chain, sslErrors) => {
                if (cert == null) return false;
                if (expectedPin == null) {
                    return sslErrors == SslPolicyErrors.None;
                }
                using (var cert2 = new X509Certificate2(cert)) {
                    var now = DateTime.UtcNow;
                    if (now < cert2.NotBefore.ToUniversalTime() || now > cert2.NotAfter.ToUniversalTime()) {
                        return false;
                    }
                    using (var sha = SHA256.Create()) {
                        var actualPin = sha.ComputeHash(cert2.RawData);
                        return FixedTimeEquals(actualPin, expectedPin);
                    }
                }
            };
            using (var resp = (HttpWebResponse)req.GetResponse()) {
                return (int)resp.StatusCode;
            }
        } catch {
            return 0;
        } finally {
            ServicePointManager.SecurityProtocol = prev;
        }
    }
}
'@
    }
    return ([NageOpsPinnedHealthProbe]::GetStatus("https://127.0.0.1:$Port/health", $ExpectedSha256) -eq 200)
}

function Get-ServiceStateSafe([string]$Name) {
    $svc = Get-Service -Name $Name -ErrorAction SilentlyContinue
    if (-not $svc) { return 'Missing' }
    return [string]$svc.Status
}

$effectiveWebhook = Resolve-WebhookUrl

$nageBase = if (-not [string]::IsNullOrWhiteSpace($ServerRoot)) { Split-Path -Parent ($ServerRoot.TrimEnd('\')) } else { 'C:\N-age' }
$webConfigCandidates = @(
    $WebConfigPath,
    (Join-Path $nageBase 'Web-Registration\settings.json'),
    'C:\N-age\Web-Registration\settings.json'
)
$webCerCandidates = @(
    (Join-Path $nageBase 'Web-Registration\Nage9-Web-Server.cer'),
    'C:\N-age\Web-Registration\Nage9-Web-Server.cer'
)
$gwConfigCandidates = @(
    $GatewayConfigPath,
    (Join-Path $nageBase 'OfflineShop-Gateway\settings.json'),
    (Join-Path $nageBase 'Offline-Shop-Gateway\settings.json'),
    'C:\N-age\OfflineShop-Gateway\settings.json',
    'C:\N-age\Offline-Shop-Gateway\settings.json'
)
$webCertPin = Get-ExpectedCertSha256 -ConfigCandidates $webConfigCandidates -CerCandidates $webCerCandidates
$gwCertPin = Get-ExpectedCertSha256 -ConfigCandidates $gwConfigCandidates -CerCandidates $webCerCandidates
if ([string]::IsNullOrEmpty($gwCertPin)) { $gwCertPin = $webCertPin }

$maintenanceActive = Test-Path -LiteralPath $MaintenanceLockPath
$coreNames = @('system_server', 'agent_server', 'agent_server_board', 'board_server', 'login_server')
$procs = @(Get-Process -ErrorAction SilentlyContinue)

$coreFound = @($coreNames | Where-Object { $n = $_; ($procs | Where-Object { $_.ProcessName -ieq $n }).Count -gt 0 })
$mapProcs = @($procs | Where-Object { $_.ProcessName -match '^\[\d+\]map_' })
$npcProcs = @($procs | Where-Object { $_.ProcessName -match '^\[\d+\]npc_' })
$mapNpcCount = $mapProcs.Count + $npcProcs.Count

$sqlState = Get-ServiceStateSafe $SqlServiceName
$webState = Get-ServiceStateSafe $WebServiceName
$gwState  = Get-ServiceStateSafe $GatewayServiceName

$ports = [ordered]@{
    game_agent_100 = Test-LocalTcpPort 100
    game_login_300 = Test-LocalTcpPort 300
    game_board_700 = Test-LocalTcpPort 700
    web_https      = Test-LocalHttpsHealth -Port $WebPort -ExpectedSha256 $webCertPin
    gateway_https  = Test-LocalHttpsHealth -Port $GatewayPort -ExpectedSha256 $gwCertPin
}

$issues = New-Object System.Collections.Generic.List[string]
if ($sqlState -ne 'Running') { $issues.Add("SQL service $SqlServiceName is $sqlState") }
if ($coreFound.Count -lt $ExpectedCoreCount) { $issues.Add("Core servers running: $($coreFound.Count)/$ExpectedCoreCount") }
if ($mapNpcCount -lt $ExpectedMapNpcCount) { $issues.Add("Map/NPC processes running: $mapNpcCount/$ExpectedMapNpcCount") }
if (-not $ports.game_agent_100) { $issues.Add('Game Agent TCP 100 not listening') }
if (-not $ports.game_login_300) { $issues.Add('Game Login TCP 300 not listening') }
if ($webState -ne 'Running' -or -not $ports.web_https) { $issues.Add("WebAdmin ($WebServiceName) state=$webState health=$($ports.web_https)") }
if ($gwState -ne 'Running' -or -not $ports.gateway_https) { $issues.Add("OfflineShop Gateway ($GatewayServiceName) state=$gwState health=$($ports.gateway_https)") }

$healActions = New-Object System.Collections.Generic.List[string]
if ($AutoHeal -and $issues.Count -gt 0) {
    if ($maintenanceActive) {
        $healActions.Add("SKIPPED_AUTOHEAL: Maintenance lock present at $MaintenanceLockPath")
    } else {
        if ($webState -eq 'Stopped') {
            try {
                Start-Service -Name $WebServiceName -ErrorAction Stop
                $healActions.Add("Restarted Windows service $WebServiceName")
            } catch {
                $healActions.Add("Failed restarting $WebServiceName : $($_.Exception.Message)")
            }
        }
        if (($coreFound.Count -lt $ExpectedCoreCount -or $mapNpcCount -lt $ExpectedMapNpcCount) -and $sqlState -eq 'Running') {
            $startScript = Join-Path $ServerRoot 'Control\Start-Nage9.ps1'
            $manageServer = Join-Path $ServerRoot 'Manage-Server.ps1'
            if (Test-Path -LiteralPath $startScript) {
                try {
                    & $psExe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $startScript -NoNotepad | Out-Null
                    $healActions.Add('Ran Control\Start-Nage9.ps1 -NoNotepad non-interactively to start missing game processes')
                } catch {
                    $healActions.Add("Start-Nage9 AutoHeal failed: $($_.Exception.Message)")
                }
            } elseif (Test-Path -LiteralPath $manageServer) {
                try {
                    & $psExe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $manageServer -Mode Start -NoNotepad | Out-Null
                    $healActions.Add('Ran Manage-Server.ps1 -Mode Start -NoNotepad to start missing game processes')
                } catch {
                    $healActions.Add("Manage-Server Start failed: $($_.Exception.Message)")
                }
            }
        }
        if ($gwState -eq 'Stopped' -and (Test-LocalTcpPort 100)) {
            try {
                Start-Service -Name $GatewayServiceName -ErrorAction Stop
                $healActions.Add("Restarted Windows service $GatewayServiceName")
            } catch {
                $healActions.Add("Failed restarting $GatewayServiceName : $($_.Exception.Message)")
            }
        }
    }
}

$overallStatus = if ($maintenanceActive) {
    'MAINTENANCE'
} elseif ($issues.Count -eq 0) {
    'HEALTHY'
} else {
    'DEGRADED'
}

$report = [ordered]@{
    timestamp_utc      = [DateTime]::UtcNow.ToString('o')
    host               = $env:COMPUTERNAME
    public_ip          = $PublicIP
    status             = $overallStatus
    maintenance_lock   = $maintenanceActive
    sql_service        = $sqlState
    web_service        = $webState
    gateway_service    = $gwState
    core_running       = $coreFound.Count
    core_expected      = $ExpectedCoreCount
    map_running        = $mapProcs.Count
    npc_running        = $npcProcs.Count
    map_npc_expected   = $ExpectedMapNpcCount
    probes             = $ports
    issues             = @($issues)
    heal_actions       = @($healActions)
}

if (-not [string]::IsNullOrWhiteSpace($LogDir)) {
    New-Item -ItemType Directory -Path $LogDir -Force | Out-Null
    $today = Get-Date -Format 'yyyyMMdd'
    $logLine = "{0} [{1}] core={2}/{3} map_npc={4}/{5} web={6} gw={7} issues={8}" -f `
        (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $overallStatus, $coreFound.Count, $ExpectedCoreCount, `
        $mapNpcCount, $ExpectedMapNpcCount, $ports.web_https, $ports.gateway_https, ($issues -join '; ')
    Add-Content -LiteralPath (Join-Path $LogDir "watchdog-$today.log") -Value $logLine -Encoding UTF8
    [IO.File]::WriteAllText((Join-Path $LogDir 'latest-health.json'), ($report | ConvertTo-Json -Depth 6), $utf8NoBom)
    # Prune logs older than 14 days
    Get-ChildItem -LiteralPath $LogDir -Filter 'watchdog-*.log' | Where-Object { $_.LastWriteTime -lt (Get-Date).AddDays(-14) } | Remove-Item -Force -ErrorAction SilentlyContinue
}

if (-not [string]::IsNullOrWhiteSpace($effectiveWebhook) -and $overallStatus -eq 'DEGRADED' -and (Test-ValidWebhookUrl $effectiveWebhook)) {
    try {
        $payload = @{ content = ("[N-age VM {0}] Status={1} | {2}" -f $env:COMPUTERNAME, $overallStatus, ($issues -join ' ; ')) } | ConvertTo-Json -Compress
        Invoke-RestMethod -Uri $effectiveWebhook -Method Post -ContentType 'application/json' -Body $payload -TimeoutSec 10 | Out-Null
    } catch {
        # Alert failure must not mask the primary health exit status
    }
}

if ($JsonOnly) {
    $report | ConvertTo-Json -Depth 6
} else {
    Write-Output ("=== N-age Server Health ({0}) : {1} ===" -f $env:COMPUTERNAME, $overallStatus)
    Write-Output ("SQL ({0}): {1} | WebAdmin: {2} (HTTPS={3}) | Gateway: {4} (HTTPS={5})" -f $SqlServiceName, $sqlState, $webState, $ports.web_https, $gwState, $ports.gateway_https)
    Write-Output ("Game Processes: Core={0}/{1}, Map={2}, NPC={3} (Total={4}/{5})" -f $coreFound.Count, $ExpectedCoreCount, $mapProcs.Count, $npcProcs.Count, ($coreFound.Count + $mapNpcCount), ($ExpectedCoreCount + $ExpectedMapNpcCount))
    Write-Output ("TCP Probes: Agent100={0} Login300={1} Board700={2}" -f $ports.game_agent_100, $ports.game_login_300, $ports.game_board_700)
    if ($issues.Count -gt 0) {
        Write-Output "Issues:"
        $issues | ForEach-Object { Write-Output "  - $_" }
    }
    if ($healActions.Count -gt 0) {
        Write-Output "Heal Actions:"
        $healActions | ForEach-Object { Write-Output "  * $_" }
    }
}

if ($overallStatus -eq 'DEGRADED') { exit 2 }
exit 0
