<#
Verifies Phase 4 warehouse (TINV) + bank/ATM persistence over encrypted TCP against isolated NAGE_TEST.
#>
[CmdletBinding()]
param([string]$Server = '.\SQLEXPRESS', [string]$Address = '127.0.0.6')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-wh-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null
$db = "Driver={SQL Server};Server=$Server;Database=NAGE_TEST;Trusted_Connection=Yes"
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii
$slot = 3; $charId = 199001 * 4 + $slot - 1; $name = 'W{0:D6}' -f (Get-Random -Maximum 999999)
$procs = @(); $failed = 0; $mine = $false
function Assert([bool]$ok, [string]$what) { Write-Host ('{0} {1}' -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $what); if (-not $ok) { $script:failed++ } }
function Invoke-Sql([string]$sql) {
    $c = New-Object Data.SqlClient.SqlConnection "Server=$Server;Database=NAGE_TEST;Integrated Security=SSPI"; $c.Open()
    try { $m = $c.CreateCommand(); $m.CommandText = $sql; $m.ExecuteScalar() } finally { $c.Close() }
}
function Start-Zone {
    $run = { param($exe, $argv) Start-Process (Join-Path $bin $exe) $argv -WorkingDirectory $work -WindowStyle Hidden -PassThru -RedirectStandardOutput "$work\$exe.log" -RedirectStandardError "$work\$exe.err" }
    $script:procs = @(
        (& $run 'nage64_login_server.exe' "--host $Address --port 16001 --legacy-port 300 --agent-host $Address --agent-port 100 --hub-agent-port 17001 --game-connstr `"$db`""),
        (& $run 'nage64_peer_hub.exe' "--host $Address --sys-port 15001 --agent-port 17001 --client-port 100 --spawns `"$root\dist\data\world_spawns.tsv`" --game-connstr `"$db`""))
    Start-Sleep -Milliseconds 1200
    $script:procs += (& $run 'nage64_map_server.exe' "--config `"$work\zone.ini`"")
    Start-Sleep -Milliseconds 1500
}
function Stop-Zone { foreach ($p in $script:procs) { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() } }; $script:procs = @() }
try {
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID = $charId") -ne 0) { throw "character $charId already exists" }
    $mine = $true
    Start-Zone
    $cr = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slot", '--create', $name, '--state') 2>&1 | ForEach-Object { "$_" }
    Assert ("$cr" -match 'PROBE-CREATE\] PASS') 'created test character for warehouse'
    Stop-Zone

    # Give 100000 money, 0 bankmoney, item 21001 in bag slot 0, and item 21002 in warehouse slot 1
    $bag = New-Object byte[] (18 * 60)
    $bag[0] = 0x09; $bag[1] = 0x52; $bag[6] = 1
    $bagHex = '0x' + ([BitConverter]::ToString($bag) -replace '-', '')
    $tinv = New-Object byte[] (12 * 60)
    $tinv[60] = 0x0A; $tinv[61] = 0x52; $tinv[66] = 1
    $tinvHex = '0x' + ([BitConverter]::ToString($tinv) -replace '-', '')
    Invoke-Sql "UPDATE CharInfo SET money = 100000, bankmoney = 0, iitem_ = $bagHex, titem_ = $tinvHex WHERE charPropID = $charId" | Out-Null

    Start-Zone
    $o = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slot", '--warehouse') 2>&1 | ForEach-Object { "$_" }
    $line = "$($o | Select-String 'LEGACY-PROBE-WAREHOUSE\]')"
    Write-Host "  $line"
    Assert ($line -match 'PASS bal=1 dep=1 atm=1 put=1 take=1 att=1') 'bank/ATM deposit+withdraw and TINV put+take passed'
    Start-Sleep -Milliseconds 1000
    Stop-Zone

    Assert ([long](Invoke-Sql "SELECT CAST(money AS bigint) FROM CharInfo WHERE charPropID = $charId") -eq 80000) 'money=80000 persisted to NAGE_TEST'
    Assert ([long](Invoke-Sql "SELECT CAST(bankmoney AS bigint) FROM CharInfo WHERE charPropID = $charId") -eq 20000) 'bankmoney=20000 persisted to NAGE_TEST'
    $tinvBytes = [byte[]](Invoke-Sql "SELECT SUBSTRING(titem_, 61, 7) FROM CharInfo WHERE charPropID = $charId")
    $tinvCheck = '0x' + ([BitConverter]::ToString($tinvBytes) -replace '-', '')
    Assert ($tinvCheck -eq '0x0A520000000001') "titem_ slot 1 round-tripped intact ($tinvCheck)"
} finally {
    Stop-Zone
    if ($mine) { Invoke-Sql "DELETE CharInfo WHERE charPropID = $charId AND charName = '$name'" | Out-Null }
}
if ($failed) { Write-Host "[warehouse] $failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[warehouse] PASS'
