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
    [switch]$JsonOnly
)
$ErrorActionPreference = 'Stop'
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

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

function Test-LocalHttpsHealth([int]$Port) {
    if (-not ('NageOpsHealthProbe' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Net;
public static class NageOpsHealthProbe {
    public static int GetStatus(string url) {
        var prev = ServicePointManager.SecurityProtocol;
        try {
            ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
            var req = (HttpWebRequest)WebRequest.Create(url);
            req.Timeout = 4000;
            req.ServerCertificateValidationCallback = (s, c, ch, e) => true;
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
    return ([NageOpsHealthProbe]::GetStatus("https://127.0.0.1:$Port/health") -eq 200)
}

function Get-ServiceStateSafe([string]$Name) {
    $svc = Get-Service -Name $Name -ErrorAction SilentlyContinue
    if (-not $svc) { return 'Missing' }
    return [string]$svc.Status
}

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
    web_https      = Test-LocalHttpsHealth $WebPort
    gateway_https  = Test-LocalHttpsHealth $GatewayPort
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
            $manageServer = Join-Path $ServerRoot 'Manage-Server.ps1'
            if (Test-Path -LiteralPath $manageServer) {
                try {
                    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $manageServer -Mode Verify | Out-Null
                    $healActions.Add('Ran Manage-Server.ps1 -Mode Verify to start missing game processes')
                } catch {
                    $healActions.Add("Manage-Server Verify failed: $($_.Exception.Message)")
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

if (-not [string]::IsNullOrWhiteSpace($WebhookUrl) -and $overallStatus -eq 'DEGRADED') {
    try {
        $payload = @{ content = ("[N-age VM {0}] Status={1} | {2}" -f $env:COMPUTERNAME, $overallStatus, ($issues -join ' ; ')) } | ConvertTo-Json -Compress
        Invoke-RestMethod -Uri $WebhookUrl -Method Post -ContentType 'application/json' -Body $payload -TimeoutSec 10 | Out-Null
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
