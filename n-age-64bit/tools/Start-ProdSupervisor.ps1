<#
.SYNOPSIS
  Watchdog supervisor for n-age-64bit (login_server, peer_hub, map_server).
  Automatically restarts any crashed process and logs timestamps to supervisor.log.
  Never embeds credentials; supply ODBC connection string via -GameConnStr or $env:NAGE64_GAME_CONNSTR.
#>
[CmdletBinding()]
param(
    [string]$BindHost = '127.0.0.10',
    [int]$LoginPort = 16001,
    [int]$LegacyLoginPort = 300,
    [int]$AgentPort = 100,
    [int]$SysPort = 15001,
    [int]$HubAgentPort = 17001,
    [string]$BinDir = 'C:\Users\admin\Documents\ChatGPT\N-age\n-age-64bit\build\x64-Release',
    [string]$DataDir = 'C:\Users\admin\Documents\ChatGPT\N-age\n-age-64bit\dist\data',
    [string]$MapConfig = 'C:\Users\admin\Documents\ChatGPT\N-age\n-age-64bit\dist\nage64_test_zone_local.ini',
    [string]$LogDir = 'C:\Nage9-Logs',
    [string]$GameConnStr = $env:NAGE64_GAME_CONNSTR,
    [int]$RestartDelaySec = 3
)
$ErrorActionPreference = 'Stop'

if (-not (Test-Path $LogDir)) {
    New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
}
$supLog = Join-Path $LogDir 'supervisor.log'
function Write-Sup([string]$msg) {
    $line = "{0} {1}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $msg
    Add-Content -Path $supLog -Value $line
    Write-Host $line
}

$dbArg = if ([string]::IsNullOrWhiteSpace($GameConnStr)) { '' } else { " --game-connstr `"$GameConnStr`"" }
$specs = @(
    @{ Name = 'peer_hub';     Exe = 'nage64_peer_hub.exe';     Args = "--host $BindHost --sys-port $SysPort --agent-port $HubAgentPort --client-port $AgentPort --spawns `"$DataDir\world_spawns.tsv`"$dbArg" },
    @{ Name = 'login_server'; Exe = 'nage64_login_server.exe'; Args = "--host $BindHost --port $LoginPort --legacy-port $LegacyLoginPort --agent-host $BindHost --agent-port $AgentPort --hub-agent-port $HubAgentPort$dbArg" },
    @{ Name = 'map_server';   Exe = 'nage64_map_server.exe';   Args = "--config `"$MapConfig`"" }
)

$procs = @{}
function Start-Managed($s) {
    $exePath = Join-Path $BinDir $s.Exe
    if (-not (Test-Path $exePath)) { throw "Missing executable: $exePath" }
    $out = Join-Path $LogDir ("{0}.log" -f $s.Name)
    $err = Join-Path $LogDir ("{0}.err" -f $s.Name)
    $p = Start-Process -FilePath $exePath -ArgumentList $s.Args -WorkingDirectory $BinDir -WindowStyle Hidden -RedirectStandardOutput $out -RedirectStandardError $err -PassThru
    $procs[$s.Name] = $p
    Write-Sup "STARTED $($s.Name) pid=$($p.Id)"
}

Write-Sup "SUPERVISOR STARTING bind=$BindHost login=$LegacyLoginPort agent=$AgentPort"
try {
    foreach ($s in $specs) { Start-Managed $s; Start-Sleep -Milliseconds 700 }
    while ($true) {
        Start-Sleep -Seconds $RestartDelaySec
        foreach ($s in $specs) {
            $p = $procs[$s.Name]
            if ($null -eq $p -or $p.HasExited) {
                $code = if ($p) { $p.ExitCode } else { -1 }
                Write-Sup "EXITED $($s.Name) exit_code=$code -> restarting"
                Start-Managed $s
            }
        }
    }
} finally {
    Write-Sup "SUPERVISOR STOPPING"
    foreach ($p in $procs.Values) {
        if ($p -and -not $p.HasExited) {
            try { $p.Kill(); $p.WaitForExit(3000) | Out-Null } catch {}
        }
    }
}
