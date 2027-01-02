<#
.SYNOPSIS
    Runs the isolated multi-client soak & load test (nage64_soak_load.exe) against NAGE_TEST.
.DESCRIPTION
    Starts a 3-process test zone on dedicated loopback (127.0.0.15) with --soak-test,
    seeds temporary soak characters in NAGE_TEST, runs concurrent encrypted clients
    through full gameplay actions, verifies zero server crashes / zero action errors /
    zero unexpected disconnects, writes a JSON soak report, and cleans up all temporary
    CharInfo, UnionInfo, and UnionMember rows in finally.
#>
[CmdletBinding()]
param(
    [string]$Server = '.\SQLEXPRESS',
    [string]$Address = '127.0.0.15',
    [int]$Clients = 12,
    [int]$DurationSec = 45,
    [string]$AccountPrefix = 'soak',
    [string]$ReportPath = ''
)

$ErrorActionPreference = 'Stop'

if ($Address -notmatch '^127\.\d{1,3}\.\d{1,3}\.\d{1,3}$') {
    throw "Refusing non-loopback address '$Address'. Only 127.0.0.x is permitted."
}
if ($Clients -lt 1 -or $Clients -gt 18) {
    throw "Clients must be between 1 and 18 (got $Clients)."
}
if ($DurationSec -lt 5) {
    throw "DurationSec must be at least 5 seconds (got $DurationSec)."
}

$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
if (-not $ReportPath) {
    $ReportPath = Join-Path $PSScriptRoot 'soak-load-latest.json'
}
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-soak-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null

$db = "Driver={SQL Server};Server=$Server;Database=NAGE_TEST;Trusted_Connection=Yes"
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii

$minPropId = 199003
$maxPropId = 199020
$minCharId = $minPropId * 4
$maxCharId = $maxPropId * 4 + 3

$script:procs = @()
$script:failed = 0
$script:createdChars = $false

function Assert([bool]$ok, [string]$what) {
    Write-Host ('{0} {1}' -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $what)
    if (-not $ok) { $script:failed++ }
}

function Invoke-Sql([string]$sql) {
    $c = New-Object Data.SqlClient.SqlConnection "Server=$Server;Database=NAGE_TEST;Integrated Security=SSPI"
    $c.Open()
    try {
        $m = $c.CreateCommand()
        $m.CommandText = $sql
        $m.ExecuteScalar()
    } finally {
        $c.Close()
    }
}

function Start-Zone {
    $run = {
        param($exe, $argv)
        Start-Process (Join-Path $bin $exe) $argv -WorkingDirectory $work -WindowStyle Hidden -PassThru `
            -RedirectStandardOutput "$work\$exe.log" -RedirectStandardError "$work\$exe.err"
    }
    $script:procs = @(
        (& $run 'nage64_login_server.exe' "--soak-test --host $Address --port 16001 --legacy-port 300 --agent-host $Address --agent-port 100 --hub-agent-port 17001 --game-connstr `"$db`""),
        (& $run 'nage64_peer_hub.exe' "--host $Address --sys-port 15001 --agent-port 17001 --client-port 100 --spawns `"$root\dist\data\world_spawns.tsv`" --game-connstr `"$db`"")
    )
    Start-Sleep -Milliseconds 1200
    $script:procs += (& $run 'nage64_map_server.exe' "--config `"$work\zone.ini`"")
    Start-Sleep -Milliseconds 1500
}

function Stop-Zone {
    foreach ($p in $script:procs) {
        if ($p -and -not $p.HasExited) {
            $p.Kill()
            $p.WaitForExit()
        }
    }
    $script:procs = @()
}

try {
    $existing = [int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID BETWEEN $minCharId AND $maxCharId")
    if ($existing -ne 0) {
        throw "Soak CharInfo rows already exist in range ${minCharId}..${maxCharId} (count=$existing). Clean up before running."
    }

    Start-Zone
    $aliveAtStart = (@($script:procs | Where-Object { -not $_.HasExited })).Count
    Assert ($aliveAtStart -eq 3) "isolated 3-process zone running on $Address (alive=$aliveAtStart/3)"

    # Create temporary slot-1 soak characters (soak01..soakNN) via login_server, then seed funds & combat stats in NAGE_TEST.
    $script:createdChars = $true
    $loginExe = Join-Path $bin 'nage64_login_server.exe'
    $allCreated = $true
    $tag = '{0:D3}' -f (Get-Random -Maximum 1000)
    for ($i = 1; $i -le $Clients; $i++) {
        $acct = '{0}{1:D2}' -f $AccountPrefix, $i
        $cname = 'Sk{0:D2}{1}' -f $i, $tag
        $crOut = & $loginExe @('--probe-legacy', $Address, '300', $acct, $acct, '--slot', '1', '--create', $cname) 2>&1 | ForEach-Object { "$_" }
        if ("$crOut" -notmatch 'PROBE-CREATE\] PASS') {
            $allCreated = $false
            Write-Host "  Create failed for ${acct}: $crOut"
            break
        }
    }
    Assert $allCreated "created $Clients temporary soak characters in NAGE_TEST"

    Invoke-Sql "UPDATE CharInfo SET money = 5000000, bankmoney = 100000, Lv = 10, HP = 1000, Str = 120, Dex = 60, cmap = 1, x = 5560, z = 10000 WHERE charPropID BETWEEN $minCharId AND $maxCharId" | Out-Null

    # Run concurrent multi-client soak & load harness
    $soakExe = Join-Path $bin 'nage64_soak_load.exe'
    $soakArgs = @(
        '--host', $Address,
        '--login-port', '300',
        '--agent-port', '100',
        '--clients', "$Clients",
        '--duration-sec', "$DurationSec",
        '--account-prefix', $AccountPrefix,
        '--report', $ReportPath
    )
    Write-Host "[soak] Launching $Clients concurrent encrypted clients for ${DurationSec}s on $Address..."
    $soakOut = & $soakExe @soakArgs 2>&1 | ForEach-Object { "$_" }
    $soakExit = $LASTEXITCODE
    foreach ($line in $soakOut) { Write-Host "  $line" }

    # Verify zero unexpected server crashes BEFORE stopping servers
    $crashed = @($script:procs | Where-Object { $_.HasExited })
    Assert ($crashed.Count -eq 0) "zero unexpected server crashes across all 3 server processes (crashed=$($crashed.Count))"

    Assert ($soakExit -eq 0) "nage64_soak_load.exe exited cleanly (exit=$soakExit)"
    Assert (Test-Path $ReportPath) "soak JSON report written to $ReportPath"

    if (Test-Path $ReportPath) {
        $rep = Get-Content $ReportPath -Raw | ConvertFrom-Json
        Assert ($rep.clients_connected -eq $rep.clients_target) "all $($rep.clients_target) clients connected ($($rep.clients_connected)/$($rep.clients_target))"
        Assert ($rep.unexpected_disconnects -eq 0) "zero unexpected disconnects ($($rep.unexpected_disconnects))"
        Assert ($rep.action_errors -eq 0) "zero action errors ($($rep.action_errors))"
        Assert ($rep.actions_ok -gt 0) "positive total actions_ok ($($rep.actions_ok)), sent=$($rep.packets_sent), recv=$($rep.packets_recv)"
        foreach ($cat in @('movement','chat','combat','shop','inventory_warehouse','party','trade','personal_shop')) {
            $cobj = $rep.categories.$cat
            $ok = ($cobj.ok -gt 0 -and $cobj.errors -eq 0)
            Assert $ok "category '$cat' ok=$($cobj.ok) errors=$($cobj.errors)"
        }
    }

    Stop-Zone
} finally {
    Stop-Zone
    if ($script:createdChars) {
        try { Invoke-Sql "DELETE FROM UnionMember WHERE charpropid BETWEEN $minCharId AND $maxCharId" | Out-Null } catch {}
        try { Invoke-Sql "DELETE FROM UnionInfo WHERE ownerid BETWEEN $minCharId AND $maxCharId" | Out-Null } catch {}
        try { Invoke-Sql "DELETE FROM CharInfo WHERE charPropID BETWEEN $minCharId AND $maxCharId" | Out-Null } catch {}
    }
    $leftover = [int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID BETWEEN $minCharId AND $maxCharId")
    if ($leftover -ne 0) {
        Write-Host "FAIL cleanup left $leftover CharInfo rows in ${minCharId}..${maxCharId}"
        $script:failed++
    } else {
        Write-Host "PASS cleanup verified 0 soak CharInfo/Union rows remaining in NAGE_TEST"
    }
}

if ($script:failed) {
    Write-Host "[soak] $script:failed FAILED, server logs preserved at: $work"
    exit 1
}

Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
Write-Host '[soak] PASS'
